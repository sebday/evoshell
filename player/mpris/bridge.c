/*
 * evoplayer-mpris: event-driven D-Bus MPRIS2 bridge for evoplayer.
 * Multiplexes D-Bus fd, persistent `state.subscribe` socket, and signalfd via poll().
 * Unix socket IPC and JSON field helpers live in json_ipc.c.
 */
#include "bridge_internal.h"

typedef struct {
    char state[64];
    char title[512];
    char artist[512];
    char album[512];
    char path[1024];
    char art[1024];
    double duration;
    double position;
    uint64_t pos_mono_ms;
    double volume;
    int shuffle;
    int repeat;
    int valid;
} MprisState;

typedef struct {
    DBusConnection *conn;
    int *got_state;
} SubCtx;

static MprisState g_state;

static double cached_position_sec(const MprisState *st) {
    if (!st->valid) return 0.0;
    double pos = st->position;
    if (strcmp(st->state, "playing") == 0 && st->pos_mono_ms > 0u) {
        uint64_t now = mpris_monotonic_ms();
        if (now > st->pos_mono_ms) {
            pos += (double)(now - st->pos_mono_ms) / 1000.0;
        }
        if (st->duration > 0.0 && pos > st->duration) {
            pos = st->duration;
        }
    }
    return mpris_clamp_double(pos, 0.0, MAX_TIME_SEC);
}

static void append_safe_dbus_str(DBusMessageIter *iter, const char *value) {
    char clean[2048];
    const char *safe = value ? value : "";
    if (!dbus_validate_utf8(safe, NULL)) {
        mpris_sanitize_utf8_buf(safe, clean, sizeof(clean));
        safe = clean;
    }
    dbus_message_iter_append_basic(iter, DBUS_TYPE_STRING, &safe);
}

static void append_variant_str(DBusMessageIter *iter, const char *value) {
    DBusMessageIter variant;
    dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "s", &variant);
    append_safe_dbus_str(&variant, value);
    dbus_message_iter_close_container(iter, &variant);
}

static void append_variant_bool(DBusMessageIter *iter, dbus_bool_t value) {
    DBusMessageIter variant;
    dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "b", &variant);
    dbus_message_iter_append_basic(&variant, DBUS_TYPE_BOOLEAN, &value);
    dbus_message_iter_close_container(iter, &variant);
}

static void append_variant_double(DBusMessageIter *iter, double value) {
    DBusMessageIter variant;
    if (!isfinite(value)) value = 0.0;
    dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "d", &variant);
    dbus_message_iter_append_basic(&variant, DBUS_TYPE_DOUBLE, &value);
    dbus_message_iter_close_container(iter, &variant);
}

static void append_variant_i64(DBusMessageIter *iter, dbus_int64_t value) {
    DBusMessageIter variant;
    dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "x", &variant);
    dbus_message_iter_append_basic(&variant, DBUS_TYPE_INT64, &value);
    dbus_message_iter_close_container(iter, &variant);
}

static void append_dict_str(DBusMessageIter *dict, const char *key, const char *value) {
    DBusMessageIter entry;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    append_variant_str(&entry, value);
    dbus_message_iter_close_container(dict, &entry);
}

static void append_dict_bool(DBusMessageIter *dict, const char *key, dbus_bool_t value) {
    DBusMessageIter entry;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    append_variant_bool(&entry, value);
    dbus_message_iter_close_container(dict, &entry);
}

static void append_dict_double(DBusMessageIter *dict, const char *key, double value) {
    DBusMessageIter entry;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    append_variant_double(&entry, value);
    dbus_message_iter_close_container(dict, &entry);
}

static void append_dict_i64_us(DBusMessageIter *dict, const char *key, dbus_int64_t value) {
    DBusMessageIter entry;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    append_variant_i64(&entry, value);
    dbus_message_iter_close_container(dict, &entry);
}

static void encode_file_url(const char *path, char *out, size_t out_len) {
    size_t i = 0;
    const char *prefix = "file://";
    while (*prefix && i + 1 < out_len) out[i++] = *prefix++;
    for (const unsigned char *p = (const unsigned char *)path; *p && i + 1 < out_len; p++) {
        unsigned char c = *p;
        if (isalnum(c) || c == '/' || c == '-' || c == '_' || c == '.' || c == '~') {
            out[i++] = (char)c;
        } else if (i + 3 < out_len) {
            static const char hex[] = "0123456789ABCDEF";
            out[i++] = '%';
            out[i++] = hex[c >> 4];
            out[i++] = hex[c & 0xF];
        } else {
            break;
        }
    }
    out[i] = 0;
}

