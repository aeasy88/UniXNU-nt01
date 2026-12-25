// SPDX-License-Identifier: BSD-2-Clause-Patent
// TI LP8556 (0x2c) 12-bit panel backlight driver over GENI I2C3 (0x009a0000, SPI 472) for NT01.
// Impersonates AppleARMBacklight safely under arm64e PAC via getMetaClass() override so
// CoreBrightness / WindowServer recognize backlight-control on macOS 27.3.
#include <IOKit/IOService.h>
#include <IOKit/IOLib.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOWorkLoop.h>
#include <IOKit/IOTimerEventSource.h>
#include <IOKit/IOInterruptEventSource.h>
#include <IOKit/IOPlatformExpert.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSSymbol.h>
#include <mach/kmod.h>
#include <pexpert/pexpert.h>
#include "Nt01Hardware.h"
#include "Nt01GeniI2c.h"
#include "Nt01Lp8556.h"

extern kmod_info_t g_kernel_kmod_info;
extern "C" void nt01_backlight_static_init(void) __asm__("__GLOBAL__sub_I_Nt01Backlight.cpp");
extern "C" int armcpu_spi_attach(uint32_t, bool, void (*)(void *), void *, uint32_t *, uint64_t *) __attribute__((weak_import));

extern "C" {
volatile int32_t nt01_backlight_stats[12];
}

namespace {
constexpr uint32_t kMaxNits = 500u;
constexpr uint32_t kMinNits = 1u;
constexpr uint32_t kMidNits = 140u;
constexpr uint32_t kStepDeadlineMs = 25u;
constexpr uint32_t kPollMs = 1u;
constexpr uint32_t kAttachMs = 250u;
constexpr uint32_t kAttachTries = 240u;

struct Window {
    IOMemoryMap *map;
    volatile uint32_t *va;
};

Window gSe;
volatile uint32_t gIrqStatus;
IOInterruptEventSource *volatile gInbox;
volatile uint64_t gRequest;

bool mapWindow(Window &w, uint64_t base, uint64_t size) {
    IODeviceMemory *mem = IODeviceMemory::withRange(base, size);
    w.map = mem ? mem->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
    if (mem) mem->release();
    w.va = w.map ? reinterpret_cast<volatile uint32_t *>(w.map->getVirtualAddress()) : nullptr;
    return w.va != nullptr;
}

uint32_t rd32(volatile uint32_t *base, uint32_t reg) { return base[reg / 4u]; }
void wr32(volatile uint32_t *base, uint32_t reg, uint32_t val) {
    base[reg / 4u] = val;
    __asm__ volatile("dsb sy" ::: "memory");
}
uint32_t ioRead(void *ctx, uint32_t reg) { return rd32(static_cast<volatile uint32_t *>(ctx), reg); }
void ioWrite(void *ctx, uint32_t reg, uint32_t val) { wr32(static_cast<volatile uint32_t *>(ctx), reg, val); }

void seIrq(void *) {
    if (!gSe.va) return;
    const uint32_t st = rd32(gSe.va, NT01_GENI_M_IRQ_STATUS);
    if (st & NT01_GENI_M_TX_WATERMARK) wr32(gSe.va, NT01_GENI_TX_WATERMARK, 0u);
    if (st) wr32(gSe.va, NT01_GENI_M_IRQ_CLEAR, st);
    __atomic_fetch_or(&gIrqStatus, st, __ATOMIC_RELEASE);
    nt01_backlight_stats[7] = nt01_backlight_stats[7] + 1;
    IOInterruptEventSource *inbox = gInbox;
    if (inbox && st) inbox->interruptOccurred(nullptr, nullptr, 0);
}
}  // namespace

class Nt01Backlight;
static Nt01Backlight *volatile gInstance;

class Nt01Backlight : public IOService {
    OSDeclareDefaultStructors(Nt01Backlight)
    enum Step : uint8_t { StepNone, StepReadLsb, StepReadMsb, StepWriteLsb, StepWriteMsb };
    static constexpr uint32_t NT01_LP8556_MAX_LEVEL_INIT = 2048u;
    static inline const OSMetaClass *gAppleClass = nullptr;
    static inline bool gImpersonating = false;

