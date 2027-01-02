/*
 * evo-polkit-bridge: native PolkitAgentListener bridge using libpolkit-agent-1.
 * Registers with polkitd for the active session, sends elevation requests to
 * evodesk over $XDG_RUNTIME_DIR/evoshell/ipc.sock, receives the user's
 * password over a private 0600 Unix socket ($XDG_RUNTIME_DIR/evoshell/polkit-reply.sock),
 * authenticates via PolkitAgentSession, and immediately explicit_bzero's all secret bytes.
 *
 * Build:
 *   clang -O2 -Wall -Wextra bridges/polkit_bridge.c -o .build/evo-polkit-bridge \
 *     $(pkg-config --cflags --libs polkit-agent-1)
 */
#define _GNU_SOURCE
#define POLKIT_AGENT_I_KNOW_API_IS_SUBJECT_TO_CHANGE
#include <errno.h>
#include <gio/gio.h>
#include <glib.h>
#include <glib-unix.h>
#include <polkit/polkit.h>
#include <polkitagent/polkitagent.h>
#include <pwd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#include "bridge.h"

static GMainLoop *g_loop = NULL;
static int g_reply_listen_fd = -1;
static char g_reply_sock_path[256] = "";

typedef struct {
    GTask *task;
    PolkitAgentSession *session;
    PolkitIdentity *identity;
    GCancellable *cancellable;
    gulong cancel_id;
    guint cancel_idle_id;
    gchar *cookie;
    gchar *message;
    gchar *user;
    gchar *program;
    gchar *command_line;
    gchar *last_error;
    gboolean cancelled;
    gboolean response_sent;
    gint completed;
} AuthReq;

static AuthReq *g_active = NULL;

static void json_escape_append(GString *out, const char *s) {
    if (!s) return;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        unsigned char c = *p;
        if (c == '"' || c == '\\') {
            g_string_append_c(out, '\\');
            g_string_append_c(out, (char)c);
        } else if (c == '\n') {
            g_string_append(out, "\\n");
        } else if (c == '\r') {
            g_string_append(out, "\\r");
        } else if (c == '\t') {
            g_string_append(out, "\\t");
        } else if (c < 0x20) {
            g_string_append_c(out, ' ');
        } else {
            g_string_append_c(out, (char)c);
        }
    }
}

static void send_ipc_json(const char *line) {
    const char *override = getenv("EVOSHELL_IPC_SOCK");
    char path[256];
    if (override && override[0]) {
        snprintf(path, sizeof(path), "%s", override);
    } else {
        const char *rt = getenv("XDG_RUNTIME_DIR");
        if (!rt || rt[0] != '/') return;
        snprintf(path, sizeof(path), "%s/evoshell/ipc.sock", rt);
    }

    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return;

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    if (strlen(path) >= sizeof(addr.sun_path)) {
        close(fd);
        return;
    }
    memcpy(addr.sun_path, path, strlen(path) + 1);

    struct timeval tv = { .tv_sec = 0, .tv_usec = 300000 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0) {
        size_t len = strlen(line);
        size_t sent = 0;
        while (sent < len) {
            ssize_t n = send(fd, line + sent, len - sent, MSG_NOSIGNAL);
            if (n < 0) {
                if (errno == EINTR) continue;
                break;
            }
            if (n == 0) break;
            sent += (size_t)n;
        }
        char discard[256];
        (void)recv(fd, discard, sizeof(discard), 0);
    }
    close(fd);
}

static void notify_ui_begin(const char *cookie, const char *message, const char *user,
                            const char *program, const char *command_line, const char *err_msg) {
    GString *s = g_string_new("{\"cmd\":\"polkit_prompt\",\"cookie\":\"");
    json_escape_append(s, cookie);
    g_string_append(s, "\",\"message\":\"");
    json_escape_append(s, message);
    g_string_append(s, "\",\"user\":\"");
    json_escape_append(s, user);
    g_string_append(s, "\",\"program\":\"");
    json_escape_append(s, program ? program : "");
    g_string_append(s, "\",\"command_line\":\"");
    json_escape_append(s, command_line ? command_line : "");
    g_string_append(s, "\",\"error\":\"");
    json_escape_append(s, err_msg ? err_msg : "");
    g_string_append(s, "\"}\n");
    send_ipc_json(s->str);
    g_string_free(s, TRUE);
}

