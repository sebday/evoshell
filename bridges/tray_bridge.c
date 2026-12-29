/*
 * evo-tray-bridge: lightweight StatusNotifierWatcher (SNI) D-Bus bridge.
 * Claims org.kde.StatusNotifierWatcher on the session bus, tracks registered
 * StatusNotifierItem services, removes departed ones on NameOwnerChanged, and
 * writes an atomic JSON list to $XDG_RUNTIME_DIR/evoshell/tray.json.
 *
 * Build:
 *   clang -O2 -Wall -Wextra bridges/tray_bridge.c -o .build/evo-tray-bridge \
 *     $(pkg-config --cflags --libs dbus-1)
 */
#define _GNU_SOURCE
#include <dbus/dbus.h>
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/signalfd.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define MAX_TRAY_ITEMS 32
#define MAX_DBUS_TIMEOUTS 64

typedef struct {
    char service[256];
    char path[256];
    char title[128];
    char icon[128];
} TrayItem;

typedef struct {
    DBusTimeout *timeout;
    int64_t next_ms;
} TimeoutSlot;

static TrayItem g_items[MAX_TRAY_ITEMS];
static int g_count = 0;
static int g_tray_dirty = 0;
static volatile sig_atomic_t g_stop = 0;
static char g_out_path[256] = "";
static char g_tmp_path[272] = "";
static TimeoutSlot g_timeouts[MAX_DBUS_TIMEOUTS];
static int g_timeout_count = 0;

static void on_sig(int sig) { (void)sig; g_stop = 1; }

static int setup_signalfd(void) {
    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGINT);
    sigaddset(&mask, SIGTERM);
    if (sigprocmask(SIG_BLOCK, &mask, NULL) != 0) return -1;
    return signalfd(-1, &mask, SFD_NONBLOCK | SFD_CLOEXEC);
}

static int64_t mono_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (int64_t)ts.tv_sec * 1000 + (int64_t)(ts.tv_nsec / 1000000);
}

static dbus_bool_t on_add_timeout(DBusTimeout *t, void *data) {
    (void)data;
    if (g_timeout_count >= MAX_DBUS_TIMEOUTS) return FALSE;
    int iv = dbus_timeout_get_interval(t);
    g_timeouts[g_timeout_count].timeout = t;
    g_timeouts[g_timeout_count].next_ms = mono_ms() + (iv > 0 ? iv : 0);
    g_timeout_count++;
    return TRUE;
}

static void on_remove_timeout(DBusTimeout *t, void *data) {
    (void)data;
    for (int i = 0; i < g_timeout_count; i++) {
        if (g_timeouts[i].timeout == t) {
            memmove(&g_timeouts[i], &g_timeouts[i + 1], (size_t)(g_timeout_count - i - 1) * sizeof(TimeoutSlot));
            g_timeout_count--;
            return;
        }
    }
}

static void on_toggle_timeout(DBusTimeout *t, void *data) {
    (void)data;
    for (int i = 0; i < g_timeout_count; i++) {
        if (g_timeouts[i].timeout == t) {
            int iv = dbus_timeout_get_interval(t);
            g_timeouts[i].next_ms = mono_ms() + (iv > 0 ? iv : 0);
            return;
        }
    }
}

static int compute_timeout_poll_ms(void) {
    int64_t now = mono_ms();
    int best = -1;
    for (int i = 0; i < g_timeout_count; i++) {
        if (!dbus_timeout_get_enabled(g_timeouts[i].timeout)) continue;
        int64_t rem = g_timeouts[i].next_ms - now;
        if (rem < 0) rem = 0;
        int r = rem > 60000 ? 60000 : (int)rem;
        if (best < 0 || r < best) best = r;
    }
    return best;
}

