#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/file.h>
#include <sys/inotify.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>

/* ---- 1. Linux inotify watcher for zero-polling UI shell.fd / theme reload ---- */

int32_t evo_sys_inotify_open(void) {
    int fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    return fd < 0 ? -1 : (int32_t)fd;
}

int32_t evo_sys_inotify_add_dir(int32_t fd, const uint8_t *path, uint64_t len) {
    if (fd < 0 || !path || len == 0 || len >= 4096) {
        return -1;
    }
    char buf[4096];
    memcpy(buf, path, (size_t)len);
    buf[len] = '\0';
    uint32_t mask = IN_CLOSE_WRITE | IN_MOVED_TO | IN_CREATE | IN_DELETE | IN_MOVED_FROM;
    int wd = inotify_add_watch(fd, buf, mask);
    return wd < 0 ? -1 : (int32_t)wd;
}

int32_t evo_sys_inotify_rm_watch(int32_t fd, int32_t wd) {
    if (fd < 0 || wd < 0) return -1;
    return inotify_rm_watch(fd, wd) == 0 ? 0 : -1;
}

int32_t evo_sys_inotify_drain(int32_t fd) {
    if (fd < 0) return -1;
    alignas(struct inotify_event) uint8_t buf[4096];
    int32_t events = 0;
    for (;;) {
        ssize_t n = read(fd, buf, sizeof(buf));
        if (n < 0) {
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            return -1;
        }
        if (n == 0) break;
        ssize_t off = 0;
        while (off + (ssize_t)sizeof(struct inotify_event) <= n) {
            const struct inotify_event *ev = (const struct inotify_event *)(buf + off);
            events++;
            off += (ssize_t)sizeof(struct inotify_event) + (ssize_t)ev->len;
        }
    }
    return events;
}

void evo_sys_inotify_close(int32_t fd) {
    if (fd >= 0) {
        (void)close(fd);
    }
}

/* ---- 2. Linux eventfd for background-worker -> daemon/UI wakeup ---- */

int32_t evo_sys_eventfd_open(void) {
    int fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    return fd < 0 ? -1 : (int32_t)fd;
}

int32_t evo_sys_eventfd_signal(int32_t fd) {
    if (fd < 0) return -1;
    uint64_t one = 1;
    for (;;) {
        ssize_t n = write(fd, &one, sizeof(one));
        if (n == (ssize_t)sizeof(one)) return 0;
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return 0;
        return -1;
    }
}

uint64_t evo_sys_eventfd_drain(int32_t fd) {
    if (fd < 0) return 0;
    uint64_t val = 0;
    for (;;) {
        ssize_t n = read(fd, &val, sizeof(val));
        if (n == (ssize_t)sizeof(val)) return val;
        if (n < 0 && errno == EINTR) continue;
        return 0;
    }
}

void evo_sys_eventfd_close(int32_t fd) {
    if (fd >= 0) {
        (void)close(fd);
    }
}

/* ---- 3. statvfs (with f_fsid) & stat(2) UID for zero-fork telemetry ---- */

int32_t evo_sys_statvfs(
    const uint8_t *path,
    uint64_t len,
    uint64_t *out,
    uint64_t out_len
) {
    if (!path || len == 0 || len >= 4096 || !out || out_len < 4) {
        return -EINVAL;
    }
    char buf[4096];
    memcpy(buf, path, (size_t)len);
    buf[len] = '\0';
    struct statvfs st;
    if (statvfs(buf, &st) != 0) {
        return -errno;
    }
    uint64_t frsize = (uint64_t)(st.f_frsize > 0 ? st.f_frsize : st.f_bsize);
    uint64_t total = (uint64_t)st.f_blocks * frsize;
    uint64_t free_all = (uint64_t)st.f_bfree * frsize;
    uint64_t avail = (uint64_t)st.f_bavail * frsize;
    uint64_t used = total >= free_all ? (total - free_all) : 0;
    out[0] = total;
    out[1] = used;
    out[2] = avail;
    out[3] = (uint64_t)st.f_fsid;
    return 0;
}