static void notify_ui_finish(const char *cookie) {
    GString *s = g_string_new("{\"cmd\":\"polkit_close\",\"cookie\":\"");
    json_escape_append(s, cookie ? cookie : "");
    g_string_append(s, "\"}\n");
    send_ipc_json(s->str);
    g_string_free(s, TRUE);
}

static void auth_req_free(AuthReq *req) {
    if (!req) return;
    g_atomic_int_set(&req->completed, 1);
    if (g_active == req) g_active = NULL;
    /* Disconnect cancellable BEFORE removing cancel_idle_id so no worker thread can schedule an idle after removal. */
    if (req->cancellable) {
        if (req->cancel_id) {
            g_cancellable_disconnect(req->cancellable, req->cancel_id);
            req->cancel_id = 0;
        }
        g_object_unref(req->cancellable);
        req->cancellable = NULL;
    }
    if (req->cancel_idle_id) {
        g_source_remove(req->cancel_idle_id);
        req->cancel_idle_id = 0;
    }
    if (req->session) {
        g_signal_handlers_disconnect_by_data(req->session, req);
        g_object_unref(req->session);
    }
    if (req->identity) g_object_unref(req->identity);
    if (req->task) g_object_unref(req->task);
    g_free(req->cookie);
    g_free(req->message);
    g_free(req->user);
    g_free(req->program);
    g_free(req->command_line);
    g_free(req->last_error);
    g_free(req);
}

static void start_polkit_session(AuthReq *req, const char *err_msg);

static gboolean on_auth_cancel_idle(gpointer user_data) {
    AuthReq *req = (AuthReq *)user_data;
    if (req != g_active || g_atomic_int_get(&req->completed)) return G_SOURCE_REMOVE;
    req->cancel_idle_id = 0;
    req->cancelled = TRUE;
    notify_ui_finish(req->cookie);
    if (req->session) {
        polkit_agent_session_cancel(req->session);
    } else {
        g_atomic_int_set(&req->completed, 1);
        g_task_return_new_error(req->task, POLKIT_ERROR, POLKIT_ERROR_CANCELLED, "Authentication cancelled");
        auth_req_free(req);
    }
    return G_SOURCE_REMOVE;
}

static void on_auth_cancelled(GCancellable *cancellable, gpointer user_data) {
    (void)cancellable;
    AuthReq *req = (AuthReq *)user_data;
    if (!req || g_atomic_int_get(&req->completed)) return;
    req->cancelled = TRUE;
    if (!req->cancel_idle_id) {
        req->cancel_idle_id = g_idle_add(on_auth_cancel_idle, req);
    }
}

static void on_session_request(PolkitAgentSession *session, gchar *request, gboolean echo_on, gpointer user_data) {
    (void)session;
    (void)request;
    (void)echo_on;
    AuthReq *req = (AuthReq *)user_data;
    if (!req || g_atomic_int_get(&req->completed)) return;
    notify_ui_begin(req->cookie, req->message, req->user, req->program, req->command_line, req->last_error);
}

static void on_session_completed(PolkitAgentSession *session, gboolean gained_auth, gpointer user_data) {
    (void)session;
    AuthReq *req = (AuthReq *)user_data;
    if (!req || g_atomic_int_get(&req->completed)) return;

    if (gained_auth || req->cancelled) {
        g_atomic_int_set(&req->completed, 1);
        notify_ui_finish(req->cookie);
        if (req->cancelled) {
            g_task_return_new_error(req->task, POLKIT_ERROR, POLKIT_ERROR_CANCELLED, "Authentication cancelled");
        } else {
            g_task_return_boolean(req->task, TRUE);
        }
        auth_req_free(req);
        return;
    }

    if (!req->response_sent) {
        /* Session failed before user submitted credentials (e.g. expired cookie or PAM error); avoid tight restart loop. */
        g_atomic_int_set(&req->completed, 1);
        notify_ui_finish(req->cookie);
        g_task_return_new_error(req->task, POLKIT_ERROR, POLKIT_ERROR_FAILED, "%s",
            (req->last_error && req->last_error[0]) ? req->last_error : "Authentication failed");
        auth_req_free(req);
        return;
    }

    /* Wrong password: start a fresh PolkitAgentSession and ask UI to retry with error highlight */
    g_signal_handlers_disconnect_by_data(req->session, req);
    g_clear_object(&req->session);
    start_polkit_session(req, "Authentication failed");
}

