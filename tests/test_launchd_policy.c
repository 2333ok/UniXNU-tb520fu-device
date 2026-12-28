// SPDX-License-Identifier: MIT
// Run the production boot hook against Linux files in a private test directory.
#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

typedef int proc_t;
typedef uintptr_t user_addr_t;
typedef ssize_t user_ssize_t;
struct open_args { user_addr_t path; int flags, mode; };
struct close_args { int fd; };
struct mkdir_args { user_addr_t path; int mode; };
struct write_args { int fd; user_addr_t cbuf; size_t nbyte; };
struct fchown_args { int fd, uid, gid; };
struct fchmod_args { int fd, mode; };
struct fsync_args { int fd; };
struct fstat64_args { int fd; user_addr_t ub; };
struct renameatx_np_args { int fromfd, tofd; user_addr_t from, to; int flags; };
struct unlink_args { user_addr_t path; };

#define DB "disabled.plist"
#define MARK "disabled.migrated"
#define TEMP ".tb520fu-disabled.seed"
#define DIR_PATH "/private/var/db/com.apple.xpc.launchd"
static const char *jobs;
static int notifications, calls, writes, directory_missing;
static enum { NORMAL, SHORT_WRITE, SYNC_FAIL, BAD_SIZE, RACE, RENAME_FAIL } fault;
// Binary plist with com.openssh.sshd disabled and other enabled.
static const unsigned char binary[] = {
    0x62, 0x70, 0x6c, 0x69, 0x73, 0x74, 0x30, 0x30, 0xd2, 0x01, 0x02, 0x03,
    0x04, 0x5f, 0x10, 0x10, 0x63, 0x6f, 0x6d, 0x2e, 0x6f, 0x70, 0x65, 0x6e,
    0x73, 0x73, 0x68, 0x2e, 0x73, 0x73, 0x68, 0x64, 0x55, 0x6f, 0x74, 0x68,
    0x65, 0x72, 0x09, 0x08, 0x08, 0x0d, 0x20, 0x26, 0x27, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x05, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x28,
};
static const char xml[] = "<plist><dict><key>com.openssh.sshd</key><false/>"
                          "<key>other</key><true/></dict></plist>";

static void put(const char *name, const void *data, size_t n)
{
    int fd = open(name, O_CREAT | O_EXCL | O_WRONLY, 0600);
    assert(fd >= 0 && write(fd, data, n) == (ssize_t)n && close(fd) == 0);
}

static void check(const char *name, const void *data, size_t n)
{
    char buf[4096];
    int fd = open(name, O_RDONLY);
    assert(fd >= 0 && read(fd, buf, sizeof(buf)) == (ssize_t)n);
    assert(!memcmp(buf, data, n) && close(fd) == 0);
}

static const char *local_path(user_addr_t path)
{
    const char *s = (const char *)path;
    assert(!strncmp(s, DIR_PATH "/", sizeof(DIR_PATH)));
    s += sizeof(DIR_PATH);
    assert(!strcmp(s, DB) || !strcmp(s, TEMP) || !strcmp(s, MARK));
    return s;
}

static int host_open(struct open_args *a, int32_t *r)
{
    const char *name = local_path(a->path);
    if (directory_missing) return ENOENT;
    assert((a->flags & O_NOFOLLOW) && !(a->flags & O_TRUNC));
    if (!strcmp(name, DB)) {
        assert(!(a->flags & (O_CREAT | O_WRONLY | O_RDWR)));
    } else {
        assert((a->flags & O_CREAT) && (a->flags & O_EXCL));
    }
    *r = open(name, a->flags, a->mode);
    return *r < 0 ? errno : 0;
}

static int host_write(struct write_args *a, user_ssize_t *r)
{
    ++writes;
    *r = write(a->fd, (void *)a->cbuf, a->nbyte - (fault == SHORT_WRITE));
    return *r < 0 ? errno : 0;
}

static int host_stat(struct fstat64_args *a)
{
    struct stat64 *st = (void *)a->ub;
    if (fstat64(a->fd, st)) return errno;
    st->st_uid = st->st_gid = 0; // Simulate kernel ownership without privileges.
    if (fault == BAD_SIZE) ++st->st_size;
    return 0;
}

static int host_publish(struct renameatx_np_args *a)
{
    assert(a->flags == RENAME_NOREPLACE);
    if (fault == RACE) put(DB, binary, sizeof(binary));
    if (fault == RENAME_FAIL) return EIO;
    return renameat2(a->fromfd, local_path(a->from), a->tofd, local_path(a->to),
                     a->flags) ? errno : 0;
}

void tb710fu_cdc_notify_root_ready(void) { ++notifications; }
static void PE_parse_boot_arg_str(const char *key, char *out, size_t size)
{
    assert(!strcmp(key, "disable-jobs"));
    assert(strlcpy(out, jobs, size) < size);
}

