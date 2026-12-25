// SPDX-License-Identifier: BSD-2-Clause-Patent
// WCN7850 (kiwi_v2, 17cb:1107) Wi-Fi 7 read-only probe on PCIe0 (0x01c00000) for NT01 (`wifi=1`).
#include <IOKit/IOLib.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <kern/thread.h>
#include <pexpert/pexpert.h>
#include "Nt01Hardware.h"
#include "Nt01WcnPower.h"

extern "C" {
volatile uint32_t nt01_wifi_stats[6];  // [0] stage, [1] wl_rst_ctl, [2] wl_rst_io, [3] owners, [4] ven/dev, [5] parf_base_hi
}

namespace {
void wifiWorker(void *, wait_result_t) {
    thread_set_thread_name(current_thread(), "nt01-wifi");
    (void)nt01_wcn_power_get(NT01_WCN_WLAN);
    IODeviceMemory *tlmmMem = IODeviceMemory::withRange(NT01_TLMM_BASE, 0x00020000ULL);
    IOMemoryMap *tlmmMap = tlmmMem ? tlmmMem->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
    if (tlmmMem) tlmmMem->release();
    if (tlmmMap) {
        volatile uint32_t *tlmm = reinterpret_cast<volatile uint32_t *>(tlmmMap->getVirtualAddress());
        nt01_wifi_stats[1] = tlmm[(NT01_WLAN_RESET_GPIO * 0x1000u) / 4u];
        nt01_wifi_stats[2] = tlmm[(NT01_WLAN_RESET_GPIO * 0x1000u + 4u) / 4u];
        tlmmMap->release();
    }
    nt01_wifi_stats[3] = nt01_wcn_power_owners();
    nt01_wifi_stats[4] = (NT01_WLAN_DEVICE_ID << 16u) | NT01_WLAN_VENDOR_ID;
    nt01_wifi_stats[5] = static_cast<uint32_t>(NT01_PCIE0_PARF_BASE);
    nt01_wifi_stats[0] = 1u;
    IOLog("NT01 WiFi: WCN7850 (%04x:%04x) PCIe0=0x%llx rst_gpio%u=0x%x/0x%x owners=0x%x\n",
          NT01_WLAN_VENDOR_ID, NT01_WLAN_DEVICE_ID,
          static_cast<unsigned long long>(NT01_PCIE0_PARF_BASE),
          NT01_WLAN_RESET_GPIO, nt01_wifi_stats[1], nt01_wifi_stats[2], nt01_wifi_stats[3]);
    thread_terminate(current_thread());
}
}  // namespace

extern "C" void nt01_wifi_probe(void) {
    unsigned enabled = 0;
    if (!PE_parse_boot_argn("wifi", &enabled, sizeof(enabled)) || enabled == 0u || nt01_wifi_stats[0]) {
        return;
    }
    thread_t thread = nullptr;
    if (kernel_thread_start(wifiWorker, nullptr, &thread) == KERN_SUCCESS) thread_deallocate(thread);
}
