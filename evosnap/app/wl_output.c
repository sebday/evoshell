#define _GNU_SOURCE
#include <errno.h>
#include <poll.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>

#include "../../wl_proto/ext-image-capture-source-v1-client-protocol.h"
#include "../../wl_proto/ext-image-copy-capture-v1-client-protocol.h"

#define SNAP_WL_MAX_OUTPUTS 8u
#define SNAP_CAPTURE_TIMEOUT_MS 5000ULL

static uint64_t snap_now_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0u;
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000L);
}

/* Dispatch Wayland events with a monotonic deadline; returns 0 on progress, -1 on error/timeout. */
static int snap_dispatch_until(struct wl_display *dpy, uint64_t deadline_ms) {
    if (wl_display_dispatch_pending(dpy) > 0) {
        return 0;
    }
    while (wl_display_prepare_read(dpy) != 0) {
        if (wl_display_dispatch_pending(dpy) < 0) return -1;
        return 0;
    }
    if (wl_display_flush(dpy) < 0 && errno != EAGAIN) {
        wl_display_cancel_read(dpy);
        return -1;
    }
    for (;;) {
        uint64_t now = snap_now_ms();
        if (now >= deadline_ms) {
            wl_display_cancel_read(dpy);
            return -1;
        }
        uint64_t rem = deadline_ms - now;
        int timeout_ms = rem > 60000ULL ? 60000 : (int)rem;
        struct pollfd pfd;
        pfd.fd = wl_display_get_fd(dpy);
        pfd.events = POLLIN;
        pfd.revents = 0;
        int pr = poll(&pfd, 1u, timeout_ms);
        if (pr < 0) {
            if (errno == EINTR) continue;
            wl_display_cancel_read(dpy);
            return -1;
        }
        if (pr == 0 || (pfd.revents & (POLLERR | POLLHUP | POLLNVAL))) {
            wl_display_cancel_read(dpy);
            return -1;
        }
        if (wl_display_read_events(dpy) < 0) return -1;
        if (wl_display_dispatch_pending(dpy) < 0) return -1;
        return 0;
    }
}

#define SNAP_FMT_ABGR8888 1u
#define SNAP_FMT_XBGR8888 2u
#define SNAP_FMT_ARGB8888 3u
#define SNAP_FMT_XRGB8888 4u

typedef struct {
    struct wl_output *out;
    uint32_t reg_index;
    char name[128];
} SnapWlOutput;

typedef struct {
    SnapWlOutput items[SNAP_WL_MAX_OUTPUTS];
    uint32_t count;
    struct wl_shm *shm;
    struct ext_output_image_capture_source_manager_v1 *src_mgr;
    struct ext_image_copy_capture_manager_v1 *cap_mgr;
} SnapWlState;

static void snap_wl_out_geom(void *d, struct wl_output *o, int32_t x, int32_t y,
    int32_t pw, int32_t ph, int32_t sub, const char *make, const char *model, int32_t tr) {
    (void)d; (void)o; (void)x; (void)y; (void)pw; (void)ph; (void)sub; (void)make; (void)model; (void)tr;
}
static void snap_wl_out_mode(void *d, struct wl_output *o, uint32_t flags, int32_t w, int32_t h, int32_t r) {
    (void)d; (void)o; (void)flags; (void)w; (void)h; (void)r;
}
static void snap_wl_out_done(void *d, struct wl_output *o) { (void)d; (void)o; }
static void snap_wl_out_scale(void *d, struct wl_output *o, int32_t factor) { (void)d; (void)o; (void)factor; }
static void snap_wl_out_desc(void *d, struct wl_output *o, const char *desc) { (void)d; (void)o; (void)desc; }
static void snap_wl_out_name(void *d, struct wl_output *o, const char *name) {
    (void)o;
    SnapWlOutput *item = (SnapWlOutput *)d;
    if (item && name) {
        size_t n = strlen(name);
        if (n >= sizeof(item->name)) n = sizeof(item->name) - 1;
        memcpy(item->name, name, n);
        item->name[n] = '\0';
    }
}

static const struct wl_output_listener snap_wl_out_listener = {
    .geometry = snap_wl_out_geom,
    .mode = snap_wl_out_mode,
    .done = snap_wl_out_done,
    .scale = snap_wl_out_scale,
    .name = snap_wl_out_name,
    .description = snap_wl_out_desc,
};

