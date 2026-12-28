// SPDX-License-Identifier: BSD-2-Clause-Patent
// Physical buttons driver for NT01 (boot argument buttons=1):
//   - PMK8550 PON (SPMI PPID 0x013): bit 7 Power, bit 6 Volume Down (RESIN)
//   - PM8550 GPIO6 (SPMI PPID 0x18d): bit 0 Volume Up (active low)
//   - TLMM 0x0f000000: slide switch GPIO 182 (0xb6), dock key GPIO 0 (read-only sampled)
// SPMI arbiter v7 (0x0c400000) -> PDC pin 1 (0x0b220000) -> GIC SPI 481.
#include <IOKit/IOLib.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOService.h>
#include <IOKit/pwr_mgt/RootDomain.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <mach/mach_time.h>
#include <pexpert/pexpert.h>
#include "Nt01Hardware.h"
#include "Nt01Spmi.h"

extern "C" int armcpu_spi_attach(uint32_t, bool, void (*)(void *), void *, uint32_t *, uint64_t *) __attribute__((weak_import));

extern "C" {
volatile int32_t native_buttons_stats[10];
volatile uint32_t nt01_gpio_keys_state[2];
}

namespace {
constexpr uint8_t kPowerBit = 1u << 7;
constexpr uint8_t kResinBit = 1u << 6;
constexpr uint8_t kVolUpBit = 1u << 0;
constexpr uint32_t kAccEnable = 0x100u;
constexpr uint32_t kIrqStatus = 0x104u;
constexpr uint32_t kIrqClear = 0x108u;
constexpr uint8_t kRtSts = 0x10u;
constexpr uint8_t kSetType = 0x11u;
constexpr uint8_t kPolHigh = 0x12u;
constexpr uint8_t kPolLow = 0x13u;
constexpr uint8_t kLatchedClr = 0x14u;
constexpr uint8_t kEnSet = 0x15u;
constexpr uint32_t kPdcVersion = 0x1000u;
constexpr uint32_t kPdcCfg = 0x110u;
constexpr uint32_t kPdcEnableBank = 0x10u;

constexpr uint32_t kReportPower = 1u << 1;
constexpr uint32_t kReportVolUp = 1u << 2;
constexpr uint32_t kReportVolDown = 1u << 3;

struct Window {
    IOMemoryMap *map;
    volatile uint32_t *va;
};

Window gCore, gCnfg, gObs, gChn, gIntr, gPdc, gTlmm;
nt01_spmi_arb gArb;
int gPon = -1, gVolUp = -1;
uint32_t gApids;
volatile uint32_t gEvents;
void (*volatile gSink)(void *, uint32_t);
void *volatile gSinkCtx;

bool mapWindow(Window &w, uint64_t base, uint64_t size) {
    IODeviceMemory *mem = IODeviceMemory::withRange(base, size);
    w.map = mem ? mem->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
    if (mem) mem->release();
    w.va = w.map ? reinterpret_cast<volatile uint32_t *>(w.map->getVirtualAddress()) : nullptr;
    return w.va != nullptr;
}

volatile uint32_t *apidReg(int apid, uint32_t reg) {
    return gChn.va + (NT01_SPMI_CHNL_STRIDE * (uint32_t)apid + reg) / 4u;
}

void fail(int step, int err) {
    native_buttons_stats[8] = err;
    native_buttons_stats[0] = -step;
}

int findApid(uint32_t ppid) {
    int found = -1;
    for (uint32_t i = 0; i < gApids; ++i) {
        const uint32_t m = gCore.va[(NT01_SPMI_APID_MAP + 4u * i) / 4u];
        if (!m || ((m >> 8u) & 0xfffu) != ppid) continue;
        const bool irqOwner = ((m >> 24u) & 1u) != 0u;
        if (irqOwner && (gCnfg.va[(NT01_SPMI_CNFG_OWNER + 4u * i) / 4u] & 7u) == gArb.ee) {
            found = (int)i;
        }
    }
    return found;
}

int armPeripheral(int apid, uint8_t bits) {
    for (unsigned attempt = 0; attempt < 4u; ++attempt) {
        uint8_t type = 0, hi = 0, lo = 0;
        int rc = nt01_spmi_read8(gObs.va, &gArb, apid, kSetType, &type);
        if (!rc) rc = nt01_spmi_read8(gObs.va, &gArb, apid, kPolHigh, &hi);
        if (!rc) rc = nt01_spmi_read8(gObs.va, &gArb, apid, kPolLow, &lo);
        if (!rc) rc = nt01_spmi_write8(gChn.va, apid, kSetType, (uint8_t)(type | bits));
        if (!rc) rc = nt01_spmi_write8(gChn.va, apid, kPolHigh, (uint8_t)(hi | bits));
        if (!rc) rc = nt01_spmi_write8(gChn.va, apid, kPolLow, (uint8_t)(lo | bits));
        if (!rc) rc = nt01_spmi_write8(gChn.va, apid, kLatchedClr, bits);
        if (!rc) rc = nt01_spmi_write8(gChn.va, apid, kEnSet, bits);
        if (!rc) {
            *apidReg(apid, kAccEnable) = 1u;
            return 0;
        }
        IOSleep(25);
    }
    return -1;
}

void buttonsIrq(void *) {
    bool ours = false;
    for (uint32_t word = 0; word * 32u < gApids; ++word) {
        uint32_t pending = gIntr.va[word];
        while (pending) {
            const int apid = (int)(word * 32u + (uint32_t)__builtin_ctz(pending));
            pending &= pending - 1u;
            if (apid != gPon && apid != gVolUp) {
                *apidReg(apid, kIrqClear) = 0xffu;
                native_buttons_stats[6] = native_buttons_stats[6] + 1;
                continue;
            }
            const uint32_t st = *apidReg(apid, kIrqStatus);
            *apidReg(apid, kIrqClear) = st;
            if (st) nt01_spmi_write8(gChn.va, apid, kLatchedClr, (uint8_t)st);
            ours = true;
        }
    }
    __asm__ volatile("dsb sy" ::: "memory");
    static uint32_t idle;
    if (!ours) {
        native_buttons_stats[9] = native_buttons_stats[9] + 1;
        if (++idle >= 1000u) {
            gPdc.va[(kPdcCfg + 4u * NT01_SPMI_PDC_PIN) / 4u] = 4u;
            __asm__ volatile("dsb sy" ::: "memory");
            native_buttons_stats[0] = -9;
        }
        return;
    }
    idle = 0u;
    native_buttons_stats[1] = native_buttons_stats[1] + 1;
    __atomic_fetch_add(&gEvents, 1u, __ATOMIC_RELEASE);
    thread_wakeup((event_t)&gEvents);
}

uint32_t sampleButtons() {
    uint8_t pon = 0, gpio = 0xffu;
    uint32_t mask = 0u;
    if (!nt01_spmi_read8(gObs.va, &gArb, gPon, kRtSts, &pon)) {
        if (pon & kPowerBit) mask |= kReportPower;
        if (pon & kResinBit) mask |= kReportVolDown;
    }
    if (gVolUp >= 0 && !nt01_spmi_read8(gObs.va, &gArb, gVolUp, kRtSts, &gpio) && !(gpio & kVolUpBit)) {
        mask |= kReportVolUp;
    }
    if (gTlmm.va) {
        nt01_gpio_keys_state[0] = gTlmm.va[(NT01_GPIO_SLIDE * 0x1000u + 4u) / 4u] & 1u;
        nt01_gpio_keys_state[1] = gTlmm.va[(NT01_GPIO_DOCK * 0x1000u + 4u) / 4u] & 1u;
    }
    return mask;
}

bool setup() {
    gArb.ee = 0u;
    if (!mapWindow(gCore, NT01_SPMI_CORE_BASE, 0x3000ULL) ||
        !mapWindow(gCnfg, NT01_SPMI_CNFG_BASE, 0x4000ULL) ||
        !mapWindow(gIntr, NT01_SPMI_INTR_BASE, 0x1000ULL) ||
        !mapWindow(gPdc, NT01_PDC_BASE, NT01_PDC_SIZE)) {
        fail(1, -12);
        return false;
    }
    (void)mapWindow(gTlmm, NT01_TLMM_BASE, 0x00100000ULL);
    gArb.core = gCore.va;
    gArb.cnfg = gCnfg.va;
    const uint32_t ver = gCore.va[0];
    gApids = gCore.va[NT01_SPMI_FEATURES / 4u] & NT01_SPMI_APIDS_MASK;
    if (ver < NT01_SPMI_V7_MIN || ver >= NT01_SPMI_V8_MIN || !gApids || gApids > 1024u) {
        fail(2, (int)ver);
        return false;
    }
    if (!mapWindow(gObs, NT01_SPMI_OBSRVR_BASE, (((uint64_t)NT01_SPMI_OBS_STRIDE * gApids) + 0xfffull) & ~0xfffull) ||
        !mapWindow(gChn, NT01_SPMI_CHNLS_BASE, (uint64_t)NT01_SPMI_CHNL_STRIDE * gApids)) {
        fail(3, -12);
        return false;
    }
    native_buttons_stats[0] = 1;
    gPon = findApid(NT01_PMIC_PON_PPID);
    gVolUp = findApid(NT01_PMIC_VOLUP_PPID);
    native_buttons_stats[4] = gPon;
    native_buttons_stats[5] = gVolUp;
    if (gPon < 0) {
        fail(4, -2);
        return false;
    }
    int rc = armPeripheral(gPon, kPowerBit | kResinBit);
    if (!rc && gVolUp >= 0) rc = armPeripheral(gVolUp, kVolUpBit);
    if (rc) {
        fail(5, rc);
        return false;
    }
    const uint32_t pdcVer = gPdc.va[kPdcVersion / 4u];
    native_buttons_stats[7] = (int32_t)pdcVer;
    if (pdcVer >= 0x30200u) {
        gPdc.va[(kPdcCfg + 4u * NT01_SPMI_PDC_PIN) / 4u] = (1u << 3u) | 4u;
    } else {
        gPdc.va[(kPdcCfg + 4u * NT01_SPMI_PDC_PIN) / 4u] = 4u;
        const uint32_t idx = (kPdcEnableBank + 4u * (NT01_SPMI_PDC_PIN / 32u)) / 4u;
        gPdc.va[idx] = gPdc.va[idx] | (1u << (NT01_SPMI_PDC_PIN % 32u));
    }
    __asm__ volatile("dsb sy" ::: "memory");
    native_buttons_stats[0] = 2;
    if (!&armcpu_spi_attach) {
        fail(6, -78);
        return false;
    }
    for (unsigned tries = 0; ; ++tries) {
        rc = armcpu_spi_attach(32u + NT01_SPMI_PDC_SPI, false, buttonsIrq, nullptr, nullptr, nullptr);
        if (rc != kIOReturnNotReady || tries == 240u) break;
        IOSleep(250);
    }
    if (rc) {
        fail(6, rc);
        return false;
    }
    native_buttons_stats[0] = 3;
    IOLog("NT01 Buttons: armed (pon=%d volup=%d pdc=0x%x)\n", gPon, gVolUp, pdcVer);
    return true;
}

void buttonsThread(void *, wait_result_t) {
    thread_set_thread_name(current_thread(), "nt01-buttons");
    if (!setup()) { thread_terminate(current_thread()); return; }
    uint32_t seen = gEvents, last = 0u;
    // macOS loginwindow ignores a power button press shorter than its 350 ms debounce;
    // hold a brief tap to 420 ms so a short press cleanly triggers macOS power behavior.
    uint64_t powerHoldUntil = 0ULL, powerHoldDelta = 0ULL;
    nanoseconds_to_absolutetime(420ULL * NSEC_PER_MSEC, &powerHoldDelta);
    for (;;) {
        uint32_t mask = sampleButtons();
        const bool physicalPower = (mask & kReportPower) != 0u;
        const uint64_t nowAbs = mach_absolute_time();
        if ((mask & kReportPower) && !(last & kReportPower)) {
            powerHoldUntil = nowAbs + powerHoldDelta;
        } else if (!(mask & kReportPower) && (last & kReportPower) && powerHoldUntil && nowAbs < powerHoldUntil) {
            mask |= kReportPower;
        } else if (!(mask & kReportPower) || nowAbs >= powerHoldUntil) {
            if (!(mask & kReportPower)) powerHoldUntil = 0ULL;
        }
        if (mask != last) {
            const uint32_t newlyPressed = mask & ~last;
            last = mask;
            native_buttons_stats[3] = (int32_t)mask;
            if (newlyPressed) {
                if (IOPMrootDomain *root = IOService::getPMRootDomain()) {
                    root->requestUserActive(root, "nt01-buttons");
                }
            }
            void (*sink)(void *, uint32_t) = __atomic_load_n(&gSink, __ATOMIC_ACQUIRE);
            if (sink) {
                sink(gSinkCtx, mask);
                native_buttons_stats[2] = native_buttons_stats[2] + 1;
            }
        }
        if (powerHoldUntil && (last & kReportPower) && !physicalPower) {
            assert_wait_deadline((event_t)&gEvents, THREAD_UNINT, powerHoldUntil);
        } else {
            assert_wait((event_t)&gEvents, THREAD_UNINT);
        }
        if (gEvents != seen) clear_wait(current_thread(), THREAD_AWAKENED);
        else thread_block(THREAD_CONTINUE_NULL);
        seen = gEvents;
    }
}
}  // namespace

extern "C" void native_buttons_set_sink(void (*sink)(void *, uint32_t), void *ctx) {
    gSinkCtx = ctx;
    __atomic_store_n(&gSink, sink, __ATOMIC_RELEASE);
}

extern "C" void nt01_buttons_probe(void) {
    unsigned enabled = 0;
    if (!PE_parse_boot_argn("buttons", &enabled, sizeof(enabled)) || enabled != 1u || native_buttons_stats[0]) {
        return;
    }
    native_buttons_stats[0] = 1;
    thread_t thread = nullptr;
    if (kernel_thread_start(buttonsThread, nullptr, &thread) == KERN_SUCCESS) thread_deallocate(thread);
    else fail(7, -12);
}
