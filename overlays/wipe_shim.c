/*
 * evodesk multi-monitor Wayland live-screen curtain wipe shim.
 *
 * Captures every connected output via ext-image-copy-capture-v1 straight into
 * wl_shm ARGB8888, freezes each monitor behind a click-through .Overlay layer
 * surface while evotheme switches the real desktop underneath, then sweeps a
 * glowing accent curtain wipe across every monitor to reveal the newly themed
 * live windows underneath. Zero VRAM and zero RAM retained once complete.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>

#include "../wl_proto/ext-image-capture-source-v1-client-protocol.h"
#include "../wl_proto/ext-image-copy-capture-v1-client-protocol.h"

#define WIPE_MAX_OUTPUTS 8u
#define WIPE_CAP_TIMEOUT_MS 1200ULL

/* ---- Local zwlr_layer_shell_v1 & wp_viewporter descriptors (static, zero symbol collision) ---- */

struct wipe_layer_shell;
struct wipe_layer_surface;
struct wipe_viewporter;
struct wipe_viewport;

static const struct wl_interface wipe_zwlr_layer_surface_v1_interface;
static const struct wl_interface wipe_wp_viewport_interface;

static const struct wl_interface *wipe_layer_types[] = {
    NULL, NULL, NULL, NULL,
    &wipe_zwlr_layer_surface_v1_interface,
    &wl_surface_interface,
    &wl_output_interface,
    NULL, NULL, NULL,
};

static const struct wl_message wipe_layer_shell_requests[] = {
    { "get_layer_surface", "no?ous", wipe_layer_types + 4 },
    { "destroy", "3", wipe_layer_types + 0 },
};

static const struct wl_interface wipe_zwlr_layer_shell_v1_interface = {
    "zwlr_layer_shell_v1", 4,
    2, wipe_layer_shell_requests,
    0, NULL,
};

static const struct wl_message wipe_layer_surface_requests[] = {
    { "set_size", "uu", wipe_layer_types + 0 },
    { "set_anchor", "u", wipe_layer_types + 0 },
    { "set_exclusive_zone", "i", wipe_layer_types + 0 },
    { "set_margin", "iiii", wipe_layer_types + 0 },
    { "set_keyboard_interactivity", "u", wipe_layer_types + 0 },
    { "get_popup", "o", wipe_layer_types + 9 },
    { "ack_configure", "u", wipe_layer_types + 0 },
    { "destroy", "", wipe_layer_types + 0 },
    { "set_layer", "2u", wipe_layer_types + 0 },
};

static const struct wl_message wipe_layer_surface_events[] = {
    { "configure", "uuu", wipe_layer_types + 0 },
    { "closed", "", wipe_layer_types + 0 },
};

static const struct wl_interface wipe_zwlr_layer_surface_v1_interface = {
    "zwlr_layer_surface_v1", 4,
    9, wipe_layer_surface_requests,
    2, wipe_layer_surface_events,
};

struct wipe_layer_surface_listener {
    void (*configure)(void *data, struct wipe_layer_surface *surf,
                      uint32_t serial, uint32_t width, uint32_t height);
    void (*closed)(void *data, struct wipe_layer_surface *surf);
};

static const struct wl_interface *wipe_vp_types[] = {
    NULL, NULL, NULL, NULL,
    &wipe_wp_viewport_interface,
    &wl_surface_interface,
};

static const struct wl_message wipe_viewporter_requests[] = {
    { "destroy", "", wipe_vp_types + 0 },
    { "get_viewport", "no", wipe_vp_types + 4 },
};

static const struct wl_interface wipe_wp_viewporter_interface = {
    "wp_viewporter", 1,
    2, wipe_viewporter_requests,
    0, NULL,
};

static const struct wl_message wipe_viewport_requests[] = {
    { "destroy", "", wipe_vp_types + 0 },
    { "set_source", "ffff", wipe_vp_types + 0 },
    { "set_destination", "ii", wipe_vp_types + 0 },
};

static const struct wl_interface wipe_wp_viewport_interface = {
    "wp_viewport", 1,
    3, wipe_viewport_requests,
    0, NULL,
};

struct wipe_xdg_out_mgr;
struct wipe_xdg_out;
static const struct wl_interface wipe_zxdg_output_v1_interface;
static const struct wl_interface *wipe_xo_types[] = { NULL, NULL, &wipe_zxdg_output_v1_interface, &wl_output_interface };
static const struct wl_message wipe_xo_mgr_reqs[] = {
    { "destroy", "", wipe_xo_types + 0 },
    { "get_xdg_output", "no", wipe_xo_types + 2 },
};
static const struct wl_interface wipe_zxdg_output_manager_v1_interface = { "zxdg_output_manager_v1", 3, 2, wipe_xo_mgr_reqs, 0, NULL };
static const struct wl_message wipe_xo_reqs[] = { { "destroy", "", wipe_xo_types + 0 } };
static const struct wl_message wipe_xo_evs[] = {
    { "logical_position", "ii", wipe_xo_types + 0 },
    { "logical_size", "ii", wipe_xo_types + 0 },
    { "done", "", wipe_xo_types + 0 },
    { "name", "2s", wipe_xo_types + 0 },
    { "description", "2s", wipe_xo_types + 0 },
};
static const struct wl_interface wipe_zxdg_output_v1_interface = { "zxdg_output_v1", 3, 1, wipe_xo_reqs, 5, wipe_xo_evs };
struct wipe_xo_listener {
    void (*logical_position)(void *d, struct wipe_xdg_out *xo, int32_t x, int32_t y);
    void (*logical_size)(void *d, struct wipe_xdg_out *xo, int32_t w, int32_t h);
    void (*done)(void *d, struct wipe_xdg_out *xo);
    void (*name)(void *d, struct wipe_xdg_out *xo, const char *n);
    void (*description)(void *d, struct wipe_xdg_out *xo, const char *s);
};
static struct wipe_xdg_out *wipe_xo_get(struct wipe_xdg_out_mgr *m, struct wl_output *o) {
    return (struct wipe_xdg_out *)wl_proxy_marshal_flags((struct wl_proxy *)m, 1, &wipe_zxdg_output_v1_interface, wl_proxy_get_version((struct wl_proxy *)m), 0, NULL, o);
}
static void wipe_xo_destroy(struct wipe_xdg_out *xo) { if (xo) wl_proxy_marshal_flags((struct wl_proxy *)xo, 0, NULL, wl_proxy_get_version((struct wl_proxy *)xo), WL_MARSHAL_FLAG_DESTROY); }
static void wipe_xo_mgr_destroy(struct wipe_xdg_out_mgr *m) { if (m) wl_proxy_marshal_flags((struct wl_proxy *)m, 0, NULL, wl_proxy_get_version((struct wl_proxy *)m), WL_MARSHAL_FLAG_DESTROY); }