static void snap_wl_reg_global(void *d, struct wl_registry *reg, uint32_t name, const char *iface, uint32_t ver) {
    SnapWlState *st = (SnapWlState *)d;
    if (!st) return;
    if (strcmp(iface, wl_output_interface.name) == 0) {
        /* Match pkg/ui Wayland output slots: skip wl_output v1 and cap at 8. */
        if (ver < 2u || st->count >= SNAP_WL_MAX_OUTPUTS) return;
        uint32_t idx = st->count++;
        SnapWlOutput *slot = &st->items[idx];
        slot->reg_index = idx;
        slot->name[0] = '\0';
        uint32_t bind_ver = ver >= 4u ? 4u : ver;
        slot->out = (struct wl_output *)wl_registry_bind(reg, name, &wl_output_interface, bind_ver);
        if (slot->out) {
            wl_output_add_listener(slot->out, &snap_wl_out_listener, slot);
        }
    } else if (strcmp(iface, wl_shm_interface.name) == 0 && !st->shm) {
        st->shm = (struct wl_shm *)wl_registry_bind(reg, name, &wl_shm_interface, 1u);
    } else if (strcmp(iface, ext_output_image_capture_source_manager_v1_interface.name) == 0 && !st->src_mgr) {
        st->src_mgr = (struct ext_output_image_capture_source_manager_v1 *)wl_registry_bind(
            reg, name, &ext_output_image_capture_source_manager_v1_interface, 1u);
    } else if (strcmp(iface, ext_image_copy_capture_manager_v1_interface.name) == 0 && !st->cap_mgr) {
        st->cap_mgr = (struct ext_image_copy_capture_manager_v1 *)wl_registry_bind(
            reg, name, &ext_image_copy_capture_manager_v1_interface, 1u);
    }
}

static void snap_wl_reg_remove(void *d, struct wl_registry *reg, uint32_t name) {
    (void)d; (void)reg; (void)name;
}

static const struct wl_registry_listener snap_wl_reg_listener = {
    .global = snap_wl_reg_global,
    .global_remove = snap_wl_reg_remove,
};

static void snap_wl_state_destroy(SnapWlState *st) {
    if (!st) return;
    if (st->cap_mgr) {
        ext_image_copy_capture_manager_v1_destroy(st->cap_mgr);
        st->cap_mgr = NULL;
    }
    if (st->src_mgr) {
        ext_output_image_capture_source_manager_v1_destroy(st->src_mgr);
        st->src_mgr = NULL;
    }
    if (st->shm) {
        wl_shm_destroy(st->shm);
        st->shm = NULL;
    }
    for (uint32_t i = 0; i < st->count; i++) {
        if (st->items[i].out) {
            wl_output_destroy(st->items[i].out);
            st->items[i].out = NULL;
        }
    }
}

typedef struct {
    uint32_t width;
    uint32_t height;
    uint32_t wl_format;
    uint32_t snap_format;
    int format_prio;
    uint64_t constraints_gen;
    int batch_active;
    int done;
    int stopped;
} SnapSessionState;

static int format_to_snap(uint32_t wl_fmt, uint32_t *out_code) {
    switch (wl_fmt) {
        case WL_SHM_FORMAT_ABGR8888: *out_code = SNAP_FMT_ABGR8888; return 4;
        case WL_SHM_FORMAT_XBGR8888: *out_code = SNAP_FMT_XBGR8888; return 3;
        case WL_SHM_FORMAT_ARGB8888: *out_code = SNAP_FMT_ARGB8888; return 2;
        case WL_SHM_FORMAT_XRGB8888: *out_code = SNAP_FMT_XRGB8888; return 1;
        default: return 0;
    }
}

static void cap_sess_begin_batch(SnapSessionState *ss) {
    if (!ss->batch_active) {
        ss->batch_active = 1;
        ss->format_prio = 0;
        ss->wl_format = 0u;
        ss->snap_format = 0u;
    }
}

static void cap_sess_buffer_size(void *d, struct ext_image_copy_capture_session_v1 *s, uint32_t w, uint32_t h) {
    (void)s;
    SnapSessionState *ss = (SnapSessionState *)d;
    cap_sess_begin_batch(ss);
    ss->width = w;
    ss->height = h;
}

