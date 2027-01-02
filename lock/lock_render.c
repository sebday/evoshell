/*
 * evolock PAM worker + wl_shm/Cairo rendering helpers.
 */
#include "lock_internal.h"

/* ---- Helpers ---- */

static double ch_r(uint32_t rgb) { return ((rgb >> 16) & 0xFF) / 255.0; }
static double ch_g(uint32_t rgb) { return ((rgb >> 8) & 0xFF) / 255.0; }
static double ch_b(uint32_t rgb) { return (rgb & 0xFF) / 255.0; }

int64_t lock_monotonic_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (int64_t)ts.tv_sec * 1000 + (int64_t)(ts.tv_nsec / 1000000);
}

static int create_shm_file(size_t size) {
    int fd = memfd_create("evolock-shm", MFD_CLOEXEC);
    if (fd < 0) return -1;
    if (ftruncate(fd, (off_t)size) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static void rounded_rect(cairo_t *cr, double x, double y, double w, double h, double r) {
    if (r < 0.0) r = 0.0;
    if (r > h * 0.5) r = h * 0.5;
    if (r > w * 0.5) r = w * 0.5;
    double deg = M_PI / 180.0;
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -90 * deg, 0 * deg);
    cairo_arc(cr, x + w - r, y + h - r, r, 0 * deg, 90 * deg);
    cairo_arc(cr, x + r, y + h - r, r, 90 * deg, 180 * deg);
    cairo_arc(cr, x + r, y + r, r, 180 * deg, 270 * deg);
    cairo_close_path(cr);
}

/* ---- PAM Authentication ---- */

typedef struct {
    char pw[MAX_PW_LEN];
} PamConvData;

static int pam_conv_cb(int num_msg, const struct pam_message **msg,
                       struct pam_response **resp, void *appdata_ptr) {
    PamConvData *d = (PamConvData *)appdata_ptr;
    if (num_msg <= 0 || !d) return PAM_CONV_ERR;
    struct pam_response *r = calloc((size_t)num_msg, sizeof(struct pam_response));
    if (!r) return PAM_BUF_ERR;
    for (int i = 0; i < num_msg; i++) {
        if (msg[i]->msg_style == PAM_PROMPT_ECHO_OFF || msg[i]->msg_style == PAM_PROMPT_ECHO_ON) {
            r[i].resp = strdup(d->pw);
            if (!r[i].resp) {
                for (int j = 0; j < i; j++) {
                    if (r[j].resp) {
                        explicit_bzero(r[j].resp, strlen(r[j].resp));
                        free(r[j].resp);
                    }
                }
                free(r);
                return PAM_BUF_ERR;
            }
            r[i].resp_retcode = 0;
        }
    }
    *resp = r;
    return PAM_SUCCESS;
}

static bool verify_pam_password(const char *user, const char *pam_dir, const char *pw) {
    PamConvData conv_data;
    memset(&conv_data, 0, sizeof(conv_data));
    snprintf(conv_data.pw, sizeof(conv_data.pw), "%s", pw ? pw : "");

    struct pam_conv conv = { .conv = pam_conv_cb, .appdata_ptr = &conv_data };
    pam_handle_t *pamh = NULL;
    int rc = PAM_AUTH_ERR;

    if (pam_dir && pam_dir[0]) {
        rc = pam_start_confdir("evolock-password", user, &conv, pam_dir, &pamh);
    }
    if (rc != PAM_SUCCESS || !pamh) {
        if (pamh) { pam_end(pamh, rc); pamh = NULL; }
        rc = pam_start("login", user, &conv, &pamh);
    }
    bool ok = false;
    if (rc == PAM_SUCCESS && pamh) {
        rc = pam_authenticate(pamh, PAM_SILENT);
        if (rc == PAM_SUCCESS) {
            rc = pam_acct_mgmt(pamh, PAM_SILENT);
            ok = (rc == PAM_SUCCESS || rc == PAM_NEW_AUTHTOK_REQD);
        }
        pam_end(pamh, rc);
    }
    explicit_bzero(&conv_data, sizeof(conv_data));
    return ok;
}

typedef struct {
    LockApp *app;
    char pw[MAX_PW_LEN];
} AuthThreadArg;

static void *auth_worker(void *arg) {
    AuthThreadArg *ta = (AuthThreadArg *)arg;
    LockApp *app = ta->app;
    bool ok = verify_pam_password(app->user, app->pam_dir, ta->pw);
    explicit_bzero(ta->pw, sizeof(ta->pw));
    free(ta);

    pthread_mutex_lock(&app->mu);
    app->auth_running = false;
    app->auth_result = ok ? 1 : -1;
    pthread_mutex_unlock(&app->mu);

    uint8_t b = 1;
    (void)write(app->wake_pipe[1], &b, 1);
    return NULL;
}

void lock_start_auth(LockApp *app) {
    pthread_mutex_lock(&app->mu);
    if (app->auth_running || app->pw_len == 0) {
        pthread_mutex_unlock(&app->mu);
        return;
    }
    pthread_mutex_unlock(&app->mu);

    if (app->auth_thread_valid) {
        pthread_join(app->auth_thread, NULL);
        app->auth_thread_valid = false;
    }

    pthread_mutex_lock(&app->mu);
    if (app->auth_running || app->pw_len == 0) {
        pthread_mutex_unlock(&app->mu);
        return;
    }
    AuthThreadArg *ta = calloc(1, sizeof(AuthThreadArg));
    if (!ta) {
        pthread_mutex_unlock(&app->mu);
        return;
    }
    ta->app = app;
    memcpy(ta->pw, app->password, app->pw_len);
    ta->pw[app->pw_len] = '\0';

    explicit_bzero(app->password, sizeof(app->password));
    app->pw_len = 0;
    app->error_msg[0] = '\0';
    app->auth_running = true;
    app->auth_result = 0;
    pthread_mutex_unlock(&app->mu);

    if (pthread_create(&app->auth_thread, NULL, auth_worker, ta) == 0) {
        app->auth_thread_valid = true;
    } else {
        explicit_bzero(ta->pw, sizeof(ta->pw));
        free(ta);
        pthread_mutex_lock(&app->mu);
        app->auth_running = false;
        app->auth_result = -1;
        pthread_mutex_unlock(&app->mu);
    }
}

/* ---- Rendering ---- */

static size_t count_utf8_codepoints(const char *s, size_t len) {
    size_t n = 0;
    for (size_t i = 0; i < len; i++) {
        if ((((unsigned char)s[i]) & 0xC0) != 0x80) n++;
    }
    return n;
}

void lock_mark_all_dirty(LockApp *app) {
    for (int i = 0; i < MAX_OUTPUTS; i++) {
        if (app->outputs[i].in_use) {
            app->outputs[i].dirty = true;
        }
    }
}

bool lock_any_output_dirty(const LockApp *app) {
    for (int i = 0; i < MAX_OUTPUTS; i++) {
        if (app->outputs[i].in_use && app->outputs[i].configured && app->outputs[i].dirty) {
            return true;
        }
    }
    return false;
}

static void destroy_shm_buf(LockShmBuf *sb) {
    if (!sb) return;
    if (sb->cr) cairo_destroy(sb->cr);
    if (sb->surf) cairo_surface_destroy(sb->surf);
    if (sb->buf) wl_buffer_destroy(sb->buf);
    if (sb->data && sb->data != MAP_FAILED && sb->size > 0) {
        munmap(sb->data, sb->size);
    }
    free(sb);
}

static void on_shm_buf_release(void *data, struct wl_buffer *buf) {
    (void)buf;
    LockShmBuf *sb = (LockShmBuf *)data;
    if (!sb) return;
    sb->busy = false;
    if (sb->retired) {
        destroy_shm_buf(sb);
    }
}

static const struct wl_buffer_listener g_buf_listener = {
    .release = on_shm_buf_release,
};

static LockShmBuf *create_shm_buf(struct wl_shm *shm, uint32_t buf_w, uint32_t buf_h) {
    if (buf_w == 0 || buf_h == 0 || buf_w > 16384u || buf_h > 16384u) return NULL;
    uint32_t stride = buf_w * 4u;
    size_t size = (size_t)stride * (size_t)buf_h;
    if (size > (size_t)INT32_MAX) return NULL;
    int fd = create_shm_file(size);
    if (fd < 0) return NULL;

    uint8_t *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (data == MAP_FAILED) {
        close(fd);
        return NULL;
    }

    LockShmBuf *sb = calloc(1, sizeof(LockShmBuf));
    if (!sb) {
        munmap(data, size);
        close(fd);
        return NULL;
    }

    struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, (int32_t)size);
    close(fd);
    if (!pool) {
        munmap(data, size);
        free(sb);
        return NULL;
    }
    sb->buf = wl_shm_pool_create_buffer(pool, 0, (int32_t)buf_w, (int32_t)buf_h, (int32_t)stride, WL_SHM_FORMAT_ARGB8888);
    wl_shm_pool_destroy(pool);
    if (!sb->buf) {
        munmap(data, size);
        free(sb);
        return NULL;
    }

    wl_buffer_add_listener(sb->buf, &g_buf_listener, sb);
    sb->data = data;
    sb->size = size;
    sb->stride = stride;
    sb->buf_w = buf_w;
    sb->buf_h = buf_h;
    sb->surf = cairo_image_surface_create_for_data(data, CAIRO_FORMAT_ARGB32, (int)buf_w, (int)buf_h, (int)stride);
    sb->cr = cairo_create(sb->surf);
    if (cairo_surface_status(sb->surf) != CAIRO_STATUS_SUCCESS || cairo_status(sb->cr) != CAIRO_STATUS_SUCCESS) {
        destroy_shm_buf(sb);
        return NULL;
    }
    return sb;
}

