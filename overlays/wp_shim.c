/*
 * evodesk zero-VRAM Wayland wallpaper shim (zwlr_layer_shell_v1 + wl_shm).
 *
 * Replaces 4 permanent wgpu layer-shell windows (~1.05 GiB VRAM) with native
 * wl_shm background surfaces. Outputs sharing identical dimensions share a
 * single backing memfd (14.7 MiB total across 4x 2560x1440 monitors) with
 * distinct per-surface wl_buffer handles, zero mapped RAM retained in evodesk,
 * and automatic output hotplug handling.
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
#include <unistd.h>
#include <wayland-client.h>

extern bool evo_wp_load_cached_or_webp(
    uint32_t *dst_xrgb, uint32_t dst_w, uint32_t dst_h,
    uint32_t bg_rgb24, const char *img_path, const char *cache_dir);
extern void evo_wp_store_cache(
    const uint32_t *src_xrgb, uint32_t dst_w, uint32_t dst_h,
    uint32_t bg_rgb24, const char *img_path, const char *cache_dir);

#define MAX_WP_OUTPUTS 16

/* ---- Local wlr-layer-shell-unstable-v1 protocol descriptors ----
 * Static/file-local wl_interface definitions avoid symbol collisions with
 * Blood pkg/ui's bundled layer-shell protocol object in the same binary.
 */

struct wp_layer_shell;
struct wp_layer_surface;

static const struct wl_interface wp_zwlr_layer_surface_v1_interface;

static const struct wl_interface *wp_layer_types[] = {
    NULL,
    NULL,
    NULL,
    NULL,
    &wp_zwlr_layer_surface_v1_interface,
    &wl_surface_interface,
    &wl_output_interface,
    NULL,
    NULL,
    NULL,
};

static const struct wl_message wp_layer_shell_requests[] = {
    { "get_layer_surface", "no?ous", wp_layer_types + 4 },
    { "destroy", "3", wp_layer_types + 0 },
};

static const struct wl_interface wp_zwlr_layer_shell_v1_interface = {
    "zwlr_layer_shell_v1", 4,
    2, wp_layer_shell_requests,
    0, NULL,
};

static const struct wl_message wp_layer_surface_requests[] = {
    { "set_size", "uu", wp_layer_types + 0 },
    { "set_anchor", "u", wp_layer_types + 0 },
    { "set_exclusive_zone", "i", wp_layer_types + 0 },
    { "set_margin", "iiii", wp_layer_types + 0 },
    { "set_keyboard_interactivity", "u", wp_layer_types + 0 },
    { "get_popup", "o", wp_layer_types + 9 },
    { "ack_configure", "u", wp_layer_types + 0 },
    { "destroy", "", wp_layer_types + 0 },
    { "set_layer", "2u", wp_layer_types + 0 },
};

static const struct wl_message wp_layer_surface_events[] = {
    { "configure", "uuu", wp_layer_types + 0 },
    { "closed", "", wp_layer_types + 0 },
};

static const struct wl_interface wp_zwlr_layer_surface_v1_interface = {
    "zwlr_layer_surface_v1", 4,
    9, wp_layer_surface_requests,
    2, wp_layer_surface_events,
};

struct wp_layer_surface_listener {
    void (*configure)(void *data, struct wp_layer_surface *surf,
                      uint32_t serial, uint32_t width, uint32_t height);
    void (*closed)(void *data, struct wp_layer_surface *surf);
};

static struct wp_layer_surface *wp_layer_shell_get_surface(
    struct wp_layer_shell *shell,
    struct wl_surface *surface,
    struct wl_output *output,
    uint32_t layer,
    const char *ns
) {
    struct wl_proxy *id = wl_proxy_marshal_flags(
        (struct wl_proxy *)shell, 0, &wp_zwlr_layer_surface_v1_interface,
        wl_proxy_get_version((struct wl_proxy *)shell), 0,
        NULL, surface, output, layer, ns);
    return (struct wp_layer_surface *)id;
}

static void wp_layer_shell_destroy(struct wp_layer_shell *shell) {
    if (!shell) return;
    uint32_t ver = wl_proxy_get_version((struct wl_proxy *)shell);
    if (ver >= 3) {
        wl_proxy_marshal_flags((struct wl_proxy *)shell, 1, NULL, ver, WL_MARSHAL_FLAG_DESTROY);
    } else {
        wl_proxy_destroy((struct wl_proxy *)shell);
    }
}