int64_t evo_sys_stat_uid(const uint8_t *path, uint64_t len) {
    if (!path || len == 0 || len >= 4096) {
        return -1;
    }
    char buf[4096];
    memcpy(buf, path, (size_t)len);
    buf[len] = '\0';
    struct stat st;
    if (stat(buf, &st) != 0) {
        return -1;
    }
    return (int64_t)st.st_uid;
}

/* ---- 4. Local process priority & system info ---- */

int32_t evo_sys_setpriority(int32_t pid, int32_t prio) {
    if (pid <= 1) return -EPERM;
    if (prio < -20 || prio > 19) return -EINVAL;
    if (setpriority(PRIO_PROCESS, (id_t)pid, prio) != 0) {
        return -errno;
    }
    return 0;
}

int64_t evo_sys_clk_tck(void) {
    long v = sysconf(_SC_CLK_TCK);
    return v > 0 ? (int64_t)v : 100;
}

int64_t evo_sys_page_size(void) {
    long v = sysconf(_SC_PAGESIZE);
    return v > 0 ? (int64_t)v : 4096;
}

int32_t evo_sys_arch(uint8_t *out, uint64_t out_len) {
    if (!out || out_len == 0) {
        return -EINVAL;
    }
    struct utsname u;
    if (uname(&u) != 0) {
        return -errno;
    }
    size_t n = strnlen(u.machine, sizeof(u.machine));
    if (n > (size_t)out_len) {
        n = (size_t)out_len;
    }
    memcpy(out, u.machine, n);
    return (int32_t)n;
}

/* ---- 5. Private runtime dir & Unix socket parent 0700 guard ---- */

static int evo_is_shared_tmp(const char *p) {
    return strcmp(p, "/tmp") == 0 || strcmp(p, "/tmp/") == 0
        || strcmp(p, "/var/tmp") == 0 || strcmp(p, "/var/tmp/") == 0;
}

int32_t evo_sys_ensure_private_dir(const uint8_t *path, uint64_t len) {
    if (!path || len == 0 || len >= 4096) {
        return -EINVAL;
    }
    char buf[4096];
    memcpy(buf, path, (size_t)len);
    buf[len] = '\0';
    if (evo_is_shared_tmp(buf)) {
        return -EPERM;
    }
    if (mkdir(buf, 0700) != 0 && errno != EEXIST) {
        return -errno;
    }
    struct stat st;
    if (lstat(buf, &st) != 0) {
        return -errno;
    }
    if (!S_ISDIR(st.st_mode)) {
        return -ENOTDIR;
    }
    if (st.st_uid != geteuid()) {
        return -EPERM;
    }
    if ((st.st_mode & 0077) != 0) {
        if (chmod(buf, 0700) != 0) {
            return -errno;
        }
        if (lstat(buf, &st) != 0) {
            return -errno;
        }
        if (!S_ISDIR(st.st_mode) || st.st_uid != geteuid() || (st.st_mode & 0077) != 0) {
            return -EPERM;
        }
    }
    return 0;
}

int32_t evo_sys_prepare_unix_socket(const uint8_t *path, uint64_t len) {
    if (!path || len == 0 || len >= 108) {
        return -EINVAL;
    }
    char buf[108];
    memcpy(buf, path, (size_t)len);
    buf[len] = '\0';

    /* Verify parent directory is user-owned 0700 (including relative paths without '/') */
    char parent[108];
    const char *slash = strrchr(buf, '/');
    if (slash) {
        size_t plen = (size_t)(slash - buf);
        if (plen == 0) {
            parent[0] = '/';
            parent[1] = '\0';
        } else {
            memcpy(parent, buf, plen);
            parent[plen] = '\0';
        }
    } else {
        parent[0] = '.';
        parent[1] = '\0';
    }
    if (evo_is_shared_tmp(parent)) {
        return -EPERM;
    }
    struct stat pst;
    if (lstat(parent, &pst) != 0) {
        return -errno;
    }
    if (!S_ISDIR(pst.st_mode) || pst.st_uid != geteuid() || (pst.st_mode & 0077) != 0) {
        return -EPERM;
    }

    struct stat st;
    if (lstat(buf, &st) == 0) {
        if (!S_ISSOCK(st.st_mode) || st.st_uid != geteuid()) {
            return -EPERM;
        }
        if (unlink(buf) != 0) {
            return -errno;
        }
    } else if (errno != ENOENT) {
        return -errno;
    }
    return 0;
}