static void append_metadata(DBusMessageIter *iter, const MprisState *st) {
    DBusMessageIter variant, dict;
    dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "a{sv}", &variant);
    dbus_message_iter_open_container(&variant, DBUS_TYPE_ARRAY, "{sv}", &dict);
    const char *trackid_key = "mpris:trackid";
    DBusMessageIter entry, track_var;
    dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &trackid_key);
    dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "o", &track_var);
    const char *trackid = "/org/evoplayer/CurrentTrack";
    dbus_message_iter_append_basic(&track_var, DBUS_TYPE_OBJECT_PATH, &trackid);
    dbus_message_iter_close_container(&entry, &track_var);
    dbus_message_iter_close_container(&dict, &entry);
    if (st->title[0]) append_dict_str(&dict, "xesam:title", st->title);
    if (st->artist[0]) {
        const char *artist_key = "xesam:artist";
        DBusMessageIter a_entry, a_var, a_arr;
        dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, NULL, &a_entry);
        dbus_message_iter_append_basic(&a_entry, DBUS_TYPE_STRING, &artist_key);
        dbus_message_iter_open_container(&a_entry, DBUS_TYPE_VARIANT, "as", &a_var);
        dbus_message_iter_open_container(&a_var, DBUS_TYPE_ARRAY, "s", &a_arr);
        append_safe_dbus_str(&a_arr, st->artist);
        dbus_message_iter_close_container(&a_var, &a_arr);
        dbus_message_iter_close_container(&a_entry, &a_var);
        dbus_message_iter_close_container(&dict, &a_entry);
    }
    if (st->album[0]) append_dict_str(&dict, "xesam:album", st->album);
    if (st->path[0]) {
        char url[2048];
        if (strncmp(st->path, "http://", 7) == 0 || strncmp(st->path, "https://", 8) == 0 || strncmp(st->path, "file://", 7) == 0)
            snprintf(url, sizeof(url), "%s", st->path);
        else
            encode_file_url(st->path, url, sizeof(url));
        append_dict_str(&dict, "xesam:url", url);
    }
    if (st->art[0]) {
        char url[2048];
        if (strncmp(st->art, "file://", 7) == 0 || strncmp(st->art, "http://", 7) == 0 || strncmp(st->art, "https://", 8) == 0)
            snprintf(url, sizeof(url), "%s", st->art);
        else
            encode_file_url(st->art, url, sizeof(url));
        append_dict_str(&dict, "mpris:artUrl", url);
    }
    if (isfinite(st->duration) && st->duration > 0.0) {
        const char *len_key = "mpris:length";
        DBusMessageIter l_entry;
        dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, NULL, &l_entry);
        dbus_message_iter_append_basic(&l_entry, DBUS_TYPE_STRING, &len_key);
        append_variant_i64(&l_entry, mpris_seconds_to_us(st->duration));
        dbus_message_iter_close_container(&dict, &l_entry);
    }
    dbus_message_iter_close_container(&variant, &dict);
    dbus_message_iter_close_container(iter, &variant);
}

static void append_player_props(DBusMessageIter *dict, const MprisState *st) {
    append_dict_str(dict, "PlaybackStatus", mpris_playback_status(st->valid ? st->state : "stopped"));
    append_dict_str(dict, "LoopStatus", st->repeat ? "Track" : "None");
    append_dict_double(dict, "Rate", 1.0);
    append_dict_bool(dict, "Shuffle", st->shuffle ? 1 : 0);
    DBusMessageIter entry;
    const char *meta_key = "Metadata";
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &meta_key);
    append_metadata(&entry, st);
    dbus_message_iter_close_container(dict, &entry);
    append_dict_double(dict, "Volume", mpris_clamp_double(st->volume, 0.0, 100.0) / 100.0);
    append_dict_i64_us(dict, "Position", mpris_seconds_to_us(cached_position_sec(st)));
    append_dict_double(dict, "MinimumRate", 1.0);
    append_dict_double(dict, "MaximumRate", 1.0);
    append_dict_bool(dict, "CanGoNext", 1);
    append_dict_bool(dict, "CanGoPrevious", 1);
    append_dict_bool(dict, "CanPlay", 1);
    append_dict_bool(dict, "CanPause", 1);
    append_dict_bool(dict, "CanSeek", 1);
    append_dict_bool(dict, "CanControl", 1);
}

