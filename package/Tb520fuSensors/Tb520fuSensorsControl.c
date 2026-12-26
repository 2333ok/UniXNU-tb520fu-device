// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <sys/param.h>
#include <sys/errno.h>
#include <sys/fcntl.h>
#include <sys/kauth.h>
#include <sys/proc.h>
#include <sys/sysctl.h>
#include <sys/systm.h>
#include <sys/uio.h>
#include <sys/vnode.h>
#include <IOKit/IOLib.h>
#include <libkern/libkern.h>

#include "Tb520fuSensors.h"

int tb520fu_sensors_vfs_read(const char *path, uint8_t **out_buf, uint64_t *out_size, uint64_t max_bytes)
{
    if (!path || !out_buf || !out_size || !max_bytes) return EINVAL;
    *out_buf = NULL;
    *out_size = 0;

    vnode_t root = vfs_rootvnode();
    if (!root) return EAGAIN;
    vnode_put(root);

    vnode_t vnode = NULLVP;
    vfs_context_t ctx = vfs_context_kernel();
    int error = vnode_open(path, FREAD, 0, 0, &vnode, ctx);
    if (error) return error;

    struct vnode_attr attr;
    VATTR_INIT(&attr);
    VATTR_WANTED(&attr, va_data_size);
    error = vnode_getattr(vnode, &attr, ctx);
    if (!error && (vnode_vtype(vnode) != VREG || !VATTR_IS_SUPPORTED(&attr, va_data_size) ||
                   attr.va_data_size < 32u || attr.va_data_size > max_bytes)) {
        error = EFTYPE;
    }

    uint8_t *buf = NULL;
    uint64_t sz = attr.va_data_size;
    if (!error) {
        buf = (uint8_t *)IOMallocData((vm_size_t)sz);
        if (!buf) error = ENOMEM;
    }
    if (!error) {
        int resid = (int)sz;
        error = vn_rdwr(UIO_READ, vnode, (caddr_t)buf, (int)sz, 0, UIO_SYSSPACE,
                        IO_NOAUTH, vfs_context_ucred(ctx), &resid, vfs_context_proc(ctx));
        if (!error && resid) error = EIO;
    }
    vnode_close(vnode, FREAD, ctx);
    if (error) {
        if (buf) IOFreeData(buf, (vm_size_t)sz);
        return error;
    }
    *out_buf = buf;
    *out_size = sz;
    return 0;
}

static int tb520fu_als_lux_sysctl SYSCTL_HANDLER_ARGS
{
    (void)oidp; (void)arg1; (void)arg2;
    int val = (int)tb520fu_als_get_mlux();
    return SYSCTL_OUT(req, &val, sizeof(val));
}

static int tb520fu_sensors_status_sysctl SYSCTL_HANDLER_ARGS
{
    (void)oidp; (void)arg1; (void)arg2;
    char buf[1024];
    size_t len = tb520fu_sensors_report(buf, sizeof(buf));
    if (len >= sizeof(buf)) len = sizeof(buf) - 1;
    buf[len] = '\0';
    return SYSCTL_OUT(req, buf, len + 1);
}

static int tb520fu_accel_sysctl SYSCTL_HANDLER_ARGS
{
    (void)oidp; (void)arg1; (void)arg2;
    int32_t v[3] = {0, 0, 0};
    char buf[64];
    int n = (tb520fu_accel_get_mms2(v) == 0)
        ? snprintf(buf, sizeof(buf), "%d,%d,%d", v[0], v[1], v[2])
        : snprintf(buf, sizeof(buf), "unavailable");
    if (n < 0) n = 0;
    if ((size_t)n >= sizeof(buf)) n = (int)sizeof(buf) - 1;
    return SYSCTL_OUT(req, buf, (size_t)n + 1);
}

static int tb520fu_gravity_sysctl SYSCTL_HANDLER_ARGS
{
    (void)oidp; (void)arg1; (void)arg2;
    int32_t v[3] = {0, 0, 0};
    char buf[64];
    int n = (tb520fu_gravity_get_mms2(v) == 0)
        ? snprintf(buf, sizeof(buf), "%d,%d,%d", v[0], v[1], v[2])
        : snprintf(buf, sizeof(buf), "unavailable");
    if (n < 0) n = 0;
    if ((size_t)n >= sizeof(buf)) n = (int)sizeof(buf) - 1;
    return SYSCTL_OUT(req, buf, (size_t)n + 1);
}