static struct wipe_layer_surface *wipe_ls_create(struct wipe_layer_shell *sh, struct wl_surface *s, struct wl_output *o, uint32_t layer, const char *ns) {
    return (struct wipe_layer_surface *)wl_proxy_marshal_flags((struct wl_proxy *)sh, 0, &wipe_zwlr_layer_surface_v1_interface, wl_proxy_get_version((struct wl_proxy *)sh), 0, NULL, s, o, layer, ns);
}
static void wipe_ls_destroy_shell(struct wipe_layer_shell *sh) {
    if (!sh) return;
    uint32_t v = wl_proxy_get_version((struct wl_proxy *)sh);
    if (v >= 3u) wl_proxy_marshal_flags((struct wl_proxy *)sh, 1, NULL, v, WL_MARSHAL_FLAG_DESTROY);
    else wl_proxy_destroy((struct wl_proxy *)sh);
}
static void wipe_ls_set_size(struct wipe_layer_surface *s, uint32_t w, uint32_t h) { wl_proxy_marshal_flags((struct wl_proxy *)s, 0, NULL, wl_proxy_get_version((struct wl_proxy *)s), 0, w, h); }
static void wipe_ls_set_anchor(struct wipe_layer_surface *s, uint32_t a) { wl_proxy_marshal_flags((struct wl_proxy *)s, 1, NULL, wl_proxy_get_version((struct wl_proxy *)s), 0, a); }
static void wipe_ls_set_exclusive_zone(struct wipe_layer_surface *s, int32_t z) { wl_proxy_marshal_flags((struct wl_proxy *)s, 2, NULL, wl_proxy_get_version((struct wl_proxy *)s), 0, z); }
static void wipe_ls_set_keyboard(struct wipe_layer_surface *s, uint32_t m) { wl_proxy_marshal_flags((struct wl_proxy *)s, 4, NULL, wl_proxy_get_version((struct wl_proxy *)s), 0, m); }
static void wipe_ls_ack(struct wipe_layer_surface *s, uint32_t ser) { wl_proxy_marshal_flags((struct wl_proxy *)s, 6, NULL, wl_proxy_get_version((struct wl_proxy *)s), 0, ser); }
static void wipe_ls_destroy(struct wipe_layer_surface *s) { if (s) wl_proxy_marshal_flags((struct wl_proxy *)s, 7, NULL, wl_proxy_get_version((struct wl_proxy *)s), WL_MARSHAL_FLAG_DESTROY); }
static struct wipe_viewport *wipe_vp_get(struct wipe_viewporter *m, struct wl_surface *s) { return (struct wipe_viewport *)wl_proxy_marshal_flags((struct wl_proxy *)m, 1, &wipe_wp_viewport_interface, wl_proxy_get_version((struct wl_proxy *)m), 0, NULL, s); }
static void wipe_vp_set_dest(struct wipe_viewport *vp, int32_t w, int32_t h) { wl_proxy_marshal_flags((struct wl_proxy *)vp, 2, NULL, wl_proxy_get_version((struct wl_proxy *)vp), 0, w, h); }
static void wipe_vp_destroy(struct wipe_viewport *vp) { if (vp) wl_proxy_marshal_flags((struct wl_proxy *)vp, 0, NULL, wl_proxy_get_version((struct wl_proxy *)vp), WL_MARSHAL_FLAG_DESTROY); }
static void wipe_viewporter_destroy(struct wipe_viewporter *m) { if (m) wl_proxy_marshal_flags((struct wl_proxy *)m, 0, NULL, wl_proxy_get_version((struct wl_proxy *)m), WL_MARSHAL_FLAG_DESTROY); }

/* ---- Time & Dispatch Helpers ---- */

