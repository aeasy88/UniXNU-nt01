// SPDX-License-Identifier: BSD-2-Clause-Patent
// Full native macOS 27.3 (26C5035r, arm64e) Novatek NT36532 Cascade Touch + Active Stylus +
// Absolute Pointer + Consumer Control (Power/Volume) HID driver for NT01 (SM8650).
//
// Boot argument `touch`:
//   0      disabled (Consumer Control HID still starts if buttons=1)
//   1      clock-gated read-only GENI SPI0 (0x00a90000) & TLMM GPIO 162 snapshot
//   2      SPI bring-up + optional firmware download + point-report telemetry (no HID)
//   3, 4   full native macOS 27.3 touch + stylus + pointer + buttons HID devices attached to
//          IOHIDResource with displayUUID / kUSBContainerID matching NativeLegacyDisplay::containerID().
//
// Coordinates automatically follow `fb-rotate` (0=portrait, 1=90 CCW USB-C right, 3=90 CW USB-C left).
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOService.h>
#include <IOKit/pwr_mgt/RootDomain.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <libkern/OSKextLib.h>
#include <libkern/c++/OSBoolean.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSMetaClass.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSSymbol.h>
#include <mach/kmod.h>
#include <mach/mach_time.h>
#include <pexpert/pexpert.h>
#include <ptrauth.h>
#include <string.h>
#include "Nt01Hardware.h"
#include "Nt01TouchBoard.h"
#include "Nt01HidSlots.h"

extern "C" {
#include "Nt01GeniSpi.h"
#include "Nt01Hid.h"
#include "Nt01Novatek.h"

extern const uint8_t nt01_novatek_fw[];
extern const size_t nt01_novatek_fw_size;
extern void native_buttons_set_sink(void (*sink)(void *, uint32_t), void *ctx);

volatile uint32_t native_touch_stage_req;
volatile uint32_t native_touch_stage_done;
volatile uint32_t native_touch_step;
volatile uint32_t native_touch_frames;
volatile uint32_t native_touch_valid;
volatile uint32_t native_touch_contacts;
volatile uint32_t native_touch_hid_reports;
volatile uint32_t native_touch_loop_count;
volatile uint32_t native_touch_read_err;
volatile uint32_t native_touch_irq_skip;
volatile int native_touch_error;
volatile int native_touch_last_x = -1;
volatile int native_touch_last_y = -1;
volatile uint32_t native_touch_seq;
volatile uint32_t native_touch_count;
volatile int native_touch_xs[NT01_TB_MAX_SLOTS];
volatile int native_touch_ys[NT01_TB_MAX_SLOTS];
volatile int native_touch_ids[NT01_TB_MAX_SLOTS];
volatile uint32_t nt01_touch_regs[4];
volatile uint32_t nt01_touch_fw_ver;
volatile uint32_t nt01_touch_spi_mode;
}

extern kmod_info_t g_kernel_kmod_info;