static void append_root_props(DBusMessageIter *dict) {
    append_dict_bool(dict, "CanQuit", 0);
    append_dict_bool(dict, "CanRaise", 0);
    append_dict_bool(dict, "HasTrackList", 0);
    append_dict_str(dict, "Identity", "evoplayer");
    append_dict_str(dict, "DesktopEntry", "evoplayer");
}

static int append_single_prop(DBusMessageIter *iter, const char *iface, const char *prop, const MprisState *st) {
    if (strcmp(iface, "org.mpris.MediaPlayer2") == 0) {
        if (strcmp(prop, "CanQuit") == 0) { append_variant_bool(iter, 0); return 1; }
        if (strcmp(prop, "CanRaise") == 0) { append_variant_bool(iter, 0); return 1; }
        if (strcmp(prop, "HasTrackList") == 0) { append_variant_bool(iter, 0); return 1; }
        if (strcmp(prop, "Identity") == 0) { append_variant_str(iter, "evoplayer"); return 1; }
        if (strcmp(prop, "DesktopEntry") == 0) { append_variant_str(iter, "evoplayer"); return 1; }
        return 0;
    }
    if (strcmp(iface, "org.mpris.MediaPlayer2.Player") == 0) {
        if (strcmp(prop, "PlaybackStatus") == 0) {
            append_variant_str(iter, mpris_playback_status(st->valid ? st->state : "stopped"));
            return 1;
        }
        if (strcmp(prop, "LoopStatus") == 0) {
            append_variant_str(iter, st->repeat ? "Track" : "None");
            return 1;
        }
        if (strcmp(prop, "Rate") == 0 || strcmp(prop, "MinimumRate") == 0 || strcmp(prop, "MaximumRate") == 0) {
            append_variant_double(iter, 1.0);
            return 1;
        }
        if (strcmp(prop, "Shuffle") == 0) {
            append_variant_bool(iter, st->shuffle ? 1 : 0);
            return 1;
        }
        if (strcmp(prop, "Metadata") == 0) {
            append_metadata(iter, st);
            return 1;
        }
        if (strcmp(prop, "Volume") == 0) {
            append_variant_double(iter, mpris_clamp_double(st->volume, 0.0, 100.0) / 100.0);
            return 1;
        }
        if (strcmp(prop, "Position") == 0) {
            append_variant_i64(iter, mpris_seconds_to_us(cached_position_sec(st)));
            return 1;
        }
        if (strcmp(prop, "CanGoNext") == 0 || strcmp(prop, "CanGoPrevious") == 0 ||
            strcmp(prop, "CanPlay") == 0 || strcmp(prop, "CanPause") == 0 ||
            strcmp(prop, "CanSeek") == 0 || strcmp(prop, "CanControl") == 0) {
            append_variant_bool(iter, 1);
            return 1;
        }
        return 0;
    }
    return 0;
}

static void emit_properties_changed(DBusConnection *conn, const MprisState *st) {
    DBusMessage *sig = dbus_message_new_signal(OBJ_PATH, "org.freedesktop.DBus.Properties", "PropertiesChanged");
    if (!sig) return;
    DBusMessageIter iter, dict, empty;
    dbus_message_iter_init_append(sig, &iter);
    const char *iface = "org.mpris.MediaPlayer2.Player";
    dbus_message_iter_append_basic(&iter, DBUS_TYPE_STRING, &iface);
    dbus_message_iter_open_container(&iter, DBUS_TYPE_ARRAY, "{sv}", &dict);
    append_player_props(&dict, st);
    dbus_message_iter_close_container(&iter, &dict);
    dbus_message_iter_open_container(&iter, DBUS_TYPE_ARRAY, "s", &empty);
    dbus_message_iter_close_container(&iter, &empty);
    dbus_connection_send(conn, sig, NULL);
    dbus_message_unref(sig);
}