    Nt01GeniI2c bus = {};
    Step step = StepNone;
    bool started = false, usable = false, published = false, irqMode = false;
    uint8_t lsb = 0;
    int32_t written = -1;
    uint32_t level = NT01_LP8556_MAX_LEVEL_INIT;
    uint32_t target = NT01_LP8556_MAX_LEVEL_INIT;
    uint32_t sending = 0;
    uint32_t attachTries = 0;
    uint64_t deadline = 0;
    IOWorkLoop *loop = nullptr;
    IOTimerEventSource *tick = nullptr;
    IOTimerEventSource *request = nullptr;
    IOTimerEventSource *attachTimer = nullptr;
    IOInterruptEventSource *inbox = nullptr;

    static uint64_t now() { return mach_absolute_time(); }
    static uint64_t after(uint32_t ms) {
        uint64_t delta = 0;
        nanoseconds_to_absolutetime((uint64_t)ms * NSEC_PER_MSEC, &delta);
        return now() + delta;
    }

    void kick() {
        if (!usable || nt01_geni_i2c_busy(&bus)) return;
        int rc = 0;
        if (!started) {
            step = StepReadLsb;
            rc = nt01_geni_i2c_start_read(&bus, NT01_LP8556_REG_BRT_LOW);
        } else if (written != (int32_t)target) {
            uint8_t l = 0, m = 0;
            sending = target;
            nt01_lp8556_encode(sending, &l, &m);
            step = StepWriteLsb;
            rc = nt01_geni_i2c_start_write(&bus, NT01_LP8556_REG_BRT_LOW, l);
        } else {
            step = StepNone;
            return;
        }
        if (rc) {
            step = StepNone;
            return;
        }
        deadline = after(kStepDeadlineMs);
    }

    void finished(int result) {
        const bool ok = (result == Nt01GeniDone);
        if (!ok) {
            nt01_backlight_stats[5] = nt01_backlight_stats[5] + 1;
            nt01_backlight_stats[6] = (int32_t)bus.error_status;
        } else {
            nt01_backlight_stats[8] = nt01_backlight_stats[8] + 1;
        }
        int rc = 0;
        switch (step) {
        case StepReadLsb:
            if (ok) {
                lsb = bus.data;
                step = StepReadMsb;
                rc = nt01_geni_i2c_start_read(&bus, NT01_LP8556_REG_BRT_HIGH);
            } else {
                started = true;
                written = -1;
                nt01_backlight_stats[3] = -1;
            }
            break;
        case StepReadMsb:
            started = true;
            written = ok ? (int32_t)nt01_lp8556_decode(lsb, bus.data) : -1;
            nt01_backlight_stats[3] = written;
            break;
        case StepWriteLsb:
            if (ok) {
                uint8_t m = 0;
                nt01_lp8556_encode(sending, nullptr, &m);
                step = StepWriteMsb;
                rc = nt01_geni_i2c_start_write(&bus, NT01_LP8556_REG_BRT_HIGH, m);
            } else {
                written = (int32_t)sending;
            }
            break;
        case StepWriteMsb:
            written = (int32_t)sending;
            if (ok) nt01_backlight_stats[2] = (int32_t)sending;
            break;
        default:
            break;
        }
        if (rc) nt01_backlight_stats[5] = nt01_backlight_stats[5] + 1;
        if (nt01_geni_i2c_busy(&bus)) {
            deadline = after(kStepDeadlineMs);
            return;
        }
        step = StepNone;
        if (!published && started) publishFirst();
        kick();
    }

