// SPDX-License-Identifier: BSD-2-Clause-Patent
// Qualcomm DWC3 USB (0x0a600000) read-only probe for NT01 (`usb=1`).
#include <IOKit/IOLib.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <kern/thread.h>
#include <pexpert/pexpert.h>
#include "Nt01Hardware.h"

extern "C" {
volatile uint32_t nt01_usb_stats[4];  // [0] stage, [1] GSNPSID, [2] GSTS, [3] DCTL
}

namespace {
constexpr uint32_t kDwc3Gsts = 0xc118u;
constexpr uint32_t kDwc3Gsnpsid = 0xc120u;
constexpr uint32_t kDwc3Dctl = 0xc704u;

void usbWorker(void *, wait_result_t) {
    thread_set_thread_name(current_thread(), "nt01-usb");
    IODeviceMemory *mem = IODeviceMemory::withRange(NT01_DWC3_BASE, NT01_DWC3_SIZE);
    IOMemoryMap *map = mem ? mem->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
    if (mem) mem->release();
    if (!map) {
        nt01_usb_stats[0] = 0xffffffffu;
        thread_terminate(current_thread());
        return;
    }
    volatile uint32_t *va = reinterpret_cast<volatile uint32_t *>(map->getVirtualAddress());
    nt01_usb_stats[1] = va[kDwc3Gsnpsid / 4u];
    nt01_usb_stats[2] = va[kDwc3Gsts / 4u];
    nt01_usb_stats[3] = va[kDwc3Dctl / 4u];
    nt01_usb_stats[0] = 1u;
    IOLog("NT01 USB: DWC3 @0x%llx GSNPSID=0x%x GSTS=0x%x DCTL=0x%x\n",
          static_cast<unsigned long long>(NT01_DWC3_BASE),
          nt01_usb_stats[1], nt01_usb_stats[2], nt01_usb_stats[3]);
    map->release();
    thread_terminate(current_thread());
}
}  // namespace

extern "C" void nt01_usb_probe(void) {
    unsigned enabled = 0;
    if (!PE_parse_boot_argn("usb", &enabled, sizeof(enabled)) || enabled == 0u || nt01_usb_stats[0]) {
        return;
    }
    thread_t thread = nullptr;
    if (kernel_thread_start(usbWorker, nullptr, &thread) == KERN_SUCCESS) thread_deallocate(thread);
}