static void on_sub_line(const char *line, void *ctx) {
    SubCtx *sctx = (SubCtx *)ctx;
    const char *ev_ptr = mpris_json_obj_find(line, "event");
    if (ev_ptr) {
        char ev_name[32];
        mpris_json_str_field(line, "event", ev_name, sizeof(ev_name));
        if (strcmp(ev_name, "state") != 0) return;
    } else if (!mpris_json_bool_field(line, "ok")) {
        return;
    }
    const char *data = mpris_json_obj_find(line, "data");
    if (!data || *data != '{') return;

    MprisState next;
    memset(&next, 0, sizeof(next));
    mpris_json_str_field(data, "state", next.state, sizeof(next.state));
    mpris_json_str_field(data, "title", next.title, sizeof(next.title));
    mpris_json_str_field(data, "artist", next.artist, sizeof(next.artist));
    mpris_json_str_field(data, "album", next.album, sizeof(next.album));
    mpris_json_str_field(data, "path", next.path, sizeof(next.path));
    mpris_json_str_field(data, "art", next.art, sizeof(next.art));
    next.duration = mpris_clamp_double(mpris_json_num_field(data, "duration"), 0.0, MAX_TIME_SEC);
    next.position = mpris_clamp_double(mpris_json_num_field(data, "position"), 0.0, MAX_TIME_SEC);
    next.pos_mono_ms = mpris_monotonic_ms();
    next.volume = mpris_clamp_double(mpris_json_num_field(data, "volume"), 0.0, 100.0);
    next.shuffle = mpris_json_bool_field(data, "shuffle");
    next.repeat = mpris_json_bool_field(data, "repeat");
    next.valid = 1;

    int prev_vol = (int)(g_state.volume + 0.5);
    int next_vol = (int)(next.volume + 0.5);
    int changed = !g_state.valid ||
        strcmp(next.state, g_state.state) != 0 ||
        strcmp(next.title, g_state.title) != 0 ||
        strcmp(next.artist, g_state.artist) != 0 ||
        strcmp(next.album, g_state.album) != 0 ||
        strcmp(next.path, g_state.path) != 0 ||
        strcmp(next.art, g_state.art) != 0 ||
        next_vol != prev_vol ||
        next.shuffle != g_state.shuffle ||
        next.repeat != g_state.repeat ||
        fabs(next.duration - g_state.duration) > 0.5;

    g_state = next;
    if (sctx->got_state) *(sctx->got_state) = 1;
    if (changed) {
        emit_properties_changed(sctx->conn, &g_state);
    }
}

static void send_empty_reply(DBusConnection *conn, DBusMessage *msg) {
    DBusMessage *reply = dbus_message_new_method_return(msg);
    if (reply) {
        dbus_connection_send(conn, reply, NULL);
        dbus_message_unref(reply);
    }
}

static void send_error_reply(DBusConnection *conn, DBusMessage *msg, const char *err_name, const char *err_msg) {
    DBusMessage *reply = dbus_message_new_error(msg, err_name, err_msg);
    if (reply) {
        dbus_connection_send(conn, reply, NULL);
        dbus_message_unref(reply);
    }
}