static void on_session_show_error(PolkitAgentSession *session, gchar *text, gpointer user_data) {
    (void)session;
    AuthReq *req = (AuthReq *)user_data;
    if (!req || g_atomic_int_get(&req->completed)) return;
    const char *msg = (text && text[0]) ? text : "Authentication failed";
    g_free(req->last_error);
    req->last_error = g_strdup(msg);
    notify_ui_begin(req->cookie, req->message, req->user, req->program, req->command_line, req->last_error);
}

static void on_session_show_info(PolkitAgentSession *session, gchar *text, gpointer user_data) {
    (void)session; (void)text; (void)user_data;
}

static void start_polkit_session(AuthReq *req, const char *err_msg) {
    req->response_sent = FALSE;
    g_free(req->last_error);
    req->last_error = (err_msg && err_msg[0]) ? g_strdup(err_msg) : NULL;
    req->session = polkit_agent_session_new(req->identity, req->cookie);
    g_signal_connect(req->session, "request", G_CALLBACK(on_session_request), req);
    g_signal_connect(req->session, "completed", G_CALLBACK(on_session_completed), req);
    g_signal_connect(req->session, "show-error", G_CALLBACK(on_session_show_error), req);
    g_signal_connect(req->session, "show-info", G_CALLBACK(on_session_show_info), req);
    if (req->last_error) {
        notify_ui_begin(req->cookie, req->message, req->user, req->program, req->command_line, req->last_error);
    }
    polkit_agent_session_initiate(req->session);
}

/* ---- Private reply socket from evodesk UI ---- */

static gboolean on_reply_readable(gint fd, GIOCondition cond, gpointer user_data) {
    (void)cond; (void)user_data;
    for (;;) {
        int c = accept4(fd, NULL, NULL, SOCK_CLOEXEC);
        if (c < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            break;
        }
        struct timeval rtv = { .tv_sec = 0, .tv_usec = 500000 };
        setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &rtv, sizeof(rtv));
        struct ucred cred;
        socklen_t cred_len = sizeof(cred);
        if (getsockopt(c, SOL_SOCKET, SO_PEERCRED, &cred, &cred_len) != 0 || cred.uid != geteuid()) {
            close(c);
            continue;
        }
        char buf[1024];
        memset(buf, 0, sizeof(buf));
        size_t total = 0;
        while (total < sizeof(buf) - 1) {
            ssize_t r = recv(c, buf + total, sizeof(buf) - 1 - total, 0);
            if (r < 0) {
                if (errno == EINTR) continue;
                break;
            }
            if (r == 0) break;
            total += (size_t)r;
            if (memchr(buf, '\n', total) != NULL) break;
        }
        buf[total] = '\0';
        close(c);
        if (total == 0 || !g_active || g_atomic_int_get(&g_active->completed)) {
            explicit_bzero(buf, sizeof(buf));
            continue;
        }
        /* Format: "OK\t<cookie>\t<password>\n" or "CANCEL\t<cookie>\n" */
        char *nl = strchr(buf, '\n');
        if (nl) *nl = '\0';
        char *t1 = strchr(buf, '\t');
        if (!t1) {
            explicit_bzero(buf, sizeof(buf));
            continue;
        }
        *t1 = '\0';
        char *cookie = t1 + 1;
        char *t2 = strchr(cookie, '\t');
        char *pw = NULL;
        if (t2) {
            *t2 = '\0';
            pw = t2 + 1;
        }
        if (strcmp(cookie, g_active->cookie) == 0) {
            if (strcmp(buf, "OK") == 0 && pw && g_active->session) {
                g_clear_pointer(&g_active->last_error, g_free);
                g_active->response_sent = TRUE;
                polkit_agent_session_response(g_active->session, pw);
            } else if (strcmp(buf, "CANCEL") == 0) {
                g_active->cancelled = TRUE;
                if (g_active->session) {
                    polkit_agent_session_cancel(g_active->session);
                } else {
                    g_atomic_int_set(&g_active->completed, 1);
                    notify_ui_finish(g_active->cookie);
                    g_task_return_new_error(g_active->task, POLKIT_ERROR, POLKIT_ERROR_CANCELLED, "Authentication cancelled");
                    auth_req_free(g_active);
                }
            }
        }
        explicit_bzero(buf, sizeof(buf));
    }
    return G_SOURCE_CONTINUE;
}