static int tb520fu_gyro_sysctl SYSCTL_HANDLER_ARGS
{
    (void)oidp; (void)arg1; (void)arg2;
    int32_t v[3] = {0, 0, 0};
    char buf[64];
    int n = (tb520fu_gyro_get_mrads(v) == 0)
        ? snprintf(buf, sizeof(buf), "%d,%d,%d", v[0], v[1], v[2])
        : snprintf(buf, sizeof(buf), "unavailable");
    if (n < 0) n = 0;
    if ((size_t)n >= sizeof(buf)) n = (int)sizeof(buf) - 1;
    return SYSCTL_OUT(req, buf, (size_t)n + 1);
}

static int tb520fu_orientation_sysctl SYSCTL_HANDLER_ARGS
{
    (void)oidp; (void)arg1; (void)arg2;
    int val = (int)tb520fu_orientation_get_deg();
    return SYSCTL_OUT(req, &val, sizeof(val));
}

static int tb520fu_hall_sysctl SYSCTL_HANDLER_ARGS
{
    (void)oidp; (void)arg1; (void)arg2;
    uint32_t mask = 0;
    int32_t ssc = tb520fu_hall_get_state(&mask);
    char buf[64];
    int n = snprintf(buf, sizeof(buf), "ssc=%d gpio177=%u gpio182=%u",
                     (int)ssc, (unsigned)(mask & 1u), (unsigned)((mask >> 1) & 1u));
    if (n < 0) n = 0;
    if ((size_t)n >= sizeof(buf)) n = (int)sizeof(buf) - 1;
    return SYSCTL_OUT(req, buf, (size_t)n + 1);
}

SYSCTL_PROC(_kern, OID_AUTO, tb520fu_als_lux,
    CTLTYPE_INT | CTLFLAG_RD | CTLFLAG_ANYBODY | CTLFLAG_LOCKED,
    NULL, 0, tb520fu_als_lux_sysctl, "I", "TB520FU ambient light in milli-lux (-1 if unavailable)");

SYSCTL_PROC(_kern, OID_AUTO, tb520fu_sensors_status,
    CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_ANYBODY | CTLFLAG_LOCKED,
    NULL, 0, tb520fu_sensors_status_sysctl, "A", "TB520FU ADSP Sensor PD, ALS, IMU & Hall diagnostic status");

SYSCTL_PROC(_kern, OID_AUTO, tb520fu_accel,
    CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_ANYBODY | CTLFLAG_LOCKED,
    NULL, 0, tb520fu_accel_sysctl, "A", "TB520FU 3-axis accelerometer (x,y,z in milli-m/s^2)");

SYSCTL_PROC(_kern, OID_AUTO, tb520fu_gravity,
    CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_ANYBODY | CTLFLAG_LOCKED,
    NULL, 0, tb520fu_gravity_sysctl, "A", "TB520FU 3-axis gravity vector (x,y,z in milli-m/s^2)");

SYSCTL_PROC(_kern, OID_AUTO, tb520fu_gyro,
    CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_ANYBODY | CTLFLAG_LOCKED,
    NULL, 0, tb520fu_gyro_sysctl, "A", "TB520FU 3-axis gyroscope (x,y,z in milli-rad/s)");

SYSCTL_PROC(_kern, OID_AUTO, tb520fu_orientation,
    CTLTYPE_INT | CTLFLAG_RD | CTLFLAG_ANYBODY | CTLFLAG_LOCKED,
    NULL, 0, tb520fu_orientation_sysctl, "I", "TB520FU orientation in degrees (0/90/180/270, -1 unavailable)");

SYSCTL_PROC(_kern, OID_AUTO, tb520fu_hall,
    CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_ANYBODY | CTLFLAG_LOCKED,
    NULL, 0, tb520fu_hall_sysctl, "A", "TB520FU Hall sensor (ADSP SSC BU52053NVX + hall_detect GPIO 177/182)");