static DBusHandlerResult handle_msg(DBusConnection *conn, DBusMessage *msg, void *user) {
    (void)user;
    if (dbus_message_is_method_call(msg, "org.freedesktop.DBus.Introspectable", "Introspect")) {
        DBusMessage *reply = dbus_message_new_method_return(msg);
        if (!reply) return DBUS_HANDLER_RESULT_HANDLED;
        const char *xml =
            "<!DOCTYPE node PUBLIC \"-//freedesktop//DTD D-BUS Object Introspection 1.0//EN\" "
            "\"http://www.freedesktop.org/standards/dbus/1.0/introspect.dtd\">"
            "<node><interface name=\"org.mpris.MediaPlayer2\">"
            "<method name=\"Raise\"/><method name=\"Quit\"/>"
            "<property name=\"Identity\" type=\"s\" access=\"read\"/>"
            "<property name=\"DesktopEntry\" type=\"s\" access=\"read\"/>"
            "<property name=\"CanQuit\" type=\"b\" access=\"read\"/>"
            "<property name=\"CanRaise\" type=\"b\" access=\"read\"/>"
            "<property name=\"HasTrackList\" type=\"b\" access=\"read\"/>"
            "</interface><interface name=\"org.mpris.MediaPlayer2.Player\">"
            "<method name=\"PlayPause\"/><method name=\"Play\"/><method name=\"Pause\"/>"
            "<method name=\"Stop\"/><method name=\"Next\"/><method name=\"Previous\"/>"
            "<method name=\"Seek\"><arg direction=\"in\" type=\"x\"/></method>"
            "<method name=\"SetPosition\"><arg direction=\"in\" type=\"o\"/><arg direction=\"in\" type=\"x\"/></method>"
            "<property name=\"PlaybackStatus\" type=\"s\" access=\"read\"/>"
            "<property name=\"LoopStatus\" type=\"s\" access=\"readwrite\"/>"
            "<property name=\"Rate\" type=\"d\" access=\"read\"/>"
            "<property name=\"Shuffle\" type=\"b\" access=\"readwrite\"/>"
            "<property name=\"Metadata\" type=\"a{sv}\" access=\"read\"/>"
            "<property name=\"Volume\" type=\"d\" access=\"readwrite\"/>"
            "<property name=\"Position\" type=\"x\" access=\"read\"/>"
            "</interface></node>";
        dbus_message_append_args(reply, DBUS_TYPE_STRING, &xml, DBUS_TYPE_INVALID);
        dbus_connection_send(conn, reply, NULL);
        dbus_message_unref(reply);
        return DBUS_HANDLER_RESULT_HANDLED;
    }

    char *raw = NULL;
    if (dbus_message_is_method_call(msg, "org.mpris.MediaPlayer2.Player", "PlayPause")) {
        mpris_ipc_call_dyn("playback.toggle", "null", &raw);
        free(raw);
        send_empty_reply(conn, msg);
        return DBUS_HANDLER_RESULT_HANDLED;
    }
    if (dbus_message_is_method_call(msg, "org.mpris.MediaPlayer2.Player", "Play")) {
        if (!g_state.valid || strcmp(g_state.state, "playing") != 0) {
            mpris_ipc_call_dyn("playback.toggle", "null", &raw);
            free(raw);
        }
        send_empty_reply(conn, msg);
        return DBUS_HANDLER_RESULT_HANDLED;
    }
    if (dbus_message_is_method_call(msg, "org.mpris.MediaPlayer2.Player", "Pause")) {
        if (g_state.valid && strcmp(g_state.state, "playing") == 0) {
            mpris_ipc_call_dyn("playback.toggle", "null", &raw);
            free(raw);
        }
        send_empty_reply(conn, msg);
        return DBUS_HANDLER_RESULT_HANDLED;
    }
    if (dbus_message_is_method_call(msg, "org.mpris.MediaPlayer2.Player", "Next")) {
        mpris_ipc_call_dyn("playback.next", "null", &raw);
        free(raw);
        send_empty_reply(conn, msg);
        return DBUS_HANDLER_RESULT_HANDLED;
    }
    if (dbus_message_is_method_call(msg, "org.mpris.MediaPlayer2.Player", "Previous")) {
        mpris_ipc_call_dyn("playback.prev", "null", &raw);
        free(raw);
        send_empty_reply(conn, msg);
        return DBUS_HANDLER_RESULT_HANDLED;
    }
    if (dbus_message_is_method_call(msg, "org.mpris.MediaPlayer2.Player", "Stop")) {
        mpris_ipc_call_dyn("playback.stop", "null", &raw);
        free(raw);
        send_empty_reply(conn, msg);
        return DBUS_HANDLER_RESULT_HANDLED;
    }
    if (dbus_message_is_method_call(msg, "org.mpris.MediaPlayer2.Player", "Seek")) {
        dbus_int64_t offset = 0;
        if (!dbus_message_get_args(msg, NULL, DBUS_TYPE_INT64, &offset, DBUS_TYPE_INVALID)) {
            send_error_reply(conn, msg, DBUS_ERROR_INVALID_ARGS, "expected int64 offset");
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        double base = cached_position_sec(&g_state);
        double pos = mpris_clamp_double(base + ((double)offset / 1000000.0), 0.0, MAX_TIME_SEC);
        char params[128];
        snprintf(params, sizeof(params), "{\"seconds\":%.3f}", pos);
        mpris_ipc_call_dyn("playback.seek", params, &raw);
        free(raw);
        send_empty_reply(conn, msg);
        return DBUS_HANDLER_RESULT_HANDLED;
    }
    if (dbus_message_is_method_call(msg, "org.mpris.MediaPlayer2.Player", "SetPosition")) {
        const char *track_id = NULL;
        dbus_int64_t pos_us = 0;
        if (!dbus_message_get_args(msg, NULL, DBUS_TYPE_OBJECT_PATH, &track_id, DBUS_TYPE_INT64, &pos_us, DBUS_TYPE_INVALID)) {
            send_error_reply(conn, msg, DBUS_ERROR_INVALID_ARGS, "expected (object_path, int64)");
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        double pos = mpris_clamp_double((double)pos_us / 1000000.0, 0.0, MAX_TIME_SEC);
        char params[128];
        snprintf(params, sizeof(params), "{\"seconds\":%.3f}", pos);
        mpris_ipc_call_dyn("playback.seek", params, &raw);
        free(raw);
        send_empty_reply(conn, msg);
        return DBUS_HANDLER_RESULT_HANDLED;
    }
    if (dbus_message_is_method_call(msg, "org.freedesktop.DBus.Properties", "Set")) {
        DBusMessageIter it, val;
        if (!dbus_message_iter_init(msg, &it) || dbus_message_iter_get_arg_type(&it) != DBUS_TYPE_STRING) {
            send_error_reply(conn, msg, DBUS_ERROR_INVALID_ARGS, "expected iface");
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        const char *iface = NULL, *prop = NULL;
        dbus_message_iter_get_basic(&it, &iface);
        if (!dbus_message_iter_next(&it) || dbus_message_iter_get_arg_type(&it) != DBUS_TYPE_STRING) {
            send_error_reply(conn, msg, DBUS_ERROR_INVALID_ARGS, "expected property");
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        dbus_message_iter_get_basic(&it, &prop);
        if (!dbus_message_iter_next(&it) || dbus_message_iter_get_arg_type(&it) != DBUS_TYPE_VARIANT) {
            send_error_reply(conn, msg, DBUS_ERROR_INVALID_ARGS, "expected variant");
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        dbus_message_iter_recurse(&it, &val);
        if (strcmp(iface, "org.mpris.MediaPlayer2.Player") == 0) {
            if (strcmp(prop, "Volume") == 0 && dbus_message_iter_get_arg_type(&val) == DBUS_TYPE_DOUBLE) {
                double v = 0.0;
                dbus_message_iter_get_basic(&val, &v);
                if (!isfinite(v)) {
                    send_error_reply(conn, msg, DBUS_ERROR_INVALID_ARGS, "non-finite volume");
                    return DBUS_HANDLER_RESULT_HANDLED;
                }
                double clamped = mpris_clamp_double(v, 0.0, 1.0);
                int pct = (int)(clamped * 100.0 + 0.5);
                if (pct < 0) pct = 0;
                if (pct > 100) pct = 100;
                char params[64];
                snprintf(params, sizeof(params), "{\"volume\":%d}", pct);
                mpris_ipc_call_dyn("playback.volume.set", params, &raw);
                free(raw);
                send_empty_reply(conn, msg);
                return DBUS_HANDLER_RESULT_HANDLED;
            }
            if (strcmp(prop, "Shuffle") == 0 && dbus_message_iter_get_arg_type(&val) == DBUS_TYPE_BOOLEAN) {
                dbus_bool_t on = 0;
                dbus_message_iter_get_basic(&val, &on);
                mpris_ipc_call_dyn("playback.shuffle.set", on ? "{\"on\":true}" : "{\"on\":false}", &raw);
                free(raw);
                send_empty_reply(conn, msg);
                return DBUS_HANDLER_RESULT_HANDLED;
            }
            if (strcmp(prop, "LoopStatus") == 0 && dbus_message_iter_get_arg_type(&val) == DBUS_TYPE_STRING) {
                const char *s = NULL;
                dbus_message_iter_get_basic(&val, &s);
                int on = s && (strcmp(s, "Track") == 0 || strcmp(s, "Playlist") == 0);
                mpris_ipc_call_dyn("playback.repeat.set", on ? "{\"on\":true}" : "{\"on\":false}", &raw);
                free(raw);
                send_empty_reply(conn, msg);
                return DBUS_HANDLER_RESULT_HANDLED;
            }
        }
        send_error_reply(conn, msg, DBUS_ERROR_PROPERTY_READ_ONLY, "property not writable");
        return DBUS_HANDLER_RESULT_HANDLED;
    }
    if (dbus_message_is_method_call(msg, "org.freedesktop.DBus.Properties", "GetAll")) {
        const char *iface = NULL;
        if (!dbus_message_get_args(msg, NULL, DBUS_TYPE_STRING, &iface, DBUS_TYPE_INVALID) || !iface) {
            send_error_reply(conn, msg, DBUS_ERROR_INVALID_ARGS, "expected interface name");
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        int is_player = (strcmp(iface, "org.mpris.MediaPlayer2.Player") == 0);
        int is_root = (strcmp(iface, "org.mpris.MediaPlayer2") == 0);
        if (!is_player && !is_root) {
            send_error_reply(conn, msg, DBUS_ERROR_UNKNOWN_INTERFACE, "unknown interface");
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        DBusMessage *reply = dbus_message_new_method_return(msg);
        if (!reply) return DBUS_HANDLER_RESULT_HANDLED;
        DBusMessageIter iter, dict;
        dbus_message_iter_init_append(reply, &iter);
        dbus_message_iter_open_container(&iter, DBUS_TYPE_ARRAY, "{sv}", &dict);
        if (is_player) append_player_props(&dict, &g_state);
        else append_root_props(&dict);
        dbus_message_iter_close_container(&iter, &dict);
        dbus_connection_send(conn, reply, NULL);
        dbus_message_unref(reply);
        return DBUS_HANDLER_RESULT_HANDLED;
    }
    if (dbus_message_is_method_call(msg, "org.freedesktop.DBus.Properties", "Get")) {
        const char *iface = NULL;
        const char *prop = NULL;
        if (!dbus_message_get_args(msg, NULL, DBUS_TYPE_STRING, &iface, DBUS_TYPE_STRING, &prop, DBUS_TYPE_INVALID) || !iface || !prop) {
            send_error_reply(conn, msg, DBUS_ERROR_INVALID_ARGS, "expected (interface, property)");
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        DBusMessage *reply = dbus_message_new_method_return(msg);
        if (!reply) return DBUS_HANDLER_RESULT_HANDLED;
        DBusMessageIter iter;
        dbus_message_iter_init_append(reply, &iter);
        if (!append_single_prop(&iter, iface, prop, &g_state)) {
            dbus_message_unref(reply);
            send_error_reply(conn, msg, DBUS_ERROR_UNKNOWN_PROPERTY, "unknown property");
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        dbus_connection_send(conn, reply, NULL);
        dbus_message_unref(reply);
        return DBUS_HANDLER_RESULT_HANDLED;
    }
    if (dbus_message_is_method_call(msg, "org.mpris.MediaPlayer2", "Raise") ||
        dbus_message_is_method_call(msg, "org.mpris.MediaPlayer2", "Quit")) {
        send_empty_reply(conn, msg);
        return DBUS_HANDLER_RESULT_HANDLED;
    }
    return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
}

static uint64_t next_backoff(uint64_t cur) {
    uint64_t doubled = cur * 2u;
    return doubled > 5000u ? 5000u : doubled;
}

int main(void) {
    signal(SIGPIPE, SIG_IGN);

    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGTERM);
    sigaddset(&mask, SIGINT);
    int sig_fd = -1;
    if (sigprocmask(SIG_BLOCK, &mask, NULL) == 0) {
        sig_fd = signalfd(-1, &mask, SFD_NONBLOCK | SFD_CLOEXEC);
    }

    const char *override = getenv("EVOPLAYER_SOCKET");
    if (!override || !override[0]) override = getenv("EVOPLAYER_BLOOD_SOCKET");
    const char *runtime = getenv("XDG_RUNTIME_DIR");
    if (override && override[0]) {
        snprintf(mpris_socket_path, sizeof(mpris_socket_path), "%s", override);
    } else if (runtime && runtime[0]) {
        snprintf(mpris_socket_path, sizeof(mpris_socket_path), "%s/evoplayer.sock", runtime);
    } else {
        snprintf(mpris_socket_path, sizeof(mpris_socket_path), "/tmp/evoplayer-%lu/evoplayer.sock", (unsigned long)geteuid());
    }

    DBusError err;
    dbus_error_init(&err);
    DBusConnection *conn = dbus_bus_get(DBUS_BUS_SESSION, &err);
    if (!conn) {
        dbus_error_free(&err);
        if (sig_fd >= 0) close(sig_fd);
        return 1;
    }
    int r = dbus_bus_request_name(conn, BUS_NAME, DBUS_NAME_FLAG_DO_NOT_QUEUE, &err);
    if (dbus_error_is_set(&err) || r != DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER) {
        dbus_error_free(&err);
        if (sig_fd >= 0) close(sig_fd);
        return 1;
    }
    DBusObjectPathVTable vt = {0};
    vt.message_function = handle_msg;
    if (!dbus_connection_register_object_path(conn, OBJ_PATH, &vt, NULL)) {
        if (sig_fd >= 0) close(sig_fd);
        return 1;
    }
    int dbus_fd = -1;
    if (!dbus_connection_get_unix_fd(conn, &dbus_fd) || dbus_fd < 0) {
        if (sig_fd >= 0) close(sig_fd);
        return 1;
    }

    memset(&g_state, 0, sizeof(g_state));
    MprisSub sub;
    mpris_sub_init(&sub);
    uint64_t backoff_ms = 200u;
    uint64_t next_reconnect_ms = 0u;
    if (mpris_sub_connect(&sub) != 0) {
        next_reconnect_ms = mpris_monotonic_ms() + backoff_ms;
        backoff_ms = next_backoff(backoff_ms);
    }

    for (;;) {
        while (dbus_connection_dispatch(conn) == DBUS_DISPATCH_DATA_REMAINS) {}
        if (!dbus_connection_get_is_connected(conn)) break;
        if (dbus_connection_has_messages_to_send(conn)) {
            dbus_connection_flush(conn);
        }

        struct pollfd pfds[3];
        nfds_t nfds = 0;
        pfds[nfds].fd = dbus_fd;
        pfds[nfds].events = POLLIN | (dbus_connection_has_messages_to_send(conn) ? POLLOUT : 0);
        pfds[nfds].revents = 0;
        nfds++;

        int sig_idx = -1;
        if (sig_fd >= 0) {
            sig_idx = (int)nfds;
            pfds[nfds].fd = sig_fd;
            pfds[nfds].events = POLLIN;
            pfds[nfds].revents = 0;
            nfds++;
        }

        int sub_idx = -1;
        int timeout_ms = -1;
        if (sub.fd >= 0) {
            sub_idx = (int)nfds;
            pfds[nfds].fd = sub.fd;
            pfds[nfds].events = POLLIN;
            pfds[nfds].revents = 0;
            nfds++;
        } else {
            uint64_t now_ms = mpris_monotonic_ms();
            if (now_ms >= next_reconnect_ms) {
                timeout_ms = 0;
            } else {
                uint64_t rem = next_reconnect_ms - now_ms;
                timeout_ms = rem > 60000u ? 60000 : (int)rem;
            }
        }

        int pr = poll(pfds, nfds, timeout_ms);
        if (pr < 0) {
            if (errno == EINTR) continue;
            break;
        }

        if (sig_idx >= 0 && (pfds[sig_idx].revents & POLLIN)) {
            struct signalfd_siginfo si;
            while (read(sig_fd, &si, sizeof(si)) > 0) {}
            break;
        }

        if (pfds[0].revents & (POLLIN | POLLOUT | POLLERR | POLLHUP)) {
            if (!dbus_connection_read_write(conn, 0)) break;
            while (dbus_connection_dispatch(conn) == DBUS_DISPATCH_DATA_REMAINS) {}
            if (dbus_connection_has_messages_to_send(conn)) {
                dbus_connection_flush(conn);
            }
        }

        if (sub_idx >= 0 && (pfds[sub_idx].revents & (POLLIN | POLLERR | POLLHUP))) {
            int got_state = 0;
            SubCtx sctx = { .conn = conn, .got_state = &got_state };
            if (mpris_sub_pump(&sub, on_sub_line, &sctx) != 0) {
                mpris_sub_close(&sub);
                next_reconnect_ms = mpris_monotonic_ms() + backoff_ms;
                backoff_ms = next_backoff(backoff_ms);
            } else if (got_state) {
                backoff_ms = 200u;
            }
        }

        if (sub.fd < 0) {
            uint64_t now_ms = mpris_monotonic_ms();
            if (now_ms >= next_reconnect_ms) {
                if (mpris_sub_connect(&sub) == 0) {
                    next_reconnect_ms = 0u;
                } else {
                    next_reconnect_ms = now_ms + backoff_ms;
                    backoff_ms = next_backoff(backoff_ms);
                }
            }
        }
    }

    mpris_sub_close(&sub);
    free(sub.buf);
    if (sig_fd >= 0) close(sig_fd);
    return 0;
}