#define TB520FU_LAUNCHD_HOST_TEST
#define RENAME_EXCL RENAME_NOREPLACE
#define copyout(s,d,n) (++calls, memcpy((void *)(d),s,n),0)
#define copyin(s,d,n) (memcpy(d,(void *)(s),n),0)
#define open(p,a,r) host_open(a,r)
#define sys_close(p,a,r) ((void)(p), close((a)->fd) ? errno : 0)
static int host_mkdir(struct mkdir_args *a)
{
    assert(!strcmp((char *)a->path, DIR_PATH) && a->mode == 0755);
    if (!directory_missing) return EEXIST;
    directory_missing = 0;
    return 0;
}
#define mkdir(p,a,r) host_mkdir(a)
#define write(p,a,r) host_write(a,r)
#define fchown(p,a,r) (assert(!(a)->uid && !(a)->gid),0)
#define fchmod(p,a,r) (fchmod((a)->fd,(a)->mode) ? errno : 0)
#define fsync(p,a,r) (fault == SYNC_FAIL ? EIO : (fsync((a)->fd) ? errno : 0))
#define sys_fstat64(p,a,r) host_stat(a)
#define renameatx_np(p,a,r) host_publish(a)
#define unlink(p,a,r) (unlink(local_path((a)->path)) ? errno : 0)
#include "../package/BootWatchdogPolicy.c"
#undef unlink

static void boot(const char *arg, int expected)
{
    _Alignas(struct stat64) char scratch[4096];
    jobs = arg;
    notifications = calls = writes = 0;
    assert(native_boot_watchdog_policy_apply(1, (uintptr_t)scratch) == expected);
    assert(tb520fu_watchdog_policy_status == expected && notifications == 1);
}

int main(void)
{
    char dir[4096];
    assert(getenv("TMPDIR"));
    assert(snprintf(dir, sizeof(dir), "%s/launchd.XXXXXX", getenv("TMPDIR")) < (int)sizeof(dir));
    assert(mkdtemp(dir) && chdir(dir) == 0);
    boot("", 0); assert(!calls);
    boot(",,,", 0); assert(!calls);

    // With a fresh Data volume, default boots must not create a launchd
    // override. An explicit seed may initialize a missing directory once.
    directory_missing = 1;
    boot("", 0);
    assert(directory_missing && !calls && !writes && access(DB, F_OK) && access(MARK, F_OK));
    boot("extra", 0);
    assert(!directory_missing && writes);
    char seed[1024];
    int len = snprintf(seed, sizeof(seed), "%s<key>extra</key><true/>%s", policy_head, policy_tail);
    assert(len > 0 && (size_t)len < sizeof(seed));
    check(DB, seed, len);
    check(MARK, "", 0);
    assert(!unlink(DB));

    // Model launchd saving Remote Login on, then off in a binary plist.
    // Neither the default hook nor explicit job seeding may undo that choice.
    put(DB, xml, sizeof(xml)-1);
    boot("", 0); assert(!calls && !writes);
    check(DB, xml, sizeof(xml)-1);
    assert(!unlink(DB));
    put(DB, binary, sizeof(binary));
    boot("", 0); assert(!calls && !writes);
    check(DB, binary, sizeof(binary));
    boot("extra", 0); assert(!writes);
    check(DB, binary, sizeof(binary));
    check(MARK, "", 0);
    assert(access(TEMP, F_OK) && !unlink(DB) && !unlink(MARK));
    boot("ok,bad&job", EINVAL); assert(!calls);
    char labels[256];
    memset(labels, 'a', 255);
    labels[255] = 0;
    boot(labels, EINVAL); assert(!calls);
    for (int i = 1; i < 255; i += 2) labels[i] = ',';
    boot(labels, ENOSPC); assert(!calls);
    put(DB, xml, sizeof(xml) - 1);
    boot("", 0); assert(!calls);
    boot("extra", 0);
    check(DB, xml, sizeof(xml) - 1);
    assert(access(MARK, F_OK) && !unlink(DB));
    assert(!symlink("missing", DB));
    boot("extra", ELOOP); assert(!unlink(DB));
    put(TEMP, binary, sizeof(binary));
    boot("extra", EEXIST);
    check(TEMP, binary, sizeof(binary)); assert(!unlink(TEMP));
    for (fault = SHORT_WRITE; fault <= RENAME_FAIL; ++fault) {
        if (fault == RACE) continue;
        boot("extra", fault == BAD_SIZE ? EINVAL : EIO);
        assert(access(DB, F_OK) && access(TEMP, F_OK) && access(MARK, F_OK));
    }
    fault = RACE;
    boot("extra", 0);
    fault = NORMAL;
    boot("", 0); assert(!calls);
    boot("other", 0);
    check(DB, binary, sizeof(binary));
    assert(access(MARK, F_OK) && access(TEMP, F_OK) && !unlink(DB));
    boot(",a.b,,x-y_z,", 0);
    char expected[1024];
    int n = snprintf(expected, sizeof(expected), "%s<key>a.b</key><true/>"
                     "<key>x-y_z</key><true/>%s", policy_head, policy_tail);
    boot("different", 0);
    check(DB, expected, n);
    check(MARK, "", 0);
    assert(!unlink(DB) && !unlink(MARK));
    put(MARK, binary, sizeof(binary));
    labels[60] = 0;
    boot(labels, 0); assert(writes > 1);
    check(MARK, binary, sizeof(binary));
    assert(!unlink(DB) && !unlink(MARK) && !chdir("/") && !rmdir(dir));
    puts("launchd policy PASS");
}