/* ---- PolkitAgentListener subclass ---- */

#define EVO_TYPE_POLKIT_LISTENER (evo_polkit_listener_get_type())
G_DECLARE_FINAL_TYPE(EvoPolkitListener, evo_polkit_listener, EVO, POLKIT_LISTENER, PolkitAgentListener)

struct _EvoPolkitListener {
    PolkitAgentListener parent_instance;
};

G_DEFINE_TYPE(EvoPolkitListener, evo_polkit_listener, POLKIT_AGENT_TYPE_LISTENER)

static gchar *identity_to_username(PolkitIdentity *id) {
    struct passwd pwd;
    struct passwd *pw = NULL;
    char pwbuf[1024];
    if (POLKIT_IS_UNIX_USER(id)) {
        const gchar *name = polkit_unix_user_get_name(POLKIT_UNIX_USER(id));
        if (name && name[0]) return g_strdup(name);
        uid_t uid = (uid_t)polkit_unix_user_get_uid(POLKIT_UNIX_USER(id));
        if (getpwuid_r(uid, &pwd, pwbuf, sizeof(pwbuf), &pw) == 0 && pw && pw->pw_name && pw->pw_name[0]) {
            return g_strdup(pw->pw_name);
        }
        return g_strdup_printf("%u", (unsigned)uid);
    }
    if (getpwuid_r(geteuid(), &pwd, pwbuf, sizeof(pwbuf), &pw) == 0 && pw && pw->pw_name && pw->pw_name[0]) {
        return g_strdup(pw->pw_name);
    }
    const char *env_u = getenv("USER");
    if (env_u && env_u[0]) return g_strdup(env_u);
    return g_strdup("unknown");
}

static void evo_polkit_init_auth(
    PolkitAgentListener *listener,
    const gchar *action_id,
    const gchar *message,
    const gchar *icon_name,
    PolkitDetails *details,
    const gchar *cookie,
    GList *identities,
    GCancellable *cancellable,
    GAsyncReadyCallback callback,
    gpointer user_data
) {
    (void)action_id; (void)icon_name;
    GTask *task = g_task_new(listener, cancellable, callback, user_data);
    if (cancellable && g_cancellable_is_cancelled(cancellable)) {
        g_task_return_new_error(task, POLKIT_ERROR, POLKIT_ERROR_CANCELLED, "Authentication cancelled");
        g_object_unref(task);
        return;
    }
    if (!identities || !identities->data) {
        g_task_return_new_error(task, POLKIT_ERROR, POLKIT_ERROR_FAILED, "No identities provided");
        g_object_unref(task);
        return;
    }
    if (g_active) {
        g_task_return_new_error(task, POLKIT_ERROR, POLKIT_ERROR_FAILED, "Another authentication is already active");
        g_object_unref(task);
        return;
    }

    PolkitIdentity *id = POLKIT_IDENTITY(g_object_ref(identities->data));
    const char *detail_prog = details ? polkit_details_lookup(details, "program") : NULL;
    const char *detail_cmd = details ? polkit_details_lookup(details, "command_line") : NULL;

    AuthReq *req = g_new0(AuthReq, 1);
    req->task = task;
    req->identity = id;
    req->cookie = g_strdup(cookie ? cookie : "");
    req->message = g_strdup(message ? message : "Authentication required");
    req->user = identity_to_username(id);
    req->program = g_strdup(detail_prog ? detail_prog : "");
    req->command_line = g_strdup(detail_cmd ? detail_cmd : "");
    g_active = req;

    if (cancellable) {
        req->cancellable = g_object_ref(cancellable);
        req->cancel_id = g_cancellable_connect(cancellable, G_CALLBACK(on_auth_cancelled), req, NULL);
    }

    if (req->cancelled) {
        return;
    }

    start_polkit_session(req, NULL);
}