static void fire_expired_timeouts(void) {
    int64_t now = mono_ms();
    for (int i = 0; i < g_timeout_count; ) {
        DBusTimeout *t = g_timeouts[i].timeout;
        if (dbus_timeout_get_enabled(t) && now >= g_timeouts[i].next_ms) {
            int iv = dbus_timeout_get_interval(t);
            g_timeouts[i].next_ms = now + (iv > 0 ? iv : 100);
            (void)dbus_timeout_handle(t);
            /* Handler may remove this timeout from g_timeouts; re-check slot */
            if (i < g_timeout_count && g_timeouts[i].timeout == t) i++;
        } else {
            i++;
        }
    }
}

static int is_valid_dbus_name(const char *s) {
    if (!s || !s[0]) return 0;
    for (const char *p = s; *p; p++) {
        unsigned char c = (unsigned char)*p;
        int ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')
              || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-' || c == ':';
        if (!ok) return 0;
    }
    return 1;
}

static int count_items_for_service(const char *svc) {
    int n = 0;
    for (int i = 0; i < g_count; i++) {
        if (strcmp(g_items[i].service, svc) == 0) n++;
    }
    return n;
}

static void add_service_match(DBusConnection *conn, const char *svc) {
    if (!is_valid_dbus_name(svc)) return;
    char rule[512];
    int n = snprintf(rule, sizeof(rule),
        "type='signal',sender='org.freedesktop.DBus',interface='org.freedesktop.DBus',member='NameOwnerChanged',arg0='%s'",
        svc);
    if (n <= 0 || (size_t)n >= sizeof(rule)) return;
    DBusError err;
    dbus_error_init(&err);
    dbus_bus_add_match(conn, rule, &err);
    dbus_error_free(&err);
}

static void remove_service_match(DBusConnection *conn, const char *svc) {
    if (!is_valid_dbus_name(svc)) return;
    char rule[512];
    int n = snprintf(rule, sizeof(rule),
        "type='signal',sender='org.freedesktop.DBus',interface='org.freedesktop.DBus',member='NameOwnerChanged',arg0='%s'",
        svc);
    if (n <= 0 || (size_t)n >= sizeof(rule)) return;
    DBusError err;
    dbus_error_init(&err);
    dbus_bus_remove_match(conn, rule, &err);
    dbus_error_free(&err);
}

static void json_fprint_escaped(FILE *fp, const char *s) {
    for (const unsigned char *p = (const unsigned char *)s; p && *p; p++) {
        if (*p == '"' || *p == '\\') { fputc('\\', fp); fputc(*p, fp); }
        else if (*p < 0x20) { fputc(' ', fp); }
        else { fputc(*p, fp); }
    }
}

static void write_tray_json(void) {
    FILE *fp = fopen(g_tmp_path, "w");
    if (!fp) return;
    fputs("{\"items\":[", fp);
    for (int i = 0; i < g_count; i++) {
        if (i > 0) fputc(',', fp);
        fputs("{\"service\":\"", fp); json_fprint_escaped(fp, g_items[i].service);
        fputs("\",\"path\":\"", fp); json_fprint_escaped(fp, g_items[i].path);
        fputs("\",\"title\":\"", fp); json_fprint_escaped(fp, g_items[i].title);
        fputs("\",\"icon\":\"", fp); json_fprint_escaped(fp, g_items[i].icon);
        fputs("\"}", fp);
    }
    fputs("]}\n", fp);
    fclose(fp);
    rename(g_tmp_path, g_out_path);
}

typedef struct {
    char service[256];
    char path[256];
    int is_icon;
} PropFetchCtx;

