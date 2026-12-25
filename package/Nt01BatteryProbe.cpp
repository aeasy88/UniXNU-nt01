// SPDX-License-Identifier: BSD-2-Clause-Patent
// IOPMPowerSource battery telemetry stub backed by NT01 measured full capacity (10100 mAh).
// Activated with boot argument battery=1 until PMIC GLINK battmgr channel is wired.
#include <IOKit/IOLib.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOService.h>
#include <IOKit/pwr_mgt/IOPMPowerSource.h>
#include <libkern/c++/OSBoolean.h>
#include <libkern/c++/OSMetaClass.h>
#include <libkern/c++/OSNumber.h>
#include <mach/kmod.h>
#include <pexpert/pexpert.h>
#include "Nt01Hardware.h"

extern kmod_info_t g_kernel_kmod_info;
extern "C" void nt01_battery_static_init(void) __asm__("__GLOBAL__sub_I_Nt01BatteryProbe.cpp");

extern "C" {
volatile int32_t nt01_battery_stage;
}

class Nt01Battery : public IOPMPowerSource {
    OSDeclareDefaultStructors(Nt01Battery)
public:
    bool startBattery() {
        setBatteryInstalled(true);
        setMaxCapacity(100);
        setCurrentCapacity(100);
        setExternalConnected(false);
        setIsCharging(false);
        setProperty("FullyCharged", kOSBooleanFalse);
        if (OSNumber *design = OSNumber::withNumber(NT01_BATTERY_CAPACITY_MAH, 32)) {
            setProperty("DesignCapacity", design);
            setProperty("NominalChargeCapacity", design);
            design->release();
        }
        setProperty("DeviceName", "nt01-battery");
        updateStatus();
        registerService();
        return true;
    }
};

OSDefineMetaClassAndStructors(Nt01Battery, IOPMPowerSource)

extern "C" void nt01_battery_probe(void) {
    unsigned enabled = 0;
    if (!PE_parse_boot_argn("battery", &enabled, sizeof(enabled)) || enabled != 1u || nt01_battery_stage) {
        return;
    }
    void *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    if (!handle) {
        nt01_battery_stage = -1;
        return;
    }
    nt01_battery_static_init();
    if (OSMetaClass::postModLoad(handle)) {
        nt01_battery_stage = -2;
        return;
    }
    Nt01Battery *batt = OSTypeAlloc(Nt01Battery);
    IOService *parent = IOService::getPlatform();
    if (!batt || !parent || !batt->init() || !batt->attach(parent) || !batt->startBattery()) {
        OSSafeReleaseNULL(batt);
        nt01_battery_stage = -3;
        return;
    }
    batt->release();
    nt01_battery_stage = 1;
    IOLog("NT01 Battery: IOPMPowerSource registered (%u mAh design)\n", NT01_BATTERY_CAPACITY_MAH);
}
