/*
 * Shared internal state and helpers for evolock's Wayland/PAM/Cairo C shim.
 */
#ifndef EVO_LOCK_INTERNAL_H
#define EVO_LOCK_INTERNAL_H

#define _GNU_SOURCE
#include <cairo/cairo.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <pwd.h>
#include <security/pam_appl.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/signalfd.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

#include "ext-session-lock-v1-client-protocol.h"

#define MAX_OUTPUTS 16
#define MAX_PW_LEN 256

typedef struct {
    uint32_t bg;
    uint32_t fg;
    uint32_t accent;
    uint32_t error;
    uint32_t muted;
    float radius;
    float font_px;
    char font_family[128];
} LockPalette;

typedef struct LockApp LockApp;

typedef struct {
    struct wl_buffer *buf;
    uint8_t *data;
    size_t size;
    uint32_t stride;
    uint32_t buf_w;
    uint32_t buf_h;
    cairo_surface_t *surf;
    cairo_t *cr;
    bool busy;
    bool has_backdrop;
    bool retired;
} LockShmBuf;

typedef struct {
    LockApp *app;
    uint32_t reg_name;
    struct wl_output *wl_out;
    struct wl_surface *surface;
    struct ext_session_lock_surface_v1 *lock_surface;
    uint32_t width;
    uint32_t height;
    int32_t scale;
    bool in_use;
    bool configured;
    bool dirty;
    bool committed_once;

    /* Cached ~400x80 password-box backdrop patch + persistent double-buffered wl_shm slots */
    uint8_t *bg_cache;
    uint32_t cache_w;
    uint32_t cache_h;
    int32_t cache_scale;
    int32_t patch_x;
    int32_t patch_y;
    int32_t patch_w;
    int32_t patch_h;
    uint32_t patch_stride;
    LockShmBuf *slots[2];
} LockOutput;

struct LockApp {
    struct wl_display *dpy;
    struct wl_registry *reg;
    struct wl_compositor *compositor;
    struct wl_shm *shm;
    struct wl_seat *seat;
    struct wl_keyboard *keyboard;
    struct ext_session_lock_manager_v1 *lock_mgr;
    struct ext_session_lock_v1 *lock;

    struct xkb_context *xkb_ctx;
    struct xkb_keymap *xkb_keymap;
    struct xkb_state *xkb_state;

    /* Compositor key repeat for BackSpace hold */
    int32_t repeat_rate;
    int32_t repeat_delay;
    bool repeat_active;
    uint32_t repeat_key;
    int64_t repeat_next_ms;

    LockOutput outputs[MAX_OUTPUTS];

    LockPalette pal;
    uint8_t *bg_bgra;
    cairo_surface_t *bg_surf;
    uint32_t bg_w;
    uint32_t bg_h;

    char user[128];
    char pam_dir[512];

    char password[MAX_PW_LEN];
    size_t pw_len;
    char error_msg[128];
    bool locked_ack;
    bool finished;
    bool unlocked;

    /* PAM worker thread + wakeup pipe */
    int wake_pipe[2];
    pthread_mutex_t mu;
    pthread_t auth_thread;
    bool auth_thread_valid;
    bool auth_running;
    int auth_result; /* 0 = pending, 1 = ok, -1 = failed */
};

int64_t lock_monotonic_ms(void);
void lock_start_auth(LockApp *app);
void lock_mark_all_dirty(LockApp *app);
bool lock_any_output_dirty(const LockApp *app);
void lock_reset_output_buffers(LockOutput *out, bool force_free);
void lock_render_output(LockOutput *out);

#endif