    void service() {
        uint32_t st = __atomic_exchange_n(&gIrqStatus, 0u, __ATOMIC_ACQUIRE);
        if (!irqMode && gSe.va) {
            const uint32_t direct = rd32(gSe.va, NT01_GENI_M_IRQ_STATUS);
            if (direct) wr32(gSe.va, NT01_GENI_M_IRQ_CLEAR, direct);
            st |= direct;
        }
        if (st && nt01_geni_i2c_busy(&bus)) {
            const int res = nt01_geni_i2c_event(&bus, st);
            if (res != Nt01GeniPending) finished(res);
        }
        if (nt01_geni_i2c_busy(&bus) && now() >= deadline) {
            const int res = nt01_geni_i2c_timeout(&bus);
            if (res != Nt01GeniPending) finished(res);
            else deadline = after(kStepDeadlineMs);
        }
        if (!nt01_geni_i2c_busy(&bus)) tick->cancelTimeout();
        else if (!irqMode) tick->setTimeoutMS(kPollMs);
        else tick->wakeAtTime((AbsoluteTime)deadline);
    }

    static void inboxFired(OSObject *owner, IOInterruptEventSource *, int) {
        if (Nt01Backlight *self = static_cast<Nt01Backlight *>(owner)) self->service();
    }
    static void tickFired(OSObject *owner, IOTimerEventSource *) {
        if (Nt01Backlight *self = static_cast<Nt01Backlight *>(owner)) self->service();
    }
    static void requestFired(OSObject *owner, IOTimerEventSource *) {
        Nt01Backlight *self = static_cast<Nt01Backlight *>(owner);
        if (!self) return;
        const uint64_t req = __atomic_exchange_n(&gRequest, 0ull, __ATOMIC_ACQUIRE);
        if (req >> 63) {
            self->target = nt01_lp8556_clamp((uint32_t)(req & 0xfffu));
            self->level = self->target;
            self->kick();
            self->service();
        }
    }
    static void attachFired(OSObject *owner, IOTimerEventSource *sender) {
        Nt01Backlight *self = static_cast<Nt01Backlight *>(owner);
        if (!self || self->irqMode) return;
        if (!&armcpu_spi_attach) {
            nt01_backlight_stats[9] = -1;
            return;
        }
        const int rc = armcpu_spi_attach(32u + NT01_I2C3_SPI, false, seIrq, nullptr, nullptr, nullptr);
        if (rc == kIOReturnNotReady && ++self->attachTries < kAttachTries) {
            sender->setTimeoutMS(kAttachMs);
            return;
        }
        if (!rc) {
            self->irqMode = true;
            nt01_backlight_stats[9] = 1;
        } else {
            nt01_backlight_stats[9] = rc;
        }
    }

    bool impersonate() {
        const OSSymbol *name = OSSymbol::withCString("AppleARMBacklight");
        gAppleClass = name ? OSMetaClass::getMetaClassWithName(name) : nullptr;
        OSSafeReleaseNULL(name);
        if (!gAppleClass) return false;
#if __has_feature(ptrauth_calls)
        __atomic_store_n(&gImpersonating, true, __ATOMIC_RELEASE);
        return true;
#else
        return false;
#endif
    }

    void publishParams(uint32_t value) {
        OSDictionary *brightness = OSDictionary::withCapacity(3);
        OSDictionary *milliNits = OSDictionary::withCapacity(3);
        OSDictionary *params = OSDictionary::withCapacity(2);
        OSNumber *min = OSNumber::withNumber(0ULL, 32);
        OSNumber *max = OSNumber::withNumber(NT01_LP8556_MAX_12BIT, 32);
        OSNumber *cur = OSNumber::withNumber(value, 32);
        OSNumber *minMn = OSNumber::withNumber(kMinNits * 1000ULL, 32);
        OSNumber *maxMn = OSNumber::withNumber(kMaxNits * 1000ULL, 32);
        const uint64_t curMnVal = ((uint64_t)value * kMaxNits * 1000ULL) / NT01_LP8556_MAX_12BIT;
        OSNumber *curMn = OSNumber::withNumber(curMnVal, 32);
        if (brightness && milliNits && params && min && max && cur && minMn && maxMn && curMn) {
            brightness->setObject("min", min);
            brightness->setObject("max", max);
            brightness->setObject("value", cur);
            milliNits->setObject("min", minMn);
            milliNits->setObject("max", maxMn);
            milliNits->setObject("value", curMn);
            params->setObject("brightness", brightness);
            params->setObject("BrightnessMilliNits", milliNits);
            setProperty("IODisplayParameters", params);
        }
        OSSafeReleaseNULL(min);
        OSSafeReleaseNULL(max);
        OSSafeReleaseNULL(cur);
        OSSafeReleaseNULL(minMn);
        OSSafeReleaseNULL(maxMn);
        OSSafeReleaseNULL(curMn);
        OSSafeReleaseNULL(brightness);
        OSSafeReleaseNULL(milliNits);
        OSSafeReleaseNULL(params);
    }

