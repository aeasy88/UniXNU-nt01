// SPDX-License-Identifier: BSD-2-Clause-Patent
// NT01 Test 25 WCN7850 Ath12k board glue: Apps-SMMU stream mapping, contiguous DMA,
// PCI MSI capability programming, firmware VFS and the native kern-control transport.
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <mach/mach_time.h>
#include <pexpert/pexpert.h>
#include <sys/errno.h>
#include <sys/kern_control.h>
#include <sys/kern_control_private.h>
#include <sys/kpi_mbuf.h>
#include <sys/socket.h>
#include <stdarg.h>
#include <string.h>
#include "Nt01Hardware.h"
#include "WifiFirmware.h"
#include "nw_abi.h"
#include "nw_control.h"
#include "nw_control_endpoint.h"

extern "C" volatile uint32_t nt01_wifi_stats[16];
extern "C" int nt01_wifi_firmware_read(const char *, uint8_t **, size_t *) __attribute__((weak_import));
extern "C" void nt01_wifi_net_start(const uint8_t mac[6]);

extern "C" void native_wifi_logf(int level, const char *fmt, ...) {
    char line[192];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt ? fmt : "", ap);
    va_end(ap);
    IOLog("NT01 WiFi[%d]: %s\n", level, line);
}
// Optional BootUiTrace hooks are not part of the NT01 driver archive. Keep the
// Wi-Fi stall reporter callable without introducing unresolved imports.
extern "C" int boot_kthread_report(const char *, char *out, unsigned size) {
    if (out && size) out[0] = '\0';
    return ENOENT;
}
extern "C" unsigned boot_cpu_kick(char *out, unsigned size) {
    if (out && size) out[0] = '\0';
    return 0;
}
// Optional integrations are not present in the NT01 driver archive. Keep the
// Wi-Fi power-policy and AWDL paths linkable when those integrations are absent.
extern "C" void nt01_wifi_awdl_radio_power(int) {}
extern "C" void nt01_backlight_policy_refresh(void) {}

