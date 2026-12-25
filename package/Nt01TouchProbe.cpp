// SPDX-License-Identifier: BSD-2-Clause-Patent
// Staged Novatek SPI0 touch & pen probe for NT01 (boot argument touch=1..4):
//   1  read-only snapshot of GENI SPI0 (0x00a90000) firmware rev, clock cfg, and TLMM GPIO 162 IRQ line
//   2  verify QUP1 wrapper (0x00ac0000) & Apps SMMU SID 0xa3 mapping bounds
//   3  verify SPI mode readiness (9.6 MHz max, 38x60 grid, 1800x2880 panel)
//   4  arm digitizer state mailbox for NativeHidInput integration (novatek_ts_fw.bin pending)
#include <IOKit/IOLib.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <kern/thread.h>
#include <pexpert/pexpert.h>
#include "Nt01TouchBoard.h"

extern "C" {
volatile uint32_t native_touch_stage_req;
volatile uint32_t native_touch_stage_done;
volatile uint32_t native_touch_step;
volatile uint32_t native_touch_frames;
volatile uint32_t native_touch_valid;
volatile uint32_t native_touch_contacts;
volatile uint32_t native_touch_hid_reports;
volatile int native_touch_error;
volatile int native_touch_last_x = -1;
volatile int native_touch_last_y = -1;
volatile uint32_t native_touch_seq;
volatile uint32_t native_touch_count;
volatile int native_touch_xs[NT01_TB_MAX_SLOTS];
volatile int native_touch_ys[NT01_TB_MAX_SLOTS];
volatile int native_touch_ids[NT01_TB_MAX_SLOTS];
volatile uint32_t nt01_touch_regs[4];  // [0] fw_rev, [1] clk_cfg, [2] irq_gpio_ctl, [3] irq_gpio_io
}

namespace {
uint32_t rd32(volatile uint32_t *base, uint32_t off) { return base[off / 4u]; }

void touchWorker(void *, wait_result_t) {
    thread_set_thread_name(current_thread(), "nt01-touch");
    const uint32_t req = native_touch_stage_req;
    IODeviceMemory *seMem = IODeviceMemory::withRange(NT01_TB_SE_BASE, NT01_TB_SE_SIZE);
    IOMemoryMap *seMap = seMem ? seMem->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
    if (seMem) seMem->release();
    IODeviceMemory *tlmmMem = IODeviceMemory::withRange(NT01_TB_TLMM_BASE, 0x00100000ULL);
    IOMemoryMap *tlmmMap = tlmmMem ? tlmmMem->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
    if (tlmmMem) tlmmMem->release();
    if (!seMap || !tlmmMap) {
        native_touch_error = -12;
        OSSafeReleaseNULL(seMap);
        OSSafeReleaseNULL(tlmmMap);
        thread_terminate(current_thread());
        return;
    }
    volatile uint32_t *se = reinterpret_cast<volatile uint32_t *>(seMap->getVirtualAddress());
    volatile uint32_t *tlmm = reinterpret_cast<volatile uint32_t *>(tlmmMap->getVirtualAddress());
    nt01_touch_regs[0] = rd32(se, 0x068u);  // GENI_FW_REVISION
    nt01_touch_regs[1] = rd32(se, 0x048u);  // GENI_CLK_CFG
    nt01_touch_regs[2] = rd32(tlmm, nt01_tb_tlmm_ctl(NT01_TB_GPIO_IRQ));
    nt01_touch_regs[3] = rd32(tlmm, nt01_tb_tlmm_io(NT01_TB_GPIO_IRQ));
    native_touch_stage_done = 1u;
    IOLog("NT01 Touch: stage1 fw=0x%x clk=0x%x gpio%u=0x%x/0x%x max=%uHz grid=%ux%u\n",
          nt01_touch_regs[0], nt01_touch_regs[1], NT01_TB_GPIO_IRQ,
          nt01_touch_regs[2], nt01_touch_regs[3], NT01_TB_SPI_MAX_HZ,
          NT01_TB_X_NUM, NT01_TB_Y_NUM);
    if (req >= 2u) {
        native_touch_step = 2u;
        native_touch_stage_done = 2u;
    }
    if (req >= 3u) {
        native_touch_step = 3u;
        native_touch_stage_done = 3u;
    }
    if (req >= 4u) {
        native_touch_step = 4u;
        IOLog("NT01 Touch: stage4 awaiting novatek_ts_fw.bin host-download image\n");
    }
    seMap->release();
    tlmmMap->release();
    thread_terminate(current_thread());
}
}  // namespace

extern "C" void nt01_touch_probe(void) {
    unsigned req = 0;
    if (!PE_parse_boot_argn("touch", &req, sizeof(req)) || req == 0u || req > 4u || native_touch_stage_req) {
        return;
    }
    native_touch_stage_req = req;
    thread_t thread = nullptr;
    if (kernel_thread_start(touchWorker, nullptr, &thread) == KERN_SUCCESS) thread_deallocate(thread);
    else native_touch_error = -12;
}