    void publishFirst() {
        published = true;
        if (nt01_backlight_stats[3] > 0) level = target = (uint32_t)nt01_backlight_stats[3];
        if (impersonate()) {
            setProperty("NativeSandboxGrantProcess", "WindowServer,corebrightnessd");
            setProperty("backlight-control", true);
            const uint8_t force = 1u;
            if (OSData *data = OSData::withBytes(&force, sizeof(force))) {
                setProperty("force-brightness-control", data);
                data->release();
            }
        }
        const int32_t table[3] = {(int32_t)(kMinNits << 16), (int32_t)(kMidNits << 16), (int32_t)(kMaxNits << 16)};
        if (OSData *marketing = OSData::withBytes(table, sizeof(table))) {
            setProperty("backlight-marketing-table", marketing);
            marketing->release();
        }
        if (OSData *lmax = OSData::withBytes(&table[2], sizeof(table[2]))) {
            setProperty("LmaxProduct", lmax);
            lmax->release();
        }
        if (OSNumber *lmin = OSNumber::withNumber(kMinNits, 32)) { setProperty("LminProduct", lmin); lmin->release(); }
        if (OSNumber *lmid = OSNumber::withNumber(kMidNits, 32)) { setProperty("LmidProduct", lmid); lmid->release(); }
        publishParams(level);
        registerService();
        nt01_backlight_stats[0] = gAppleClass ? 4 : 3;
        IOLog("NT01 Backlight: LP8556 @0x%02x ready (initial=%u/4095)\n", NT01_LP8556_ADDR, level);
    }

    static IOReturn beginAction(OSObject *owner, void *, void *, void *, void *) {
        Nt01Backlight *self = static_cast<Nt01Backlight *>(owner);
        if (!self) return kIOReturnBadArgument;
        self->kick();
        if (!self->published && self->started) self->publishFirst();
        self->attachTimer->setTimeoutMS(1);
        return kIOReturnSuccess;
    }

public:
    bool startBacklight() {
        loop = IOWorkLoop::workLoop();
        tick = IOTimerEventSource::timerEventSource(this, &Nt01Backlight::tickFired);
        request = IOTimerEventSource::timerEventSource(this, &Nt01Backlight::requestFired);
        attachTimer = IOTimerEventSource::timerEventSource(this, &Nt01Backlight::attachFired);
        inbox = IOInterruptEventSource::interruptEventSource(this, &Nt01Backlight::inboxFired);
        if (!loop || !tick || !request || !attachTimer || !inbox) return false;
        if (loop->addEventSource(tick) || loop->addEventSource(request) ||
            loop->addEventSource(attachTimer) || loop->addEventSource(inbox)) {
            return false;
        }
        const Nt01GeniIo io = {ioRead, ioWrite, (void *)gSe.va};
        uint32_t cfg = 0;
        usable = (nt01_geni_i2c_prepare(&bus, &io, NT01_LP8556_ADDR, &cfg) == 0);
        nt01_backlight_stats[4] = (int32_t)cfg;
        if (!usable) {
            nt01_backlight_stats[0] = -2;
            return false;
        }
        gInbox = inbox;
        __atomic_store_n(&gInstance, this, __ATOMIC_RELEASE);
        nt01_backlight_stats[0] = 2;
        loop->runAction(&Nt01Backlight::beginAction, this);
        return true;
    }