namespace {
struct Mmio { IOMemoryMap *map = nullptr; volatile uint32_t *va = nullptr; };
Mmio gBar, gCfg, gSmmu;
IOBufferMemoryDescriptor *gDma;
uint8_t *gDmaVa;
uint64_t gDmaBus;
size_t gDmaBytes;
volatile uint32_t gStarted;
uint16_t gMsiCap;

bool mapMmio(Mmio &m, uint64_t pa, size_t bytes) {
    IODeviceMemory *mem = IODeviceMemory::withRange(pa, bytes);
    m.map = mem ? mem->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
    if (mem) mem->release();
    m.va = m.map ? reinterpret_cast<volatile uint32_t *>(m.map->getVirtualAddress()) : nullptr;
    return m.va != nullptr;
}
void unmapMmio(Mmio &m) { if (m.map) m.map->release(); m = {}; }
void barrier() { __asm__ volatile("dsb sy" ::: "memory"); }

// Qualcomm Apps SMMU firmware leaves the last context bank reserved for the
// pass-through streams. S2CR is programmed before SMR, then read back.
bool mapStream(uint16_t sid, unsigned slot, unsigned bank, unsigned pages) {
    volatile uint32_t *s = gSmmu.va;
    (void)pages;
    s[0x1800 / 4 + bank] = 1u;                 // CBA2R.VA64
    s[0x1000 / 4 + bank] = 0x10000u;            // CBAR S1_TRANS_S2_BYPASS
    s[0xc00 / 4 + slot] = bank;                 // S2CR type=translate, bank
    barrier();
    s[0x800 / 4 + slot] = 0x80000000u | sid;    // SMR valid, exact SID
    barrier();
    return s[0x1000 / 4 + bank] == 0x10000u &&
           s[0x1800 / 4 + bank] == 1u &&
           s[0xc00 / 4 + slot] == bank &&
           s[0x800 / 4 + slot] == (0x80000000u | sid);
}

bool configureSmmu() {
    if (!mapMmio(gSmmu, NT01_APPS_SMMU_BASE, NT01_APPS_SMMU_SIZE)) return false;
    const uint32_t idr0 = gSmmu.va[0x20 / 4], idr1 = gSmmu.va[0x24 / 4], idr2 = gSmmu.va[0x28 / 4];
    unsigned groups = idr0 & 0xffu, banks = idr1 & 0xffu;
    unsigned pages = 1u << (((idr1 >> 28) & 7u) + 1u);
    if (!groups || groups > 128u || banks < 2u || banks > 128u || pages > 128u ||
        (pages + banks) * 4096u > NT01_APPS_SMMU_SIZE || (idr1 >> 31) || !(idr0 & (1u << 30))) return false;
    const unsigned bank = banks - 1u;
    unsigned free0 = 0xffffffffu, free1 = 0xffffffffu;
    for (unsigned i = 0; i < groups; ++i) {
        const uint32_t smr = gSmmu.va[0x800 / 4 + i];
        if (!(smr & 0x80000000u)) { if (free0 == 0xffffffffu) free0 = i; continue; }
        if ((smr & 0x7fff7fffu) == NT01_PCIE0_SID_ROOT) free0 = i;
        if ((smr & 0x7fff7fffu) == NT01_PCIE0_SID_RADIO) free1 = i;
    }
    if (free0 == 0xffffffffu) return false;
    if (free1 == 0xffffffffu || free1 == free0) {
        for (unsigned i = 0; i < groups; ++i) if (i != free0 && !(gSmmu.va[0x800 / 4 + i] & 0x80000000u)) { free1 = i; break; }
    }
    if (free1 == 0xffffffffu) return false;
    const bool ok0 = mapStream(static_cast<uint16_t>(NT01_PCIE0_SID_ROOT), free0, bank, pages);
    const bool ok1 = mapStream(static_cast<uint16_t>(NT01_PCIE0_SID_RADIO), free1, bank, pages);
    if (ok0 && ok1) {
        IOLog("NT01 WiFi: Apps SMMU bypass bank=%u SID 0x%x/0x%x slots=%u/%u OAS=%u\n",
              bank, NT01_PCIE0_SID_ROOT, NT01_PCIE0_SID_RADIO, free0, free1, (idr2 >> 4) & 7u);
    }
    return ok0 && ok1;
}

bool dmaInit() {
    if (gDma) return true;
    gDma = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(
        kernel_task,
        static_cast<IOOptionBits>(kIODirectionInOut) | static_cast<IOOptionBits>(kIOMemoryPhysicallyContiguous),
        32u * 1024u * 1024u, 0xffffffffull);
    if (!gDma || gDma->prepare() != kIOReturnSuccess) { OSSafeReleaseNULL(gDma); return false; }
    gDmaVa = static_cast<uint8_t *>(gDma->getBytesNoCopy());
    gDmaBus = gDma->getPhysicalSegment(0, nullptr, 0);
    gDmaBytes = gDma->getLength();
    if (!gDmaVa || !gDmaBus || gDmaBus > 0xffffffffull || gDmaBytes < 2u * 1024u * 1024u) return false;
    bzero(gDmaVa, gDmaBytes);
    return true;
}

struct AllocHeader { size_t bytes; };
void *platAlloc(size_t n) {
    if (n > SIZE_MAX - sizeof(AllocHeader)) return nullptr;
    auto *h = static_cast<AllocHeader *>(IOMallocData(sizeof(AllocHeader) + n));
    if (!h) return nullptr;
    h->bytes = n;
    return h + 1;
}
void platFree(void *p) {
    if (!p) return;
    auto *h = static_cast<AllocHeader *>(p) - 1;
    IOFreeData(h, sizeof(AllocHeader) + h->bytes);
}
void *dmaAlloc(size_t n, uint64_t *bus) {
    static size_t used = 4096u;
    n = (n + 4095u) & ~size_t(4095u);
    const size_t at = (used + n <= gDmaBytes) ? used : 0;
    if (!at) return nullptr;
    used = at + n;
    bzero(gDmaVa + at, n);
    if (bus) *bus = gDmaBus + at;
    return gDmaVa + at;
}
void dmaFree(size_t, void *, uint64_t) {}
uint64_t dmaMap(void *p, size_t n, int) {
    if (!p || p < gDmaVa || static_cast<uint8_t *>(p) + n > gDmaVa + gDmaBytes) return 0;
    return gDmaBus + static_cast<uint8_t *>(p) - gDmaVa;
}
void dmaSync(uint64_t bus, size_t n, int) {
    if (!bus || bus < gDmaBus || bus + n > gDmaBus + gDmaBytes) return;
    for (uintptr_t at = reinterpret_cast<uintptr_t>(gDmaVa + (bus - gDmaBus));
         at < reinterpret_cast<uintptr_t>(gDmaVa + (bus - gDmaBus) + n); at += 64u)
        __asm__ volatile("dc cvac, %0" :: "r"(at) : "memory");
    barrier();
}
uint64_t nowNs() { uint64_t ns = 0; absolutetime_to_nanoseconds(mach_absolute_time(), &ns); return ns; }
uint64_t nowMs() { return nowNs() / 1000000u; }
void sleepMs(unsigned ms) { IOSleep(ms); }
void busyUs(unsigned us) { IODelay(us); }
void platLog(int level, const char *line) { IOLog("NT01 WiFi[%d]: %s\n", level, line ? line : ""); }
void platPoll() { nw_wifi_poll(); }
void platHalt() { IOLog("NT01 WiFi: Ath12k requested halt\n"); }
int fwGet(const char *name, const uint8_t **data, size_t *size) {
    uint8_t *p = nullptr; size_t n = 0;
    const int e = nt01_wifi_firmware_read ? nt01_wifi_firmware_read(name, &p, &n) : ENOENT;
    if (!e) { *data = p; *size = n; }
    return e;
}
int cfgRead(int off, int size, uint32_t *v) {
    if (!gCfg.va || !v || off < 0 || off >= 0x1000) return EINVAL;
    const uint32_t w = gCfg.va[static_cast<unsigned>(off) / 4u];
    *v = size == 4 ? w : size == 2 ? (w >> ((off & 2) * 8)) & 0xffffu : (w >> ((off & 3) * 8)) & 0xffu;
    return 0;
}
int cfgWrite(int off, int size, uint32_t v) {
    if (!gCfg.va || off < 0 || off >= 0x1000) return EINVAL;
    if (size == 4) gCfg.va[static_cast<unsigned>(off) / 4u] = v;
    else { const unsigned sh = (size == 2 ? off & 2 : off & 3) * 8u; const uint32_t mask = (size == 2 ? 0xffffu : 0xffu) << sh; volatile uint32_t *p = gCfg.va + (off & ~3) / 4; *p = (*p & ~mask) | ((v << sh) & mask); }
    barrier(); return 0;
}
int msiTarget(uint32_t *lo, uint32_t *hi, uint32_t *data) {
    if (!lo || !hi || !data || !gDmaBus) return ENXIO;
    *lo = static_cast<uint32_t>(gDmaBus); *hi = static_cast<uint32_t>(gDmaBus >> 32); *data = 1; return 0;
}
uint16_t findMsiCap() {
    if (!gCfg.va) return 0;
    uint8_t cap = static_cast<uint8_t>(gCfg.va[0x34 / 4] & 0xffu);
    for (unsigned guard = 0; cap >= 0x40 && guard < 48; ++guard) {
        const uint32_t w = gCfg.va[cap / 4];
        const uint8_t id = static_cast<uint8_t>(w), next = static_cast<uint8_t>(w >> 8);
        if (id == 0x05) return cap;
        cap = next;
    }
    return 0;
}
uint16_t enableMsi() {
    if (!gCfg.va || !gDmaBus) return 0;
    const uint16_t found = findMsiCap();
    if (!found) return 0;
    const uint8_t cap = static_cast<uint8_t>(found);
    const uint32_t w = gCfg.va[cap / 4];
    const bool is64 = (w >> 16) & 0x80u;
    gCfg.va[(cap + 4) / 4] = static_cast<uint32_t>(gDmaBus);
    if (is64) {
        gCfg.va[(cap + 8) / 4] = static_cast<uint32_t>(gDmaBus >> 32);
        gCfg.va[(cap + 12) / 4] = 1u;
    } else {
        gCfg.va[(cap + 8) / 4] = 1u;
    }
    gCfg.va[cap / 4] = (w & 0xffffu) | (((w >> 16) & ~0x70u) | 0x20u | 1u) << 16;
    barrier();
    const uint32_t verify = gCfg.va[cap / 4];
    const uint32_t addrLo = gCfg.va[(cap + 4) / 4];
    const uint32_t addrHi = is64 ? gCfg.va[(cap + 8) / 4] : 0u;
    return (verify & 0x10000u) && addrLo == static_cast<uint32_t>(gDmaBus) &&
           (!is64 || addrHi == static_cast<uint32_t>(gDmaBus >> 32)) ? found : 0;
}

extern "C" int nt01_wifi_file(const char *name, const uint8_t **data, size_t *size) {
    if (!data || !size || !name) return EINVAL;
    uint8_t *owned = nullptr; size_t length = 0;
    const int e = nt01_wifi_firmware_read ? nt01_wifi_firmware_read(name, &owned, &length) : ENOENT;
    if (e) return e;
    *data = owned; *size = length;
    return 0;
}
extern "C" void nt01_wifi_wake(void) { nw_wifi_poll(); }

// Native kern-control transport used by unixnu-wpa_supplicant -Dsheng.
struct ControlClient { uint64_t session; uint32_t unit; };
kern_ctl_ref gCtl; IOLock *gCtlLock; ControlClient *gCtlClient;
int controlSend(void *, uint64_t session, const void *bytes, size_t len) {
    if (!gCtlLock) return NW_CONTROL_SEND_CLOSED; IOLockLock(gCtlLock); const bool active = gCtlClient && gCtlClient->session == session; const uint32_t unit = active ? gCtlClient->unit : 0; IOLockUnlock(gCtlLock); if (!active) return NW_CONTROL_SEND_CLOSED; const errno_t e = ctl_enqueuedata(gCtl, unit, const_cast<void *>(bytes), len, CTL_DATA_EOR); return e == 0 ? NW_CONTROL_SEND_OK : (e == ENOBUFS || e == EWOULDBLOCK ? NW_CONTROL_SEND_AGAIN : NW_CONTROL_SEND_CLOSED);
}
void controlWake(void *) { nw_wifi_poll(); }
errno_t ctlConnect(kern_ctl_ref, sockaddr_ctl *a, void **info) { auto *c = static_cast<ControlClient *>(IOMalloc(sizeof(ControlClient))); if (!c) return ENOMEM; const int e = nw_wifi_control_attach(&c->session); if (e) { IOFree(c, sizeof(*c)); return EIO; } c->unit = a->sc_unit; IOLockLock(gCtlLock); gCtlClient = c; IOLockUnlock(gCtlLock); *info = c; return 0; }
errno_t ctlDisconnect(kern_ctl_ref, uint32_t, void *info) { auto *c = static_cast<ControlClient *>(info); if (!c) return 0; nw_wifi_control_detach(c->session); IOLockLock(gCtlLock); if (gCtlClient == c) gCtlClient = nullptr; IOLockUnlock(gCtlLock); IOFree(c, sizeof(*c)); return 0; }
int ctlReader(void *src, void *dst, size_t len) { return mbuf_copydata(static_cast<mbuf_t>(src), 0, len, dst); }
errno_t ctlReceive(kern_ctl_ref, uint32_t, void *info, mbuf_t packet, int) { auto *c = static_cast<ControlClient *>(info); const int e = c ? nw_wifi_control_receive(c->session, mbuf_pkthdr_len(packet), ctlReader, packet) : ENXIO; mbuf_freem(packet); return e ? EIO : 0; }
void ctlWritable(kern_ctl_ref, uint32_t, void *info, int) { auto *c = static_cast<ControlClient *>(info); if (c) nw_wifi_control_writable(c->session); }
int startControl() {
    if (gCtl) return 0; if (!gCtlLock) gCtlLock = IOLockAlloc(); if (!gCtlLock) return ENOMEM; kern_ctl_reg r{}; snprintf(r.ctl_name, sizeof(r.ctl_name), "%s", NW_CONTROL_NAME); r.ctl_flags = CTL_FLAG_PRIVILEGED | CTL_FLAG_REG_EXTENDED; r.ctl_sendsize = 256 * 1024; r.ctl_recvsize = 512 * 1024; r.ctl_connect = ctlConnect; r.ctl_disconnect = ctlDisconnect; r.ctl_send = ctlReceive; r.ctl_rcvd = ctlWritable; const errno_t e = ctl_register(&r, &gCtl); if (e) return e; const nw_control_transport t{nullptr, controlSend, controlWake}; const int s = nw_wifi_control_transport_set(&t); if (s) { ctl_deregister(gCtl); gCtl = nullptr; return EIO; } return 0;
}

void wifiWorker(void *, wait_result_t) {
    thread_set_thread_name(current_thread(), "nt01-ath12k");
    struct lx_platform p{}; p.now_ms = nowMs; p.sleep_ms = sleepMs; p.poll = platPoll; p.log = platLog; p.halt = platHalt; p.alloc = platAlloc; p.free = platFree; p.dma_alloc = dmaAlloc; p.dma_free = dmaFree; p.dma_map = dmaMap; p.dma_sync = dmaSync; p.fw_get = fwGet; p.now_ns = nowNs; p.boottime_ns = nowNs; p.busy_delay_us = busyUs;
    struct nw_board b{}; b.bar = const_cast<uint32_t *>(gBar.va); b.bar_len = NT01_PCIE0_BAR0_SIZE; b.device_id = NT01_WLAN_DEVICE_ID; b.msi_cap = gMsiCap; b.irq_base = 0; b.cfg_read = cfgRead; b.cfg_write = cfgWrite; b.msi_target = msiTarget; b.map_phys = nullptr; b.diagnostics = 0; b.pci_mrrs = 512;
    nw_wifi_set_platform(&p); const int control = startControl(); if (control) IOLog("NT01 WiFi: control transport unavailable (%d)\n", control);
    const int e = nw_wifi_start(&p, &b); if (e) { IOLog("NT01 WiFi: nw_wifi_start failed %d\n", e); thread_terminate(current_thread()); return; }
    nw_wifi_irq_mode(0); // MSI is programmed; keep the shim's deterministic polling fallback until a GIC route is measured.
    struct nw_wifi_status st{}; nw_wifi_status_get(&st); nt01_wifi_net_start(st.mac);
    IOLog("NT01 WiFi: Ath12k mission mode, Apple80211 control and en0 carrier ready\n");
    for (;;) { const int moved = nw_wifi_step(); nw_wifi_control_poll(); if (!moved) { const unsigned wait = nw_wifi_wait_ms(20); if (wait) IOSleep(wait); } }
}
}