namespace {

constexpr uint16_t kMetaClassBaseDiv = 0xcda1u;
constexpr uint32_t kTlmmGpioStride = 0x1000u;
constexpr uint32_t kTlmmMuxShift = 2u;
constexpr uint16_t kHidVendorId = 0x19D2u;  // ZTE / nubia

enum HidKind {
    kHidTouch = 0,
    kHidPen = 1,
    kHidPointer = 2,
    kHidConsumer = 3,
};

struct Region {
    IOMemoryMap *keep;
    uintptr_t va;
};

bool mapRegion(uint64_t pa, uint64_t size, Region &out, bool writable = true) {
    IODeviceMemory *mem = IODeviceMemory::withRange(pa, size);
    out.keep = mem ? mem->map(kIOMapAnywhere | kIOMapInhibitCache | (writable ? 0 : kIOMapReadOnly)) : nullptr;
    if (mem) mem->release();
    out.va = out.keep ? static_cast<uintptr_t>(out.keep->getVirtualAddress()) : 0u;
    return out.va != 0u;
}

void unmapRegion(Region &r) {
    if (r.keep) {
        r.keep->release();
        r.keep = nullptr;
    }
    r.va = 0u;
}

inline uint32_t mmioRd32(const Region &r, uint32_t off) {
    return *reinterpret_cast<volatile const uint32_t *>(r.va + off);
}

inline void mmioWr32(const Region &r, uint32_t off, uint32_t val) {
    *reinterpret_cast<volatile uint32_t *>(r.va + off) = val;
    __asm__ volatile("dsb sy" ::: "memory");
}

bool isKernelPtr(const void *p) {
    const uintptr_t v = reinterpret_cast<uintptr_t>(p);
    return v >= 0xfffff00000000000ULL && v != ~0ULL;
}

unsigned readFbRotate(void) {
    unsigned rot = 0u;
    PE_parse_boot_argn("fb-rotate", &rot, sizeof(rot));
    return (rot == 1u || rot == 3u) ? rot : 0u;
}

struct TouchBuffers {
    uint8_t scratch[NT01_NVT_READ_MAX];
    uint8_t rx[NT01_NVT_READ_MAX];
    uint64_t touchVtable[NT01_HID_VTABLE_SLOTS];
    uint64_t penVtable[NT01_HID_VTABLE_SLOTS];
    uint64_t pointerVtable[NT01_HID_VTABLE_SLOTS];
    uint64_t consumerVtable[NT01_HID_VTABLE_SLOTS];
};

Region gSe;
Region gWrap;
Region gGccVote;
Region gGccWrapCbcr;
Region gGccSeCbcr;
Region gSpiPins;
Region gIrqPin;
TouchBuffers *gBuf;
bool gUseGpioSpi;
unsigned gFbRotate;
struct nt01_geni_spi gGeni;
struct nt01_nvt_bus gNvtBus;
struct nt01_nvt_chip gChip;

IOService *gHidResource;
IOService *gTouchDevice;
IOService *gPenDevice;
IOService *gPointerDevice;
IOService *gConsumerDevice;
IOBufferMemoryDescriptor *gTouchReport;
IOBufferMemoryDescriptor *gPenReport;
IOBufferMemoryDescriptor *gPointerReport;
IOBufferMemoryDescriptor *gConsumerReport;
IOLock *gConsumerLock;
bool gTouchVtableReady;
bool gPenVtableReady;
bool gPointerVtableReady;
bool gConsumerVtableReady;
bool gHidMetaAttempted;
const OSMetaClass *gHidMetaClass;
volatile uint64_t gLastWakeMs;

struct Nt01HidObj {
    uint8_t familyStorage[NT01_HID_INSTANCE_BYTES];
};
static_assert(sizeof(Nt01HidObj) == NT01_HID_INSTANCE_BYTES, "IOHIDDevice extent mismatch");

class Nt01HidMetaClass final : public OSMetaClass {
public:
    static void *operator new(size_t, void *p) noexcept { return p; }
    Nt01HidMetaClass(const char *name, const OSMetaClass *superClass, unsigned int size)
        : OSMetaClass(name, superClass, size) {}
    OSObject *alloc() const override { return nullptr; }
};

alignas(Nt01HidMetaClass) unsigned char gHidMetaStorage[sizeof(Nt01HidMetaClass)];

void tickleUserActivity(IOService *source) {
    uint64_t ns = 0;
    absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
    const uint64_t nowMs = ns / 1000000ULL;
    const uint64_t stamped = nowMs ? nowMs : 1ULL;
    uint64_t prev = __atomic_load_n(&gLastWakeMs, __ATOMIC_ACQUIRE);
    if (prev && stamped >= prev && stamped - prev < 3000ULL) return;
    if (!__atomic_compare_exchange_n(&gLastWakeMs, &prev, stamped, false, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
        return;
    }
    if (IOPMrootDomain *root = IOService::getPMRootDomain()) {
        root->requestUserActive(source ? source : static_cast<IOService *>(root), "nt01-touch");
    }
}

// ---- GPIO & GENI SPI helpers ----

inline void gpioSpiPin(unsigned idx, bool high) {
    mmioWr32(gSpiPins, idx * kTlmmGpioStride + 4u, high ? 2u : 0u);
}

inline void gpioSpiHalfPeriod(void) {
    uint64_t start = 0, now = 0;
    __asm__ volatile("isb\n\tmrs %0, cntpct_el0" : "=r"(start));
    do {
        __asm__ volatile("isb\n\tmrs %0, cntpct_el0" : "=r"(now));
    } while ((now - start) < 6ull);
}

// Vote SM8650 QUP1 SE4 clocks (GCC + 0x52008) and verify all 5 CBCR branches unhalt BEFORE touching 0x00a90000.
bool voteQup1Clocks(void) {
    if (!gGccVote.va || !gGccWrapCbcr.va || !gGccSeCbcr.va) return false;
    const uint32_t before = mmioRd32(gGccVote, NT01_GCC_QUP1_VOTE_OFFSET & 0xfffu);
    if (before == UINT32_MAX) return false;
    mmioWr32(gGccVote, NT01_GCC_QUP1_VOTE_OFFSET & 0xfffu, before | NT01_GCC_QUP1_SE4_VOTE_MASK);
    const uint32_t held = mmioRd32(gGccVote, NT01_GCC_QUP1_VOTE_OFFSET & 0xfffu);
    static constexpr uint32_t kWrapOffsets[4] = {
        NT01_GCC_QUP1_CBCR_CORE2X & 0xfffu,
        NT01_GCC_QUP1_CBCR_CORE & 0xfffu,
        NT01_GCC_QUP1_CBCR_MAHB & 0xfffu,
        NT01_GCC_QUP1_CBCR_SAHB & 0xfffu,
    };
    bool running = false;
    for (unsigned retry = 0u; retry < 25u; ++retry) {
        running = (held & NT01_GCC_QUP1_SE4_VOTE_MASK) == NT01_GCC_QUP1_SE4_VOTE_MASK;
        for (unsigned i = 0u; i < 4u && running; ++i) {
            const uint32_t cb = mmioRd32(gGccWrapCbcr, kWrapOffsets[i]);
            const bool hwcg = (i >= 2u) && ((cb & 2u) != 0u);
            running = (cb != UINT32_MAX) && (((cb & (1u << 31)) == 0u) || hwcg);
        }
        if (running) {
            const uint32_t seCb = mmioRd32(gGccSeCbcr, NT01_GCC_QUP1_CBCR_SE4 & 0xfffu);
            running = (seCb != UINT32_MAX) && ((seCb & (1u << 31)) == 0u);
        }
        if (running) break;
        IOSleep(1);
    }
    IOLog("NT01 Touch: GCC QUP1 vote 0x%x -> 0x%x running=%u\n", before, held, running ? 1u : 0u);
    return running;
}

void setupPinsGeni(void) {
    if (!gSpiPins.va) return;
    const uint32_t cfg = (NT01_TOUCH_SPI_FUNC << kTlmmMuxShift) | (2u << 6);
    for (unsigned i = 0; i < 4u; ++i) {
        mmioWr32(gSpiPins, i * kTlmmGpioStride, cfg);
    }
    gUseGpioSpi = false;
}

void setupPinsGpio(void) {
    if (!gSpiPins.va) return;
    // MISO(48)=input 6mA, MOSI(49)/CLK(50)/CS(51)=output 6mA, CS idle high.
    mmioWr32(gSpiPins, 0u * kTlmmGpioStride, (2u << 6));
    gpioSpiPin(3u, true);
    gpioSpiPin(2u, false);
    gpioSpiPin(1u, false);
    const uint32_t outCfg = (2u << 6) | (1u << 9);
    mmioWr32(gSpiPins, 3u * kTlmmGpioStride, outCfg);
    mmioWr32(gSpiPins, 2u * kTlmmGpioStride, outCfg);
    mmioWr32(gSpiPins, 1u * kTlmmGpioStride, outCfg);
    gUseGpioSpi = true;
    IOLog("NT01 Touch: switched pins 48..51 -> GPIO SPI mode 0\n");
}

void setupIrqPin(void) {
    if (!gIrqPin.va) return;
    // Input, pull-up (bits 1:0 = 3), 2mA drive.
    mmioWr32(gIrqPin, 0u, 3u);
}

int gpioSpiXfer(const uint8_t *tx, uint8_t *rx, size_t len) {
    if (!gSpiPins.va || !tx || len == 0u) return -1;
    gpioSpiPin(3u, false);
    IODelay(1);
    for (size_t n = 0; n < len; ++n) {
        uint8_t inByte = 0u;
        const uint8_t outByte = tx[n];
        for (unsigned bit = 0; bit < 8u; ++bit) {
            gpioSpiPin(1u, (outByte & (0x80u >> bit)) != 0u);
            gpioSpiHalfPeriod();
            gpioSpiPin(2u, true);
            gpioSpiHalfPeriod();
            if (rx) inByte = static_cast<uint8_t>((static_cast<unsigned>(inByte) << 1u) | (mmioRd32(gSpiPins, 4u) & 1u));
            gpioSpiPin(2u, false);
        }
        if (rx) rx[n] = inByte;
    }
    IODelay(1);
    gpioSpiPin(3u, true);
    IODelay(1);
    return 0;
}

uint32_t geniRead(void *, uint32_t off) { return mmioRd32(gSe, off); }
void geniWrite(void *, uint32_t off, uint32_t val) { mmioWr32(gSe, off, val); }
uint32_t geniReadWrap(void *, uint32_t off) { return mmioRd32(gWrap, off); }
void geniDelayUs(void *, unsigned us) { IODelay(us); }

int nvtBusXfer(void *, const uint8_t *tx, uint8_t *rx, size_t len) {
    if (gUseGpioSpi) return gpioSpiXfer(tx, rx, len);
    return nt01_geni_transfer(&gGeni, tx, rx, len, 0) == NT01_GENI_OK ? 0 : -1;
}

void nvtBusDelayMs(void *, unsigned ms) {
    IOSleep(ms);
}

// ---- Display container UUID (matches NativeLegacyDisplay::containerID) ----

void computeDisplayContainerUuid(char out[37]) {
    uint64_t seed = 0;
    if (IORegistryEntry *chosen = IORegistryEntry::fromPath("/chosen", gIODTPlane)) {
        OSData *id = OSDynamicCast(OSData, chosen->getProperty("unique-chip-id"));
        if (id && id->getLength() >= sizeof(seed)) memcpy(&seed, id->getBytesNoCopy(), sizeof(seed));
        chosen->release();
    }
    static const char label[] = "builtin-display-container";
    uint64_t h = 0xcbf29ce484222325ull;
    uint8_t u[16];
    for (unsigned i = 0; i < 8u; ++i) h = (h ^ ((seed >> (8u * i)) & 0xffu)) * 0x100000001b3ull;
    for (unsigned half = 0; half < 2u; ++half) {
        for (const char *c = label; *c; ++c) h = (h ^ static_cast<uint8_t>(*c)) * 0x100000001b3ull;
        h = (h ^ half) * 0x100000001b3ull;
        for (unsigned i = 0; i < 8u; ++i) u[half * 8u + i] = static_cast<uint8_t>(h >> (8u * i));
    }
    u[6] = static_cast<uint8_t>((u[6] & 0x0fu) | 0x50u);
    u[8] = static_cast<uint8_t>((u[8] & 0x3fu) | 0x80u);
    snprintf(out, 37,
             "%02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X",
             u[0], u[1], u[2], u[3], u[4], u[5], u[6], u[7],
             u[8], u[9], u[10], u[11], u[12], u[13], u[14], u[15]);
}

// ---- Runtime IOHIDDevice PAC vtable adoption ----

const OSMetaClass *findMetaClass(const char *name) {
    const OSSymbol *sym = OSSymbol::withCString(name);
    if (!sym) return nullptr;
    const OSMetaClass *meta = OSMetaClass::getMetaClassWithName(sym);
    sym->release();
    return meta;
}

bool ensureHidFamily(void) {
    if (findMetaClass("IOHIDDevice")) return true;
    const OSReturn rc = OSKextLoadKextWithIdentifier("com.apple.iokit.IOHIDFamily");
    if (rc != kOSReturnSuccess) {
        IOLog("NT01 Touch: IOHIDFamily load failed 0x%x\n", rc);
        return false;
    }
    return findMetaClass("IOHIDDevice") != nullptr;
}

IOService *acquireHidProvider(void) {
    if (gHidResource) return gHidResource;
    if (OSDictionary *match = IOService::serviceMatching("IOHIDResource")) {
        gHidResource = IOService::waitForMatchingService(match, 5000000000ULL);
        match->release();
    }
    if (!gHidResource) {
        for (unsigned w = 0u; w < 200u && !gHidResource; ++w) {
            gHidResource = IOService::getResourceService();
            if (!gHidResource) IOSleep(10);
        }
    }
    return gHidResource;
}

uintptr_t kernelSlide(void) {
    const uintptr_t metaAddr = reinterpret_cast<uintptr_t>(findMetaClass("IOHIDDevice"));
    return metaAddr ? (metaAddr - NT01_HID_METACLASS_VA) : 0u;
}

const OSMetaClass *hidGetMetaClass(const void *) { return gHidMetaClass; }

OSNumber *hidNewVendorId(const void *) {
    return OSNumber::withNumber(kHidVendorId, 32);
}

OSNumber *hidNewProductId(const void *self) {
    uint32_t pid = 0x0001u;
    if (self == gPenDevice) pid = 0x0002u;
    else if (self == gPointerDevice) pid = 0x0003u;
    else if (self == gConsumerDevice) pid = 0x0004u;
    return OSNumber::withNumber(pid, 32);
}

IOReturn hidNewReportDescriptor(const void *self, IOMemoryDescriptor **out) {
    if (!out) return kIOReturnBadArgument;
    const uint8_t *desc = nullptr;
    unsigned len = 0u;
    if (self == gTouchDevice) {
        desc = nt01_hid_touch_descriptor;
        len = nt01_hid_touch_descriptor_bytes;
    } else if (self == gPenDevice) {
        if (gFbRotate == 1u || gFbRotate == 3u) {
            desc = nt01_hid_pen_landscape_descriptor;
            len = nt01_hid_pen_landscape_descriptor_bytes;
        } else {
            desc = nt01_hid_pen_descriptor;
            len = nt01_hid_pen_descriptor_bytes;
        }
    } else if (self == gPointerDevice) {
        desc = nt01_hid_pointer_descriptor;
        len = nt01_hid_pointer_descriptor_bytes;
    } else if (self == gConsumerDevice) {
        desc = nt01_hid_consumer_descriptor;
        len = nt01_hid_consumer_descriptor_bytes;
    } else {
        return kIOReturnNotAttached;
    }
    *out = IOBufferMemoryDescriptor::withBytes(desc, len, kIODirectionNone);
    return *out ? kIOReturnSuccess : kIOReturnNoMemory;
}

void installOverride(uint64_t *table, unsigned slot, void *fn) {
    void *raw = ptrauth_strip(fn, ptrauth_key_function_pointer);
    table[slot] = reinterpret_cast<uint64_t>(ptrauth_sign_unauthenticated(
        raw, ptrauth_key_function_pointer,
        ptrauth_blend_discriminator(&table[slot], nt01_hid_slot_diversity[slot])));
}

bool adoptVtable(IOService *device, uint64_t *table, HidKind kind) {
    void *live = ptrauth_auth_data(
        *reinterpret_cast<void **>(device), ptrauth_key_cxx_vtable_pointer,
        ptrauth_blend_discriminator(device, kMetaClassBaseDiv));
    if (!live || !isKernelPtr(live)) {
        IOLog("NT01 HID: adoptVtable invalid live vtable\n");
        return false;
    }
    for (unsigned i = 0u; i < NT01_HID_VTABLE_SLOTS; ++i) {
        void *entry = static_cast<void *const *>(live)[i];
        if (!entry || !isKernelPtr(ptrauth_strip(entry, ptrauth_key_function_pointer))) {
            IOLog("NT01 HID: adoptVtable invalid slot %u\n", i);
            return false;
        }
        const uint16_t div = nt01_hid_slot_diversity[i];
        table[i] = reinterpret_cast<uint64_t>(ptrauth_auth_and_resign(
            entry, ptrauth_key_function_pointer,
            ptrauth_blend_discriminator(&static_cast<void *const *>(live)[i], div),
            ptrauth_key_function_pointer,
            ptrauth_blend_discriminator(&table[i], div)));
    }
    installOverride(table, NT01_HID_SLOT_GET_META_CLASS, reinterpret_cast<void *>(&hidGetMetaClass));
    installOverride(table, NT01_HID_SLOT_NEW_REPORT_DESC, reinterpret_cast<void *>(&hidNewReportDescriptor));
    installOverride(table, NT01_HID_SLOT_NEW_VENDOR_ID, reinterpret_cast<void *>(&hidNewVendorId));
    installOverride(table, NT01_HID_SLOT_NEW_PRODUCT_ID, reinterpret_cast<void *>(&hidNewProductId));
    *reinterpret_cast<void **>(device) = ptrauth_sign_unauthenticated(
        table, ptrauth_key_cxx_vtable_pointer,
        ptrauth_blend_discriminator(device, kMetaClassBaseDiv));
    if (kind == kHidTouch) gTouchVtableReady = true;
    else if (kind == kHidPen) gPenVtableReady = true;
    else if (kind == kHidPointer) gPointerVtableReady = true;
    else gConsumerVtableReady = true;
    return true;
}

typedef IOReturn (*HidHandleReportFn)(IOService *, IOMemoryDescriptor *, uint32_t, uint32_t);

IOReturn submitReport(IOService *device, uint64_t *table, IOBufferMemoryDescriptor *buf,
                      const uint8_t *bytes, unsigned len) {
    if (!device || !table || !buf || !bytes || len == 0u) return kIOReturnBadArgument;
    buf->setLength(len);
    if (buf->writeBytes(0, bytes, len) != len) return kIOReturnNoSpace;
    const unsigned slot = NT01_HID_SLOT_HANDLE_REPORT;
    void *fn = ptrauth_auth_and_resign(
        reinterpret_cast<void *>(table[slot]), ptrauth_key_function_pointer,
        ptrauth_blend_discriminator(&table[slot], nt01_hid_slot_diversity[slot]),
        ptrauth_key_function_pointer, 0);
    if (!fn) return kIOReturnNotPermitted;
    return reinterpret_cast<HidHandleReportFn>(fn)(device, buf, 0u, 0u);
}

const OSMetaClass *ensureHidMetaClass(void) {
    if (gHidMetaClass) return gHidMetaClass;
    if (gHidMetaAttempted) return nullptr;
    gHidMetaAttempted = true;
    const OSMetaClass *super = findMetaClass("IOHIDDevice");
    if (!super || super->getClassSize() != NT01_HID_INSTANCE_BYTES) return nullptr;
    if ((kernelSlide() & 0x3fffull) != 0u) {
        IOLog("NT01 Touch: unaligned kernel slide for IOHIDDevice\n");
        return nullptr;
    }
    void *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    if (!handle) return nullptr;
    auto *meta = new (gHidMetaStorage) Nt01HidMetaClass(
        "Nt01HidDevice", super, static_cast<unsigned int>(sizeof(Nt01HidObj)));
    if (OSMetaClass::postModLoad(handle) != kOSReturnSuccess) return nullptr;
    gHidMetaClass = meta;
    return meta;
}

IOService *createAndStartHidDevice(const char *product, const char *transport,
                                   unsigned page, unsigned usage,
                                   unsigned pid, uint64_t *table, HidKind kind,
                                   IOService **slotOut) {
    const OSMetaClass *meta = ensureHidMetaClass();
    if (!meta || !gHidResource) return nullptr;
    auto *obj = static_cast<Nt01HidObj *>(OSObject::operator new(sizeof(Nt01HidObj)));
    if (!obj) return nullptr;
    memset(obj, 0, sizeof(Nt01HidObj));
    const uintptr_t c2Addr = NT01_HID_C2_VA + kernelSlide();
    using C2Fn = void (*)(void *, const OSMetaClass *);
    auto c2 = reinterpret_cast<C2Fn>(ptrauth_sign_unauthenticated(
        reinterpret_cast<void *>(c2Addr), ptrauth_key_function_pointer, 0));
    c2(obj, meta);
    const_cast<OSMetaClass *>(meta)->instanceConstructed();
    auto *dev = reinterpret_cast<IOService *>(obj);
    if (!adoptVtable(dev, table, kind) || !dev->init()) {
        dev->release();
        return nullptr;
    }
    dev->setProperty("Product", product);
    dev->setProperty("VendorID", kHidVendorId, 32);
    dev->setProperty("ProductID", pid, 32);
    dev->setProperty("VersionNumber", 0x0100u, 32);
    dev->setProperty("Transport", transport);
    dev->setProperty("PrimaryUsagePage", page, 32);
    dev->setProperty("PrimaryUsage", usage, 32);
    dev->setProperty("Built-In", kOSBooleanTrue);
    dev->setProperty("HIDDefaultBehavior", kOSBooleanTrue);
    if (kind == kHidTouch || kind == kHidPen) {
        char uuid[37];
        computeDisplayContainerUuid(uuid);
        dev->setProperty("kUSBContainerID", uuid);
        dev->setProperty("displayUUID", uuid);
        dev->setProperty("DisplayIntegrated", kOSBooleanTrue);
        if (kind == kHidTouch) {
            dev->setProperty("DigitizerCollectionDispatch", kOSBooleanTrue);
        } else {
            dev->setProperty("DigitizerCollectionDispatch", kOSBooleanFalse);
            dev->setProperty("DigitizerTipThreshold", static_cast<unsigned long long>(0u), 32);
        }
    }
    if (!dev->attach(gHidResource)) {
        dev->release();
        return nullptr;
    }
    // Publish slot pointer BEFORE start() so hidNewReportDescriptor() matches `self`.
    if (slotOut) *slotOut = dev;
    if (!dev->start(gHidResource)) {
        if (slotOut) *slotOut = nullptr;
        IOLog("NT01 HID: %s start failed\n", product);
        dev->detach(gHidResource);
        dev->release();
        return nullptr;
    }
    dev->registerService();
    IOLog("NT01 HID: %s registered on %s\n", product, gHidResource->getName());
    return dev;
}

void buttonsHidSink(void *, uint32_t mask) {
    if (!gConsumerLock || !gConsumerDevice || !gConsumerVtableReady || !gConsumerReport || !gBuf) return;
    uint8_t pkt[NT01_HID_CONSUMER_BYTES] = {};
    if (nt01_hid_consumer_report(mask, pkt, sizeof(pkt)) != sizeof(pkt)) return;
    IOLockLock(gConsumerLock);
    (void)submitReport(gConsumerDevice, gBuf->consumerVtable, gConsumerReport, pkt, sizeof(pkt));
    IOLockUnlock(gConsumerLock);
}

void startConsumerHidIfNeeded(void) {
    unsigned btns = 0u;
    if (!PE_parse_boot_argn("buttons", &btns, sizeof(btns)) || btns != 1u) return;
    if (gConsumerDevice) return;
    if (!gBuf) {
        gBuf = static_cast<TouchBuffers *>(IOMallocZero(sizeof(TouchBuffers)));
        if (!gBuf) return;
    }
    if (!gConsumerLock) {
        gConsumerLock = IOLockAlloc();
        if (!gConsumerLock) return;
    }
    if (nt01_hid_report_bits(nt01_hid_consumer_descriptor, nt01_hid_consumer_descriptor_bytes,
                             NT01_HID_CONSUMER_REPORT_ID) != NT01_HID_CONSUMER_PAYLOAD_BYTES * 8u) {
        return;
    }
    if (!ensureHidFamily() || !acquireHidProvider()) return;
    gConsumerDevice = createAndStartHidDevice(
        "NT01 Buttons", "SPMI", 0x0Cu, 0x01u, 0x0004u, gBuf->consumerVtable, kHidConsumer, &gConsumerDevice);
    if (gConsumerDevice) {
        gConsumerReport = IOBufferMemoryDescriptor::withCapacity(NT01_HID_CONSUMER_BYTES, kIODirectionNone);
        if (gConsumerReport) {
            native_buttons_set_sink(&buttonsHidSink, nullptr);
            IOLog("NT01 HID: buttons Consumer Control sink attached\n");
        }
    }
}

void buttonsOnlyHidWorker(void *, wait_result_t) {
    thread_set_thread_name(current_thread(), "nt01-btn-hid");
    IOSleep(2500);
    startConsumerHidIfNeeded();
    thread_terminate(current_thread());
}

// ---- Contact tracking (prevents stuck fingers on lift) ----

uint16_t normCoord(unsigned v, unsigned maxPx) {
    if (maxPx <= 1u) return 0u;
    if (v >= maxPx) v = maxPx - 1u;
    return static_cast<uint16_t>((static_cast<uint64_t>(v) * NT01_HID_TOUCH_NORM_MAX) / (maxPx - 1u));
}

void publishTouchFrame(const struct nt01_nvt_point *pts, int count,
                       struct nt01_hid_contact prev[NT01_HID_TOUCH_MAX_CONTACTS],
                       unsigned &prevCount, uint8_t lastReport[NT01_HID_TOUCH_BYTES],
                       bool &sentAny) {
    // Update shared mailbox for diagnostics (rotated into logical display coords).
    const uint32_t seq = native_touch_seq;
    native_touch_seq = seq | 1u;
    __asm__ volatile("dmb ish" ::: "memory");
    const unsigned n = (count < 0) ? 0u : (count > static_cast<int>(NT01_TB_MAX_SLOTS) ? NT01_TB_MAX_SLOTS : static_cast<unsigned>(count));
    native_touch_count = n;
    for (unsigned i = 0; i < n; ++i) {
        unsigned lx = 0u, ly = 0u, lw = NT01_PANEL_WIDTH, lh = NT01_PANEL_HEIGHT;
        nt01_rotate_point(gFbRotate, pts[i].x, pts[i].y, NT01_PANEL_WIDTH, NT01_PANEL_HEIGHT, &lx, &ly, &lw, &lh);
        native_touch_ids[i] = pts[i].id;
        native_touch_xs[i] = static_cast<int>(lx);
        native_touch_ys[i] = static_cast<int>(ly);
    }
    if (n > 0u) {
        native_touch_last_x = native_touch_xs[0];
        native_touch_last_y = native_touch_ys[0];
    }
    __asm__ volatile("dmb ish" ::: "memory");
    native_touch_seq = (seq | 1u) + 1u;

    if (!gTouchDevice || !gTouchVtableReady || !gTouchReport) return;

    struct nt01_hid_contact out[NT01_HID_TOUCH_MAX_CONTACTS];
    unsigned outCount = 0u;
    struct nt01_hid_contact cur[NT01_HID_TOUCH_MAX_CONTACTS];
    unsigned curCount = 0u;

    // 1. Emit explicit tip-up (TouchValid=1, TipSwitch=0) for vanished IDs.
    for (unsigned j = 0; j < prevCount && outCount < NT01_HID_TOUCH_MAX_CONTACTS; ++j) {
        bool kept = false;
        for (unsigned i = 0; i < n && !kept; ++i) kept = (pts[i].id == prev[j].id);
        if (!kept) {
            out[outCount] = prev[j];
            out[outCount].active = 0u;
            outCount++;
        }
    }
    // 2. Emit active contacts (TouchValid=1, TipSwitch=1).
    for (unsigned i = 0; i < n && curCount < NT01_HID_TOUCH_MAX_CONTACTS; ++i) {
        unsigned lx = 0u, ly = 0u, lw = NT01_PANEL_WIDTH, lh = NT01_PANEL_HEIGHT;
        nt01_rotate_point(gFbRotate, pts[i].x, pts[i].y, NT01_PANEL_WIDTH, NT01_PANEL_HEIGHT, &lx, &ly, &lw, &lh);
        cur[curCount].id = pts[i].id;
        cur[curCount].active = 1u;
        cur[curCount].x = normCoord(lx, lw);
        cur[curCount].y = normCoord(ly, lh);
        if (outCount < NT01_HID_TOUCH_MAX_CONTACTS) out[outCount++] = cur[curCount];
        curCount++;
    }

    uint8_t report[NT01_HID_TOUCH_BYTES];
    if (nt01_hid_touch_report(out, outCount, report, sizeof(report)) != sizeof(report)) return;
    if (sentAny && memcmp(report, lastReport, sizeof(report)) == 0) {
        prevCount = curCount;
        memcpy(prev, cur, curCount * sizeof(cur[0]));
        return;
    }
    if (submitReport(gTouchDevice, gBuf->touchVtable, gTouchReport, report, sizeof(report)) == kIOReturnSuccess) {
        memcpy(lastReport, report, sizeof(report));
        sentAny = true;
        prevCount = curCount;
        memcpy(prev, cur, curCount * sizeof(cur[0]));
        native_touch_hid_reports = native_touch_hid_reports + 1u;
    }
}

// Diagnostic line printed from the poll loop and, when nt01-diag-hold is set, from
// validateSwap() while the text console is still owned, once per second.
void nt01TouchDiagLog(const char *tag) {
    const uint32_t irq = gIrqPin.va ? (mmioRd32(gIrqPin, 4u) & 1u) : 0xffffffffu;
    IOLog("NT01 TOUCH DIAG %s: step=%u req=%u done=%u err=%d frames=%u valid=%u contacts=%u hid=%u loop=%u readerr=%u irqskip=%u irq=0x%x cnt=%u seq=%u last=%d,%d dev=%d%d%d vt=%d%d%d rpt=%d%d%d fw=0x%x spi=%u regs=%x,%x\n",
          tag,
          static_cast<unsigned>(native_touch_step), static_cast<unsigned>(native_touch_stage_req),
          static_cast<unsigned>(native_touch_stage_done), static_cast<int>(native_touch_error),
          static_cast<unsigned>(native_touch_frames), static_cast<unsigned>(native_touch_valid),
          static_cast<unsigned>(native_touch_contacts), static_cast<unsigned>(native_touch_hid_reports),
          static_cast<unsigned>(native_touch_loop_count), static_cast<unsigned>(native_touch_read_err),
          static_cast<unsigned>(native_touch_irq_skip), irq,
          static_cast<unsigned>(native_touch_count), static_cast<unsigned>(native_touch_seq),
          static_cast<int>(native_touch_last_x), static_cast<int>(native_touch_last_y),
          gTouchDevice ? 1 : 0, gPenDevice ? 1 : 0, gPointerDevice ? 1 : 0,
          gTouchVtableReady ? 1 : 0, gPenVtableReady ? 1 : 0, gPointerVtableReady ? 1 : 0,
          gTouchReport ? 1 : 0, gPenReport ? 1 : 0, gPointerReport ? 1 : 0,
          static_cast<unsigned>(nt01_touch_fw_ver), static_cast<unsigned>(nt01_touch_spi_mode),
          static_cast<unsigned>(nt01_touch_regs[0]), static_cast<unsigned>(nt01_touch_regs[1]));
}

bool ensureRunningFirmware(bool allowDownload) {
    struct nt01_nvt_fw_info info = {};
    const uint32_t altBuf = (gChip.event_buf == NT01_NVT_EVENT_BUF_CASCADE)
                                ? NT01_NVT_EVENT_BUF : NT01_NVT_EVENT_BUF_CASCADE;
    bool running = (nt01_nvt_read_fw_info(&gChip, gChip.event_buf, &info) == NT01_NVT_OK);
    if (!running && nt01_nvt_read_fw_info(&gChip, altBuf, &info) == NT01_NVT_OK) {
        gChip.event_buf = altBuf;
        running = true;
    }
    if (!running && allowDownload && nt01_novatek_fw_size >= NT01_TOUCH_FW_SIZE) {
        struct nt01_nvt_dl_diag diag = {};
        const int rc = nt01_nvt_download_firmware(&gChip, nt01_novatek_fw, nt01_novatek_fw_size, &diag);
        IOLog("NT01 Touch: fw download rc=%d attempt=%u stage=%u parts=%u casc2=%d buf=0x%06x rst=%02x %02x crc=%02x\n",
              rc, diag.attempt, diag.stage, diag.partitions, diag.cascade_2nd_header,
              diag.event_buf, diag.reset_state[0], diag.reset_state[1], diag.crc_flags);
        if (rc == NT01_NVT_OK) {
            running = (nt01_nvt_read_fw_info(&gChip, gChip.event_buf, &info) == NT01_NVT_OK);
            if (!running && nt01_nvt_read_fw_info(&gChip, altBuf, &info) == NT01_NVT_OK) {
                gChip.event_buf = altBuf;
                running = true;
            }
        }
    }
    if (running) {
        nt01_touch_fw_ver = info.fw_ver;
        IOLog("NT01 Touch: fw active buf=0x%06x ver=0x%02x grid=%ux%u abs=%ux%u pid=0x%04x\n",
              gChip.event_buf, info.fw_ver, info.x_num, info.y_num,
              info.abs_x_max, info.abs_y_max, info.pid);
        (void)nt01_nvt_set_pen_support(&gChip, 1);
    } else if (nt01_novatek_fw_size == 0u) {
        IOLog("NT01 Touch: no running fw and novatek_ts_fw.bin not embedded yet\n");
    }
    return running;
}

void touchWorker(void *, wait_result_t) {
    thread_set_thread_name(current_thread(), "nt01-touch");
    const uint32_t req = native_touch_stage_req;
    gFbRotate = readFbRotate();

    // Let NativeLegacyDisplay and IOSurface finish early registration before loading IOHIDFamily.
    IOSleep(2500);

    // Ensure buttons Consumer Control HID attaches early even if touch SPI fails later.
    startConsumerHidIfNeeded();

    if (!mapRegion(NT01_GCC_BASE + 0x52000ULL, 0x1000ULL, gGccVote, true) ||
        !mapRegion(NT01_GCC_BASE + 0x23000ULL, 0x1000ULL, gGccWrapCbcr, false) ||
        !mapRegion(NT01_GCC_BASE + 0x18000ULL, 0x1000ULL, gGccSeCbcr, false) ||
        !mapRegion(NT01_TB_TLMM_BASE + NT01_TOUCH_SPI_PIN_MISO * kTlmmGpioStride,
                   4u * kTlmmGpioStride, gSpiPins, true) ||
        !mapRegion(NT01_TB_TLMM_BASE + NT01_TB_GPIO_IRQ * kTlmmGpioStride,
                   kTlmmGpioStride, gIrqPin, true)) {
        unmapRegion(gIrqPin);
        unmapRegion(gSpiPins);
        unmapRegion(gGccSeCbcr);
        unmapRegion(gGccWrapCbcr);
        unmapRegion(gGccVote);
        native_touch_error = -12;
        IOLog("NT01 Touch: clock/GPIO MMIO map failed\n");
        thread_terminate(current_thread());
        return;
    }

    // CRITICAL: vote & verify all 5 SM8650 QUP1 SE4 clocks BEFORE touching 0x00a90000 / 0x00ac0000!
    if (!voteQup1Clocks()) {
        unmapRegion(gIrqPin);
        unmapRegion(gSpiPins);
        unmapRegion(gGccSeCbcr);
        unmapRegion(gGccWrapCbcr);
        unmapRegion(gGccVote);
        native_touch_error = -110;
        IOLog("NT01 Touch: QUP1 SE4 clocks failed to unhalt; aborting safely\n");
        thread_terminate(current_thread());
        return;
    }

    if (!mapRegion(NT01_TB_SE_BASE, NT01_TB_SE_SIZE, gSe, true) ||
        !mapRegion(NT01_TB_QUP_WRAPPER_BASE, 0x4000ULL, gWrap, false)) {
        unmapRegion(gWrap);
        unmapRegion(gSe);
        unmapRegion(gIrqPin);
        unmapRegion(gSpiPins);
        unmapRegion(gGccSeCbcr);
        unmapRegion(gGccWrapCbcr);
        unmapRegion(gGccVote);
        native_touch_error = -12;
        IOLog("NT01 Touch: QUP SE MMIO map failed\n");
        thread_terminate(current_thread());
        return;
    }

    nt01_touch_regs[0] = mmioRd32(gSe, NT01_GENI_FW_REVISION_RO);
    nt01_touch_regs[1] = mmioRd32(gSe, NT01_GENI_SER_M_CLK_CFG);
    nt01_touch_regs[2] = mmioRd32(gIrqPin, 0u);
    nt01_touch_regs[3] = mmioRd32(gIrqPin, 4u);
    native_touch_stage_done = 1u;
    IOLog("NT01 Touch: stage1 fw=0x%x clk=0x%x gpio%u=0x%x/0x%x rot=%u max=%uHz fw_blob=%zu\n",
          nt01_touch_regs[0], nt01_touch_regs[1], NT01_TB_GPIO_IRQ,
          nt01_touch_regs[2], nt01_touch_regs[3], gFbRotate, NT01_TB_SPI_MAX_HZ,
          nt01_novatek_fw_size);
    if (req == 1u) {
        unmapRegion(gWrap);
        unmapRegion(gSe);
        unmapRegion(gIrqPin);
        unmapRegion(gSpiPins);
        unmapRegion(gGccSeCbcr);
        unmapRegion(gGccWrapCbcr);
        unmapRegion(gGccVote);
        thread_terminate(current_thread());
        return;
    }

    if (!gBuf) {
        gBuf = static_cast<TouchBuffers *>(IOMallocZero(sizeof(TouchBuffers)));
        if (!gBuf) {
            native_touch_error = -12;
            thread_terminate(current_thread());
            return;
        }
    }

    setupIrqPin();
    setupPinsGeni();

    memset(&gGeni, 0, sizeof(gGeni));
    gGeni.io = {geniRead, geniWrite, geniReadWrap, geniDelayUs, nullptr};
    gGeni.poll_only = 1;
    gGeni.poll_limit = 200000u;

    int geniRc = nt01_geni_read_info(&gGeni, 1);
    if (geniRc == NT01_GENI_OK && !gGeni.info.fifo_disabled) {
        geniRc = nt01_geni_init(&gGeni);
        if (geniRc == NT01_GENI_OK) {
            (void)nt01_geni_setup(&gGeni, 0u, 0u);
            geniRc = nt01_geni_set_clock(&gGeni, NT01_TB_SPI_MAX_HZ, 19200000u, 0u);
        }
    }
    if (geniRc != NT01_GENI_OK || gGeni.info.fifo_disabled) {
        IOLog("NT01 Touch: GENI FIFO unavailable (rc=%d fuse=%d), using GPIO SPI mode 0\n",
              geniRc, gGeni.info.fifo_disabled);
        setupPinsGpio();
    }

    gNvtBus = {nvtBusXfer, nvtBusDelayMs, nullptr};
    nt01_nvt_chip_init(&gChip, &gNvtBus, gBuf->scratch, sizeof(gBuf->scratch), gBuf->rx, sizeof(gBuf->rx));

    bool identified = (nt01_nvt_identify(&gChip, 0) == NT01_NVT_OK);
    if (!identified && !gUseGpioSpi) {
        (void)nt01_geni_setup(&gGeni, 3u, 0u);
        identified = (nt01_nvt_identify(&gChip, 0) == NT01_NVT_OK);
    }
    if (!identified && !gUseGpioSpi) {
        setupPinsGpio();
        identified = (nt01_nvt_identify(&gChip, 0) == NT01_NVT_OK);
    }
    if (!identified) {
        identified = (nt01_nvt_identify(&gChip, 1) == NT01_NVT_OK);
    }
    if (!identified) {
        native_touch_error = -19;
        IOLog("NT01 Touch: NT36532 not responding (id=%02x %02x %02x %02x %02x %02x)\n",
              gChip.id[0], gChip.id[1], gChip.id[2], gChip.id[3], gChip.id[4], gChip.id[5]);
        thread_terminate(current_thread());
        return;
    }
    nt01_touch_spi_mode = gUseGpioSpi ? 10u : 0u;
    native_touch_step = 2u;
    native_touch_stage_done = 2u;
    IOLog("NT01 Touch: NT36532 identified via %s id=%02x %02x %02x %02x %02x %02x casc=%d buf=0x%06x\n",
          gUseGpioSpi ? "gpio" : "geni", gChip.id[0], gChip.id[1], gChip.id[2],
          gChip.id[3], gChip.id[4], gChip.id[5], gChip.cascade, gChip.event_buf);

    bool fwActive = ensureRunningFirmware(true);
    native_touch_step = 3u;
    native_touch_stage_done = 3u;

    if (req >= 3u) {
        const uint8_t *penDesc = (gFbRotate == 1u || gFbRotate == 3u)
                                     ? nt01_hid_pen_landscape_descriptor : nt01_hid_pen_descriptor;
        const unsigned penDescLen = (gFbRotate == 1u || gFbRotate == 3u)
                                        ? nt01_hid_pen_landscape_descriptor_bytes : nt01_hid_pen_descriptor_bytes;
        const unsigned touchBits = nt01_hid_report_bits(
            nt01_hid_touch_descriptor, nt01_hid_touch_descriptor_bytes, NT01_HID_TOUCH_REPORT_ID);
        const unsigned penBits = nt01_hid_report_bits(penDesc, penDescLen, NT01_HID_PEN_REPORT_ID);
        if (touchBits != NT01_HID_TOUCH_PAYLOAD_BYTES * 8u ||
            penBits != NT01_HID_PEN_PAYLOAD_BYTES * 8u) {
            IOLog("NT01 Touch: HID descriptor bit mismatch touch=%u pen=%u\n", touchBits, penBits);
            native_touch_error = -22;
            thread_terminate(current_thread());
            return;
        }
        if (ensureHidFamily() && acquireHidProvider()) {
            gTouchDevice = createAndStartHidDevice(
                "NT01 Touchscreen", "SPI", 0x0Du, 0x04u, 0x0001u, gBuf->touchVtable, kHidTouch, &gTouchDevice);
            if (gTouchDevice) {
                gTouchReport = IOBufferMemoryDescriptor::withCapacity(
                    NT01_HID_TOUCH_BYTES, kIODirectionNone);
            }
            gPenDevice = createAndStartHidDevice(
                "NT01 Stylus", "SPI", 0x0Du, 0x02u, 0x0002u, gBuf->penVtable, kHidPen, &gPenDevice);
            if (gPenDevice) {
                gPenReport = IOBufferMemoryDescriptor::withCapacity(
                    NT01_HID_PEN_BYTES, kIODirectionNone);
            }
            unsigned enablePtr = 1u;
            PE_parse_boot_argn("nt01-touch-pointer", &enablePtr, sizeof(enablePtr));
            if (enablePtr) {
                gPointerDevice = createAndStartHidDevice(
                    "NT01 Pointer", "SPI", 0x01u, 0x02u, 0x0003u, gBuf->pointerVtable, kHidPointer, &gPointerDevice);
                if (gPointerDevice) {
                    gPointerReport = IOBufferMemoryDescriptor::withCapacity(
                        NT01_HID_POINTER_BYTES, kIODirectionNone);
                }
            }
        }
        native_touch_step = 4u;
        native_touch_stage_done = 4u;
    }

    if (!fwActive) {
        IOLog("NT01 Touch: stopping poll thread (controller firmware inactive)\n");
        thread_terminate(current_thread());
        return;
    }

    struct nt01_hid_contact prevContacts[NT01_HID_TOUCH_MAX_CONTACTS] = {};
    unsigned prevCount = 0u;
    uint8_t lastTouchReport[NT01_HID_TOUCH_BYTES] = {};
    bool touchSentAny = false;
    bool penActive = false;
    unsigned watchdogStreak = 0u;
    uint8_t reportBuf[NT01_NVT_POINT_REPORT_BYTES] = {};
    struct nt01_nvt_point rawPoints[NT01_NVT_MAX_CONTACTS];

    // Send one initial empty report so WindowServer confirms digitizer liveness.
    publishTouchFrame(rawPoints, 0, prevContacts, prevCount, lastTouchReport, touchSentAny);

    native_touch_step = 5u;
    IOLog("NT01 Touch: poll loop entered\n");
    for (;;) {
        native_touch_loop_count = native_touch_loop_count + 1u;
        if ((native_touch_loop_count & 255u) == 0u) nt01TouchDiagLog("loop");
        const bool irqLow = (mmioRd32(gIrqPin, 4u) & 1u) == 0u;
        if (!irqLow && prevCount == 0u && !penActive) {
            IOSleep(8);
            if ((mmioRd32(gIrqPin, 4u) & 1u) != 0u) {
                native_touch_irq_skip = native_touch_irq_skip + 1u;
                continue;
            }
        }
        if (nt01_nvt_read(&gChip, gChip.event_buf, reportBuf, sizeof(reportBuf)) != NT01_NVT_OK) {
            native_touch_read_err = native_touch_read_err + 1u;
            if (!gUseGpioSpi) (void)nt01_geni_recover(&gGeni);
            IOSleep(16);
            continue;
        }
        native_touch_frames = native_touch_frames + 1u;

        const int count = nt01_nvt_decode_points(
            reportBuf, sizeof(reportBuf), NT01_PANEL_WIDTH, NT01_PANEL_HEIGHT,
            rawPoints, NT01_NVT_MAX_CONTACTS);
        if (count == NT01_NVT_ERR_FRAME) {
            if (reportBuf[0] == 0x77u) { IOSleep(10); continue; }
            if (++watchdogStreak >= 3u && nt01_novatek_fw_size >= NT01_TOUCH_FW_SIZE) {
                watchdogStreak = 0u;
                publishTouchFrame(rawPoints, 0, prevContacts, prevCount, lastTouchReport, touchSentAny);
                (void)ensureRunningFirmware(true);
            }
            IOSleep(16);
            continue;
        }
        if (count < 0) continue;
        watchdogStreak = 0u;
        native_touch_valid = native_touch_valid + 1u;
        if (count > 0) {
            native_touch_contacts = native_touch_contacts + static_cast<uint32_t>(count);
            tickleUserActivity(gTouchDevice);
        }

        publishTouchFrame(rawPoints, count, prevContacts, prevCount, lastTouchReport, touchSentAny);

        // Active Stylus handling (rotated to match fb-rotate)
        if (gPenDevice && gPenVtableReady && gPenReport) {
            struct nt01_nvt_pen pen = {};
            uint8_t penPkt[NT01_HID_PEN_BYTES] = {};
            if (nt01_nvt_decode_pen(reportBuf, sizeof(reportBuf), &pen) == 1) {
                unsigned px = 0u, py = 0u;
                int8_t tx = 0, ty = 0;
                nt01_rotate_point(gFbRotate, pen.x, pen.y,
                                  NT01_TOUCH_ABS_X_MAX + 1u, NT01_TOUCH_ABS_Y_MAX + 1u,
                                  &px, &py, nullptr, nullptr);
                nt01_rotate_tilt(gFbRotate, pen.tilt_x, pen.tilt_y, &tx, &ty);
                if (nt01_hid_pen_report(1, pen.pressure > 0u, pen.btn1, pen.btn2,
                                        static_cast<uint16_t>(px), static_cast<uint16_t>(py),
                                        pen.pressure, tx, ty,
                                        penPkt, sizeof(penPkt)) == sizeof(penPkt)) {
                    (void)submitReport(gPenDevice, gBuf->penVtable, gPenReport, penPkt, sizeof(penPkt));
                    penActive = true;
                    tickleUserActivity(gPenDevice);
                }
            } else if (penActive) {
                if (nt01_hid_pen_report(0, 0, 0, 0, 0u, 0u, 0u, 0, 0,
                                        penPkt, sizeof(penPkt)) == sizeof(penPkt)) {
                    (void)submitReport(gPenDevice, gBuf->penVtable, gPenReport, penPkt, sizeof(penPkt));
                }
                penActive = false;
            }
        }

        // Absolute pointer (rotated to match fb-rotate)
        if (gPointerDevice && gPointerVtableReady && gPointerReport) {
            static bool ptrDown = false;
            static uint16_t lastPx = 0u, lastPy = 0u;
            uint8_t ptrPkt[NT01_HID_POINTER_BYTES] = {};
            if (count > 0) {
                unsigned lx = 0u, ly = 0u, lw = NT01_PANEL_WIDTH, lh = NT01_PANEL_HEIGHT;
                nt01_rotate_point(gFbRotate, rawPoints[0].x, rawPoints[0].y,
                                  NT01_PANEL_WIDTH, NT01_PANEL_HEIGHT, &lx, &ly, &lw, &lh);
                lastPx = normCoord(lx, lw);
                lastPy = normCoord(ly, lh);
                if (!ptrDown) {
                    (void)nt01_hid_pointer_report(0, lastPx, lastPy, ptrPkt, sizeof(ptrPkt));
                    (void)submitReport(gPointerDevice, gBuf->pointerVtable, gPointerReport, ptrPkt, sizeof(ptrPkt));
                    IOSleep(1);
                }
                (void)nt01_hid_pointer_report(1, lastPx, lastPy, ptrPkt, sizeof(ptrPkt));
                (void)submitReport(gPointerDevice, gBuf->pointerVtable, gPointerReport, ptrPkt, sizeof(ptrPkt));
                ptrDown = true;
            } else if (ptrDown) {
                (void)nt01_hid_pointer_report(0, lastPx, lastPy, ptrPkt, sizeof(ptrPkt));
                (void)submitReport(gPointerDevice, gBuf->pointerVtable, gPointerReport, ptrPkt, sizeof(ptrPkt));
                ptrDown = false;
            }
        }

        IOSleep((count > 0 || penActive) ? 4 : 8);
    }
}

}  // namespace

extern "C" void nt01_touch_diag_dump(void) {
    nt01TouchDiagLog("dump");
}

extern "C" void nt01_touch_probe(void) {
    unsigned req = 0u;
    const bool hasTouch = PE_parse_boot_argn("touch", &req, sizeof(req)) && req > 0u && req <= 4u;
    if (!hasTouch) {
        unsigned btns = 0u;
        if (PE_parse_boot_argn("buttons", &btns, sizeof(btns)) && btns == 1u) {
            thread_t thread = nullptr;
            if (kernel_thread_start(buttonsOnlyHidWorker, nullptr, &thread) == KERN_SUCCESS) {
                thread_deallocate(thread);
            }
        }
        return;
    }
    if (native_touch_stage_req) return;
    native_touch_stage_req = req;
    thread_t thread = nullptr;
    if (kernel_thread_start(touchWorker, nullptr, &thread) == KERN_SUCCESS) {
        thread_deallocate(thread);
    } else {
        native_touch_error = -12;
    }
}