void lock_reset_output_buffers(LockOutput *out, bool force_free) {
    free(out->bg_cache);
    out->bg_cache = NULL;
    out->cache_w = 0;
    out->cache_h = 0;
    out->cache_scale = 0;
    out->patch_x = 0;
    out->patch_y = 0;
    out->patch_w = 0;
    out->patch_h = 0;
    out->patch_stride = 0;
    out->committed_once = false;
    for (int i = 0; i < 2; i++) {
        LockShmBuf *sb = out->slots[i];
        out->slots[i] = NULL;
        if (!sb) continue;
        if (!force_free && sb->busy) {
            sb->retired = true;
        } else {
            destroy_shm_buf(sb);
        }
    }
}

static void paint_full_backdrop(const LockOutput *out, cairo_t *cr, uint32_t w, uint32_t h, int32_t scale) {
    LockApp *app = out->app;
    cairo_save(cr);
    if (scale > 1) {
        cairo_scale(cr, (double)scale, (double)scale);
    }

    /* 1. Solid theme backdrop */
    cairo_set_source_rgb(cr, ch_r(app->pal.bg), ch_g(app->pal.bg), ch_b(app->pal.bg));
    cairo_paint(cr);

    /* 2. Pre-decoded, blurred, and pre-converted BGRA wallpaper (cover-fit) */
    if (app->bg_surf && app->bg_w > 0 && app->bg_h > 0) {
        double sx = (double)w / (double)app->bg_w;
        double sy = (double)h / (double)app->bg_h;
        double sc = sx > sy ? sx : sy;
        double dw = (double)app->bg_w * sc;
        double dh = (double)app->bg_h * sc;
        double ox = ((double)w - dw) * 0.5;
        double oy = ((double)h - dh) * 0.5;
        cairo_save(cr);
        cairo_translate(cr, ox, oy);
        cairo_scale(cr, sc, sc);
        cairo_set_source_surface(cr, app->bg_surf, 0, 0);
        cairo_paint(cr);
        cairo_restore(cr);

        /* Subtle dark tint for crisp input legibility */
        cairo_set_source_rgba(cr, ch_r(app->pal.bg), ch_g(app->pal.bg), ch_b(app->pal.bg), 0.24);
        cairo_paint(cr);
    }

    cairo_restore(cr);
}

