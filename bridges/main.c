/*
 * evo-dbus-bridge: unified single-process desktop bridge daemon.
 * Runs D-Bus (Notifications, Polkit, StatusNotifierWatcher) and Wayland
 * (ext-data-control clipboard, ext-idle-notify) bridges in one lightweight process.
 *
 * Build:
 *   clang -O2 -Wall -Wextra -Werror \
 *     bridges/main.c bridges/notify_bridge.c bridges/tray_bridge.c \
 *     bridges/polkit_bridge.c bridges/idle_bridge.c \
 *     bridges/clip_bridge.c bridges/clip_store.c \
 *     bridges/protocols/ext-idle-notify-v1-protocol.c \
 *     bridges/protocols/ext-data-control-v1-protocol.c \
 *     -Ibridges -Ibridges/protocols -o .build/evo-dbus-bridge \
 *     $(pkg-config --cflags --libs dbus-1 polkit-agent-1 glib-2.0 gio-2.0 wayland-client) -lpthread
 */
#define _GNU_SOURCE
#include "bridge.h"

#include <dbus/dbus.h>
#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/eventfd.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <unistd.h>

volatile sig_atomic_t g_evo_bridge_stop = 0;
static int g_stop_fd = -1;

int evo_bridge_stop_fd(void) {
    return g_stop_fd;
}

void evo_bridge_request_stop(void) {
    g_evo_bridge_stop = 1;
    if (g_stop_fd >= 0) {
        uint64_t one = 1;
        ssize_t n = write(g_stop_fd, &one, sizeof(one));
        (void)n;
    }
}

static void on_term_signal(int sig) {
    (void)sig;
    evo_bridge_request_stop();
}

static void *notify_thread(void *arg) {
    (void)arg;
    (void)evo_notify_bridge_run();
    return NULL;
}

static void *tray_thread(void *arg) {
    (void)arg;
    (void)evo_tray_bridge_run();
    return NULL;
}

static void *clip_thread(void *arg) {
    (void)arg;
    (void)evo_clip_bridge_run();
    return NULL;
}

static void *idle_thread(void *arg) {
    uint32_t secs = (uint32_t)(uintptr_t)arg;
    (void)evo_idle_bridge_run(secs);
    return NULL;
}

int main(int argc, char **argv) {
    signal(SIGPIPE, SIG_IGN);
    prctl(PR_SET_PDEATHSIG, SIGTERM);
    umask(0077);

    g_stop_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    signal(SIGINT, on_term_signal);
    signal(SIGTERM, on_term_signal);

    dbus_threads_init_default();

    uint32_t idle_secs = 1200;
    if (argc >= 2) {
        long parsed = strtol(argv[1], NULL, 10);
        if (parsed >= 10 && parsed <= 86400) idle_secs = (uint32_t)parsed;
    }

    pthread_t th_notify, th_tray, th_clip, th_idle;
    int has_notify = (pthread_create(&th_notify, NULL, notify_thread, NULL) == 0);
    int has_tray = (pthread_create(&th_tray, NULL, tray_thread, NULL) == 0);
    int has_clip = (pthread_create(&th_clip, NULL, clip_thread, NULL) == 0);
    int has_idle = (pthread_create(&th_idle, NULL, idle_thread, (void *)(uintptr_t)idle_secs) == 0);

    int prc = evo_polkit_bridge_run();
    if (prc != 0 && !g_evo_bridge_stop) {
        /* If polkit failed to register (e.g. non-session environment), stay alive for other bridges. */
        while (!g_evo_bridge_stop) {
            if (g_stop_fd >= 0) {
                struct pollfd pfd = { .fd = g_stop_fd, .events = POLLIN };
                int r = poll(&pfd, 1, 500);
                if (r > 0) break;
            } else {
                usleep(250000);
            }
        }
    }

    evo_bridge_request_stop();
    if (has_notify) pthread_join(th_notify, NULL);
    if (has_tray) pthread_join(th_tray, NULL);
    if (has_clip) pthread_join(th_clip, NULL);
    if (has_idle) pthread_join(th_idle, NULL);

    if (g_stop_fd >= 0) close(g_stop_fd);
    return 0;
}
