/*
 * evolock C shim: Wayland ext-session-lock-v1 event loop, input listeners, and FFI entrypoints.
 * Rendering and PAM worker helpers live in lock_render.c.
 */
#include "lock_internal.h"

/* ---- Wayland Listeners ---- */

static void on_out_geometry(void *d, struct wl_output *o, int32_t x, int32_t y,
    int32_t pw, int32_t ph, int32_t sub, const char *make, const char *model, int32_t tr) {
    (void)d; (void)o; (void)x; (void)y; (void)pw; (void)ph; (void)sub; (void)make; (void)model; (void)tr;
}
static void on_out_mode(void *d, struct wl_output *o, uint32_t flags, int32_t w, int32_t h, int32_t r) {
    (void)d; (void)o; (void)flags; (void)w; (void)h; (void)r;
}
static void on_out_done(void *d, struct wl_output *o) { (void)d; (void)o; }
static void on_out_scale(void *d, struct wl_output *o, int32_t factor) {
    (void)o;
    LockOutput *out = (LockOutput *)d;
    if (!out || !out->in_use) return;
    int32_t s = factor > 0 ? factor : 1;
    if (s > 8) s = 8;
    if (out->scale != s) {
        out->scale = s;
        out->dirty = true;
    }
}
static void on_out_name(void *d, struct wl_output *o, const char *name) { (void)d; (void)o; (void)name; }
static void on_out_description(void *d, struct wl_output *o, const char *desc) { (void)d; (void)o; (void)desc; }

static const struct wl_output_listener g_out_listener = {
    .geometry = on_out_geometry,
    .mode = on_out_mode,
    .done = on_out_done,
    .scale = on_out_scale,
    .name = on_out_name,
    .description = on_out_description,
};

static void on_lock_surface_configure(void *data, struct ext_session_lock_surface_v1 *ls,
                                      uint32_t serial, uint32_t width, uint32_t height) {
    LockOutput *out = (LockOutput *)data;
    ext_session_lock_surface_v1_ack_configure(ls, serial);
    out->width = width;
    out->height = height;
    out->configured = true;
    out->dirty = true;
    lock_render_output(out);
}

static const struct ext_session_lock_surface_v1_listener g_lock_surface_listener = {
    .configure = on_lock_surface_configure,
};

static void create_lock_surface_for(LockApp *app, LockOutput *out) {
    if (!app->lock || !app->compositor || !out->wl_out || out->lock_surface) return;
    out->surface = wl_compositor_create_surface(app->compositor);
    out->lock_surface = ext_session_lock_v1_get_lock_surface(app->lock, out->surface, out->wl_out);
    ext_session_lock_surface_v1_add_listener(out->lock_surface, &g_lock_surface_listener, out);
}

static void on_lock_locked(void *data, struct ext_session_lock_v1 *lock) {
    (void)lock;
    LockApp *app = (LockApp *)data;
    app->locked_ack = true;
    lock_mark_all_dirty(app);
}

static void on_lock_finished(void *data, struct ext_session_lock_v1 *lock) {
    (void)lock;
    LockApp *app = (LockApp *)data;
    app->finished = true;
}

static const struct ext_session_lock_v1_listener g_lock_listener = {
    .locked = on_lock_locked,
    .finished = on_lock_finished,
};

/* ---- Keyboard Input (xkbcommon) ---- */

static void on_kbd_keymap(void *data, struct wl_keyboard *kbd, uint32_t format, int32_t fd, uint32_t size) {
    (void)kbd;
    LockApp *app = (LockApp *)data;
    if (format != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 || size == 0) {
        close(fd);
        return;
    }
    char *map = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (map == MAP_FAILED) return;

    struct xkb_keymap *km = xkb_keymap_new_from_string(app->xkb_ctx, map, XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS);
    munmap(map, size);
    if (!km) return;

    struct xkb_state *st = xkb_state_new(km);
    if (!st) {
        xkb_keymap_unref(km);
        return;
    }
    if (app->xkb_state) xkb_state_unref(app->xkb_state);
    if (app->xkb_keymap) xkb_keymap_unref(app->xkb_keymap);
    app->xkb_keymap = km;
    app->xkb_state = st;
}