    void queueLevel(uint32_t goal) {
        const uint32_t clamped = nt01_lp8556_clamp(goal);
        nt01_backlight_stats[1] = nt01_backlight_stats[1] + 1;
        __atomic_store_n(&gRequest, (1ull << 63) | clamped, __ATOMIC_RELEASE);
        if (request) request->setTimeoutUS(1);
        publishParams(clamped);
    }

    IOReturn setProperties(OSObject *properties) override {
        OSDictionary *dict = OSDynamicCast(OSDictionary, properties);
        if (!dict) return kIOReturnBadArgument;
        uint32_t goal = 0;
        if (OSNumber *nits = OSDynamicCast(OSNumber, dict->getObject("brightness-nits"))) {
            goal = nt01_lp8556_from_nits((int32_t)nits->unsigned32BitValue(), kMaxNits);
        } else if (OSNumber *brt = OSDynamicCast(OSNumber, dict->getObject("brightness"))) {
            const int32_t req = (int32_t)brt->unsigned32BitValue();
            goal = req <= 0 ? 0u : nt01_lp8556_clamp((uint32_t)req);
        } else {
            return kIOReturnSuccess;
        }
        queueLevel(goal);
        return kIOReturnSuccess;
    }
};

#if __has_feature(ptrauth_calls)
Nt01Backlight::MetaClass Nt01Backlight::gMetaClass;
const OSMetaClass * const Nt01Backlight::metaClass = &Nt01Backlight::gMetaClass;
const OSMetaClass * const Nt01Backlight::superClass = &IOService::gMetaClass;
Nt01Backlight::Nt01Backlight(const OSMetaClass *meta) : IOService(meta) {}
Nt01Backlight::~Nt01Backlight() {}
const OSMetaClass *Nt01Backlight::getMetaClass() const {
    return (__atomic_load_n(&gImpersonating, __ATOMIC_ACQUIRE) && gAppleClass) ? gAppleClass : &gMetaClass;
}
OSMetaClassConstructorInit(Nt01Backlight, IOService, )
OSDefineDefaultStructors(Nt01Backlight, IOService)
#else
OSDefineMetaClassAndStructors(Nt01Backlight, IOService)
#endif

extern "C" IOReturn qcom_dsi_backlight_set_level(int32_t level) {
    Nt01Backlight *self = __atomic_load_n(&gInstance, __ATOMIC_ACQUIRE);
    if (!self) return kIOReturnUnsupported;
    self->queueLevel(level <= 0 ? 0u : (uint32_t)level);
    return kIOReturnSuccess;
}

extern "C" IOReturn sheng_backlight_set_level(int32_t level) {
    return qcom_dsi_backlight_set_level(level);
}

extern "C" IOReturn qcom_dsi_backlight_set_nits(int32_t nits_16_16) {
    Nt01Backlight *self = __atomic_load_n(&gInstance, __ATOMIC_ACQUIRE);
    if (!self) return kIOReturnUnsupported;
    self->queueLevel(nt01_lp8556_from_nits(nits_16_16, kMaxNits));
    return kIOReturnSuccess;
}

extern "C" void nt01_backlight_probe(void) {
    unsigned enabled = 0;
    if (!PE_parse_boot_argn("backlight", &enabled, sizeof(enabled)) || enabled != 1u || nt01_backlight_stats[0]) {
        return;
    }
    void *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    if (!handle) {
        nt01_backlight_stats[0] = -5;
        return;
    }
    nt01_backlight_static_init();
    if (OSMetaClass::postModLoad(handle)) {
        nt01_backlight_stats[0] = -5;
        return;
    }
    if (!mapWindow(gSe, NT01_I2C3_BASE, 0x4000ULL)) {
        nt01_backlight_stats[0] = -1;
        return;
    }
    nt01_backlight_stats[0] = 1;
    Nt01Backlight *bl = OSTypeAlloc(Nt01Backlight);
    if (!bl || !bl->init() || !bl->attach(IOService::getPlatform()) || !bl->startBacklight()) {
        OSSafeReleaseNULL(bl);
        nt01_backlight_stats[0] = -3;
        return;
    }
    bl->release();
}