static void on_prop_reply(DBusPendingCall *pending, void *user_data) {
    PropFetchCtx *ctx = (PropFetchCtx *)user_data;
    DBusMessage *rep = dbus_pending_call_steal_reply(pending);
    if (rep) {
        if (dbus_message_get_type(rep) == DBUS_MESSAGE_TYPE_METHOD_RETURN) {
            DBusMessageIter it, var;
            if (dbus_message_iter_init(rep, &it) && dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_VARIANT) {
                dbus_message_iter_recurse(&it, &var);
                if (dbus_message_iter_get_arg_type(&var) == DBUS_TYPE_STRING) {
                    const char *val = "";
                    dbus_message_iter_get_basic(&var, &val);
                    if (val && val[0]) {
                        for (int i = 0; i < g_count; i++) {
                            if (strcmp(g_items[i].service, ctx->service) == 0 &&
                                strcmp(g_items[i].path, ctx->path) == 0) {
                                if (ctx->is_icon) {
                                    if (strcmp(g_items[i].icon, val) != 0) {
                                        snprintf(g_items[i].icon, sizeof(g_items[i].icon), "%s", val);
                                        g_tray_dirty = 1;
                                    }
                                } else {
                                    if (strcmp(g_items[i].title, val) != 0) {
                                        snprintf(g_items[i].title, sizeof(g_items[i].title), "%s", val);
                                        g_tray_dirty = 1;
                                    }
                                }
                                break;
                            }
                        }
                    }
                }
            }
        }
        dbus_message_unref(rep);
    }
    dbus_pending_call_unref(pending);
}

static void fetch_item_prop_async(DBusConnection *conn, const char *svc, const char *path, const char *prop, int is_icon) {
    DBusMessage *req = dbus_message_new_method_call(svc, path, "org.freedesktop.DBus.Properties", "Get");
    if (!req) return;
    const char *iface = "org.kde.StatusNotifierItem";
    dbus_message_append_args(req, DBUS_TYPE_STRING, &iface, DBUS_TYPE_STRING, &prop, DBUS_TYPE_INVALID);
    DBusPendingCall *pending = NULL;
    if (dbus_connection_send_with_reply(conn, req, &pending, 200) && pending) {
        PropFetchCtx *ctx = (PropFetchCtx *)calloc(1, sizeof(PropFetchCtx));
        if (ctx) {
            snprintf(ctx->service, sizeof(ctx->service), "%s", svc);
            snprintf(ctx->path, sizeof(ctx->path), "%s", path);
            ctx->is_icon = is_icon;
            if (!dbus_pending_call_set_notify(pending, on_prop_reply, ctx, free)) {
                free(ctx);
                dbus_pending_call_unref(pending);
            }
        } else {
            dbus_pending_call_unref(pending);
        }
    }
    dbus_message_unref(req);
}

static void register_item(DBusConnection *conn, const char *sender, const char *arg) {
    char svc[256] = "";
    char path[256] = "/StatusNotifierItem";
    if (arg && arg[0] == '/') {
        snprintf(svc, sizeof(svc), "%s", sender ? sender : "");
        snprintf(path, sizeof(path), "%s", arg);
    } else if (arg && arg[0]) {
        snprintf(svc, sizeof(svc), "%s", arg);
    } else {
        snprintf(svc, sizeof(svc), "%s", sender ? sender : "");
    }
    if (!svc[0]) return;

    int idx = -1;
    for (int i = 0; i < g_count; i++) {
        if (strcmp(g_items[i].service, svc) == 0 && strcmp(g_items[i].path, path) == 0) {
            idx = i;
            break;
        }
    }
    if (idx < 0) {
        if (g_count >= MAX_TRAY_ITEMS) return;
        int had_svc = count_items_for_service(svc) > 0;
        idx = g_count++;
        memset(&g_items[idx], 0, sizeof(TrayItem));
        snprintf(g_items[idx].service, sizeof(g_items[idx].service), "%s", svc);
        snprintf(g_items[idx].path, sizeof(g_items[idx].path), "%s", path);
        if (!had_svc) {
            add_service_match(conn, svc);
        }
        g_tray_dirty = 1;
    }
    fetch_item_prop_async(conn, svc, path, "Title", 0);
    fetch_item_prop_async(conn, svc, path, "IconName", 1);
}