static void on_kbd_enter(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf, struct wl_array *keys) {
    (void)d; (void)k; (void)s; (void)sf; (void)keys;
}
static void on_kbd_leave(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf) {
    (void)k; (void)s; (void)sf;
    LockApp *app = (LockApp *)d;
    if (app) app->repeat_active = false;
}
static void on_kbd_repeat(void *d, struct wl_keyboard *k, int32_t rate, int32_t delay) {
    (void)k;
    LockApp *app = (LockApp *)d;
    if (!app) return;
    app->repeat_rate = rate;
    app->repeat_delay = delay > 0 ? delay : 400;
}

static void delete_last_codepoint(LockApp *app) {
    if (app->pw_len == 0) return;
    size_t cut = app->pw_len - 1;
    while (cut > 0 && (((unsigned char)app->password[cut]) & 0xC0) == 0x80) cut--;
    explicit_bzero(app->password + cut, app->pw_len - cut);
    app->pw_len = cut;
    app->error_msg[0] = '\0';
    lock_mark_all_dirty(app);
}

static void on_kbd_modifiers(void *data, struct wl_keyboard *kbd, uint32_t serial,
                             uint32_t mods_depressed, uint32_t mods_latched, uint32_t mods_locked, uint32_t group) {
    (void)kbd; (void)serial;
    LockApp *app = (LockApp *)data;
    if (app->xkb_state) {
        xkb_state_update_mask(app->xkb_state, mods_depressed, mods_latched, mods_locked, 0, 0, group);
    }
}

static void on_kbd_key(void *data, struct wl_keyboard *kbd, uint32_t serial, uint32_t time, uint32_t key, uint32_t state) {
    (void)kbd; (void)serial; (void)time;
    LockApp *app = (LockApp *)data;
    if (state == WL_KEYBOARD_KEY_STATE_RELEASED) {
        if (app->repeat_active && app->repeat_key == key) {
            app->repeat_active = false;
        }
        return;
    }
    if (state != WL_KEYBOARD_KEY_STATE_PRESSED || !app->xkb_state) return;

    app->repeat_active = false;

    pthread_mutex_lock(&app->mu);
    bool busy = app->auth_running;
    pthread_mutex_unlock(&app->mu);
    if (busy) return;

    xkb_keycode_t kc = key + 8;
    xkb_keysym_t sym = xkb_state_key_get_one_sym(app->xkb_state, kc);
    bool ctrl = xkb_state_mod_name_is_active(app->xkb_state, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0;

    if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) {
        lock_start_auth(app);
        lock_mark_all_dirty(app);
        return;
    }
    if (sym == XKB_KEY_Escape || (ctrl && (sym == XKB_KEY_u || sym == XKB_KEY_U))) {
        explicit_bzero(app->password, sizeof(app->password));
        app->pw_len = 0;
        app->error_msg[0] = '\0';
        lock_mark_all_dirty(app);
        return;
    }
    if (sym == XKB_KEY_BackSpace) {
        delete_last_codepoint(app);
        if (app->repeat_rate > 0) {
            app->repeat_active = true;
            app->repeat_key = key;
            app->repeat_next_ms = lock_monotonic_ms() + (int64_t)(app->repeat_delay > 0 ? app->repeat_delay : 400);
        }
        return;
    }
    if (ctrl) return;

    char utf8[32];
    int n = xkb_state_key_get_utf8(app->xkb_state, kc, utf8, sizeof(utf8));
    if (n > 0 && (size_t)n < sizeof(utf8) && (unsigned char)utf8[0] >= 0x20 && (unsigned char)utf8[0] != 0x7F) {
        if (app->pw_len + (size_t)n < MAX_PW_LEN - 1) {
            memcpy(app->password + app->pw_len, utf8, (size_t)n);
            app->pw_len += (size_t)n;
            app->password[app->pw_len] = '\0';
            app->error_msg[0] = '\0';
            lock_mark_all_dirty(app);
        }
    }
    explicit_bzero(utf8, sizeof(utf8));
}

