/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Weak defaults for optional ArmCpu static-kernel hooks when their board
 * providers (display blanking, GPU render activity, platform sleep) are not
 * yet linked. Any strong definition from a real subsystem overrides these.
 * Reference: UniXNU drivers/ArmCpu/ArmCpu.cpp & UniXNU-tb710fu.
 */
#include <stdbool.h>
#include <stdint.h>

__attribute__((weak, visibility("hidden"))) void (*arm64_platform_sleep_hook)(int boot_cpu) = 0;
__attribute__((weak, visibility("hidden"))) int (*arm64_platform_idle_enter_hook)(
    void *cpu_id, int no_local_timer, int (*migrate_local_timers)(void)) = 0;
__attribute__((weak, visibility("hidden"))) void (*arm64_platform_idle_resume_hook)(void *cpu_id) = 0;
__attribute__((weak, visibility("hidden"))) volatile uint32_t native_legacy_panel_off = 0;
__attribute__((weak, visibility("hidden"))) volatile uint32_t native_external_display_active = 0;
__attribute__((weak, visibility("hidden"))) volatile uint32_t sheng_system_sleeping = 0;
__attribute__((weak, visibility("hidden"))) bool sheng_sched_has_active_gpu_render(void) { return false; }