static uint64_t wipe_now_ns(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0u;
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static int wipe_dispatch_until(struct wl_display *dpy, uint64_t deadline_ns) {
    if (wl_display_dispatch_pending(dpy) > 0) return 0;
    while (wl_display_prepare_read(dpy) != 0) {
        if (wl_display_dispatch_pending(dpy) < 0) return -1;
        return 0;
    }
    if (wl_display_flush(dpy) < 0 && errno != EAGAIN) {
        wl_display_cancel_read(dpy);
        return -1;
    }
    for (;;) {
        uint64_t now = wipe_now_ns();
        if (now >= deadline_ns) {
            wl_display_cancel_read(dpy);
            return -1;
        }
        uint64_t rem_ms = (deadline_ns - now) / 1000000ULL + 1ULL;
        int t_ms = rem_ms > 5000ULL ? 5000 : (int)rem_ms;
        struct pollfd pfd = { .fd = wl_display_get_fd(dpy), .events = POLLIN, .revents = 0 };
        int pr = poll(&pfd, 1u, t_ms);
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

/* ---- Capture & Wipe State ---- */

typedef struct {
    struct wl_output *out;
    struct wipe_xdg_out *xdg_out;
    int32_t scale;
    int32_t gx;
    int32_t gy;
    int32_t log_w;
    struct wl_surface *surf;
    struct wipe_layer_surface *ls;
    struct wipe_viewport *vp;
    struct wl_buffer *buf;
    uint32_t *pixels;
    size_t buf_size;
    uint32_t w;
    uint32_t h;
    uint32_t cfg_w;
    uint32_t cfg_h;
    bool configured;
    bool active;
    bool cleared;
    uint32_t prev_clear_x;
} WipeOutput;

typedef struct {
    struct wl_display *dpy;
    struct wl_registry *reg;
    struct wl_compositor *comp;
    struct wl_shm *shm;
    struct wipe_layer_shell *layer_shell;
    struct wipe_viewporter *viewporter;
    struct wipe_xdg_out_mgr *xdg_out_mgr;
    struct ext_output_image_capture_source_manager_v1 *src_mgr;
    struct ext_image_copy_capture_manager_v1 *cap_mgr;
    WipeOutput outs[WIPE_MAX_OUTPUTS];
    uint32_t out_count;
    bool frozen;
    bool wiping;
    int32_t dir;
    int32_t global_min_x;
    double global_span;
    uint32_t accent_rgb24;
    uint64_t start_ns;
    uint64_t dur_ns;
} WipeState;

static WipeState g_wipe;

static void wipe_out_geom(void *d, struct wl_output *o, int32_t x, int32_t y, int32_t pw, int32_t ph, int32_t sub, const char *mk, const char *md, int32_t tr) {
    (void)o;(void)pw;(void)ph;(void)sub;(void)mk;(void)md;(void)tr;
    if (d) { ((WipeOutput *)d)->gx = x; ((WipeOutput *)d)->gy = y; }
}
static void wipe_out_mode(void *d, struct wl_output *o, uint32_t f, int32_t w, int32_t h, int32_t r) { (void)d;(void)o;(void)f;(void)w;(void)h;(void)r; }
static void wipe_out_done(void *d, struct wl_output *o) { (void)d;(void)o; }
static void wipe_out_scale(void *d, struct wl_output *o, int32_t f) { (void)o; if (d && f > 0) ((WipeOutput *)d)->scale = f; }
static void wipe_out_name(void *d, struct wl_output *o, const char *n) { (void)d;(void)o;(void)n; }
static void wipe_out_desc(void *d, struct wl_output *o, const char *s) { (void)d;(void)o;(void)s; }
static const struct wl_output_listener wipe_out_listener = { wipe_out_geom, wipe_out_mode, wipe_out_done, wipe_out_scale, wipe_out_name, wipe_out_desc };

static void wipe_xo_pos(void *d, struct wipe_xdg_out *xo, int32_t x, int32_t y) { (void)xo; if (d) { ((WipeOutput *)d)->gx = x; ((WipeOutput *)d)->gy = y; } }
static void wipe_xo_sz(void *d, struct wipe_xdg_out *xo, int32_t w, int32_t h) { (void)xo;(void)h; if (d && w > 0) ((WipeOutput *)d)->log_w = w; }
static void wipe_xo_done(void *d, struct wipe_xdg_out *xo) { (void)d;(void)xo; }
static void wipe_xo_name(void *d, struct wipe_xdg_out *xo, const char *n) { (void)d;(void)xo;(void)n; }
static void wipe_xo_desc(void *d, struct wipe_xdg_out *xo, const char *s) { (void)d;(void)xo;(void)s; }
static const struct wipe_xo_listener wipe_xo_cbs = { wipe_xo_pos, wipe_xo_sz, wipe_xo_done, wipe_xo_name, wipe_xo_desc };

static void wipe_reg_global(void *d, struct wl_registry *reg, uint32_t name, const char *iface, uint32_t ver) {
    WipeState *st = (WipeState *)d;
    if (strcmp(iface, wl_compositor_interface.name) == 0 && !st->comp) {
        st->comp = (struct wl_compositor *)wl_registry_bind(reg, name, &wl_compositor_interface, ver >= 4u ? 4u : ver);
    } else if (strcmp(iface, wl_shm_interface.name) == 0 && !st->shm) {
        st->shm = (struct wl_shm *)wl_registry_bind(reg, name, &wl_shm_interface, 1u);
    } else if (strcmp(iface, wipe_zwlr_layer_shell_v1_interface.name) == 0 && !st->layer_shell) {
        st->layer_shell = (struct wipe_layer_shell *)wl_registry_bind(reg, name, &wipe_zwlr_layer_shell_v1_interface, ver >= 4u ? 4u : ver);
    } else if (strcmp(iface, wipe_wp_viewporter_interface.name) == 0 && !st->viewporter) {
        st->viewporter = (struct wipe_viewporter *)wl_registry_bind(reg, name, &wipe_wp_viewporter_interface, 1u);
    } else if (strcmp(iface, wipe_zxdg_output_manager_v1_interface.name) == 0 && !st->xdg_out_mgr) {
        st->xdg_out_mgr = (struct wipe_xdg_out_mgr *)wl_registry_bind(reg, name, &wipe_zxdg_output_manager_v1_interface, ver >= 3u ? 3u : ver);
    } else if (strcmp(iface, ext_output_image_capture_source_manager_v1_interface.name) == 0 && !st->src_mgr) {
        st->src_mgr = (struct ext_output_image_capture_source_manager_v1 *)wl_registry_bind(
            reg, name, &ext_output_image_capture_source_manager_v1_interface, 1u);
    } else if (strcmp(iface, ext_image_copy_capture_manager_v1_interface.name) == 0 && !st->cap_mgr) {
        st->cap_mgr = (struct ext_image_copy_capture_manager_v1 *)wl_registry_bind(
            reg, name, &ext_image_copy_capture_manager_v1_interface, 1u);
    } else if (strcmp(iface, wl_output_interface.name) == 0 && ver >= 2u && st->out_count < WIPE_MAX_OUTPUTS) {
        WipeOutput *wo = &st->outs[st->out_count++];
        memset(wo, 0, sizeof(*wo));
        wo->scale = 1;
        wo->out = (struct wl_output *)wl_registry_bind(reg, name, &wl_output_interface, ver >= 4u ? 4u : ver);
        if (wo->out) wl_output_add_listener(wo->out, &wipe_out_listener, wo);
    }
}

static void wipe_reg_remove(void *d, struct wl_registry *reg, uint32_t name) {
    (void)d; (void)reg; (void)name;
}

static const struct wl_registry_listener wipe_reg_listener = {
    .global = wipe_reg_global,
    .global_remove = wipe_reg_remove,
};

typedef struct {
    uint32_t w;
    uint32_t h;
    uint32_t wl_fmt;
    int fmt_prio;
    bool done;
    bool stopped;
} WipeCapSess;

static void wcs_size(void *d, struct ext_image_copy_capture_session_v1 *s, uint32_t w, uint32_t h) {
    (void)s;
    WipeCapSess *cs = (WipeCapSess *)d;
    cs->w = w; cs->h = h;
}
static void wcs_shm_fmt(void *d, struct ext_image_copy_capture_session_v1 *s, uint32_t fmt) {
    (void)s;
    WipeCapSess *cs = (WipeCapSess *)d;
    int prio = 0;
    if (fmt == WL_SHM_FORMAT_ARGB8888) prio = 4;
    else if (fmt == WL_SHM_FORMAT_XRGB8888) prio = 3;
    else if (fmt == WL_SHM_FORMAT_ABGR8888) prio = 2;
    else if (fmt == WL_SHM_FORMAT_XBGR8888) prio = 1;
    if (prio > cs->fmt_prio) {
        cs->fmt_prio = prio;
        cs->wl_fmt = fmt;
    }
}
static void wcs_dmabuf_dev(void *d, struct ext_image_copy_capture_session_v1 *s, struct wl_array *a) { (void)d; (void)s; (void)a; }
static void wcs_dmabuf_fmt(void *d, struct ext_image_copy_capture_session_v1 *s, uint32_t f, struct wl_array *a) { (void)d; (void)s; (void)f; (void)a; }
static void wcs_done(void *d, struct ext_image_copy_capture_session_v1 *s) { (void)s; ((WipeCapSess *)d)->done = true; }
static void wcs_stopped(void *d, struct ext_image_copy_capture_session_v1 *s) { (void)s; ((WipeCapSess *)d)->stopped = true; }

static const struct ext_image_copy_capture_session_v1_listener wcs_listener = {
    .buffer_size = wcs_size,
    .shm_format = wcs_shm_fmt,
    .dmabuf_device = wcs_dmabuf_dev,
    .dmabuf_format = wcs_dmabuf_fmt,
    .done = wcs_done,
    .stopped = wcs_stopped,
};

typedef struct {
    bool ready;
    bool failed;
} WipeCapFrame;

static void wcf_tr(void *d, struct ext_image_copy_capture_frame_v1 *f, uint32_t t) { (void)d; (void)f; (void)t; }
static void wcf_dmg(void *d, struct ext_image_copy_capture_frame_v1 *f, int32_t x, int32_t y, int32_t w, int32_t h) { (void)d; (void)f; (void)x; (void)y; (void)w; (void)h; }
static void wcf_pt(void *d, struct ext_image_copy_capture_frame_v1 *f, uint32_t hi, uint32_t lo, uint32_t ns) { (void)d; (void)f; (void)hi; (void)lo; (void)ns; }
static void wcf_ready(void *d, struct ext_image_copy_capture_frame_v1 *f) { (void)f; ((WipeCapFrame *)d)->ready = true; }
static void wcf_failed(void *d, struct ext_image_copy_capture_frame_v1 *f, uint32_t r) { (void)f; (void)r; ((WipeCapFrame *)d)->failed = true; }

static const struct ext_image_copy_capture_frame_v1_listener wcf_listener = {
    .transform = wcf_tr,
    .damage = wcf_dmg,
    .presentation_time = wcf_pt,
    .ready = wcf_ready,
    .failed = wcf_failed,
};

static void wipe_ls_configure(void *data, struct wipe_layer_surface *ls, uint32_t serial, uint32_t w, uint32_t h) {
    WipeOutput *wo = (WipeOutput *)data;
    wipe_ls_ack(ls, serial);
    if (wo) {
        wo->cfg_w = w;
        wo->cfg_h = h;
        wo->configured = true;
    }
}
static void wipe_ls_closed(void *data, struct wipe_layer_surface *ls) {
    (void)ls;
    WipeOutput *wo = (WipeOutput *)data;
    if (wo) wo->active = false;
}
static const struct wipe_layer_surface_listener wipe_ls_listener = {
    .configure = wipe_ls_configure,
    .closed = wipe_ls_closed,
};

static bool capture_all_outputs_parallel(WipeState *st) {
    struct ext_image_capture_source_v1 *srcs[WIPE_MAX_OUTPUTS] = {0};
    struct ext_image_copy_capture_session_v1 *sesses[WIPE_MAX_OUTPUTS] = {0};
    WipeCapSess cs[WIPE_MAX_OUTPUTS];
    memset(cs, 0, sizeof(cs));

    uint32_t pending = 0u;
    for (uint32_t i = 0; i < st->out_count; i++) {
        WipeOutput *wo = &st->outs[i];
        if (!wo->out) continue;
        srcs[i] = ext_output_image_capture_source_manager_v1_create_source(st->src_mgr, wo->out);
        if (!srcs[i]) continue;
        sesses[i] = ext_image_copy_capture_manager_v1_create_session(st->cap_mgr, srcs[i], 0u);
        if (!sesses[i]) {
            ext_image_capture_source_v1_destroy(srcs[i]);
            srcs[i] = NULL;
            continue;
        }
        ext_image_copy_capture_session_v1_add_listener(sesses[i], &wcs_listener, &cs[i]);
        pending++;
    }
    if (pending == 0u) return false;

    /* Phase 1: wait for all output capture sessions' geometry/format in one batched dispatch */
    uint64_t dl = wipe_now_ns() + WIPE_CAP_TIMEOUT_MS * 1000000ULL;
    for (;;) {
        uint32_t left = 0u;
        for (uint32_t i = 0; i < st->out_count; i++) {
            if (sesses[i] && !cs[i].done && !cs[i].stopped) left++;
        }
        if (left == 0u) break;
        if (wipe_dispatch_until(st->dpy, dl) < 0) break;
    }

    /* Phase 2: allocate SHM buffers and trigger capture() on every output simultaneously */
    struct ext_image_copy_capture_frame_v1 *frames[WIPE_MAX_OUTPUTS] = {0};
    struct wl_buffer *cap_bufs[WIPE_MAX_OUTPUTS] = {0};
    struct wl_buffer *disp_bufs[WIPE_MAX_OUTPUTS] = {0};
    void *maps[WIPE_MAX_OUTPUTS] = {0};
    size_t sizes[WIPE_MAX_OUTPUTS] = {0};
    WipeCapFrame cf[WIPE_MAX_OUTPUTS];
    memset(cf, 0, sizeof(cf));

    uint32_t cap_pending = 0u;
    for (uint32_t i = 0; i < st->out_count; i++) {
        if (!sesses[i] || cs[i].stopped || !cs[i].done) continue;
        if (cs[i].w == 0u || cs[i].h == 0u || cs[i].w > 16384u || cs[i].h > 16384u || cs[i].fmt_prio <= 0) continue;
        uint64_t stride64 = (uint64_t)cs[i].w * 4ULL;
        uint64_t size64 = stride64 * (uint64_t)cs[i].h;
        if (size64 == 0ULL || size64 > (uint64_t)INT32_MAX) continue;
        int fd = memfd_create("evo-wipe-buf", MFD_CLOEXEC);
        if (fd < 0) continue;
        if (ftruncate(fd, (off_t)size64) != 0) { close(fd); continue; }
        void *map = mmap(NULL, (size_t)size64, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (map == MAP_FAILED) { close(fd); continue; }
        struct wl_shm_pool *pool = wl_shm_create_pool(st->shm, fd, (int32_t)size64);
        close(fd);
        if (!pool) { munmap(map, (size_t)size64); continue; }
        struct wl_buffer *cb = wl_shm_pool_create_buffer(pool, 0, (int32_t)cs[i].w, (int32_t)cs[i].h, (int32_t)stride64, cs[i].wl_fmt);
        struct wl_buffer *db = (cs[i].wl_fmt == WL_SHM_FORMAT_ARGB8888)
            ? cb
            : wl_shm_pool_create_buffer(pool, 0, (int32_t)cs[i].w, (int32_t)cs[i].h, (int32_t)stride64, WL_SHM_FORMAT_ARGB8888);
        wl_shm_pool_destroy(pool);
        if (!cb || !db) {
            if (cb) wl_buffer_destroy(cb);
            if (db && db != cb) wl_buffer_destroy(db);
            munmap(map, (size_t)size64);
            continue;
        }
        struct ext_image_copy_capture_frame_v1 *fr = ext_image_copy_capture_session_v1_create_frame(sesses[i]);
        if (!fr) {
            if (cb != db) wl_buffer_destroy(cb);
            wl_buffer_destroy(db);
            munmap(map, (size_t)size64);
            continue;
        }
        maps[i] = map;
        sizes[i] = (size_t)size64;
        cap_bufs[i] = cb;
        disp_bufs[i] = db;
        frames[i] = fr;
        ext_image_copy_capture_frame_v1_add_listener(fr, &wcf_listener, &cf[i]);
        ext_image_copy_capture_frame_v1_attach_buffer(fr, cb);
        ext_image_copy_capture_frame_v1_damage_buffer(fr, 0, 0, (int32_t)cs[i].w, (int32_t)cs[i].h);
        ext_image_copy_capture_frame_v1_capture(fr);
        cap_pending++;
    }

    if (cap_pending > 0u) {
        for (;;) {
            uint32_t left = 0u;
            for (uint32_t i = 0; i < st->out_count; i++) {
                if (frames[i] && !cf[i].ready && !cf[i].failed && !cs[i].stopped) left++;
            }
            if (left == 0u) break;
            if (wipe_dispatch_until(st->dpy, dl) < 0) break;
        }
    }

    /* Phase 3: finalize captured buffers (skip alpha scan for native opaque ARGB8888) */
    bool any_ok = false;
    for (uint32_t i = 0; i < st->out_count; i++) {
        WipeOutput *wo = &st->outs[i];
        if (frames[i]) ext_image_copy_capture_frame_v1_destroy(frames[i]);
        if (sesses[i]) ext_image_copy_capture_session_v1_destroy(sesses[i]);
        if (srcs[i]) ext_image_capture_source_v1_destroy(srcs[i]);
        if (maps[i] && cf[i].ready) {
            uint32_t *px = (uint32_t *)maps[i];
            size_t count = (size_t)cs[i].w * (size_t)cs[i].h;
            if (cs[i].wl_fmt == WL_SHM_FORMAT_ABGR8888 || cs[i].wl_fmt == WL_SHM_FORMAT_XBGR8888) {
                for (size_t k = 0; k < count; k++) {
                    uint32_t v = px[k];
                    px[k] = 0xFF000000u | ((v & 0xFFu) << 16u) | (v & 0x0000FF00u) | ((v >> 16u) & 0xFFu);
                }
            } else if (cs[i].wl_fmt == WL_SHM_FORMAT_XRGB8888) {
                for (size_t k = 0; k < count; k++) px[k] |= 0xFF000000u;
            }
            wo->pixels = px;
            wo->buf_size = sizes[i];
            wo->w = cs[i].w;
            wo->h = cs[i].h;
            wo->buf = disp_bufs[i];
            wo->active = true;
            if (cap_bufs[i] != disp_bufs[i]) wl_buffer_destroy(cap_bufs[i]);
            any_ok = true;
        } else if (maps[i]) {
            if (cap_bufs[i] && cap_bufs[i] != disp_bufs[i]) wl_buffer_destroy(cap_bufs[i]);
            if (disp_bufs[i]) wl_buffer_destroy(disp_bufs[i]);
            munmap(maps[i], sizes[i]);
        }
    }
    return any_ok;
}

void evo_wipe_clear(void) {
    for (uint32_t i = 0; i < g_wipe.out_count; i++) {
        WipeOutput *wo = &g_wipe.outs[i];
        if (wo->vp) { wipe_vp_destroy(wo->vp); wo->vp = NULL; }
        if (wo->ls) { wipe_ls_destroy(wo->ls); wo->ls = NULL; }
        if (wo->surf) { wl_surface_destroy(wo->surf); wo->surf = NULL; }
        if (wo->buf) { wl_buffer_destroy(wo->buf); wo->buf = NULL; }
        if (wo->pixels && wo->buf_size > 0u) {
            munmap(wo->pixels, wo->buf_size);
            wo->pixels = NULL;
            wo->buf_size = 0u;
        }
        if (wo->xdg_out) { wipe_xo_destroy(wo->xdg_out); wo->xdg_out = NULL; }
        if (wo->out) { wl_output_destroy(wo->out); wo->out = NULL; }
    }
    if (g_wipe.xdg_out_mgr) { wipe_xo_mgr_destroy(g_wipe.xdg_out_mgr); g_wipe.xdg_out_mgr = NULL; }
    if (g_wipe.cap_mgr) { ext_image_copy_capture_manager_v1_destroy(g_wipe.cap_mgr); g_wipe.cap_mgr = NULL; }
    if (g_wipe.src_mgr) { ext_output_image_capture_source_manager_v1_destroy(g_wipe.src_mgr); g_wipe.src_mgr = NULL; }
    if (g_wipe.viewporter) { wipe_viewporter_destroy(g_wipe.viewporter); g_wipe.viewporter = NULL; }
    if (g_wipe.layer_shell) { wipe_ls_destroy_shell(g_wipe.layer_shell); g_wipe.layer_shell = NULL; }
    if (g_wipe.shm) { wl_shm_destroy(g_wipe.shm); g_wipe.shm = NULL; }
    if (g_wipe.comp) { wl_compositor_destroy(g_wipe.comp); g_wipe.comp = NULL; }
    if (g_wipe.reg) { wl_registry_destroy(g_wipe.reg); g_wipe.reg = NULL; }
    if (g_wipe.dpy) {
        wl_display_flush(g_wipe.dpy);
        wl_display_disconnect(g_wipe.dpy);
        g_wipe.dpy = NULL;
    }
    memset(&g_wipe, 0, sizeof(g_wipe));
}

int32_t evo_wipe_freeze(void) {
    evo_wipe_clear();
    g_wipe.dpy = wl_display_connect(NULL);
    if (!g_wipe.dpy) return -1;
    g_wipe.reg = wl_display_get_registry(g_wipe.dpy);
    if (!g_wipe.reg) { evo_wipe_clear(); return -1; }
    wl_registry_add_listener(g_wipe.reg, &wipe_reg_listener, &g_wipe);
    if (wl_display_roundtrip(g_wipe.dpy) < 0 || wl_display_roundtrip(g_wipe.dpy) < 0) {
        evo_wipe_clear();
        return -1;
    }
    if (!g_wipe.comp || !g_wipe.shm || !g_wipe.layer_shell || !g_wipe.src_mgr || !g_wipe.cap_mgr || g_wipe.out_count == 0u) {
        evo_wipe_clear();
        return -1;
    }
    if (g_wipe.xdg_out_mgr) {
        for (uint32_t i = 0; i < g_wipe.out_count; i++) {
            WipeOutput *wo = &g_wipe.outs[i];
            if (wo->out) {
                wo->xdg_out = wipe_xo_get(g_wipe.xdg_out_mgr, wo->out);
                if (wo->xdg_out) wl_proxy_add_listener((struct wl_proxy *)wo->xdg_out, (void (**)(void))&wipe_xo_cbs, wo);
            }
        }
    }

    if (!capture_all_outputs_parallel(&g_wipe)) {
        evo_wipe_clear();
        return -1;
    }

    struct wl_region *empty_reg = wl_compositor_create_region(g_wipe.comp);
    for (uint32_t i = 0; i < g_wipe.out_count; i++) {
        WipeOutput *wo = &g_wipe.outs[i];
        if (!wo->active) continue;
        wo->surf = wl_compositor_create_surface(g_wipe.comp);
        if (!wo->surf) { wo->active = false; continue; }
        if (empty_reg) wl_surface_set_input_region(wo->surf, empty_reg);
        /* Layer 3 = OVERLAY, anchor 15 = TOP|BOTTOM|LEFT|RIGHT, exclusive_zone = -1 */
        wo->ls = wipe_ls_create(g_wipe.layer_shell, wo->surf, wo->out, 3u, "evo-wipe");
        if (!wo->ls) { wo->active = false; continue; }
        wipe_ls_set_anchor(wo->ls, 15u);
        wipe_ls_set_size(wo->ls, 0u, 0u);
        wipe_ls_set_exclusive_zone(wo->ls, -1);
        wipe_ls_set_keyboard(wo->ls, 0u);
        wl_proxy_add_listener((struct wl_proxy *)wo->ls, (void (**)(void))&wipe_ls_listener, wo);
        wl_surface_commit(wo->surf);
    }
    if (empty_reg) wl_region_destroy(empty_reg);

    if (wl_display_roundtrip(g_wipe.dpy) < 0) {
        evo_wipe_clear();
        return -1;
    }

    int32_t mapped = 0;
    for (uint32_t i = 0; i < g_wipe.out_count; i++) {
        WipeOutput *wo = &g_wipe.outs[i];
        if (!wo->active || !wo->configured) continue;
        if (g_wipe.viewporter && wo->cfg_w > 0u && wo->cfg_h > 0u) {
            wo->vp = wipe_vp_get(g_wipe.viewporter, wo->surf);
            if (wo->vp) wipe_vp_set_dest(wo->vp, (int32_t)wo->cfg_w, (int32_t)wo->cfg_h);
        } else if (wo->scale > 1) {
            wl_surface_set_buffer_scale(wo->surf, wo->scale);
        }
        wl_surface_attach(wo->surf, wo->buf, 0, 0);
        wl_surface_damage_buffer(wo->surf, 0, 0, (int32_t)wo->w, (int32_t)wo->h);
        wl_surface_commit(wo->surf);
        mapped++;
    }
    if (mapped == 0) {
        evo_wipe_clear();
        return -1;
    }
    wl_display_flush(g_wipe.dpy);
    g_wipe.frozen = true;
    g_wipe.wiping = false;
    return mapped;
}

int32_t evo_wipe_begin(int32_t dir, uint32_t accent_rgb24, uint32_t duration_ms) {
    if (!g_wipe.frozen || !g_wipe.dpy) return -1;
    g_wipe.dir = dir >= 0 ? -1 : 1;
    g_wipe.accent_rgb24 = accent_rgb24 & 0x00FFFFFFu;
    g_wipe.start_ns = wipe_now_ns();

    int32_t min_x = INT32_MAX;
    int32_t max_x = INT32_MIN;
    int32_t max_single_w = 0;
    for (uint32_t i = 0; i < g_wipe.out_count; i++) {
        WipeOutput *wo = &g_wipe.outs[i];
        wo->prev_clear_x = 0u;
        wo->cleared = false;
        if (!wo->active || !wo->configured) continue;
        int32_t lw = wo->log_w > 0 ? wo->log_w : (wo->cfg_w > 0u ? (int32_t)wo->cfg_w : (int32_t)wo->w);
        if (lw > max_single_w) max_single_w = lw;
        if (wo->gx < min_x) min_x = wo->gx;
        if (wo->gx + lw > max_x) max_x = wo->gx + lw;
    }
    if (min_x >= max_x) {
        g_wipe.global_min_x = 0;
        g_wipe.global_span = max_single_w > 0 ? (double)max_single_w : 1920.0;
    } else {
        g_wipe.global_min_x = min_x;
        g_wipe.global_span = (double)(max_x - min_x);
    }

    /* Scale duration gently for wide multi-monitor canvases so the beam glides briskly across bezels */
    uint32_t dms = duration_ms < 60u ? 60u : (duration_ms > 2000u ? 2000u : duration_ms);
    if (max_single_w > 0 && g_wipe.global_span > (double)max_single_w * 1.25) {
        double mult = 1.0 + 0.16 * ((g_wipe.global_span / (double)max_single_w) - 1.0);
        if (mult > 1.32) mult = 1.32;
        dms = (uint32_t)((double)dms * mult);
    }
    g_wipe.dur_ns = (uint64_t)dms * 1000000ULL;
    g_wipe.wiping = true;
    return 0;
}

int32_t evo_wipe_step(void) {
    if (!g_wipe.wiping || !g_wipe.dpy) return 0;
    uint64_t now = wipe_now_ns();
    uint64_t elapsed = now >= g_wipe.start_ns ? (now - g_wipe.start_ns) : 0ULL;
    double t = g_wipe.dur_ns > 0ULL ? (double)elapsed / (double)g_wipe.dur_ns : 1.0;
    if (t >= 1.0) {
        evo_wipe_clear();
        return 0;
    }
    /* Smooth quadratic ease-in-out so multi-monitor sweeps glide evenly across every bezel */
    double eased = (t < 0.5) ? (2.0 * t * t) : (1.0 - 2.0 * (1.0 - t) * (1.0 - t));

    uint32_t beam_solid = 0xFF000000u | g_wipe.accent_rgb24;
    uint32_t ar = (g_wipe.accent_rgb24 >> 16u) & 0xFFu;
    uint32_t ag = (g_wipe.accent_rgb24 >> 8u) & 0xFFu;
    uint32_t ab = g_wipe.accent_rgb24 & 0xFFu;
    uint32_t beam_glow = (0x8Cu << 24u) | (((ar * 140u) >> 8u) << 16u) | (((ag * 140u) >> 8u) << 8u) | ((ab * 140u) >> 8u);

    double front_gx = (g_wipe.dir >= 0)
        ? ((double)g_wipe.global_min_x + g_wipe.global_span * (1.0 - eased))
        : ((double)g_wipe.global_min_x + g_wipe.global_span * eased);

    for (uint32_t i = 0; i < g_wipe.out_count; i++) {
        WipeOutput *wo = &g_wipe.outs[i];
        if (!wo->active || !wo->configured || !wo->pixels || wo->cleared) continue;
        uint32_t w = wo->w;
        uint32_t h = wo->h;
        double lw = wo->log_w > 0 ? (double)wo->log_w : (wo->cfg_w > 0u ? (double)wo->cfg_w : (double)w);
        double ox0 = (double)wo->gx;
        double ox1 = ox0 + lw;

        uint32_t cur = 0u;
        bool finish_mon = false;
        if (g_wipe.dir >= 0) {
            if (front_gx >= ox1) continue;
            if (front_gx <= ox0) {
                cur = w;
                finish_mon = true;
            } else {
                cur = (uint32_t)(((ox1 - front_gx) / lw) * (double)w);
                if (cur > w) cur = w;
            }
        } else {
            if (front_gx <= ox0) continue;
            if (front_gx >= ox1) {
                cur = w;
                finish_mon = true;
            } else {
                cur = (uint32_t)(((front_gx - ox0) / lw) * (double)w);
                if (cur > w) cur = w;
            }
        }

        uint32_t prev = wo->prev_clear_x;
        if (!finish_mon && cur <= prev) continue;

        uint32_t beam_w = 5u;
        uint32_t glow_w = 6u;
        uint32_t clear_from = prev > (beam_w + glow_w) ? (prev - beam_w - glow_w) : 0u;
        if (g_wipe.dir >= 0) {
            uint32_t x_clear_start = w - cur;
            uint32_t x_clear_end = w - clear_from;
            uint32_t beam_end = finish_mon ? 0u : x_clear_start;
            uint32_t beam_start = beam_end > beam_w ? (beam_end - beam_w) : 0u;
            uint32_t glow_start = x_clear_start;
            uint32_t glow_end = finish_mon ? x_clear_start : ((x_clear_start + glow_w < w) ? (x_clear_start + glow_w) : w);
            for (uint32_t y = 0; y < h; y++) {
                uint32_t *row = wo->pixels + (size_t)y * (size_t)w;
                if (x_clear_end > x_clear_start) {
                    memset(row + x_clear_start, 0, (size_t)(x_clear_end - x_clear_start) * 4u);
                }
                for (uint32_t x = beam_start; x < beam_end; x++) row[x] = beam_solid;
                for (uint32_t x = glow_start; x < glow_end; x++) row[x] = beam_glow;
            }
            uint32_t dmg_x = finish_mon ? x_clear_start : beam_start;
            uint32_t dmg_end = x_clear_end > glow_end ? x_clear_end : glow_end;
            wl_surface_attach(wo->surf, wo->buf, 0, 0);
            wl_surface_damage_buffer(wo->surf, (int32_t)dmg_x, 0, (int32_t)(dmg_end - dmg_x), (int32_t)h);
            wl_surface_commit(wo->surf);
        } else {
            uint32_t x_clear_start = clear_from;
            uint32_t x_clear_end = cur;
            uint32_t beam_start = cur;
            uint32_t beam_end = finish_mon ? cur : ((cur + beam_w < w) ? (cur + beam_w) : w);
            uint32_t glow_end = cur;
            uint32_t glow_start = finish_mon ? cur : (cur > glow_w ? (cur - glow_w) : 0u);
            for (uint32_t y = 0; y < h; y++) {
                uint32_t *row = wo->pixels + (size_t)y * (size_t)w;
                if (x_clear_end > x_clear_start) {
                    memset(row + x_clear_start, 0, (size_t)(x_clear_end - x_clear_start) * 4u);
                }
                for (uint32_t x = glow_start; x < glow_end; x++) row[x] = beam_glow;
                for (uint32_t x = beam_start; x < beam_end; x++) row[x] = beam_solid;
            }
            uint32_t dmg_x = x_clear_start < glow_start ? x_clear_start : glow_start;
            uint32_t dmg_end = beam_end > x_clear_end ? beam_end : x_clear_end;
            wl_surface_attach(wo->surf, wo->buf, 0, 0);
            wl_surface_damage_buffer(wo->surf, (int32_t)dmg_x, 0, (int32_t)(dmg_end - dmg_x), (int32_t)h);
            wl_surface_commit(wo->surf);
        }
        wo->prev_clear_x = cur;
        if (finish_mon) wo->cleared = true;
    }

    wl_display_dispatch_pending(g_wipe.dpy);
    wl_display_flush(g_wipe.dpy);
    return 1;
}
