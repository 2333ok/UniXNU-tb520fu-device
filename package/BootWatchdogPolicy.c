// SPDX-License-Identifier: MIT
// Minimal launchd disabled.plist writer for TB520FU macOS 27.3 bring-up.
// Adapted from UniXNU/UniXNU-sheng@1108068537d5396edb2c63b2f8c6f5b97b0a4bbc
// and UniXNU-tb710fu/package/BootWatchdogPolicy.c.
// Seed-only behavior from limingerf@74fef553 and 2333ok@63ebb168.
// Patch 0016 guards watchdogd independently of launchd's persistent settings.
#ifndef TB520FU_LAUNCHD_HOST_TEST
#include <sys/stdio.h>
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/proc.h>
#include <sys/sysproto.h>
#include <sys/fcntl.h>
#include <sys/stat.h>
#include <pexpert/pexpert.h>
#endif

volatile int tb520fu_watchdog_policy_status = -1;
extern void tb710fu_cdc_notify_root_ready(void);

static const char policy_head[] =
    "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
    "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
    "<plist version=\"1.0\"><dict>";
static const char policy_tail[] = "</dict></plist>\n";

static int
append_job(char *out, size_t size, const char **cursor)
{
    const char *start = *cursor;
    while (*start == ',') {
        ++start;
    }
    if (!*start) {
        *cursor = start;
        return 0;
    }
    const char *end = start;
    while (*end && *end != ',') {
        const char c = *end;
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_')) {
            return EINVAL;
        }
        ++end;
    }
    const size_t len = (size_t)(end - start);
    if (len == 0 || len > 128) {
        return EINVAL;
    }
    char entry[160];
    if (snprintf(entry, sizeof(entry), "<key>%.*s</key><true/>", (int)len, start) >= (int)sizeof(entry)) {
        return EINVAL;
    }
    if (strlcat(out, entry, size) >= size) {
        return ENOSPC;
    }
    *cursor = *end ? end + 1 : end;
    return 0;
}

static int
mark_migrated(proc_t p, user_addr_t scratch)
{
    const char *marker = "/private/var/db/com.apple.xpc.launchd/disabled.migrated";
    int error = copyout(marker, scratch, strlen(marker) + 1);
    if (error) {
        return error;
    }
    struct open_args mark = {
        .path = scratch, .flags = O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, .mode = 0644,
    };
    int32_t result = 0;
    error = open(p, &mark, &result);
    if (error) {
        return error == EEXIST ? 0 : error;
    }
    struct close_args cl = { .fd = result };
    return sys_close(p, &cl, &result);
}

static int
seed_launchd_policy(proc_t p, user_addr_t scratch, const char *jobs)
{
    char policy[2048] = { 0 };
    strlcat(policy, policy_head, sizeof(policy));
    int error = 0;
    for (const char *c = jobs; *c;) {
        if ((error = append_job(policy, sizeof(policy), &c)) != 0) {
            return error;
        }
    }
    if (strlcat(policy, policy_tail, sizeof(policy)) >= sizeof(policy)) {
        return ENOSPC;
    }

    int32_t result = 0;
    const char *path = "/private/var/db/com.apple.xpc.launchd/disabled.plist";
    const char *tmp = "/private/var/db/com.apple.xpc.launchd/.tb520fu-disabled.seed";
    const char *directory = "/private/var/db/com.apple.xpc.launchd";
    if ((error = copyout(path, scratch + 0x100, strlen(path) + 1)) != 0) {
        return error;
    }
    struct open_args lookup = { .path = scratch + 0x100, .flags = O_RDONLY | O_NOFOLLOW | O_NONBLOCK };
    error = open(p, &lookup, &result);
    if (!error) {
        struct close_args cl = { .fd = result };
        return sys_close(p, &cl, &result);
    }
    if (error != ENOENT) {
        return error;
    }
    if ((error = copyout(directory, scratch, strlen(directory) + 1)) != 0) {
        return error;
    }
    struct mkdir_args md = { .path = scratch, .mode = 0755 };
    error = mkdir(p, &md, &result);
    if (error && error != EEXIST) {
        return error;
    }
    if ((error = copyout(tmp, scratch, strlen(tmp) + 1)) != 0) {
        return error;
    }
    struct open_args op = {
        .path = scratch,
        .flags = O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW,
        .mode = 0644,
    };
    if ((error = open(p, &op, &result)) != 0) {
        return error;
    }
    int fd = result;
    for (size_t sent = 0, policy_len = strlen(policy); sent < policy_len;) {
        size_t piece = policy_len - sent < 0x1f0 ? policy_len - sent : 0x1f0;
        if ((error = copyout(policy + sent, scratch + 0x200, piece)) != 0) {
            goto done;
        }
        struct write_args wr = { .fd = fd, .cbuf = scratch + 0x200, .nbyte = piece };
        user_ssize_t written = 0;
        if ((error = write(p, &wr, &written)) != 0) {
            goto done;
        }
        if (written != (user_ssize_t)piece) {
            error = EIO;
            goto done;
        }
        sent += piece;
    }
    struct fchown_args owner = { .fd = fd, .uid = 0, .gid = 0 };
    if ((error = fchown(p, &owner, &result)) != 0) {
        goto done;
    }
    struct fchmod_args mode = { .fd = fd, .mode = 0644 };
    if ((error = fchmod(p, &mode, &result)) != 0) {
        goto done;
    }
    struct fsync_args sync = { .fd = fd };
    if ((error = fsync(p, &sync, &result)) != 0) {
        goto done;
    }
    struct fstat64_args sa = { .fd = fd, .ub = scratch + 0x800 };
    struct stat64 st = { 0 };
    if ((error = sys_fstat64(p, &sa, &result)) != 0 ||
        (error = copyin(sa.ub, &st, sizeof(st))) != 0) {
        goto done;
    }
    if (st.st_uid != 0 || st.st_gid != 0 || !S_ISREG(st.st_mode) ||
        (st.st_mode & 0777) != 0644 || st.st_size != (off_t)strlen(policy)) {
        error = EINVAL;
    }
done:
    {
        struct close_args cl = { .fd = fd };
        int e = sys_close(p, &cl, &result);
        if (!error) {
            error = e;
        }
    }
    // Never replace a database created between lookup and publication.
    if (!error) {
        struct renameatx_np_args publish = {
            .fromfd = AT_FDCWD, .from = scratch,
            .tofd = AT_FDCWD, .to = scratch + 0x100, .flags = RENAME_EXCL,
        };
        error = renameatx_np(p, &publish, &result);
        if (!error) {
            return mark_migrated(p, scratch);
        }
        if (error == EEXIST) {
            error = 0;
        }
    }
    struct unlink_args cleanup = { .path = scratch };
    int cleanup_error = unlink(p, &cleanup, &result);
    return error ? error : cleanup_error;
}

int
native_boot_watchdog_policy_apply(proc_t p, user_addr_t scratch)
{
    char jobs[256] = { 0 };
    PE_parse_boot_arg_str("disable-jobs", jobs, sizeof(jobs));
    const char *labels = jobs;
    while (*labels == ',') {
        ++labels;
    }
    int error = *labels ? seed_launchd_policy(p, scratch, labels) : 0;
    tb520fu_watchdog_policy_status = error;
    printf("TB520FU boot-policy: launchd=%s status=%d\n", *labels ? "seed-if-missing" : "unchanged", error);
    tb710fu_cdc_notify_root_ready();
    return error;
}