static const struct wl_keyboard_listener g_kbd_listener = {
    .keymap = on_kbd_keymap,
    .enter = on_kbd_enter,
    .leave = on_kbd_leave,
    .key = on_kbd_key,
    .modifiers = on_kbd_modifiers,
    .repeat_info = on_kbd_repeat,
};

static void on_seat_caps(void *data, struct wl_seat *seat, uint32_t caps) {
    LockApp *app = (LockApp *)data;
    if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !app->keyboard) {
        app->keyboard = wl_seat_get_keyboard(seat);
        wl_keyboard_add_listener(app->keyboard, &g_kbd_listener, app);
    } else if (!(caps & WL_SEAT_CAPABILITY_KEYBOARD) && app->keyboard) {
        wl_keyboard_destroy(app->keyboard);
        app->keyboard = NULL;
    }
}
static void on_seat_name(void *d, struct wl_seat *s, const char *n) { (void)d; (void)s; (void)n; }

static const struct wl_seat_listener g_seat_listener = {
    .capabilities = on_seat_caps,
    .name = on_seat_name,
};

static void on_reg_global(void *data, struct wl_registry *reg, uint32_t name, const char *iface, uint32_t ver) {
    LockApp *app = (LockApp *)data;
    if (strcmp(iface, wl_compositor_interface.name) == 0) {
        app->compositor = wl_registry_bind(reg, name, &wl_compositor_interface, ver >= 4 ? 4 : ver);
    } else if (strcmp(iface, wl_shm_interface.name) == 0) {
        app->shm = wl_registry_bind(reg, name, &wl_shm_interface, 1);
    } else if (strcmp(iface, wl_seat_interface.name) == 0 && !app->seat) {
        app->seat = wl_registry_bind(reg, name, &wl_seat_interface, ver >= 5 ? 5 : ver);
        wl_seat_add_listener(app->seat, &g_seat_listener, app);
    } else if (strcmp(iface, ext_session_lock_manager_v1_interface.name) == 0) {
        app->lock_mgr = wl_registry_bind(reg, name, &ext_session_lock_manager_v1_interface, 1);
    } else if (strcmp(iface, wl_output_interface.name) == 0) {
        LockOutput *o = NULL;
        for (int i = 0; i < MAX_OUTPUTS; i++) {
            if (!app->outputs[i].in_use) {
                o = &app->outputs[i];
                break;
            }
        }
        if (!o) return;
        memset(o, 0, sizeof(*o));
        o->app = app;
        o->reg_name = name;
        o->scale = 1;
        o->in_use = true;
        o->wl_out = wl_registry_bind(reg, name, &wl_output_interface, ver >= 4 ? 4 : ver);
        if (o->wl_out) {
            wl_output_add_listener(o->wl_out, &g_out_listener, o);
        }
        if (app->lock) {
            create_lock_surface_for(app, o);
        }
    }
}

static void on_reg_remove(void *data, struct wl_registry *reg, uint32_t name) {
    (void)reg;
    LockApp *app = (LockApp *)data;
    for (int i = 0; i < MAX_OUTPUTS; i++) {
        if (app->outputs[i].in_use && app->outputs[i].reg_name == name) {
            if (app->outputs[i].lock_surface) ext_session_lock_surface_v1_destroy(app->outputs[i].lock_surface);
            if (app->outputs[i].surface) wl_surface_destroy(app->outputs[i].surface);
            if (app->outputs[i].wl_out) wl_output_destroy(app->outputs[i].wl_out);
            lock_reset_output_buffers(&app->outputs[i], true);
            memset(&app->outputs[i], 0, sizeof(LockOutput));
            break;
        }
    }
}

static const struct wl_registry_listener g_reg_listener = {
    .global = on_reg_global,
    .global_remove = on_reg_remove,
};

