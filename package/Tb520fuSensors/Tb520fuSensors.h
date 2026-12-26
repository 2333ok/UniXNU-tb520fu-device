// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Starts TB520FU (lapis) ADSP Sensor PD (FastRPC + QRTR/QMI 400: ALS, accel,
// gravity, gyro, SSC hall) and read-only TLMM hall_detect@0 GPIO 177/182 monitor.
// Must be called in Macos27Services BEFORE lapis_adsp_run() and BEFORE
// kern_exec releases NGPUADD2.
void    tb520fu_sensors_start(void);

// Returns latest ambient light in milli-lux, or -1 if unavailable.
int32_t tb520fu_als_get_mlux(void);

// Returns 0 and writes latest 3-axis accelerometer / gravity vector in milli-m/s^2, or -1.
int     tb520fu_accel_get_mms2(int32_t out[3]);
int     tb520fu_gravity_get_mms2(int32_t out[3]);

// Returns 0 and writes latest 3-axis gyroscope in milli-rad/s, or -1.
int     tb520fu_gyro_get_mrads(int32_t out[3]);

// Returns tablet orientation in degrees (0, 90, 180, 270), or -1 if unavailable.
int32_t tb520fu_orientation_get_deg(void);

// Returns latest SSC Hall sensor state (-1 unavailable, 0 near/open, 1 far/closed raw int),
// and populates optional read-only TLMM hall_detect@0 GPIO 177/182 bitmask (bit0=g177, bit1=g182).
int32_t tb520fu_hall_get_state(uint32_t *gpio_mask_out);

// Diagnostic status report for sysctl kern.tb520fu_sensors_status.
size_t  tb520fu_sensors_report(char *dst, size_t cap);

// BSD VFS helper to load fallback sensors.pack from Data volume when not in NGPUADD2.
int     tb520fu_sensors_vfs_read(const char *path, uint8_t **out_buf, uint64_t *out_size, uint64_t max_bytes);

#ifdef __cplusplus
}
#endif