/* ---- 6. Wayland wl_output registry index lookup by output name (e.g. "HDMI-A-1") ---- */

typedef struct {
    struct wl_output *out;
    uint32_t reg_index;
    char name[128];
} EvoWlOutput;

typedef struct {
    EvoWlOutput items[16];
    uint32_t count;
} EvoWlList;

static void evo_wl_out_geom(void *d, struct wl_output *o, int32_t x, int32_t y,
    int32_t pw, int32_t ph, int32_t sub, const char *make, const char *model, int32_t tr) {
    (void)d; (void)o; (void)x; (void)y; (void)pw; (void)ph; (void)sub; (void)make; (void)model; (void)tr;
}
static void evo_wl_out_mode(void *d, struct wl_output *o, uint32_t flags, int32_t w, int32_t h, int32_t r) {
    (void)d; (void)o; (void)flags; (void)w; (void)h; (void)r;
}
static void evo_wl_out_done(void *d, struct wl_output *o) { (void)d; (void)o; }
static void evo_wl_out_scale(void *d, struct wl_output *o, int32_t factor) { (void)d; (void)o; (void)factor; }
static void evo_wl_out_desc(void *d, struct wl_output *o, const char *desc) { (void)d; (void)o; (void)desc; }
static void evo_wl_out_name(void *d, struct wl_output *o, const char *name) {
    (void)o;
    EvoWlOutput *item = (EvoWlOutput *)d;
    if (item && name) {
        size_t n = strlen(name);
        if (n >= sizeof(item->name)) n = sizeof(item->name) - 1;
        memcpy(item->name, name, n);
        item->name[n] = '\0';
    }
}

static const struct wl_output_listener evo_wl_out_listener = {
    .geometry = evo_wl_out_geom,
    .mode = evo_wl_out_mode,
    .done = evo_wl_out_done,
    .scale = evo_wl_out_scale,
    .name = evo_wl_out_name,
    .description = evo_wl_out_desc,
};

static void evo_wl_reg_global(void *d, struct wl_registry *reg, uint32_t name, const char *iface, uint32_t ver) {
    EvoWlList *list = (EvoWlList *)d;
    if (!list || strcmp(iface, wl_output_interface.name) != 0) return;
    if (list->count >= 16) return;
    uint32_t idx = list->count++;
    EvoWlOutput *slot = &list->items[idx];
    slot->reg_index = idx;
    slot->name[0] = '\0';
    uint32_t bind_ver = ver >= 4 ? 4 : ver;
    slot->out = (struct wl_output *)wl_registry_bind(reg, name, &wl_output_interface, bind_ver);
    if (slot->out) {
        wl_output_add_listener(slot->out, &evo_wl_out_listener, slot);
    }
}

static void evo_wl_reg_remove(void *d, struct wl_registry *reg, uint32_t name) {
    (void)d; (void)reg; (void)name;
}

static const struct wl_registry_listener evo_wl_reg_listener = {
    .global = evo_wl_reg_global,
    .global_remove = evo_wl_reg_remove,
};

int32_t evo_sys_wl_output_index(const uint8_t *want, uint64_t want_len) {
    if (!want || want_len == 0 || want_len >= 128) return -1;
    char target[128];
    memcpy(target, want, (size_t)want_len);
    target[want_len] = '\0';

    struct wl_display *dpy = wl_display_connect(NULL);
    if (!dpy) return -1;

    EvoWlList list;
    memset(&list, 0, sizeof(list));
    struct wl_registry *reg = wl_display_get_registry(dpy);
    if (!reg) {
        wl_display_disconnect(dpy);
        return -1;
    }
    wl_registry_add_listener(reg, &evo_wl_reg_listener, &list);
    wl_display_roundtrip(dpy);
    wl_display_roundtrip(dpy);

    int32_t found = -1;
    for (uint32_t i = 0; i < list.count; i++) {
        if (strcmp(list.items[i].name, target) == 0) {
            found = (int32_t)list.items[i].reg_index;
        }
        if (list.items[i].out) {
            wl_output_destroy(list.items[i].out);
        }
    }
    wl_registry_destroy(reg);
    wl_display_disconnect(dpy);
    return found;
}