static void cap_sess_shm_format(void *d, struct ext_image_copy_capture_session_v1 *s, uint32_t fmt) {
    (void)s;
    SnapSessionState *ss = (SnapSessionState *)d;
    cap_sess_begin_batch(ss);
    uint32_t code = 0;
    int prio = format_to_snap(fmt, &code);
    if (prio > ss->format_prio) {
        ss->format_prio = prio;
        ss->wl_format = fmt;
        ss->snap_format = code;
    }
}

static void cap_sess_dmabuf_device(void *d, struct ext_image_copy_capture_session_v1 *s, struct wl_array *dev) {
    (void)s; (void)dev;
    cap_sess_begin_batch((SnapSessionState *)d);
}

static void cap_sess_dmabuf_format(void *d, struct ext_image_copy_capture_session_v1 *s, uint32_t fmt, struct wl_array *mods) {
    (void)s; (void)fmt; (void)mods;
    cap_sess_begin_batch((SnapSessionState *)d);
}

static void cap_sess_done(void *d, struct ext_image_copy_capture_session_v1 *s) {
    (void)s;
    SnapSessionState *ss = (SnapSessionState *)d;
    ss->done = 1;
    ss->batch_active = 0;
    ss->constraints_gen++;
}

static void cap_sess_stopped(void *d, struct ext_image_copy_capture_session_v1 *s) {
    (void)s;
    ((SnapSessionState *)d)->stopped = 1;
}

static const struct ext_image_copy_capture_session_v1_listener cap_sess_listener = {
    .buffer_size = cap_sess_buffer_size,
    .shm_format = cap_sess_shm_format,
    .dmabuf_device = cap_sess_dmabuf_device,
    .dmabuf_format = cap_sess_dmabuf_format,
    .done = cap_sess_done,
    .stopped = cap_sess_stopped,
};

typedef struct {
    uint32_t transform;
    int ready;
    int failed;
    uint32_t fail_reason;
} SnapFrameState;

static void cap_frame_transform(void *d, struct ext_image_copy_capture_frame_v1 *f, uint32_t tr) {
    (void)f;
    ((SnapFrameState *)d)->transform = tr;
}

static void cap_frame_damage(void *d, struct ext_image_copy_capture_frame_v1 *f, int32_t x, int32_t y, int32_t w, int32_t h) {
    (void)d; (void)f; (void)x; (void)y; (void)w; (void)h;
}

static void cap_frame_ptime(void *d, struct ext_image_copy_capture_frame_v1 *f, uint32_t hi, uint32_t lo, uint32_t ns) {
    (void)d; (void)f; (void)hi; (void)lo; (void)ns;
}

static void cap_frame_ready(void *d, struct ext_image_copy_capture_frame_v1 *f) {
    (void)f;
    ((SnapFrameState *)d)->ready = 1;
}

static void cap_frame_failed(void *d, struct ext_image_copy_capture_frame_v1 *f, uint32_t reason) {
    (void)f;
    SnapFrameState *fs = (SnapFrameState *)d;
    fs->failed = 1;
    fs->fail_reason = reason;
}

static const struct ext_image_copy_capture_frame_v1_listener cap_frame_listener = {
    .transform = cap_frame_transform,
    .damage = cap_frame_damage,
    .presentation_time = cap_frame_ptime,
    .ready = cap_frame_ready,
    .failed = cap_frame_failed,
};

typedef struct {
    void *map;
    size_t size;
    uint32_t width;
    uint32_t height;
    uint32_t stride;
    uint32_t snap_format;
    uint32_t transform;
} SnapCaptureBuf;

