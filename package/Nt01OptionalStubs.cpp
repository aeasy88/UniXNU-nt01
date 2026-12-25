// SPDX-License-Identifier: BSD-2-Clause-Patent
// Weak default stubs for optional Stage-3 XNU/ArmCpu/NativeLegacyDisplay hooks.
// On arm64e, PAC-authenticated pointers to undefined weak_import symbols cannot remain
// unresolved at static kernel link time. Real Adreno/DPU/UFS/DiagExport drivers override
// these definitions automatically once linked in Stage 3.
#include <IOKit/IOMemoryDescriptor.h>
#include <mach/boolean.h>
#include <stdint.h>
#include <sys/types.h>

extern "C" {

// XNU core optional hooks (kern_exit.o, mac_vfs.o, vfs_syscalls.o)
__attribute__((weak)) volatile int native_gpu_addon_stage = 0;
__attribute__((weak)) volatile int native_owner_root_accepted = 0;
__attribute__((weak)) volatile dev_t native_owner_root_mount_device = static_cast<dev_t>(-1);
__attribute__((weak)) void native_exit_trace(int pid, const char *name, int status) {
    (void)pid;
    (void)name;
    (void)status;
}

// ArmCpu idle/sleep/render telemetry hooks
__attribute__((weak)) volatile uint32_t native_external_display_active = 0u;
__attribute__((weak)) volatile uint32_t sheng_system_sleeping = 0u;
__attribute__((weak)) bool sheng_sched_has_active_gpu_render(void) {
    return false;
}

// NativeLegacyDisplay optional GPU/DPU/UBWC/trace/standby hooks
__attribute__((weak)) bool native_adreno_surface_fence(uint64_t first_pa, uint64_t mid_pa,
                                                       uint64_t last_pa, void *info) {
    (void)first_pa;
    (void)mid_pa;
    (void)last_pa;
    (void)info;
    return false;
}

__attribute__((weak)) int native_gpu_trace_enabled(void) {
    return 0;
}

__attribute__((weak)) void native_gpu_trace_record(uint32_t event, uint32_t pid,
                                                   const uint64_t *values, uint32_t count) {
    (void)event;
    (void)pid;
    (void)values;
    (void)count;
}

__attribute__((weak)) volatile uint32_t native_ufs_dpu_state = 0u;

__attribute__((weak)) uint32_t native_ufs_dpu_map(unsigned slot, const uint64_t *pages,
                                                  unsigned count) {
    (void)slot;
    (void)pages;
    (void)count;
    return 0u;
}

__attribute__((weak)) bool native_dpu_ubwc_ready(void) {
    return false;
}

__attribute__((weak)) void native_dpu_set_scanout_slot(unsigned slot, uint64_t physical) {
    (void)slot;
    (void)physical;
}

__attribute__((weak)) bool native_dpu_query_ubwc_surface(uint64_t anchor_pa,
                                                         uint32_t *out_total_bytes,
                                                         uint32_t *out_pixel_offset,
                                                         uint32_t *out_pixel_pitch,
                                                         uint32_t *out_flag_pitch) {
    (void)anchor_pa;
    if (out_total_bytes) *out_total_bytes = 0u;
    if (out_pixel_offset) *out_pixel_offset = 0u;
    if (out_pixel_pitch) *out_pixel_pitch = 0u;
    if (out_flag_pitch) *out_flag_pitch = 0u;
    return false;
}

__attribute__((weak)) bool native_dpu_retain_ubwc_companion(uint64_t anchor_pa,
                                                            IOMemoryDescriptor **out_comp,
                                                            uint32_t *out_total_bytes,
                                                            uint32_t *out_pixel_offset,
                                                            uint32_t *out_pixel_pitch,
                                                            uint32_t *out_flag_pitch) {
    (void)anchor_pa;
    if (out_comp) *out_comp = nullptr;
    if (out_total_bytes) *out_total_bytes = 0u;
    if (out_pixel_offset) *out_pixel_offset = 0u;
    if (out_pixel_pitch) *out_pixel_pitch = 0u;
    if (out_flag_pitch) *out_flag_pitch = 0u;
    return false;
}

__attribute__((weak)) bool native_dpu_ubwc_companion_matches(uint64_t anchor_pa,
                                                             const IOMemoryDescriptor *comp_desc,
                                                             bool cur_active) {
    (void)anchor_pa;
    (void)comp_desc;
    return !cur_active;
}

__attribute__((weak)) void sheng_display_standby_notify(bool off) {
    (void)off;
}

__attribute__((weak)) bool sheng_display_standby_wait_awake(void) {
    return true;
}

__attribute__((weak)) int sheng_dpu_vblank_register(void (*cb)(void *), void *ctx) {
    (void)cb;
    (void)ctx;
    return -1;
}

__attribute__((weak)) void sheng_dpu_vblank_arm(bool enable) {
    (void)enable;
}

__attribute__((weak)) uint64_t sheng_dpu_vblank_last_abs(void) {
    return 0ULL;
}

__attribute__((weak)) void sheng_gpu_note_display_wait(void) {}

// ArmCpu platform sleep hook (normally defined in osfmk/arm64/cpu.c board patch)
__attribute__((weak)) void (*arm64_platform_sleep_hook)(boolean_t boot_cpu) = nullptr;

// NativeLegacyDisplay Adreno fence/watch/wake hooks (overridden by Stage-3 GPU backend)
__attribute__((weak)) void native_adreno_arm_display_watch(uint32_t r0Target, uint32_t r1Target,
                                                           uint32_t globalTarget,
                                                           bool useSurface) {
    (void)r0Target;
    (void)r1Target;
    (void)globalTarget;
    (void)useSurface;
}

__attribute__((weak)) bool native_adreno_both_rings_fences(uint32_t *r0_sub, uint32_t *r0_hw,
                                                           uint32_t *r1_sub, uint32_t *r1_hw) {
    if (r0_sub) *r0_sub = 0u;
    if (r0_hw) *r0_hw = 0u;
    if (r1_sub) *r1_sub = 0u;
    if (r1_hw) *r1_hw = 0u;
    return false;
}

__attribute__((weak)) void native_adreno_disarm_display_watch(void) {}

__attribute__((weak)) bool native_adreno_fences(uint32_t *submitted, uint32_t *retired) {
    if (submitted) *submitted = 0u;
    if (retired) *retired = 0u;
    return false;
}

__attribute__((weak)) bool native_adreno_fences_detail(uint32_t *submitted, uint32_t *retired,
                                                       uint32_t *detail) {
    if (submitted) *submitted = 0u;
    if (retired) *retired = 0u;
    (void)detail;
    return false;
}

__attribute__((weak)) void native_adreno_register_display_wake(void (*cb)(void *ctx), void *ctx) {
    (void)cb;
    (void)ctx;
}

__attribute__((weak)) bool native_adreno_ring_done_lockfree(uint32_t ring_done[2],
                                                            uint32_t *recovery_epoch) {
    if (ring_done) {
        ring_done[0] = 0u;
        ring_done[1] = 0u;
    }
    if (recovery_epoch) *recovery_epoch = 0u;
    return false;
}

__attribute__((weak)) void native_adreno_scanout_released(void) {}

}  // extern "C"
