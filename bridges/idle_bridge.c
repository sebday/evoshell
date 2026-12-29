/*
 * evo-idle-bridge: lightweight ext-idle-notify-v1 Wayland idle monitor.
 * Watches compositor idle timeout (default 1200s from shell.json) and invokes
 * `evo system lock` when idle, automatically respecting Wayland idle-inhibit.
 *
 * Build:
 *   clang -O2 -Wall -Wextra bridges/idle_bridge.c bridges/protocols/ext-idle-notify-v1-protocol.c \
 *     -Ibridges/protocols -o .build/evo-idle-bridge $(pkg-config --cflags --libs wayland-client)
 */
#define _GNU_SOURCE
#include <errno.h>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/signalfd.h>
#include <sys/wait.h>
#include <unistd.h>
#include <wayland-client.h>

#include "ext-idle-notify-v1-client-protocol.h"

static volatile sig_atomic_t g_stop = 0;

static void on_sig(int sig) {
    (void)sig;
    g_stop = 1;
}

static int setup_signalfd(void) {
    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGINT);
    sigaddset(&mask, SIGTERM);
    if (sigprocmask(SIG_BLOCK, &mask, NULL) != 0) return -1;
    return signalfd(-1, &mask, SFD_NONBLOCK | SFD_CLOEXEC);
}

typedef struct {
    struct wl_seat *seat;
    struct ext_idle_notifier_v1 *notifier;
    struct ext_idle_notification_v1 *notif;
    uint32_t timeout_ms;
    char evo_path[512];
} IdleCtx;

static void spawn_lock(const char *evo_path) {
    pid_t pid = fork();
    if (pid == 0) {
        sigset_t empty;
        sigemptyset(&empty);
        (void)sigprocmask(SIG_SETMASK, &empty, NULL);
        setsid();
        execl(evo_path, "evo", "system", "lock", (char *)NULL);
        _exit(127);
    }
    /* Reap zombies non-blockingly */
    while (waitpid(-1, NULL, WNOHANG) > 0) {}
}

static void on_idled(void *data, struct ext_idle_notification_v1 *n) {
    (void)n;
    IdleCtx *ctx = (IdleCtx *)data;
    if (ctx && ctx->evo_path[0]) {
        spawn_lock(ctx->evo_path);
    }
}

static void on_resumed(void *data, struct ext_idle_notification_v1 *n) {
    (void)data;
    (void)n;
}

static const struct ext_idle_notification_v1_listener g_notif_listener = {
    .idled = on_idled,
    .resumed = on_resumed,
};

static void on_global(void *data, struct wl_registry *reg, uint32_t name, const char *iface, uint32_t ver) {
    IdleCtx *ctx = (IdleCtx *)data;
    if (!ctx) return;
    if (strcmp(iface, wl_seat_interface.name) == 0 && !ctx->seat) {
        ctx->seat = wl_registry_bind(reg, name, &wl_seat_interface, ver >= 1 ? 1 : ver);
    } else if (strcmp(iface, ext_idle_notifier_v1_interface.name) == 0 && !ctx->notifier) {
        uint32_t v = ver >= 2 ? 2 : 1;
        ctx->notifier = wl_registry_bind(reg, name, &ext_idle_notifier_v1_interface, v);
    }
}

static void on_global_remove(void *data, struct wl_registry *reg, uint32_t name) {
    (void)data; (void)reg; (void)name;
}

static const struct wl_registry_listener g_reg_listener = {
    .global = on_global,
    .global_remove = on_global_remove,
};

int main(int argc, char **argv) {
    signal(SIGCHLD, SIG_IGN);
    prctl(PR_SET_PDEATHSIG, SIGTERM);
    int sig_fd = setup_signalfd();
    if (sig_fd < 0) {
        signal(SIGINT, on_sig);
        signal(SIGTERM, on_sig);
    }

    uint32_t secs = 1200;
    if (argc >= 2) {
        long parsed = strtol(argv[1], NULL, 10);
        if (parsed >= 10 && parsed <= 86400) secs = (uint32_t)parsed;
    }

    const char *home = getenv("HOME");
    if (!home || !home[0]) {
        struct passwd *pw = getpwuid(geteuid());
        if (pw && pw->pw_dir && pw->pw_dir[0]) home = pw->pw_dir;
    }
    if (!home || !home[0]) {
        fprintf(stderr, "evo-idle-bridge: cannot determine HOME directory\n");
        return 1;
    }

    IdleCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.timeout_ms = secs * 1000u;
    snprintf(ctx.evo_path, sizeof(ctx.evo_path), "%s/.local/bin/evo", home);

    struct wl_display *dpy = wl_display_connect(NULL);
    if (!dpy) {
        fprintf(stderr, "evo-idle-bridge: cannot connect to Wayland\n");
        return 1;
    }

    struct wl_registry *reg = wl_display_get_registry(dpy);
    wl_registry_add_listener(reg, &g_reg_listener, &ctx);
    wl_display_roundtrip(dpy);

    if (!ctx.seat || !ctx.notifier) {
        fprintf(stderr, "evo-idle-bridge: compositor missing seat or ext-idle-notify-v1\n");
        wl_registry_destroy(reg);
        wl_display_disconnect(dpy);
        return 1;
    }

    ctx.notif = ext_idle_notifier_v1_get_idle_notification(ctx.notifier, ctx.timeout_ms, ctx.seat);
    ext_idle_notification_v1_add_listener(ctx.notif, &g_notif_listener, &ctx);
    wl_display_flush(dpy);

    int wl_fd = wl_display_get_fd(dpy);
    while (!g_stop) {
        while (wl_display_prepare_read(dpy) != 0) {
            if (wl_display_dispatch_pending(dpy) < 0) goto done;
        }
        if (wl_display_flush(dpy) < 0 && errno != EAGAIN) {
            wl_display_cancel_read(dpy);
            break;
        }
        struct pollfd pfds[2] = {
            { .fd = wl_fd, .events = POLLIN },
            { .fd = sig_fd, .events = POLLIN },
        };
        nfds_t nfds = sig_fd >= 0 ? 2 : 1;
        int timeout_ms = sig_fd >= 0 ? -1 : 500;
        int r = poll(pfds, nfds, timeout_ms);
        if (sig_fd >= 0 && r > 0 && (pfds[1].revents & POLLIN)) {
            struct signalfd_siginfo si;
            (void)read(sig_fd, &si, sizeof(si));
            wl_display_cancel_read(dpy);
            g_stop = 1;
            break;
        }
        if (r > 0 && (pfds[0].revents & (POLLERR | POLLHUP | POLLNVAL))) {
            wl_display_cancel_read(dpy);
            break;
        }
        if (r > 0 && (pfds[0].revents & POLLIN)) {
            if (wl_display_read_events(dpy) < 0) break;
            if (wl_display_dispatch_pending(dpy) < 0) break;
        } else {
            wl_display_cancel_read(dpy);
            if (r < 0 && errno != EINTR) break;
        }
    }

done:
    if (sig_fd >= 0) close(sig_fd);
    if (ctx.notif) ext_idle_notification_v1_destroy(ctx.notif);
    if (ctx.notifier) ext_idle_notifier_v1_destroy(ctx.notifier);
    if (ctx.seat) wl_seat_destroy(ctx.seat);
    wl_registry_destroy(reg);
    wl_display_disconnect(dpy);
    return 0;
}