static void wp_ls_set_size(struct wp_layer_surface *s, uint32_t w, uint32_t h) {
    wl_proxy_marshal_flags((struct wl_proxy *)s, 0, NULL, wl_proxy_get_version((struct wl_proxy *)s), 0, w, h);
}

static void wp_ls_set_anchor(struct wp_layer_surface *s, uint32_t anchor) {
    wl_proxy_marshal_flags((struct wl_proxy *)s, 1, NULL, wl_proxy_get_version((struct wl_proxy *)s), 0, anchor);
}

static void wp_ls_set_exclusive_zone(struct wp_layer_surface *s, int32_t zone) {
    wl_proxy_marshal_flags((struct wl_proxy *)s, 2, NULL, wl_proxy_get_version((struct wl_proxy *)s), 0, zone);
}

static void wp_ls_set_keyboard_interactivity(struct wp_layer_surface *s, uint32_t mode) {
    wl_proxy_marshal_flags((struct wl_proxy *)s, 4, NULL, wl_proxy_get_version((struct wl_proxy *)s), 0, mode);
}

static void wp_ls_ack_configure(struct wp_layer_surface *s, uint32_t serial) {
    wl_proxy_marshal_flags((struct wl_proxy *)s, 6, NULL, wl_proxy_get_version((struct wl_proxy *)s), 0, serial);
}

static void wp_ls_destroy(struct wp_layer_surface *s) {
    if (!s) return;
    wl_proxy_marshal_flags((struct wl_proxy *)s, 7, NULL, wl_proxy_get_version((struct wl_proxy *)s), WL_MARSHAL_FLAG_DESTROY);
}

/* ---- State ---- */

typedef struct WpBuffer WpBuffer;
struct WpBuffer {
    struct wl_buffer *buf;
    bool released;
    bool retired;
    WpBuffer *next;
    WpBuffer *prev;
};

typedef struct WpApp WpApp;

typedef struct {
    WpApp *app;
    uint32_t reg_name;
    struct wl_output *wl_out;
    struct wl_surface *surface;
    struct wp_layer_surface *lsurf;
    WpBuffer *active_buf;
    uint32_t width;
    uint32_t height;
    bool in_use;
    bool configured;
    bool needs_draw;
} WpOutput;

struct WpApp {
    struct wl_display *dpy;
    struct wl_registry *reg;
    struct wl_compositor *compositor;
    struct wl_shm *shm;
    struct wp_layer_shell *layer_shell;
    WpOutput outputs[MAX_WP_OUTPUTS];
    WpBuffer *retired_head;
    bool needs_redraw;
    bool outputs_changed;
};

static WpApp g_wp;
static bool g_wp_inited = false;

/* ---- Buffer lifecycle ---- */

static void retired_unlink(WpBuffer *wb) {
    if (wb->prev) wb->prev->next = wb->next;
    else if (g_wp.retired_head == wb) g_wp.retired_head = wb->next;
    if (wb->next) wb->next->prev = wb->prev;
    wb->prev = NULL;
    wb->next = NULL;
}

static void retired_push(WpBuffer *wb) {
    wb->retired = true;
    wb->prev = NULL;
    wb->next = g_wp.retired_head;
    if (g_wp.retired_head) g_wp.retired_head->prev = wb;
    g_wp.retired_head = wb;
}

static void on_buffer_release(void *data, struct wl_buffer *wl_buf) {
    (void)wl_buf;
    WpBuffer *wb = (WpBuffer *)data;
    if (!wb) return;
    wb->released = true;
    if (wb->retired) {
        retired_unlink(wb);
        if (wb->buf) wl_buffer_destroy(wb->buf);
        free(wb);
    }
}

static const struct wl_buffer_listener wp_buffer_listener = {
    .release = on_buffer_release,
};

static void retire_output_buffer(WpOutput *out) {
    WpBuffer *old = out->active_buf;
    out->active_buf = NULL;
    if (!old) return;
    if (old->released) {
        if (old->buf) wl_buffer_destroy(old->buf);
        free(old);
    } else {
        retired_push(old);
    }
}

/* ---- Output surface lifecycle ---- */