/* ---- 7. POSIX flock, localtime, stat, symlink, hardlink, chmod, inplace write ---- */

int32_t evo_sys_flock_open(const uint8_t *path, uint64_t len, int32_t nonblock) {
    if (!path || len == 0 || len >= 4096) return -1;
    char buf[4096];
    memcpy(buf, path, (size_t)len);
    buf[len] = '\0';
    int fd = open(buf, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0) return -errno;
    int op = LOCK_EX | (nonblock ? LOCK_NB : 0);
    while (flock(fd, op) != 0) {
        if (errno == EINTR) continue;
        int e = errno;
        close(fd);
        return -e;
    }
    return fd;
}

void evo_sys_flock_close(int32_t fd) {
    if (fd >= 0) {
        (void)flock(fd, LOCK_UN);
        (void)close(fd);
    }
}

int32_t evo_sys_localtime_parts(int64_t epoch_sec, int64_t *out, uint64_t out_len) {
    if (!out || out_len < 9) return -EINVAL;
    time_t t = (time_t)epoch_sec;
    struct tm lt;
    if (!localtime_r(&t, &lt)) return -EINVAL;
    out[0] = (int64_t)lt.tm_year + 1900;
    out[1] = (int64_t)lt.tm_mon + 1;
    out[2] = (int64_t)lt.tm_mday;
    out[3] = (int64_t)lt.tm_hour;
    out[4] = (int64_t)lt.tm_min;
    out[5] = (int64_t)lt.tm_sec;
    out[6] = (int64_t)lt.tm_yday;
    out[7] = (int64_t)lt.tm_wday;
    out[8] = (int64_t)lt.tm_gmtoff;
    return 0;
}

int64_t evo_sys_mktime_local(int64_t y, int64_t m, int64_t d, int64_t h, int64_t min, int64_t s) {
    struct tm lt;
    memset(&lt, 0, sizeof(lt));
    lt.tm_year = (int)(y - 1900);
    lt.tm_mon = (int)(m - 1);
    lt.tm_mday = (int)d;
    lt.tm_hour = (int)h;
    lt.tm_min = (int)min;
    lt.tm_sec = (int)s;
    lt.tm_isdst = -1;
    time_t t = mktime(&lt);
    return (int64_t)t;
}

int32_t evo_sys_stat_meta(const uint8_t *path, uint64_t len, int32_t follow, int64_t *out, uint64_t out_len) {
    if (!path || len == 0 || len >= 4096 || !out || out_len < 5) return -EINVAL;
    char buf[4096];
    memcpy(buf, path, (size_t)len);
    buf[len] = '\0';
    struct stat st;
    int rc = follow ? stat(buf, &st) : lstat(buf, &st);
    if (rc != 0) return -errno;
    out[0] = (int64_t)st.st_mode;
    out[1] = (int64_t)st.st_uid;
    out[2] = (int64_t)st.st_nlink;
    out[3] = (int64_t)st.st_size;
    out[4] = (int64_t)st.st_mtime;
    return 0;
}

int32_t evo_sys_write_inplace(const uint8_t *path, uint64_t plen, const uint8_t *data, uint64_t dlen, uint32_t mode) {
    if (!path || plen == 0 || plen >= 4096 || (dlen > 0 && !data)) return -EINVAL;
    char buf[4096];
    memcpy(buf, path, (size_t)plen);
    buf[plen] = '\0';
    int fd = open(buf, O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, (mode_t)(mode ? mode : 0644));
    if (fd < 0) return -errno;
    if (ftruncate(fd, 0) != 0) {
        int e = errno;
        close(fd);
        return -e;
    }
    uint64_t off = 0;
    while (off < dlen) {
        ssize_t n = write(fd, data + off, (size_t)(dlen - off));
        if (n < 0) {
            if (errno == EINTR) continue;
            int e = errno;
            close(fd);
            return -e;
        }
        if (n == 0) {
            close(fd);
            return -EIO;
        }
        off += (uint64_t)n;
    }
    (void)fsync(fd);
    close(fd);
    return 0;
}

