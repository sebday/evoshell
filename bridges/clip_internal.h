/*
 * Shared internal types and storage prototypes for evo-clip-bridge.
 */
#ifndef EVO_CLIP_INTERNAL_H
#define EVO_CLIP_INTERNAL_H

#define _GNU_SOURCE
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>

#include "ext-data-control-v1-client-protocol.h"

#define MAX_HISTORY 60
#define MAX_CLIP_BYTES (16u * 1024u * 1024u)
#define MAX_PREVIEW_LEN 180

typedef struct {
    uint64_t id;
    char ext[8];
    char mime[64];
    char preview[256];
    uint64_t hash;
    size_t byte_len;
} ClipEntry;

typedef struct OfferState OfferState;
struct OfferState {
    struct ext_data_control_offer_v1 *offer;
    OfferState *prev;
    OfferState *next;
    uint64_t seq;
    bool has_png;
    bool has_jpeg;
    bool has_utf8;
    bool has_utf8_string;
    bool has_text;
    bool is_sensitive;
    bool is_self;
};

typedef struct {
    struct wl_display *dpy;
    struct wl_registry *reg;
    struct wl_seat *seat;
    struct ext_data_control_manager_v1 *mgr;
    struct ext_data_control_device_v1 *dev;

    struct ext_data_control_source_v1 *owned_src;
    uint8_t *owned_data;
    size_t owned_len;
    char owned_mime[64];

    OfferState *offers_head;
    uint64_t next_offer_seq;

    char state_dir[512];
    char items_dir[560];
    char index_path[560];
    char sock_path[560];
    int sock_fd;

    ClipEntry entries[MAX_HISTORY];
    size_t count;
    uint64_t next_id;
} ClipCtx;

void clip_mkdir_p(const char *path, mode_t mode);
bool clip_write_all_fd(int fd, const uint8_t *buf, size_t len);
uint8_t *clip_read_file_all(const char *path, size_t *out_len);
void clip_entry_file_path(const ClipCtx *ctx, const ClipEntry *e, char *out, size_t cap);
void clip_save_index(const ClipCtx *ctx);
void clip_load_index(ClipCtx *ctx);
uint64_t clip_store_entry(ClipCtx *ctx, const char *mime, const uint8_t *data, size_t len);
bool clip_delete_entry_by_id(ClipCtx *ctx, uint64_t id);
void clip_release_owned_selection(ClipCtx *ctx, bool clear_wayland);
void clip_clear_entries(ClipCtx *ctx);

#endif