static void on_ls_configure(void *data, struct wp_layer_surface *lsurf,
                            uint32_t serial, uint32_t width, uint32_t height) {
    WpOutput *out = (WpOutput *)data;
    wp_ls_ack_configure(lsurf, serial);
    if (!out || !out->in_use) return;
    if (width > 0 && height > 0) {
        bool changed = !out->configured || out->width != width || out->height != height;
        out->width = width;
        out->height = height;
        out->configured = true;
        if (changed) {
            out->needs_draw = true;
            out->app->needs_redraw = true;
        }
    }
}

static void teardown_output_surface(WpOutput *out) {
    retire_output_buffer(out);
    if (out->lsurf) {
        wp_ls_destroy(out->lsurf);
        out->lsurf = NULL;
    }
    if (out->surface) {
        wl_surface_destroy(out->surface);
        out->surface = NULL;
    }
    out->configured = false;
    out->needs_draw = false;
}

static void on_ls_closed(void *data, struct wp_layer_surface *lsurf) {
    (void)lsurf;
    WpOutput *out = (WpOutput *)data;
    if (!out || !out->in_use) return;
    teardown_output_surface(out);
}

static const struct wp_layer_surface_listener wp_ls_listener = {
    .configure = on_ls_configure,
    .closed = on_ls_closed,
};

static void attach_surface_for_output(WpOutput *out) {
    WpApp *app = out->app;
    if (!out->in_use || out->surface || !app->compositor || !app->layer_shell) return;
    out->surface = wl_compositor_create_surface(app->compositor);
    if (!out->surface) return;
    struct wl_region *empty = wl_compositor_create_region(app->compositor);
    if (empty) {
        wl_surface_set_input_region(out->surface, empty);
        wl_region_destroy(empty);
    }
    out->lsurf = wp_layer_shell_get_surface(
        app->layer_shell, out->surface, out->wl_out, 0 /* BACKGROUND */, "evo-sys-wallpaper");
    if (!out->lsurf) {
        wl_surface_destroy(out->surface);
        out->surface = NULL;
        return;
    }
    wl_proxy_add_listener((struct wl_proxy *)out->lsurf, (void (**)(void))&wp_ls_listener, out);
    wp_ls_set_anchor(out->lsurf, 1u | 2u | 4u | 8u);
    wp_ls_set_size(out->lsurf, 0, 0);
    wp_ls_set_exclusive_zone(out->lsurf, -1);
    wp_ls_set_keyboard_interactivity(out->lsurf, 0);
    wl_surface_commit(out->surface);
}

static void teardown_output(WpOutput *out) {
    teardown_output_surface(out);
    if (out->wl_out) {
        wl_output_destroy(out->wl_out);
        out->wl_out = NULL;
    }
    out->in_use = false;
    out->reg_name = 0;
    out->width = 0;
    out->height = 0;
}

static void on_reg_global(void *data, struct wl_registry *reg, uint32_t name,
                          const char *iface, uint32_t ver) {
    WpApp *app = (WpApp *)data;
    if (strcmp(iface, wl_compositor_interface.name) == 0 && !app->compositor) {
        uint32_t bind_v = ver < 4 ? ver : 4;
        app->compositor = wl_registry_bind(reg, name, &wl_compositor_interface, bind_v);
    } else if (strcmp(iface, wl_shm_interface.name) == 0 && !app->shm) {
        app->shm = wl_registry_bind(reg, name, &wl_shm_interface, 1);
    } else if (strcmp(iface, wp_zwlr_layer_shell_v1_interface.name) == 0 && !app->layer_shell) {
        uint32_t bind_v = ver < 4 ? ver : 4;
        app->layer_shell = wl_registry_bind(reg, name, &wp_zwlr_layer_shell_v1_interface, bind_v);
    } else if (strcmp(iface, wl_output_interface.name) == 0) {
        for (int i = 0; i < MAX_WP_OUTPUTS; i++) {
            if (!app->outputs[i].in_use) {
                WpOutput *o = &app->outputs[i];
                memset(o, 0, sizeof(*o));
                o->app = app;
                o->reg_name = name;
                o->in_use = true;
                uint32_t bind_v = ver < 3 ? ver : 3;
                o->wl_out = wl_registry_bind(reg, name, &wl_output_interface, bind_v);
                app->outputs_changed = true;
                attach_surface_for_output(o);
                break;
            }
        }
    }
}