static _Atomic uint64_t g_atomic_tmp_seq = 0;

int32_t evo_sys_symlink_atomic(const uint8_t *target, uint64_t tlen, const uint8_t *link_path, uint64_t llen) {
    if (!target || tlen == 0 || tlen >= 4096 || !link_path || llen == 0 || llen >= 3900) return -EINVAL;
    char tbuf[4096], lbuf[4096], tmp[4096];
    memcpy(tbuf, target, (size_t)tlen);
    tbuf[tlen] = '\0';
    memcpy(lbuf, link_path, (size_t)llen);
    lbuf[llen] = '\0';
    uint64_t seq = atomic_fetch_add(&g_atomic_tmp_seq, 1u);
    snprintf(tmp, sizeof(tmp), "%s.tmp.%d.%llu", lbuf, (int)getpid(), (unsigned long long)seq);
    (void)unlink(tmp);
    if (symlink(tbuf, tmp) != 0) return -errno;
    if (rename(tmp, lbuf) != 0) {
        int e = errno;
        (void)unlink(tmp);
        return -e;
    }
    return 0;
}

int32_t evo_sys_hardlink(const uint8_t *src, uint64_t slen, const uint8_t *dst, uint64_t dlen) {
    if (!src || slen == 0 || slen >= 4096 || !dst || dlen == 0 || dlen >= 3900) return -EINVAL;
    char sbuf[4096], dbuf[4096];
    memcpy(sbuf, src, (size_t)slen);
    sbuf[slen] = '\0';
    memcpy(dbuf, dst, (size_t)dlen);
    dbuf[dlen] = '\0';
    struct stat sst;
    if (lstat(sbuf, &sst) != 0) return -errno;
    struct stat dst_st;
    if (lstat(dbuf, &dst_st) == 0 && sst.st_dev == dst_st.st_dev && sst.st_ino == dst_st.st_ino) {
        return 0;
    }
    if (link(sbuf, dbuf) == 0) return 0;
    if (errno != EEXIST) return -errno;
    char tmp[4096];
    uint64_t seq = atomic_fetch_add(&g_atomic_tmp_seq, 1u);
    snprintf(tmp, sizeof(tmp), "%s.tmp.%d.%llu", dbuf, (int)getpid(), (unsigned long long)seq);
    (void)unlink(tmp);
    if (link(sbuf, tmp) != 0) return -errno;
    if (rename(tmp, dbuf) != 0) {
        int e = errno;
        (void)unlink(tmp);
        return -e;
    }
    return 0;
}

int32_t evo_sys_chmod(const uint8_t *path, uint64_t len, uint32_t mode) {
    if (!path || len == 0 || len >= 4096) return -EINVAL;
    char buf[4096];
    memcpy(buf, path, (size_t)len);
    buf[len] = '\0';
    if (chmod(buf, (mode_t)mode) != 0) return -errno;
    return 0;
}

int32_t evo_sys_realpath(const uint8_t *path, uint64_t len, uint8_t *out, uint64_t out_cap) {
    if (!path || len == 0 || len >= 4096 || !out || out_cap == 0) return -EINVAL;
    char buf[4096];
    memcpy(buf, path, (size_t)len);
    buf[len] = '\0';
    char resolved[PATH_MAX];
    if (!realpath(buf, resolved)) return -errno;
    size_t n = strlen(resolved);
    if (n > (size_t)out_cap) return -ENAMETOOLONG;
    memcpy(out, resolved, n);
    return (int32_t)n;
}

int32_t evo_sys_readlink(const uint8_t *path, uint64_t len, uint8_t *out, uint64_t out_cap) {
    if (!path || len == 0 || len >= 4096 || !out || out_cap == 0) return -EINVAL;
    char buf[4096];
    memcpy(buf, path, (size_t)len);
    buf[len] = '\0';
    ssize_t n = readlink(buf, (char *)out, (size_t)out_cap);
    if (n < 0) return -errno;
    return (int32_t)n;
}

int32_t evo_sys_getpid(void) {
    return (int32_t)getpid();
}