extern "C" int nt01_wifi_runtime_start(void) {
    if (__atomic_exchange_n(&gStarted, 1u, __ATOMIC_ACQ_REL)) return 0;
    if (!dmaInit() || !configureSmmu()) { gStarted = 0; IOLog("NT01 WiFi: DMA/SMMU setup failed; Bus Master remains clear\n"); return ENXIO; }
    if (!mapMmio(gBar, NT01_PCIE0_BAR0_BASE, NT01_PCIE0_BAR0_SIZE) || !mapMmio(gCfg, NT01_PCIE0_CFG_BASE, 0x1000)) { unmapMmio(gCfg); unmapMmio(gBar); gStarted = 0; return ENXIO; }
    gMsiCap = enableMsi();
    if (!gMsiCap) { IOLog("NT01 WiFi: endpoint has no MSI capability; Bus Master remains clear\n"); unmapMmio(gCfg); unmapMmio(gBar); gStarted = 0; return ENODEV; }
    uint32_t command = 0; cfgRead(4, 2, &command); cfgWrite(4, 2, command | 6u);
    thread_t t = THREAD_NULL; if (kernel_thread_start(wifiWorker, nullptr, &t) != KERN_SUCCESS) { gStarted = 0; return EAGAIN; } thread_deallocate(t); return 0;
}