/* ---- Exported FFI Symbols ---- */

int32_t evo_lock_pam_ready(const uint8_t *pam_dir, uint64_t pam_dir_len) {
    if (pam_dir && pam_dir_len > 0 && pam_dir_len < 480) {
        char path[512];
        memcpy(path, pam_dir, (size_t)pam_dir_len);
        snprintf(path + pam_dir_len, sizeof(path) - (size_t)pam_dir_len, "/evolock-password");
        if (access(path, R_OK) == 0) return 1;
    }
    return access("/etc/pam.d/login", R_OK) == 0 ? 1 : 0;
}

int32_t evo_lock_run(
    const uint8_t *user, uint64_t user_len,
    const uint8_t *pam_dir, uint64_t pam_dir_len,
    const uint8_t *font_family, uint64_t font_family_len,
    float font_px,
    uint32_t bg_rgb, uint32_t fg_rgb, uint32_t accent_rgb, uint32_t err_rgb, uint32_t muted_rgb,
    float corner_radius,
    const uint8_t *bg_rgba, uint64_t bg_rgba_len,
    uint32_t bg_w, uint32_t bg_h
) {
    if (!evo_lock_pam_ready(pam_dir, pam_dir_len)) return -2;

    LockApp app;
    memset(&app, 0, sizeof(app));
    struct passwd *pw = getpwuid(geteuid());
    if (pw && pw->pw_name && pw->pw_name[0]) {
        snprintf(app.user, sizeof(app.user), "%s", pw->pw_name);
    } else if (user && user_len > 0 && user_len < 120) {
        memcpy(app.user, user, (size_t)user_len);
        app.user[user_len] = '\0';
    } else {
        return -1;
    }
    if (pam_dir && pam_dir_len > 0 && pam_dir_len < sizeof(app.pam_dir) - 1) {
        memcpy(app.pam_dir, pam_dir, (size_t)pam_dir_len);
        app.pam_dir[pam_dir_len] = '\0';
    }
    app.pal.bg = bg_rgb;
    app.pal.fg = fg_rgb;
    app.pal.accent = accent_rgb;
    app.pal.error = err_rgb;
    app.pal.muted = muted_rgb;
    app.pal.radius = corner_radius;
    app.pal.font_px = font_px;
    if (font_family && font_family_len > 0 && font_family_len < sizeof(app.pal.font_family) - 1) {
        memcpy(app.pal.font_family, font_family, (size_t)font_family_len);
        app.pal.font_family[font_family_len] = '\0';
    }
    app.repeat_rate = 25;
    app.repeat_delay = 400;

    if (pipe2(app.wake_pipe, O_NONBLOCK | O_CLOEXEC) < 0) return -3;
    pthread_mutex_init(&app.mu, NULL);
    int32_t ret = 1;

    int sig_fd = -1;
    sigset_t old_sigmask;
    bool sigmask_saved = false;
    {
        sigset_t smask;
        sigemptyset(&smask);
        sigaddset(&smask, SIGINT);
        sigaddset(&smask, SIGTERM);
        if (pthread_sigmask(SIG_BLOCK, &smask, &old_sigmask) == 0) {
            sigmask_saved = true;
            sig_fd = signalfd(-1, &smask, SFD_NONBLOCK | SFD_CLOEXEC);
        }
    }

    /* Pre-convert RGBA wallpaper to Cairo BGRA surface once */
    if (bg_rgba && bg_w > 0 && bg_h > 0 && bg_rgba_len >= (uint64_t)bg_w * (uint64_t)bg_h * 4u) {
        size_t npx = (size_t)bg_w * (size_t)bg_h;
        size_t bg_stride = (size_t)bg_w * 4;
        app.bg_bgra = malloc(bg_stride * (size_t)bg_h);
        if (app.bg_bgra) {
            for (size_t p = 0; p < npx; p++) {
                uint8_t r = bg_rgba[p * 4 + 0];
                uint8_t g = bg_rgba[p * 4 + 1];
                uint8_t b = bg_rgba[p * 4 + 2];
                app.bg_bgra[p * 4 + 0] = b;
                app.bg_bgra[p * 4 + 1] = g;
                app.bg_bgra[p * 4 + 2] = r;
                app.bg_bgra[p * 4 + 3] = 255;
            }
            app.bg_surf = cairo_image_surface_create_for_data(
                app.bg_bgra, CAIRO_FORMAT_RGB24, (int)bg_w, (int)bg_h, (int)bg_stride);
            app.bg_w = bg_w;
            app.bg_h = bg_h;
        }
    }

    app.xkb_ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    app.dpy = wl_display_connect(NULL);
    if (!app.dpy || !app.xkb_ctx) {
        ret = -4;
        goto cleanup;
    }

    app.reg = wl_display_get_registry(app.dpy);
    if (!app.reg) {
        ret = -4;
        goto cleanup;
    }
    wl_registry_add_listener(app.reg, &g_reg_listener, &app);
    wl_display_roundtrip(app.dpy);
    wl_display_roundtrip(app.dpy);

    int active_outputs = 0;
    for (int i = 0; i < MAX_OUTPUTS; i++) {
        if (app.outputs[i].in_use) active_outputs++;
    }
    if (!app.lock_mgr || !app.compositor || !app.shm || active_outputs == 0) {
        fprintf(stderr, "evolock: missing Wayland lock manager or outputs\n");
        ret = -5;
        goto cleanup;
    }

    app.lock = ext_session_lock_manager_v1_lock(app.lock_mgr);
    ext_session_lock_v1_add_listener(app.lock, &g_lock_listener, &app);
    for (int i = 0; i < MAX_OUTPUTS; i++) {
        if (app.outputs[i].in_use) {
            create_lock_surface_for(&app, &app.outputs[i]);
        }
    }
    wl_display_roundtrip(app.dpy);

    int wl_fd = wl_display_get_fd(app.dpy);
    while (!app.finished && !app.unlocked) {
        /* Drain PAM auth completions */
        uint8_t drain[32];
        while (read(app.wake_pipe[0], drain, sizeof(drain)) > 0) {}

        pthread_mutex_lock(&app.mu);
        int res = app.auth_result;
        if (res != 0) app.auth_result = 0;
        pthread_mutex_unlock(&app.mu);

        if (res != 0 && app.auth_thread_valid) {
            pthread_join(app.auth_thread, NULL);
            app.auth_thread_valid = false;
        }

        if (res == 1) {
            app.unlocked = true;
            ret = 0;
            break;
        } else if (res == -1) {
            snprintf(app.error_msg, sizeof(app.error_msg), "Authentication failed");
            lock_mark_all_dirty(&app);
        }

        if (app.repeat_active && app.repeat_rate > 0) {
            int64_t now = lock_monotonic_ms();
            if (now >= app.repeat_next_ms) {
                pthread_mutex_lock(&app.mu);
                bool busy = app.auth_running;
                pthread_mutex_unlock(&app.mu);
                if (!busy && app.pw_len > 0) {
                    delete_last_codepoint(&app);
                    int64_t step = 1000 / app.repeat_rate;
                    if (step < 10) step = 10;
                    app.repeat_next_ms = now + step;
                } else {
                    app.repeat_active = false;
                }
            }
        }

        for (int i = 0; i < MAX_OUTPUTS; i++) {
            if (app.outputs[i].in_use && app.outputs[i].dirty && app.outputs[i].configured) {
                lock_render_output(&app.outputs[i]);
            }
        }

        bool dispatched_more = false;
        while (wl_display_prepare_read(app.dpy) != 0) {
            if (wl_display_dispatch_pending(app.dpy) < 0) goto cleanup;
            dispatched_more = true;
        }
        if (dispatched_more && (app.finished || app.unlocked || lock_any_output_dirty(&app))) {
            wl_display_cancel_read(app.dpy);
            continue;
        }
        bool flush_again = false;
        if (wl_display_flush(app.dpy) < 0) {
            if (errno == EAGAIN) {
                flush_again = true;
            } else {
                wl_display_cancel_read(app.dpy);
                goto cleanup;
            }
        }

        int poll_ms = sig_fd >= 0 ? -1 : 250;
        if (app.repeat_active && app.repeat_rate > 0) {
            int64_t rem = app.repeat_next_ms - lock_monotonic_ms();
            if (rem < 0) rem = 0;
            if (poll_ms < 0 || rem < poll_ms) poll_ms = (int)rem;
        }

        struct pollfd pfds[3] = {
            { .fd = wl_fd, .events = (short)(POLLIN | (flush_again ? POLLOUT : 0)) },
            { .fd = app.wake_pipe[0], .events = POLLIN },
            { .fd = sig_fd, .events = POLLIN },
        };
        nfds_t nfds = sig_fd >= 0 ? 3 : 2;
        int r = poll(pfds, nfds, poll_ms);
        if (sig_fd >= 0 && r > 0 && (pfds[2].revents & POLLIN)) {
            struct signalfd_siginfo si;
            (void)read(sig_fd, &si, sizeof(si));
            wl_display_cancel_read(app.dpy);
            goto cleanup;
        }
        if (r > 0 && (pfds[0].revents & (POLLERR | POLLHUP | POLLNVAL))) {
            wl_display_cancel_read(app.dpy);
            goto cleanup;
        }
        if (r > 0 && (pfds[0].revents & POLLIN)) {
            if (wl_display_read_events(app.dpy) < 0) goto cleanup;
            if (wl_display_dispatch_pending(app.dpy) < 0) goto cleanup;
        } else {
            wl_display_cancel_read(app.dpy);
            if (r < 0 && errno != EINTR) goto cleanup;
        }
    }

cleanup:
    if (sig_fd >= 0) close(sig_fd);
    if (sigmask_saved) (void)pthread_sigmask(SIG_SETMASK, &old_sigmask, NULL);
    explicit_bzero(app.password, sizeof(app.password));
    if (app.unlocked && app.lock) {
        ext_session_lock_v1_unlock_and_destroy(app.lock);
        app.lock = NULL;
        if (app.dpy) wl_display_roundtrip(app.dpy);
    } else if (app.lock) {
        ext_session_lock_v1_destroy(app.lock);
        app.lock = NULL;
    }
    for (int i = 0; i < MAX_OUTPUTS; i++) {
        if (!app.outputs[i].in_use) continue;
        if (app.outputs[i].lock_surface) ext_session_lock_surface_v1_destroy(app.outputs[i].lock_surface);
        if (app.outputs[i].surface) wl_surface_destroy(app.outputs[i].surface);
        if (app.outputs[i].wl_out) wl_output_destroy(app.outputs[i].wl_out);
        lock_reset_output_buffers(&app.outputs[i], true);
    }
    if (app.keyboard) wl_keyboard_destroy(app.keyboard);
    if (app.seat) wl_seat_destroy(app.seat);
    if (app.lock_mgr) ext_session_lock_manager_v1_destroy(app.lock_mgr);
    if (app.shm) wl_shm_destroy(app.shm);
    if (app.compositor) wl_compositor_destroy(app.compositor);
    if (app.reg) wl_registry_destroy(app.reg);
    if (app.dpy) wl_display_disconnect(app.dpy);
    if (app.bg_surf) cairo_surface_destroy(app.bg_surf);
    free(app.bg_bgra);
    if (app.xkb_state) xkb_state_unref(app.xkb_state);
    if (app.xkb_keymap) xkb_keymap_unref(app.xkb_keymap);
    if (app.xkb_ctx) xkb_context_unref(app.xkb_ctx);
    if (app.auth_thread_valid) {
        pthread_join(app.auth_thread, NULL);
        app.auth_thread_valid = false;
    }
    close(app.wake_pipe[0]);
    close(app.wake_pipe[1]);
    pthread_mutex_destroy(&app.mu);
    return ret;
}
