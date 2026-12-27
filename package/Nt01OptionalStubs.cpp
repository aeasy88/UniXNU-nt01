// SPDX-License-Identifier: BSD-2-Clause-Patent
// Strong default stubs for optional Stage-3 XNU/ArmCpu/NativeLegacyDisplay hooks.
// On arm64e with -fixup_chains, bare __attribute__((weak)) definitions emit N_WEAK_DEF
// chained fixup imports that XnuPrelink rejects (imports_count must be 0). Remove the
// matching stub here when linking each real Stage-3 driver (Adreno/DPU/UFS/DiagExport).
#include <IOKit/IOMemoryDescriptor.h>
#include <mach/boolean.h>
#include <stdint.h>
#include <sys/types.h>

extern "C" {

// XNU core optional hooks (kern_exit.o, mac_vfs.o, vfs_syscalls.o)
// Note: native_owner_root_accepted and native_owner_root_mount_device are now
// defined by XNU bsd/kern/bsd_init.c under CONFIG_XNU_OWNER_ROOT_AUDIT=y, and
// native_gpu_addon_stage is defined by XNU bsd/kern/kern_exec.c (zzy-native-gpu-addon-mount.patch).
void native_exit_trace(int pid, const char *name, int status) {
    (void)pid;
    (void)name;
    (void)status;
}

// ArmCpu idle/sleep/render telemetry hooks
volatile uint32_t native_external_display_active = 0u;
volatile uint32_t sheng_system_sleeping = 0u;
bool sheng_sched_has_active_gpu_render(void) {
    return false;
}

// Optional scheduler hook called by Adreno740 NativeAdrenoPublish.cpp.
void sheng_sched_note_gpu_client_thread(void) {}

// NativeLegacyDisplay optional GPU/DPU/UBWC/trace/standby hooks
// (native_adreno_surface_fence is strongly defined by Adreno740 NativeAdrenoPublish.cpp.)
int native_gpu_trace_enabled(void) {
    return 0;
}

void native_gpu_trace_record(uint32_t event, uint32_t pid,
                                                   const uint64_t *values, uint32_t count) {
    (void)event;
    (void)pid;
    (void)values;
    (void)count;
}

// Note: native_ufs_dpu_state and native_ufs_dpu_map are strongly defined by
// ShengUfs/NativeUfs.cpp inside libNt01SourceStorage.a.

bool native_dpu_ubwc_ready(void) {
    return false;
}

void native_dpu_set_scanout_slot(unsigned slot, uint64_t physical) {
    (void)slot;
    (void)physical;
}

bool native_dpu_query_ubwc_surface(uint64_t anchor_pa,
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

bool native_dpu_retain_ubwc_companion(uint64_t anchor_pa,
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

bool native_dpu_ubwc_companion_matches(uint64_t anchor_pa,
                                                             const IOMemoryDescriptor *comp_desc,
                                                             bool cur_active) {
    (void)anchor_pa;
    (void)comp_desc;
    return !cur_active;
}

void sheng_display_standby_notify(bool off) {
    (void)off;
}

bool sheng_display_standby_wait_awake(void) {
    return true;
}

int sheng_dpu_vblank_register(void (*cb)(void *), void *ctx) {
    (void)cb;
    (void)ctx;
    return -1;
}

void sheng_dpu_vblank_arm(bool enable) {
    (void)enable;
}

uint64_t sheng_dpu_vblank_last_abs(void) {
    return 0ULL;
}

void sheng_gpu_note_display_wait(void) {}

// ArmCpu platform sleep hook (normally defined in osfmk/arm64/cpu.c board patch)
void (*arm64_platform_sleep_hook)(boolean_t boot_cpu) = nullptr;

// NativeLegacyDisplay Adreno watch/wake hooks not defined by Adreno740 NativeAdrenoPublish.cpp.
// (native_adreno_both_rings_fences, native_adreno_fences, native_adreno_fences_detail,
// native_adreno_ring_done_lockfree, and native_adreno_scanout_released live in NativeAdrenoPublish.cpp.)
void native_adreno_arm_display_watch(uint32_t r0Target, uint32_t r1Target,
                                     uint32_t globalTarget, bool useSurface) {
    (void)r0Target;
    (void)r1Target;
    (void)globalTarget;
    (void)useSurface;
}

void native_adreno_disarm_display_watch(void) {}

void native_adreno_register_display_wake(void (*cb)(void *ctx), void *ctx) {
    (void)cb;
    (void)ctx;
}

}  // extern "C"
