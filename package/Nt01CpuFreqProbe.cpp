// SPDX-License-Identifier: BSD-2-Clause-Patent
// SM8650-AB 4-domain EPSS CPU frequency probe for NT01 (boot argument cpufreq=1..3):
//   1  read-only: report enable bit, state MHz, and max non-turbo LUT MHz per domain + L3
//   2  request highest non-turbo level in domain 0 (cpu0-1, Cortex-A520)
//   3  request highest non-turbo level in all 4 domains (2+3+2+1) and L3
#include <IOKit/IOLib.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <kern/thread.h>
#include <pexpert/pexpert.h>
#include "Nt01Hardware.h"

extern "C" {
volatile uint32_t nt01_cpufreq_stage;
volatile uint32_t nt01_cpufreq_state_mhz[NT01_EPSS_DOMAIN_COUNT];
volatile uint32_t nt01_cpufreq_max_mhz[NT01_EPSS_DOMAIN_COUNT];
volatile uint32_t nt01_cpufreq_voted_mhz[NT01_EPSS_DOMAIN_COUNT];
volatile uint32_t nt01_cpufreq_l3_max_mhz;
}

namespace {
constexpr uint32_t kRegEnable = 0x000u;
constexpr uint32_t kRegDomainState = 0x020u;
constexpr uint32_t kRegDcvsCtrl = 0x0b0u;
constexpr uint32_t kRegFreqLut = 0x100u;
constexpr uint32_t kRegPerfState = 0x320u;
constexpr uint32_t kRegL3Vote = 0x090u;
constexpr unsigned kLutEntries = 40u;
constexpr uint32_t kXoKHz = 19200u;
constexpr uint32_t kGpllHalfKHz = 300000u;

const uint64_t kDomainBase[NT01_EPSS_DOMAIN_COUNT] = {
    NT01_EPSS_DOMAIN0_BASE,
    NT01_EPSS_DOMAIN1_BASE,
    NT01_EPSS_DOMAIN2_BASE,
    NT01_EPSS_DOMAIN3_BASE,
};
const unsigned kDomainCpus[NT01_EPSS_DOMAIN_COUNT] = {2u, 3u, 2u, 1u};

uint32_t rd32(uintptr_t va, uint32_t off) { return *reinterpret_cast<volatile uint32_t *>(va + off); }
void wr32(uintptr_t va, uint32_t off, uint32_t val) {
    *reinterpret_cast<volatile uint32_t *>(va + off) = val;
    __asm__ volatile("dsb sy" ::: "memory");
}
uint32_t lutKHz(uint32_t row) { return (row >> 30u) ? (kXoKHz * (row & 0xffu)) : kGpllHalfKHz; }

int pickMaxLevel(uintptr_t va, bool skipTurbo, uint32_t *outKHz) {
    int best = -1;
    uint32_t bestKHz = 0u, prev = 0u;
    for (unsigned i = 0; i < kLutEntries; ++i) {
        const uint32_t row = rd32(va, kRegFreqLut + i * 4u);
        const uint32_t khz = lutKHz(row);
        if (i > 0u && khz == prev) break;
        prev = khz;
        if (skipTurbo && (((row >> 16u) & 7u) == 1u)) continue;
        if (khz >= bestKHz) {
            best = (int)i;
            bestKHz = khz;
        }
    }
    if (outKHz) *outKHz = bestKHz;
    return best;
}

void cpufreqWorker(void *arg, wait_result_t) {
    thread_set_thread_name(current_thread(), "nt01-cpufreq");
    const unsigned mode = static_cast<unsigned>(reinterpret_cast<uintptr_t>(arg));
    for (unsigned d = 0; d < NT01_EPSS_DOMAIN_COUNT; ++d) {
        IODeviceMemory *mem = IODeviceMemory::withRange(kDomainBase[d], NT01_EPSS_WINDOW_SIZE);
        IOMemoryMap *map = mem ? mem->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
        if (mem) mem->release();
        if (!map) continue;
        const uintptr_t va = static_cast<uintptr_t>(map->getVirtualAddress());
        const bool enabled = (rd32(va, kRegEnable) & 1u) != 0u;
        if (enabled) {
            nt01_cpufreq_state_mhz[d] = ((rd32(va, kRegDomainState) & 0xffu) * kXoKHz) / 1000u;
            uint32_t maxKHz = 0u;
            const int level = pickMaxLevel(va, true, &maxKHz);
            nt01_cpufreq_max_mhz[d] = maxKHz / 1000u;
            if (level >= 0 && ((mode == 2u && d == 0u) || mode >= 3u)) {
                wr32(va, kRegPerfState, (uint32_t)level);
                if (rd32(va, kRegDcvsCtrl) & 1u) {
                    for (unsigned c = 1u; c < kDomainCpus[d]; ++c) {
                        wr32(va, kRegPerfState + c * 4u, (uint32_t)level);
                    }
                }
                nt01_cpufreq_voted_mhz[d] = maxKHz / 1000u;
            }
        }
        IOLog("NT01 CPUFreq: d%u (%u cores) en=%u cur=%uMHz max=%uMHz vote=%uMHz\n",
              d, kDomainCpus[d], enabled ? 1u : 0u,
              nt01_cpufreq_state_mhz[d], nt01_cpufreq_max_mhz[d], nt01_cpufreq_voted_mhz[d]);
        map->release();
    }
    IODeviceMemory *l3Mem = IODeviceMemory::withRange(NT01_EPSS_L3_BASE, NT01_EPSS_WINDOW_SIZE);
    IOMemoryMap *l3Map = l3Mem ? l3Mem->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
    if (l3Mem) l3Mem->release();
    if (l3Map) {
        const uintptr_t va = static_cast<uintptr_t>(l3Map->getVirtualAddress());
        if (rd32(va, kRegEnable) & 1u) {
            uint32_t maxKHz = 0u;
            const int level = pickMaxLevel(va, false, &maxKHz);
            nt01_cpufreq_l3_max_mhz = maxKHz / 1000u;
            if (level >= 0 && mode >= 3u) wr32(va, kRegL3Vote, (uint32_t)level);
        }
        l3Map->release();
    }
    nt01_cpufreq_stage = mode;
    thread_terminate(current_thread());
}
}  // namespace

extern "C" void nt01_cpufreq_probe(void) {
    unsigned mode = 0;
    if (!PE_parse_boot_argn("cpufreq", &mode, sizeof(mode)) || mode == 0u || mode > 3u || nt01_cpufreq_stage) {
        return;
    }
    thread_t thread = nullptr;
    if (kernel_thread_start(cpufreqWorker, reinterpret_cast<void *>(static_cast<uintptr_t>(mode)), &thread) == KERN_SUCCESS) {
        thread_deallocate(thread);
    }
}