static void capture_backdrop_patch(LockOutput *out, const LockShmBuf *sb,
                                   int32_t bx, int32_t by, int32_t bw, int32_t bh) {
    if (bw <= 0 || bh <= 0) return;
    uint32_t pstride = (uint32_t)bw * 4u;
    size_t psize = (size_t)pstride * (size_t)bh;
    uint8_t *patch = malloc(psize);
    if (!patch) return;

    size_t x_off = (size_t)bx * 4u;
    for (int32_t row = 0; row < bh; row++) {
        size_t src_off = (size_t)(by + row) * (size_t)sb->stride + x_off;
        memcpy(patch + (size_t)row * (size_t)pstride, sb->data + src_off, (size_t)pstride);
    }
    free(out->bg_cache);
    out->bg_cache = patch;
    out->patch_x = bx;
    out->patch_y = by;
    out->patch_w = bw;
    out->patch_h = bh;
    out->patch_stride = pstride;
}

void lock_render_output(LockOutput *out) {
    LockApp *app = out->app;
    if (!out->in_use || !out->configured || out->width == 0 || out->height == 0 || !app->shm) return;
    out->dirty = false;

    int32_t scale = out->scale > 0 ? out->scale : 1;
    if (scale > 8) scale = 8;
    bool can_scale = wl_proxy_get_version((struct wl_proxy *)out->surface) >= WL_SURFACE_SET_BUFFER_SCALE_SINCE_VERSION;
    if (!can_scale) scale = 1;

    uint32_t w = out->width;
    uint32_t h = out->height;
    uint32_t buf_w = w * (uint32_t)scale;
    uint32_t buf_h = h * (uint32_t)scale;

    if (out->cache_w != buf_w || out->cache_h != buf_h || out->cache_scale != scale) {
        lock_reset_output_buffers(out, false);
        out->cache_w = buf_w;
        out->cache_h = buf_h;
        out->cache_scale = scale;
    }

    /* Pick a non-busy persistent SHM slot (fall back to a one-shot retired buffer if both are busy) */
    LockShmBuf *sb = NULL;
    for (int i = 0; i < 2; i++) {
        if (out->slots[i] && !out->slots[i]->busy) {
            sb = out->slots[i];
            break;
        }
    }
    if (!sb) {
        for (int i = 0; i < 2; i++) {
            if (!out->slots[i]) {
                out->slots[i] = create_shm_buf(app->shm, buf_w, buf_h);
                sb = out->slots[i];
                break;
            }
        }
    }
    if (!sb) {
        sb = create_shm_buf(app->shm, buf_w, buf_h);
        if (!sb) return;
        sb->retired = true;
    }

    /* Input box geometry (381x67, 3px border) and padded pixel damage rectangle */
    double fw = 381.0;
    double fh = 67.0;
    double fx = ((double)w - fw) * 0.5;
    double fy = ((double)h - fh) * 0.5;
    double rad = (double)app->pal.radius;

    int32_t pad = 6;
    int32_t lx0 = (int32_t)floor(fx) - pad;
    int32_t ly0 = (int32_t)floor(fy) - pad;
    int32_t lx1 = (int32_t)ceil(fx + fw) + pad;
    int32_t ly1 = (int32_t)ceil(fy + fh) + pad;
    if (lx0 < 0) lx0 = 0;
    if (ly0 < 0) ly0 = 0;
    if (lx1 > (int32_t)w) lx1 = (int32_t)w;
    if (ly1 > (int32_t)h) ly1 = (int32_t)h;

    int32_t bx = lx0 * scale;
    int32_t by = ly0 * scale;
    int32_t bw = (lx1 - lx0) * scale;
    int32_t bh = (ly1 - ly0) * scale;
    if (bw < 0) bw = 0;
    if (bh < 0) bh = 0;
    if (bx + bw > (int32_t)buf_w) bw = (int32_t)buf_w - bx;
    if (by + bh > (int32_t)buf_h) bh = (int32_t)buf_h - by;

    bool full_damage = !out->committed_once;
    if (!sb->has_backdrop) {
        paint_full_backdrop(out, sb->cr, w, h, scale);
        cairo_surface_flush(sb->surf);
        sb->has_backdrop = true;
        if (!out->bg_cache || out->patch_x != bx || out->patch_y != by
            || out->patch_w != bw || out->patch_h != bh) {
            capture_backdrop_patch(out, sb, bx, by, bw, bh);
        }
    } else if (bw > 0 && bh > 0) {
        if (out->bg_cache && out->patch_x == bx && out->patch_y == by
            && out->patch_w == bw && out->patch_h == bh) {
            /* Restore only the ~400x80 box patch from the compact cached patch (sub-millisecond) */
            size_t row_bytes = (size_t)out->patch_stride;
            size_t x_off = (size_t)bx * 4u;
            for (int32_t row = 0; row < bh; row++) {
                size_t dst_off = (size_t)(by + row) * (size_t)sb->stride + x_off;
                memcpy(sb->data + dst_off, out->bg_cache + (size_t)row * row_bytes, row_bytes);
            }
            cairo_surface_mark_dirty_rectangle(sb->surf, bx, by, bw, bh);
        } else {
            cairo_save(sb->cr);
            cairo_rectangle(sb->cr, (double)bx, (double)by, (double)bw, (double)bh);
            cairo_clip(sb->cr);
            paint_full_backdrop(out, sb->cr, w, h, scale);
            cairo_restore(sb->cr);
        }
    }

    cairo_t *cr = sb->cr;
    cairo_save(cr);
    if (scale > 1) {
        cairo_scale(cr, (double)scale, (double)scale);
    }

    pthread_mutex_lock(&app->mu);
    bool checking = app->auth_running;
    size_t dots = count_utf8_codepoints(app->password, app->pw_len);
    char err_copy[128];
    snprintf(err_copy, sizeof(err_copy), "%s", app->error_msg);
    pthread_mutex_unlock(&app->mu);

    bool has_err = (err_copy[0] != '\0');
    uint32_t border_rgb = has_err ? app->pal.error : app->pal.accent;

    rounded_rect(cr, fx, fy, fw, fh, rad);
    cairo_set_source_rgba(cr, ch_r(app->pal.bg), ch_g(app->pal.bg), ch_b(app->pal.bg), 0.94);
    cairo_fill_preserve(cr);
    cairo_set_source_rgb(cr, ch_r(border_rgb), ch_g(border_rgb), ch_b(border_rgb));
    cairo_set_line_width(cr, 3.0);
    cairo_stroke(cr);

    if (dots > 0) {
        /* Draw centered password dots, auto-scaling when long */
        double dot_r = 7.0;
        double gap = 10.0;
        double total_w = (double)dots * (dot_r * 2.0) + (double)(dots - 1) * gap;
        double avail = fw - 44.0;
        if (total_w > avail && total_w > 0.0) {
            double k = avail / total_w;
            dot_r *= k;
            gap *= k;
            if (dot_r < 2.2) dot_r = 2.2;
            total_w = (double)dots * (dot_r * 2.0) + (double)(dots - 1) * gap;
        }
        double start_x = fx + (fw - total_w) * 0.5 + dot_r;
        double cy = fy + fh * 0.5;
        cairo_save(cr);
        rounded_rect(cr, fx + 6.0, fy + 4.0, fw - 12.0, fh - 8.0, rad > 4.0 ? rad - 4.0 : 0.0);
        cairo_clip(cr);
        cairo_set_source_rgb(cr, ch_r(app->pal.fg), ch_g(app->pal.fg), ch_b(app->pal.fg));
        for (size_t i = 0; i < dots; i++) {
            double cx = start_x + (double)i * (dot_r * 2.0 + gap);
            cairo_new_sub_path(cr);
            cairo_arc(cr, cx, cy, dot_r, 0, 2.0 * M_PI);
            cairo_fill(cr);
        }
        cairo_restore(cr);
    } else {
        const char *label = checking ? "Checking..." : (has_err ? err_copy : "Enter Password");
        uint32_t txt_rgb = checking ? app->pal.fg : (has_err ? app->pal.error : app->pal.muted);
        const char *font_fam = app->pal.font_family[0] ? app->pal.font_family : "monospace";
        double font_sz = (app->pal.font_px > 6.0f && app->pal.font_px < 64.0f) ? (double)app->pal.font_px : 18.67;
        cairo_select_font_face(cr, font_fam,
            has_err ? CAIRO_FONT_SLANT_ITALIC : CAIRO_FONT_SLANT_NORMAL,
            CAIRO_FONT_WEIGHT_BOLD);
        cairo_set_font_size(cr, font_sz);
        cairo_text_extents_t ext;
        cairo_text_extents(cr, label, &ext);
        double tx = fx + (fw - ext.width) * 0.5 - ext.x_bearing;
        double ty = fy + (fh - ext.height) * 0.5 - ext.y_bearing;
        cairo_set_source_rgb(cr, ch_r(txt_rgb), ch_g(txt_rgb), ch_b(txt_rgb));
        cairo_move_to(cr, tx, ty);
        cairo_show_text(cr, label);
    }

    cairo_restore(cr);
    cairo_surface_flush(sb->surf);

    sb->busy = true;
    if (can_scale) {
        wl_surface_set_buffer_scale(out->surface, scale);
    }
    wl_surface_attach(out->surface, sb->buf, 0, 0);
    if (full_damage) {
        wl_surface_damage_buffer(out->surface, 0, 0, (int32_t)buf_w, (int32_t)buf_h);
    } else if (bw > 0 && bh > 0) {
        wl_surface_damage_buffer(out->surface, bx, by, bw, bh);
    }
    wl_surface_commit(out->surface);
    out->committed_once = true;
}