uint64_t evosnap_wl_capture_begin(const uint8_t *want, uint64_t want_len, uint32_t *out_meta, uint64_t out_meta_len) {
    if (!want || want_len == 0 || want_len >= 128 || !out_meta || out_meta_len < 6u) return 0u;
    char target[128];
    memcpy(target, want, (size_t)want_len);
    target[want_len] = '\0';

    struct wl_display *dpy = wl_display_connect(NULL);
    if (!dpy) return 0u;

    SnapWlState st;
    memset(&st, 0, sizeof(st));
    struct wl_registry *reg = wl_display_get_registry(dpy);
    if (!reg) {
        wl_display_disconnect(dpy);
        return 0u;
    }
    wl_registry_add_listener(reg, &snap_wl_reg_listener, &st);
    if (wl_display_roundtrip(dpy) < 0 || wl_display_roundtrip(dpy) < 0) {
        snap_wl_state_destroy(&st);
        wl_registry_destroy(reg);
        wl_display_disconnect(dpy);
        return 0u;
    }

    struct wl_output *target_out = NULL;
    uint32_t target_idx = 0u;
    for (uint32_t i = 0; i < st.count; i++) {
        if (strcmp(st.items[i].name, target) == 0) {
            target_out = st.items[i].out;
            target_idx = st.items[i].reg_index;
            break;
        }
    }
    if (!target_out || !st.shm || !st.src_mgr || !st.cap_mgr) {
        snap_wl_state_destroy(&st);
        wl_registry_destroy(reg);
        wl_display_disconnect(dpy);
        return 0u;
    }

    struct ext_image_capture_source_v1 *source =
        ext_output_image_capture_source_manager_v1_create_source(st.src_mgr, target_out);
    if (!source) {
        snap_wl_state_destroy(&st);
        wl_registry_destroy(reg);
        wl_display_disconnect(dpy);
        return 0u;
    }

    struct ext_image_copy_capture_session_v1 *session =
        ext_image_copy_capture_manager_v1_create_session(st.cap_mgr, source, 0u);
    if (!session) {
        ext_image_capture_source_v1_destroy(source);
        snap_wl_state_destroy(&st);
        wl_registry_destroy(reg);
        wl_display_disconnect(dpy);
        return 0u;
    }

    uint64_t deadline_ms = snap_now_ms() + SNAP_CAPTURE_TIMEOUT_MS;

    SnapSessionState ss;
    memset(&ss, 0, sizeof(ss));
    ext_image_copy_capture_session_v1_add_listener(session, &cap_sess_listener, &ss);
    while (!ss.done && !ss.stopped) {
        if (snap_dispatch_until(dpy, deadline_ms) < 0) {
            ss.stopped = 1;
            break;
        }
    }

    SnapCaptureBuf *result = NULL;
    for (int attempt = 0; attempt < 2 && !ss.stopped && !result; attempt++) {
        if (ss.width == 0u || ss.height == 0u || ss.width > 32768u || ss.height > 32768u || ss.snap_format == 0u) {
            break;
        }
        uint32_t cap_w = ss.width;
        uint32_t cap_h = ss.height;
        uint32_t cap_snap_fmt = ss.snap_format;
        uint32_t cap_wl_fmt = ss.wl_format;
        uint64_t stride64 = (uint64_t)cap_w * 4u;
        uint64_t size64 = stride64 * (uint64_t)cap_h;
        if (stride64 > (uint64_t)INT32_MAX || size64 == 0u || size64 > (uint64_t)INT32_MAX) {
            break;
        }
        int32_t stride = (int32_t)stride64;
        size_t buf_size = (size_t)size64;

        int fd = memfd_create("evosnap-cap", MFD_CLOEXEC);
        if (fd < 0) break;
        if (ftruncate(fd, (off_t)buf_size) < 0) {
            close(fd);
            break;
        }
        void *map = mmap(NULL, buf_size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (map == MAP_FAILED) {
            close(fd);
            break;
        }
        struct wl_shm_pool *pool = wl_shm_create_pool(st.shm, fd, (int32_t)buf_size);
        close(fd);
        if (!pool) {
            munmap(map, buf_size);
            break;
        }
        struct wl_buffer *buf = wl_shm_pool_create_buffer(
            pool, 0, (int32_t)cap_w, (int32_t)cap_h, stride, cap_wl_fmt);
        wl_shm_pool_destroy(pool);
        if (!buf) {
            munmap(map, buf_size);
            break;
        }

        struct ext_image_copy_capture_frame_v1 *frame =
            ext_image_copy_capture_session_v1_create_frame(session);
        if (!frame) {
            wl_buffer_destroy(buf);
            munmap(map, buf_size);
            break;
        }

        SnapFrameState fs;
        memset(&fs, 0, sizeof(fs));
        uint64_t gen = ss.constraints_gen;
        ext_image_copy_capture_frame_v1_add_listener(frame, &cap_frame_listener, &fs);
        ext_image_copy_capture_frame_v1_attach_buffer(frame, buf);
        ext_image_copy_capture_frame_v1_damage_buffer(frame, 0, 0, (int32_t)cap_w, (int32_t)cap_h);
        ext_image_copy_capture_frame_v1_capture(frame);

        while (!fs.ready && !fs.failed && !ss.stopped) {
            if (snap_dispatch_until(dpy, deadline_ms) < 0) {
                fs.failed = 1;
                ss.stopped = 1;
                break;
            }
        }

        ext_image_copy_capture_frame_v1_destroy(frame);
        wl_buffer_destroy(buf);

        if (fs.ready) {
            result = (SnapCaptureBuf *)malloc(sizeof(SnapCaptureBuf));
            if (result) {
                uint32_t tr = fs.transform % 8u;
                int swap_axes = (tr == 1u || tr == 3u || tr == 5u || tr == 7u);
                result->map = map;
                result->size = buf_size;
                result->width = cap_w;
                result->height = cap_h;
                result->stride = (uint32_t)stride;
                result->snap_format = cap_snap_fmt;
                result->transform = fs.transform;
                out_meta[0] = swap_axes ? cap_h : cap_w;
                out_meta[1] = swap_axes ? cap_w : cap_h;
                out_meta[2] = (uint32_t)stride;
                out_meta[3] = cap_snap_fmt;
                out_meta[4] = fs.transform;
                out_meta[5] = target_idx;
            } else {
                munmap(map, buf_size);
            }
            break;
        }

        munmap(map, buf_size);
        if (!(fs.failed && fs.fail_reason == EXT_IMAGE_COPY_CAPTURE_FRAME_V1_FAILURE_REASON_BUFFER_CONSTRAINTS)) {
            break;
        }
        while ((ss.constraints_gen == gen || ss.batch_active) && !ss.stopped) {
            if (snap_dispatch_until(dpy, deadline_ms) < 0) {
                ss.stopped = 1;
                break;
            }
        }
    }

    ext_image_copy_capture_session_v1_destroy(session);
    ext_image_capture_source_v1_destroy(source);
    snap_wl_state_destroy(&st);
    wl_registry_destroy(reg);
    wl_display_disconnect(dpy);
    return (uint64_t)(uintptr_t)result;
}

static inline void snap_pixel_to_rgba(const uint8_t *sp, uint32_t fmt, uint8_t *dp) {
    switch (fmt) {
        case SNAP_FMT_ABGR8888:
            dp[0] = sp[0]; dp[1] = sp[1]; dp[2] = sp[2]; dp[3] = sp[3];
            break;
        case SNAP_FMT_XBGR8888:
            dp[0] = sp[0]; dp[1] = sp[1]; dp[2] = sp[2]; dp[3] = 255u;
            break;
        case SNAP_FMT_ARGB8888:
            dp[0] = sp[2]; dp[1] = sp[1]; dp[2] = sp[0]; dp[3] = sp[3];
            break;
        default:
            dp[0] = sp[2]; dp[1] = sp[1]; dp[2] = sp[0]; dp[3] = 255u;
            break;
    }
}

static void snap_convert_row_upright(const uint8_t *srow, uint8_t *drow, uint32_t w, uint32_t fmt) {
    if (fmt == SNAP_FMT_ABGR8888) {
        memcpy(drow, srow, (size_t)w * 4u);
        return;
    }
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    if (fmt == SNAP_FMT_XBGR8888) {
        for (uint32_t x = 0; x < w; x++) {
            uint32_t v;
            memcpy(&v, srow + (size_t)x * 4u, 4u);
            v |= 0xFF000000u;
            memcpy(drow + (size_t)x * 4u, &v, 4u);
        }
        return;
    }
    if (fmt == SNAP_FMT_ARGB8888) {
        for (uint32_t x = 0; x < w; x++) {
            uint32_t v;
            memcpy(&v, srow + (size_t)x * 4u, 4u);
            v = (v & 0xFF00FF00u) | ((v & 0x00FF0000u) >> 16) | ((v & 0x000000FFu) << 16);
            memcpy(drow + (size_t)x * 4u, &v, 4u);
        }
        return;
    }
    for (uint32_t x = 0; x < w; x++) {
        uint32_t v;
        memcpy(&v, srow + (size_t)x * 4u, 4u);
        v = 0xFF000000u | ((v & 0x00FF0000u) >> 16) | (v & 0x0000FF00u) | ((v & 0x000000FFu) << 16);
        memcpy(drow + (size_t)x * 4u, &v, 4u);
    }
#else
    for (uint32_t x = 0; x < w; x++) {
        snap_pixel_to_rgba(srow + (size_t)x * 4u, fmt, drow + (size_t)x * 4u);
    }
#endif
}

uint64_t evosnap_wl_convert_rgba(
    const uint8_t *src,
    uint64_t src_len,
    uint32_t w,
    uint32_t h,
    uint32_t stride,
    uint32_t fmt,
    uint32_t transform,
    uint8_t *dst,
    uint64_t dst_len
) {
    if (!src || !dst || w == 0u || h == 0u || w > 32768u || h > 32768u) return 0u;
    if (fmt < SNAP_FMT_ABGR8888 || fmt > SNAP_FMT_XRGB8888) return 0u;
    uint64_t wu = (uint64_t)w;
    uint64_t hu = (uint64_t)h;
    uint64_t su = (uint64_t)stride;
    if (su < wu * 4u || src_len < su * hu) return 0u;
    uint64_t out_bytes = wu * hu * 4u;
    if (dst_len < out_bytes) return 0u;

    uint32_t tr = transform % 8u;
    if (tr == 0u) {
        if (fmt == SNAP_FMT_ABGR8888 && su == wu * 4u) {
            memcpy(dst, src, (size_t)out_bytes);
            return out_bytes;
        }
        uint64_t dst_row_bytes = wu * 4u;
        for (uint32_t y = 0; y < h; y++) {
            snap_convert_row_upright(src + (size_t)y * (size_t)su, dst + (size_t)y * (size_t)dst_row_bytes, w, fmt);
        }
        return out_bytes;
    }

    int swap_axes = (tr == 1u || tr == 3u || tr == 5u || tr == 7u);
    uint32_t out_w = swap_axes ? h : w;
    uint32_t out_h = swap_axes ? w : h;
    for (uint32_t dy = 0; dy < out_h; dy++) {
        uint8_t *drow = dst + (size_t)dy * (size_t)out_w * 4u;
        for (uint32_t dx = 0; dx < out_w; dx++) {
            uint32_t sx = 0u;
            uint32_t sy = 0u;
            switch (tr) {
                case 1u: sx = w - 1u - dy; sy = dx; break;
                case 2u: sx = w - 1u - dx; sy = h - 1u - dy; break;
                case 3u: sx = dy; sy = h - 1u - dx; break;
                case 4u: sx = w - 1u - dx; sy = dy; break;
                case 5u: sx = dy; sy = dx; break;
                case 6u: sx = dx; sy = h - 1u - dy; break;
                default: sx = w - 1u - dy; sy = h - 1u - dx; break;
            }
            snap_pixel_to_rgba(src + (size_t)sy * (size_t)su + (size_t)sx * 4u, fmt, drow + (size_t)dx * 4u);
        }
    }
    return out_bytes;
}

uint64_t evosnap_wl_capture_read_rgba(uint64_t handle, uint8_t *dst, uint64_t dst_len) {
    if (handle == 0u || !dst) return 0u;
    SnapCaptureBuf *cap = (SnapCaptureBuf *)(uintptr_t)handle;
    return evosnap_wl_convert_rgba(
        (const uint8_t *)cap->map,
        (uint64_t)cap->size,
        cap->width,
        cap->height,
        cap->stride,
        cap->snap_format,
        cap->transform,
        dst,
        dst_len
    );
}

void evosnap_wl_capture_free(uint64_t handle) {
    if (handle == 0u) return;
    SnapCaptureBuf *cap = (SnapCaptureBuf *)(uintptr_t)handle;
    if (cap->map && cap->size > 0u) {
        munmap(cap->map, cap->size);
    }
    free(cap);
}