static void remove_by_service(DBusConnection *conn, const char *svc) {
    if (!svc || !svc[0]) return;
    int changed = 0;
    for (int i = 0; i < g_count; ) {
        if (strcmp(g_items[i].service, svc) == 0) {
            memmove(&g_items[i], &g_items[i + 1], (size_t)(g_count - i - 1) * sizeof(TrayItem));
            g_count--;
            changed = 1;
        } else {
            i++;
        }
    }
    if (changed) {
        remove_service_match(conn, svc);
        g_tray_dirty = 1;
    }
}

static DBusHandlerResult handle_watcher(DBusConnection *conn, DBusMessage *msg, void *userdata) {
    (void)userdata;
    if (dbus_message_is_method_call(msg, "org.kde.StatusNotifierWatcher", "RegisterStatusNotifierItem")) {
        const char *arg = "";
        DBusError err;
        dbus_error_init(&err);
        dbus_message_get_args(msg, &err, DBUS_TYPE_STRING, &arg, DBUS_TYPE_INVALID);
        dbus_error_free(&err);
        register_item(conn, dbus_message_get_sender(msg), arg);
        DBusMessage *rep = dbus_message_new_method_return(msg);
        if (rep) { dbus_connection_send(conn, rep, NULL); dbus_message_unref(rep); }
        return DBUS_HANDLER_RESULT_HANDLED;
    }
    if (dbus_message_is_method_call(msg, "org.kde.StatusNotifierWatcher", "RegisterStatusNotifierHost")) {
        DBusMessage *rep = dbus_message_new_method_return(msg);
        if (rep) { dbus_connection_send(conn, rep, NULL); dbus_message_unref(rep); }
        return DBUS_HANDLER_RESULT_HANDLED;
    }
    if (dbus_message_is_method_call(msg, "org.freedesktop.DBus.Properties", "Get")) {
        const char *iface = "", *prop = "";
        DBusError err;
        dbus_error_init(&err);
        if (dbus_message_get_args(msg, &err, DBUS_TYPE_STRING, &iface, DBUS_TYPE_STRING, &prop, DBUS_TYPE_INVALID)) {
            if (strcmp(prop, "IsStatusNotifierHostRegistered") == 0 ||
                strcmp(prop, "ProtocolVersion") == 0 ||
                strcmp(prop, "RegisteredStatusNotifierItems") == 0) {
                DBusMessage *rep = dbus_message_new_method_return(msg);
                if (rep) {
                    DBusMessageIter it, var;
                    dbus_message_iter_init_append(rep, &it);
                    if (strcmp(prop, "IsStatusNotifierHostRegistered") == 0) {
                        dbus_bool_t b = TRUE;
                        dbus_message_iter_open_container(&it, DBUS_TYPE_VARIANT, "b", &var);
                        dbus_message_iter_append_basic(&var, DBUS_TYPE_BOOLEAN, &b);
                        dbus_message_iter_close_container(&it, &var);
                    } else if (strcmp(prop, "ProtocolVersion") == 0) {
                        dbus_int32_t v = 0;
                        dbus_message_iter_open_container(&it, DBUS_TYPE_VARIANT, "i", &var);
                        dbus_message_iter_append_basic(&var, DBUS_TYPE_INT32, &v);
                        dbus_message_iter_close_container(&it, &var);
                    } else {
                        DBusMessageIter arr;
                        dbus_message_iter_open_container(&it, DBUS_TYPE_VARIANT, "as", &var);
                        dbus_message_iter_open_container(&var, DBUS_TYPE_ARRAY, "s", &arr);
                        for (int i = 0; i < g_count; i++) {
                            char full[520];
                            snprintf(full, sizeof(full), "%s%s", g_items[i].service, g_items[i].path);
                            const char *p = full;
                            dbus_message_iter_append_basic(&arr, DBUS_TYPE_STRING, &p);
                        }
                        dbus_message_iter_close_container(&var, &arr);
                        dbus_message_iter_close_container(&it, &var);
                    }
                    dbus_connection_send(conn, rep, NULL);
                    dbus_message_unref(rep);
                }
            } else {
                DBusMessage *rep = dbus_message_new_error(msg, DBUS_ERROR_UNKNOWN_PROPERTY, "Unknown property");
                if (rep) {
                    dbus_connection_send(conn, rep, NULL);
                    dbus_message_unref(rep);
                }
            }
        } else {
            DBusMessage *rep = dbus_message_new_error(msg, DBUS_ERROR_INVALID_ARGS, err.message ? err.message : "Invalid arguments");
            if (rep) {
                dbus_connection_send(conn, rep, NULL);
                dbus_message_unref(rep);
            }
        }
        dbus_error_free(&err);
        return DBUS_HANDLER_RESULT_HANDLED;
    }
    if (dbus_message_is_method_call(msg, "org.freedesktop.DBus.Properties", "GetAll")) {
        DBusMessage *rep = dbus_message_new_method_return(msg);
        if (rep) {
            DBusMessageIter it, dict, entry, var, arr;
            dbus_message_iter_init_append(rep, &it);
            dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "{sv}", &dict);

            const char *k1 = "IsStatusNotifierHostRegistered";
            dbus_bool_t b = TRUE;
            dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry);
            dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &k1);
            dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "b", &var);
            dbus_message_iter_append_basic(&var, DBUS_TYPE_BOOLEAN, &b);
            dbus_message_iter_close_container(&entry, &var);
            dbus_message_iter_close_container(&dict, &entry);

            const char *k2 = "ProtocolVersion";
            dbus_int32_t v = 0;
            dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry);
            dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &k2);
            dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "i", &var);
            dbus_message_iter_append_basic(&var, DBUS_TYPE_INT32, &v);
            dbus_message_iter_close_container(&entry, &var);
            dbus_message_iter_close_container(&dict, &entry);

            const char *k3 = "RegisteredStatusNotifierItems";
            dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry);
            dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &k3);
            dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "as", &var);
            dbus_message_iter_open_container(&var, DBUS_TYPE_ARRAY, "s", &arr);
            for (int i = 0; i < g_count; i++) {
                char full[520];
                snprintf(full, sizeof(full), "%s%s", g_items[i].service, g_items[i].path);
                const char *p = full;
                dbus_message_iter_append_basic(&arr, DBUS_TYPE_STRING, &p);
            }
            dbus_message_iter_close_container(&var, &arr);
            dbus_message_iter_close_container(&entry, &var);
            dbus_message_iter_close_container(&dict, &entry);

            dbus_message_iter_close_container(&it, &dict);
            dbus_connection_send(conn, rep, NULL);
            dbus_message_unref(rep);
        }
        return DBUS_HANDLER_RESULT_HANDLED;
    }
    return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
}