static gboolean evo_polkit_finish_auth(PolkitAgentListener *listener, GAsyncResult *res, GError **error) {
    (void)listener;
    return g_task_propagate_boolean(G_TASK(res), error);
}

static void evo_polkit_listener_class_init(EvoPolkitListenerClass *klass) {
    PolkitAgentListenerClass *lc = POLKIT_AGENT_LISTENER_CLASS(klass);
    lc->initiate_authentication = evo_polkit_init_auth;
    lc->initiate_authentication_finish = evo_polkit_finish_auth;
}

static void evo_polkit_listener_init(EvoPolkitListener *self) {
    (void)self;
}

static gboolean on_unix_sig(gpointer user_data) {
    (void)user_data;
    evo_bridge_request_stop();
    if (g_loop) g_main_loop_quit(g_loop);
    return G_SOURCE_REMOVE;
}

static gboolean on_stop_fd_readable(gint fd, GIOCondition cond, gpointer user_data) {
    (void)fd; (void)cond; (void)user_data;
    if (g_loop) g_main_loop_quit(g_loop);
    return G_SOURCE_REMOVE;
}

static gchar *lookup_display_session_id(void) {
    const char *env_sid = getenv("XDG_SESSION_ID");
    if (env_sid && env_sid[0]) {
        return g_strdup(env_sid);
    }
    GError *err = NULL;
    GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SYSTEM, NULL, &err);
    if (!bus) {
        g_clear_error(&err);
        return NULL;
    }
    GVariant *u_res = g_dbus_connection_call_sync(
        bus,
        "org.freedesktop.login1",
        "/org/freedesktop/login1",
        "org.freedesktop.login1.Manager",
        "GetUser",
        g_variant_new("(u)", (guint32)geteuid()),
        G_VARIANT_TYPE("(o)"),
        G_DBUS_CALL_FLAGS_NONE,
        2000,
        NULL,
        &err
    );
    if (!u_res) {
        g_clear_error(&err);
        g_object_unref(bus);
        return NULL;
    }
    const gchar *user_path = NULL;
    g_variant_get(u_res, "(&o)", &user_path);

    GVariant *p_res = g_dbus_connection_call_sync(
        bus,
        "org.freedesktop.login1",
        user_path,
        "org.freedesktop.DBus.Properties",
        "Get",
        g_variant_new("(ss)", "org.freedesktop.login1.User", "Display"),
        G_VARIANT_TYPE("(v)"),
        G_DBUS_CALL_FLAGS_NONE,
        2000,
        NULL,
        &err
    );
    g_variant_unref(u_res);
    g_object_unref(bus);
    if (!p_res) {
        g_clear_error(&err);
        return NULL;
    }
    GVariant *inner = NULL;
    g_variant_get(p_res, "(v)", &inner);
    gchar *sid_out = NULL;
    if (inner && g_variant_is_of_type(inner, G_VARIANT_TYPE("(so)"))) {
        const gchar *sid = NULL;
        const gchar *spath = NULL;
        g_variant_get(inner, "(&s&o)", &sid, &spath);
        if (sid && sid[0]) {
            sid_out = g_strdup(sid);
        }
    }
    if (inner) g_variant_unref(inner);
    g_variant_unref(p_res);
    return sid_out;
}

