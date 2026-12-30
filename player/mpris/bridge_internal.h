/*
 * Shared internal helpers for evoplayer's MPRIS2 D-Bus bridge.
 */
#ifndef EVOPLAYER_MPRIS_INTERNAL_H
#define EVOPLAYER_MPRIS_INTERNAL_H

#define _GNU_SOURCE
#include <ctype.h>
#include <dbus/dbus.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#define BUS_NAME "org.mpris.MediaPlayer2.evoplayer"
#define OBJ_PATH "/org/mpris/MediaPlayer2"
#define MAX_IPC_BYTES (4 * 1024 * 1024)
#define MAX_TIME_SEC 1.0e12

extern char mpris_socket_path[512];

typedef struct {
    int fd;
    char *buf;
    size_t len;
    size_t cap;
} MprisSub;

typedef void (*mpris_line_cb)(const char *line, void *ctx);

uint64_t mpris_monotonic_ms(void);
double mpris_clamp_double(double v, double lo, double hi);
dbus_int64_t mpris_seconds_to_us(double sec);
int mpris_ipc_call_dyn(const char *method, const char *params, char **out_buf);
void mpris_sub_init(MprisSub *sub);
void mpris_sub_close(MprisSub *sub);
int mpris_sub_connect(MprisSub *sub);
int mpris_sub_pump(MprisSub *sub, mpris_line_cb cb, void *ctx);
const char *mpris_json_obj_find(const char *obj, const char *key);
void mpris_sanitize_utf8_buf(const char *src, char *dst, size_t dst_len);
void mpris_json_str_field(const char *data_obj, const char *key, char *out, size_t out_len);
double mpris_json_num_field(const char *data_obj, const char *key);
int mpris_json_bool_field(const char *data_obj, const char *key);
const char *mpris_playback_status(const char *state);

#endif
