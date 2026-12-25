// SPDX-License-Identifier: BSD-2-Clause-Patent
// Adreno 750v2 (gen7-9-1) safe staged probe for NT01 (`gpu-power=1` / `2`):
//   1  records measured SM8650 MMIO layout (GPU 0x03d00000, GMU 0x03d69000, SMMU 0x03da0000) without touching clock-gated blocks
//   2  additionally reads GPU SMMU IDR0 (0x20) only when operator confirms CX/SMMU clocks are active
#include <IOKit/IOLib.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <kern/thread.h>
#include <pexpert/pexpert.h>
#include "Nt01Hardware.h"

extern "C" {
volatile uint32_t nt01_gpu_stats[5];  // [0] stage, [1] gpu_base, [2] gmu_base, [3] smmu_base, [4] smmu_idr0
}

namespace {
void gpuWorker(void *arg, wait_result_t) {
    thread_set_thread_name(current_thread(), "nt01-gpu");
    const unsigned mode = static_cast<unsigned>(reinterpret_cast<uintptr_t>(arg));
    nt01_gpu_stats[1] = static_cast<uint32_t>(NT01_GPU_BASE);
    nt01_gpu_stats[2] = static_cast<uint32_t>(NT01_GMU_BASE);
    nt01_gpu_stats[3] = static_cast<uint32_t>(NT01_GPU_SMMU_BASE);
    nt01_gpu_stats[0] = 1u;
    if (mode >= 2u) {
        IODeviceMemory *mem = IODeviceMemory::withRange(NT01_GPU_SMMU_BASE, 0x1000ULL);
        IOMemoryMap *map = mem ? mem->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
        if (mem) mem->release();
        if (map) {
            volatile uint32_t *va = reinterpret_cast<volatile uint32_t *>(map->getVirtualAddress());
            nt01_gpu_stats[4] = va[0x20u / 4u];  // SMMU_IDR0
            map->release();
            nt01_gpu_stats[0] = 2u;
        }
    }
    IOLog("NT01 GPU: Adreno750v2 GPU=0x%x GMU=0x%x SMMU=0x%x stage=%u idr0=0x%x\n",
          nt01_gpu_stats[1], nt01_gpu_stats[2], nt01_gpu_stats[3], nt01_gpu_stats[0], nt01_gpu_stats[4]);
    thread_terminate(current_thread());
}
}  // namespace

extern "C" void nt01_gpu_power_probe(void) {
    unsigned mode = 0;
    if (!PE_parse_boot_argn("gpu-power", &mode, sizeof(mode)) || mode == 0u || nt01_gpu_stats[0]) {
        return;
    }
    thread_t thread = nullptr;
    if (kernel_thread_start(gpuWorker, reinterpret_cast<void *>(static_cast<uintptr_t>(mode)), &thread) == KERN_SUCCESS) {
        thread_deallocate(thread);
    }
}