static DBusHandlerResult handle_filter(DBusConnection *conn, DBusMessage *msg, void *userdata) {
    (void)userdata;
    if (dbus_message_is_signal(msg, "org.freedesktop.DBus", "NameOwnerChanged")) {
        const char *name = "", *old_owner = "", *new_owner = "";
        DBusError err;
        dbus_error_init(&err);
        if (dbus_message_get_args(msg, &err,
            DBUS_TYPE_STRING, &name,
            DBUS_TYPE_STRING, &old_owner,
            DBUS_TYPE_STRING, &new_owner,
            DBUS_TYPE_INVALID)) {
            if (new_owner && !new_owner[0]) {
                remove_by_service(conn, name);
            }
        }
        dbus_error_free(&err);
    }
    return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
}

int main(void) {
    signal(SIGPIPE, SIG_IGN);
    prctl(PR_SET_PDEATHSIG, SIGTERM);
    int sig_fd = setup_signalfd();
    if (sig_fd < 0) {
        signal(SIGINT, on_sig);
        signal(SIGTERM, on_sig);
    }

    const char *rt = getenv("XDG_RUNTIME_DIR");
    char dir[256];
    if (!rt || rt[0] != '/') {
        snprintf(dir, sizeof(dir), "/run/user/%u/evoshell", (unsigned)geteuid());
    } else {
        snprintf(dir, sizeof(dir), "%s/evoshell", rt);
    }
    mkdir(dir, 0700);
    snprintf(g_out_path, sizeof(g_out_path), "%s/tray.json", dir);
    snprintf(g_tmp_path, sizeof(g_tmp_path), "%s/tray.json.tmp", dir);

    DBusError err;
    dbus_error_init(&err);
    DBusConnection *conn = dbus_bus_get(DBUS_BUS_SESSION, &err);
    if (!conn || dbus_error_is_set(&err)) {
        dbus_error_free(&err);
        if (sig_fd >= 0) close(sig_fd);
        return 1;
    }

    int rc = dbus_bus_request_name(conn, "org.kde.StatusNotifierWatcher",
        DBUS_NAME_FLAG_REPLACE_EXISTING | DBUS_NAME_FLAG_ALLOW_REPLACEMENT, &err);
    if (dbus_error_is_set(&err) || (rc != DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER && rc != DBUS_REQUEST_NAME_REPLY_ALREADY_OWNER)) {
        fprintf(stderr, "evo-tray-bridge: name request failed (rc=%d): %s\n", rc, err.message ? err.message : "busy");
        dbus_error_free(&err);
        if (sig_fd >= 0) close(sig_fd);
        return 1;
    }
    dbus_error_free(&err);
    write_tray_json();

    /* Per-service NameOwnerChanged match rules are added dynamically on register_item (0 matches when empty) */
    dbus_connection_add_filter(conn, handle_filter, NULL, NULL);
    (void)dbus_connection_set_timeout_functions(conn, on_add_timeout, on_remove_timeout, on_toggle_timeout, NULL, NULL);

    static const DBusObjectPathVTable vtable = {
        .unregister_function = NULL,
        .message_function = handle_watcher,
    };
    dbus_connection_register_object_path(conn, "/StatusNotifierWatcher", &vtable, NULL);

    int dbus_fd = -1;
    if (!dbus_connection_get_unix_fd(conn, &dbus_fd) || dbus_fd < 0) {
        while (!g_stop) {
            if (!dbus_connection_read_write_dispatch(conn, 250)) break;
            if (g_tray_dirty) {
                write_tray_json();
                g_tray_dirty = 0;
            }
        }
        if (sig_fd >= 0) close(sig_fd);
        return 0;
    }

    while (!g_stop) {
        while (dbus_connection_get_dispatch_status(conn) == DBUS_DISPATCH_DATA_REMAINS) {
            dbus_connection_dispatch(conn);
        }
        if (g_tray_dirty) {
            write_tray_json();
            g_tray_dirty = 0;
        }
        dbus_connection_flush(conn);
        if (!dbus_connection_get_is_connected(conn)) break;

        int poll_ms = compute_timeout_poll_ms();
        if (sig_fd < 0 && (poll_ms < 0 || poll_ms > 250)) poll_ms = 250;

        struct pollfd pfds[2] = {
            { .fd = dbus_fd, .events = POLLIN },
            { .fd = sig_fd, .events = POLLIN },
        };
        nfds_t nfds = sig_fd >= 0 ? 2 : 1;
        int r = poll(pfds, nfds, poll_ms);
        if (r < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (sig_fd >= 0 && r > 0 && (pfds[1].revents & POLLIN)) {
            struct signalfd_siginfo si;
            (void)read(sig_fd, &si, sizeof(si));
            g_stop = 1;
            break;
        }
        if (r > 0 && (pfds[0].revents & (POLLERR | POLLHUP | POLLNVAL))) {
            break;
        }
        if (r > 0 && (pfds[0].revents & POLLIN)) {
            if (!dbus_connection_read_write(conn, 0)) break;
        }
        fire_expired_timeouts();
    }
    if (sig_fd >= 0) close(sig_fd);
    return 0;
}