static void on_reg_remove(void *data, struct wl_registry *reg, uint32_t name) {
    (void)reg;
    WpApp *app = (WpApp *)data;
    for (int i = 0; i < MAX_WP_OUTPUTS; i++) {
        if (app->outputs[i].in_use && app->outputs[i].reg_name == name) {
            teardown_output(&app->outputs[i]);
            app->outputs_changed = true;
            break;
        }
    }
}

static const struct wl_registry_listener wp_reg_listener = {
    .global = on_reg_global,
    .global_remove = on_reg_remove,
};

/* ---- Pixel rendering (fast cover-crop bilinear RGBA -> XRGB8888) ---- */

static int create_shm_file(size_t size) {
    int fd = memfd_create("evodesk-wp", MFD_CLOEXEC);
    if (fd < 0) return -1;
    if (ftruncate(fd, (off_t)size) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static inline uint32_t blend_over_bg(uint8_t r, uint8_t g, uint8_t b, uint8_t a,
                                     uint32_t bg_r, uint32_t bg_g, uint32_t bg_b) {
    if (a == 255) {
        return 0xFF000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
    }
    uint32_t ia = 255u - (uint32_t)a;
    uint32_t or_ = ((uint32_t)r * a + bg_r * ia + 127u) / 255u;
    uint32_t og = ((uint32_t)g * a + bg_g * ia + 127u) / 255u;
    uint32_t ob = ((uint32_t)b * a + bg_b * ia + 127u) / 255u;
    return 0xFF000000u | (or_ << 16) | (og << 8) | ob;
}

static void render_pixels_xrgb(
    uint32_t *dst, uint32_t dst_w, uint32_t dst_h,
    uint32_t bg_rgb24,
    const uint8_t *rgba, uint32_t img_w, uint32_t img_h
) {
    uint32_t bg_px = 0xFF000000u | (bg_rgb24 & 0x00FFFFFFu);
    uint32_t bg_r = (bg_rgb24 >> 16) & 0xFFu;
    uint32_t bg_g = (bg_rgb24 >> 8) & 0xFFu;
    uint32_t bg_b = bg_rgb24 & 0xFFu;

    if (!rgba || img_w == 0 || img_h == 0) {
        size_t n = (size_t)dst_w * (size_t)dst_h;
        for (size_t i = 0; i < n; i++) dst[i] = bg_px;
        return;
    }

    if (img_w == dst_w && img_h == dst_h) {
        size_t n = (size_t)dst_w * (size_t)dst_h;
        for (size_t i = 0; i < n; i++) {
            const uint8_t *p = rgba + i * 4u;
            dst[i] = blend_over_bg(p[0], p[1], p[2], p[3], bg_r, bg_g, bg_b);
        }
        return;
    }

    /* Aspect-fill (cover crop) with bilinear interpolation */
    double sx = (double)dst_w / (double)img_w;
    double sy = (double)dst_h / (double)img_h;
    double sc = sx > sy ? sx : sy;
    double inv_sc = 1.0 / sc;
    double src_vis_w = (double)dst_w * inv_sc;
    double src_vis_h = (double)dst_h * inv_sc;
    double off_x = ((double)img_w - src_vis_w) * 0.5;
    double off_y = ((double)img_h - src_vis_h) * 0.5;

    int32_t max_x = (int32_t)img_w - 1;
    int32_t max_y = (int32_t)img_h - 1;

    /* Precompute X lookup tables to avoid per-pixel float math in inner loop */
    uint32_t *x0_tab = malloc((size_t)dst_w * sizeof(uint32_t));
    uint32_t *x1_tab = malloc((size_t)dst_w * sizeof(uint32_t));
    uint32_t *wx_tab = malloc((size_t)dst_w * sizeof(uint32_t));
    if (!x0_tab || !x1_tab || !wx_tab) {
        free(x0_tab); free(x1_tab); free(wx_tab);
        size_t n = (size_t)dst_w * (size_t)dst_h;
        for (size_t i = 0; i < n; i++) dst[i] = bg_px;
        return;
    }
    for (uint32_t x = 0; x < dst_w; x++) {
        double fx = off_x + ((double)x + 0.5) * inv_sc - 0.5;
        if (fx < 0.0) fx = 0.0;
        if (fx > (double)max_x) fx = (double)max_x;
        int32_t ix = (int32_t)fx;
        int32_t ix1 = ix < max_x ? ix + 1 : max_x;
        x0_tab[x] = (uint32_t)ix * 4u;
        x1_tab[x] = (uint32_t)ix1 * 4u;
        wx_tab[x] = (uint32_t)((fx - (double)ix) * 256.0 + 0.5);
    }

    size_t src_stride = (size_t)img_w * 4u;
    for (uint32_t y = 0; y < dst_h; y++) {
        double fy = off_y + ((double)y + 0.5) * inv_sc - 0.5;
        if (fy < 0.0) fy = 0.0;
        if (fy > (double)max_y) fy = (double)max_y;
        int32_t iy = (int32_t)fy;
        int32_t iy1 = iy < max_y ? iy + 1 : max_y;
        uint32_t wy = (uint32_t)((fy - (double)iy) * 256.0 + 0.5);
        uint32_t iwy = 256u - wy;
        const uint8_t *row0 = rgba + (size_t)iy * src_stride;
        const uint8_t *row1 = rgba + (size_t)iy1 * src_stride;
        uint32_t *out_row = dst + (size_t)y * (size_t)dst_w;

        for (uint32_t x = 0; x < dst_w; x++) {
            uint32_t o0 = x0_tab[x];
            uint32_t o1 = x1_tab[x];
            uint32_t wx = wx_tab[x];
            uint32_t iwx = 256u - wx;
            uint32_t w00 = iwx * iwy;
            uint32_t w10 = wx * iwy;
            uint32_t w01 = iwx * wy;
            uint32_t w11 = wx * wy;
            const uint8_t *p00 = row0 + o0;
            const uint8_t *p10 = row0 + o1;
            const uint8_t *p01 = row1 + o0;
            const uint8_t *p11 = row1 + o1;
            uint8_t r = (uint8_t)((p00[0]*w00 + p10[0]*w10 + p01[0]*w01 + p11[0]*w11 + 32768u) >> 16);
            uint8_t g = (uint8_t)((p00[1]*w00 + p10[1]*w10 + p01[1]*w01 + p11[1]*w11 + 32768u) >> 16);
            uint8_t b = (uint8_t)((p00[2]*w00 + p10[2]*w10 + p01[2]*w01 + p11[2]*w11 + 32768u) >> 16);
            uint8_t a = (uint8_t)((p00[3]*w00 + p10[3]*w10 + p01[3]*w01 + p11[3]*w11 + 32768u) >> 16);
            out_row[x] = blend_over_bg(r, g, b, a, bg_r, bg_g, bg_b);
        }
    }

    free(x0_tab);
    free(x1_tab);
    free(wx_tab);
}

/* ---- Public FFI API ---- */

void evo_wp_close(void);

int32_t evo_wp_init(void) {
    if (g_wp_inited) return 0;
    memset(&g_wp, 0, sizeof(g_wp));
    g_wp.dpy = wl_display_connect(NULL);
    if (!g_wp.dpy) return -1;
    g_wp.reg = wl_display_get_registry(g_wp.dpy);
    if (!g_wp.reg) {
        wl_display_disconnect(g_wp.dpy);
        memset(&g_wp, 0, sizeof(g_wp));
        return -1;
    }
    wl_registry_add_listener(g_wp.reg, &wp_reg_listener, &g_wp);
    g_wp_inited = true;
    if (wl_display_roundtrip(g_wp.dpy) < 0 || !g_wp.compositor || !g_wp.shm || !g_wp.layer_shell) {
        evo_wp_close();
        return -1;
    }

    /* Ensure surfaces exist for any wl_outputs announced before compositor/layer_shell */
    for (int i = 0; i < MAX_WP_OUTPUTS; i++) {
        if (g_wp.outputs[i].in_use && !g_wp.outputs[i].surface) {
            attach_surface_for_output(&g_wp.outputs[i]);
        }
    }
    if (wl_display_roundtrip(g_wp.dpy) < 0) {
        evo_wp_close();
        return -1;
    }
    return 0;
}

int32_t evo_wp_fd(void) {
    if (!g_wp_inited || !g_wp.dpy) return -1;
    return wl_display_get_fd(g_wp.dpy);
}

/*
 * Pump pending non-blocking Wayland events.
 * Returns:
 *   1 if any output was newly configured/resized and needs evo_wp_set_image()
 *   0 if idle / no redraw needed
 *  -1 if the Wayland connection failed
 */
int32_t evo_wp_dispatch(void) {
    if (!g_wp_inited || !g_wp.dpy) return -1;
    while (wl_display_prepare_read(g_wp.dpy) != 0) {
        if (wl_display_dispatch_pending(g_wp.dpy) < 0) return -1;
    }
    if (wl_display_flush(g_wp.dpy) < 0 && errno != EAGAIN) {
        wl_display_cancel_read(g_wp.dpy);
        return -1;
    }
    struct pollfd pfd = { .fd = wl_display_get_fd(g_wp.dpy), .events = POLLIN };
    int pr = poll(&pfd, 1, 0);
    if (pr > 0 && (pfd.revents & (POLLERR | POLLHUP | POLLNVAL))) {
        wl_display_cancel_read(g_wp.dpy);
        return -1;
    }
    if (pr > 0 && (pfd.revents & POLLIN)) {
        if (wl_display_read_events(g_wp.dpy) < 0) return -1;
    } else {
        wl_display_cancel_read(g_wp.dpy);
    }
    if (wl_display_dispatch_pending(g_wp.dpy) < 0) return -1;

    for (int i = 0; i < MAX_WP_OUTPUTS; i++) {
        if (g_wp.outputs[i].in_use && !g_wp.outputs[i].surface) {
            attach_surface_for_output(&g_wp.outputs[i]);
        }
    }
    (void)wl_display_flush(g_wp.dpy);

    if (g_wp.needs_redraw) {
        g_wp.needs_redraw = false;
        g_wp.outputs_changed = false;
        return 1;
    }
    if (g_wp.outputs_changed) {
        g_wp.outputs_changed = false;
        return 2;
    }
    return 0;
}

static void copy_cstr(char *dst, size_t dst_sz, const uint8_t *src, uint64_t len) {
    if (!dst || dst_sz == 0) return;
    size_t n = (src && len > 0) ? (size_t)len : 0;
    if (n >= dst_sz) n = dst_sz - 1;
    if (n > 0) memcpy(dst, src, n);
    dst[n] = '\0';
}

static int32_t wp_commit_outputs(
    uint32_t bg_rgb24,
    const uint8_t *src_rgba, uint32_t img_w, uint32_t img_h,
    const char *img_path, const char *cache_dir, bool use_cache_only
) {
    if (!g_wp_inited || !g_wp.dpy || !g_wp.shm) return -1;

    bool done[MAX_WP_OUTPUTS];
    memset(done, 0, sizeof(done));

    /* Group configured outputs by identical (width, height) so they share one memfd */
    for (int i = 0; i < MAX_WP_OUTPUTS; i++) {
        if (done[i]) continue;
        WpOutput *o = &g_wp.outputs[i];
        if (!o->in_use || !o->configured || !o->surface || o->width == 0 || o->height == 0) {
            done[i] = true;
            continue;
        }
        uint32_t w = o->width;
        uint32_t h = o->height;
        uint64_t stride64 = (uint64_t)w * 4ULL;
        uint64_t size64 = stride64 * (uint64_t)h;
        if (w > 16384u || h > 16384u || size64 == 0ULL || size64 > (uint64_t)INT32_MAX) {
            done[i] = true;
            continue;
        }
        uint32_t stride = (uint32_t)stride64;
        size_t size = (size_t)size64;

        int fd = create_shm_file(size);
        if (fd < 0) { done[i] = true; continue; }
        uint32_t *pixels = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (pixels == MAP_FAILED) { close(fd); done[i] = true; continue; }

        if (use_cache_only) {
            if (!evo_wp_load_cached_or_webp(pixels, w, h, bg_rgb24, img_path, cache_dir)) {
                munmap(pixels, size);
                close(fd);
                return 1;
            }
        } else {
            render_pixels_xrgb(pixels, w, h, bg_rgb24, src_rgba, img_w, img_h);
            if (src_rgba && img_path && *img_path && cache_dir && *cache_dir) {
                evo_wp_store_cache(pixels, w, h, bg_rgb24, img_path, cache_dir);
            }
        }
        munmap(pixels, size);

        struct wl_shm_pool *pool = wl_shm_create_pool(g_wp.shm, fd, (int32_t)size);
        close(fd);
        if (!pool) { done[i] = true; continue; }

        for (int j = i; j < MAX_WP_OUTPUTS; j++) {
            if (done[j]) continue;
            WpOutput *oj = &g_wp.outputs[j];
            if (!oj->in_use || !oj->configured || !oj->surface) continue;
            if (oj->width != w || oj->height != h) continue;
            done[j] = true;

            WpBuffer *wb = calloc(1, sizeof(*wb));
            if (!wb) continue;
            wb->buf = wl_shm_pool_create_buffer(pool, 0, (int32_t)w, (int32_t)h,
                                                (int32_t)stride, WL_SHM_FORMAT_XRGB8888);
            if (!wb->buf) { free(wb); continue; }
            wl_buffer_add_listener(wb->buf, &wp_buffer_listener, wb);
            wl_surface_attach(oj->surface, wb->buf, 0, 0);
            if (wl_proxy_get_version((struct wl_proxy *)oj->surface) >= 4) {
                wl_surface_damage_buffer(oj->surface, 0, 0, (int32_t)w, (int32_t)h);
            } else {
                wl_surface_damage(oj->surface, 0, 0, (int32_t)w, (int32_t)h);
            }
            wl_surface_commit(oj->surface);
            retire_output_buffer(oj);
            oj->active_buf = wb;
            oj->needs_draw = false;
        }

        wl_shm_pool_destroy(pool);
    }

    g_wp.needs_redraw = false;
    (void)wl_display_flush(g_wp.dpy);
    return 0;
}

int32_t evo_wp_set_file(
    uint32_t bg_rgb24,
    const uint8_t *path, uint64_t path_len,
    const uint8_t *cache_dir, uint64_t cache_dir_len
) {
    char pbuf[512], cbuf[512];
    copy_cstr(pbuf, sizeof(pbuf), path, path_len);
    copy_cstr(cbuf, sizeof(cbuf), cache_dir, cache_dir_len);
    if (!pbuf[0]) return 1;
    return wp_commit_outputs(bg_rgb24, NULL, 0, 0, pbuf, cbuf, true);
}

int32_t evo_wp_set_image(
    uint32_t bg_rgb24,
    const uint8_t *rgba, uint64_t rgba_len,
    uint32_t img_w, uint32_t img_h,
    const uint8_t *path, uint64_t path_len,
    const uint8_t *cache_dir, uint64_t cache_dir_len
) {
    const uint8_t *src = NULL;
    if (rgba && img_w > 0 && img_h > 0) {
        uint64_t need = (uint64_t)img_w * (uint64_t)img_h * 4u;
        if (rgba_len >= need) src = rgba;
    }
    char pbuf[512], cbuf[512];
    copy_cstr(pbuf, sizeof(pbuf), path, path_len);
    copy_cstr(cbuf, sizeof(cbuf), cache_dir, cache_dir_len);
    return wp_commit_outputs(bg_rgb24, src, img_w, img_h, pbuf, cbuf, false);
}

void evo_wp_close(void) {
    if (!g_wp_inited) return;
    for (int i = 0; i < MAX_WP_OUTPUTS; i++) {
        if (g_wp.outputs[i].in_use) {
            teardown_output(&g_wp.outputs[i]);
        }
    }
    while (g_wp.retired_head) {
        WpBuffer *wb = g_wp.retired_head;
        retired_unlink(wb);
        if (wb->buf) wl_buffer_destroy(wb->buf);
        free(wb);
    }
    if (g_wp.layer_shell) {
        wp_layer_shell_destroy(g_wp.layer_shell);
        g_wp.layer_shell = NULL;
    }
    if (g_wp.shm) {
        wl_shm_destroy(g_wp.shm);
        g_wp.shm = NULL;
    }
    if (g_wp.compositor) {
        wl_compositor_destroy(g_wp.compositor);
        g_wp.compositor = NULL;
    }
    if (g_wp.reg) {
        wl_registry_destroy(g_wp.reg);
        g_wp.reg = NULL;
    }
    if (g_wp.dpy) {
        wl_display_disconnect(g_wp.dpy);
        g_wp.dpy = NULL;
    }
    g_wp_inited = false;
}