int evo_polkit_bridge_run(void) {

    const char *rt = getenv("XDG_RUNTIME_DIR");
    if (!rt || rt[0] != '/') {
        fprintf(stderr, "evo-polkit-bridge: XDG_RUNTIME_DIR is unset or invalid; refusing /tmp fallback\n");
        return 1;
    }
    char dir[256];
    snprintf(dir, sizeof(dir), "%s/evoshell", rt);
    mkdir(dir, 0700);
    snprintf(g_reply_sock_path, sizeof(g_reply_sock_path), "%s/polkit-reply.sock", dir);

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    if (strlen(g_reply_sock_path) >= sizeof(addr.sun_path)) {
        fprintf(stderr, "evo-polkit-bridge: socket path too long\n");
        return 1;
    }
    unlink(g_reply_sock_path);

    g_reply_listen_fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (g_reply_listen_fd < 0) {
        return 1;
    }
    memcpy(addr.sun_path, g_reply_sock_path, strlen(g_reply_sock_path) + 1);
    if (bind(g_reply_listen_fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        close(g_reply_listen_fd);
        g_reply_listen_fd = -1;
        return 1;
    }
    chmod(g_reply_sock_path, 0600);
    if (listen(g_reply_listen_fd, 8) < 0) {
        unlink(g_reply_sock_path);
        close(g_reply_listen_fd);
        g_reply_listen_fd = -1;
        return 1;
    }

    GError *err = NULL;
    PolkitSubject *subject = NULL;
    gchar *display_sid = lookup_display_session_id();
    if (display_sid) {
        subject = polkit_unix_session_new(display_sid);
        g_free(display_sid);
    }
    if (!subject) {
        subject = polkit_unix_session_new_for_process_sync(getpid(), NULL, &err);
    }
    if (!subject) {
        fprintf(stderr, "evo-polkit-bridge: session lookup failed: %s\n", err ? err->message : "unknown");
        g_clear_error(&err);
        unlink(g_reply_sock_path);
        close(g_reply_listen_fd);
        return 1;
    }

    EvoPolkitListener *listener = g_object_new(EVO_TYPE_POLKIT_LISTENER, NULL);
    gpointer reg_handle = polkit_agent_listener_register(
        POLKIT_AGENT_LISTENER(listener),
        POLKIT_AGENT_REGISTER_FLAGS_NONE,
        subject,
        "/org/evoshell/PolicyKit1/AuthenticationAgent",
        NULL,
        &err
    );
    if (!reg_handle) {
        fprintf(stderr, "evo-polkit-bridge: register failed: %s\n", err ? err->message : "unknown");
        g_clear_error(&err);
        g_object_unref(listener);
        g_object_unref(subject);
        unlink(g_reply_sock_path);
        close(g_reply_listen_fd);
        return 1;
    }

    guint reply_src_id = g_unix_fd_add(g_reply_listen_fd, G_IO_IN, on_reply_readable, NULL);
    int stop_fd = evo_bridge_stop_fd();
    guint stop_src_id = (stop_fd >= 0) ? g_unix_fd_add(stop_fd, G_IO_IN, on_stop_fd_readable, NULL) : 0;
    guint term_src_id = g_unix_signal_add(SIGTERM, on_unix_sig, NULL);
    guint int_src_id = g_unix_signal_add(SIGINT, on_unix_sig, NULL);

    g_loop = g_main_loop_new(NULL, FALSE);
    if (!g_evo_bridge_stop) {
        g_main_loop_run(g_loop);
    }

    if (reply_src_id) g_source_remove(reply_src_id);
    if (stop_src_id) g_source_remove(stop_src_id);
    if (term_src_id) g_source_remove(term_src_id);
    if (int_src_id) g_source_remove(int_src_id);

    if (g_active) {
        AuthReq *req = g_active;
        req->cancelled = TRUE;
        if (!g_atomic_int_get(&req->completed)) {
            g_atomic_int_set(&req->completed, 1);
            notify_ui_finish(req->cookie);
            if (req->session) {
                polkit_agent_session_cancel(req->session);
            }
            if (req->task) {
                g_task_return_new_error(req->task, POLKIT_ERROR, POLKIT_ERROR_CANCELLED, "Authentication cancelled");
            }
        }
        auth_req_free(req);
    }

    polkit_agent_listener_unregister(reg_handle);
    g_main_loop_unref(g_loop);
    g_loop = NULL;
    g_object_unref(listener);
    g_object_unref(subject);
    unlink(g_reply_sock_path);
    close(g_reply_listen_fd);
    g_reply_listen_fd = -1;
    return 0;
}
