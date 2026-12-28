/*
 * evo-clip-bridge: native Wayland ext-data-control-v1 clipboard daemon & history store.
 * Replaces wl-clipboard (wl-copy / wl-paste) and cliphist for evoshell:
 *   - Watches Wayland selections and persists text/PNG/JPEG history under
 *     $EVOSHELL_STATE/clipboard/{index.tsv,items/<id>.<ext>} (0600, max 60 items).
 *   - Skips password-manager secrets (x-kde-passwordManagerHint).
 *   - Serves clipboard ownership and history operations over
 *     $XDG_RUNTIME_DIR/evoshell/clip.sock (0600).
 *
 * Build:
 *   clang -std=c23 -O2 -Wall -Wextra bridges/clip_bridge.c \
 *     bridges/protocols/ext-data-control-v1-protocol.c \
 *     -Ibridges/protocols -o .build/evo-clip-bridge $(pkg-config --cflags --libs wayland-client)
 */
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

static volatile sig_atomic_t g_stop = 0;

static void on_sig(int sig) {
    (void)sig;
    g_stop = 1;
}

typedef struct {
    uint64_t id;
    char ext[8];
    char mime[64];
    char preview[256];
    uint64_t hash;
    size_t byte_len;
} ClipEntry;

typedef struct {
    struct ext_data_control_offer_v1 *offer;
    bool has_png;
    bool has_jpeg;
    bool has_utf8;
    bool has_utf8_string;
    bool has_text;
    bool is_sensitive;
    bool is_self;
} OfferState;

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

    char state_dir[512];
    char items_dir[560];
    char index_path[560];
    char sock_path[560];
    int sock_fd;

    ClipEntry entries[MAX_HISTORY];
    size_t count;
    uint64_t next_id;
} ClipCtx;

static uint64_t fnv1a64(const uint8_t *data, size_t len) {
    uint64_t h = 14695981039346656037ULL;
    for (size_t i = 0; i < len; i++) {
        h ^= (uint64_t)data[i];
        h *= 1099511628211ULL;
    }
    return h;
}

static void mkdir_p(const char *path, mode_t mode) {
    char tmp[600];
    size_t n = strlen(path);
    if (n == 0 || n >= sizeof(tmp)) return;
    memcpy(tmp, path, n + 1);
    for (size_t i = 1; i < n; i++) {
        if (tmp[i] == '/') {
            tmp[i] = '\0';
            (void)mkdir(tmp, mode);
            tmp[i] = '/';
        }
    }
    (void)mkdir(tmp, mode);
}

static bool write_all_fd(int fd, const uint8_t *buf, size_t len) {
    size_t off = 0;
    while (off < len) {
        ssize_t n = write(fd, buf + off, len - off);
        if (n < 0) {
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                struct pollfd p = { .fd = fd, .events = POLLOUT };
                if (poll(&p, 1, 2000) <= 0) return false;
                continue;
            }
            return false;
        }
        if (n == 0) return false;
        off += (size_t)n;
    }
    return true;
}

static bool write_file_atomic(const char *path, const uint8_t *data, size_t len) {
    char tmp[640];
    snprintf(tmp, sizeof(tmp), "%s.tmp.%d", path, (int)getpid());
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) return false;
    bool ok = write_all_fd(fd, data, len);
    if (close(fd) != 0) ok = false;
    if (!ok) {
        unlink(tmp);
        return false;
    }
    if (rename(tmp, path) != 0) {
        unlink(tmp);
        return false;
    }
    return true;
}

static uint8_t *read_file_all(const char *path, size_t *out_len) {
    *out_len = 0;
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return NULL;
    struct stat st;
    if (fstat(fd, &st) != 0 || st.st_size < 0 || (size_t)st.st_size > MAX_CLIP_BYTES) {
        close(fd);
        return NULL;
    }
    size_t sz = (size_t)st.st_size;
    uint8_t *buf = malloc(sz > 0 ? sz : 1);
    if (!buf) {
        close(fd);
        return NULL;
    }
    size_t off = 0;
    while (off < sz) {
        ssize_t n = read(fd, buf + off, sz - off);
        if (n < 0) {
            if (errno == EINTR) continue;
            free(buf);
            close(fd);
            return NULL;
        }
        if (n == 0) break;
        off += (size_t)n;
    }
    close(fd);
    *out_len = off;
    return buf;
}

static void parse_png_dims(const uint8_t *data, size_t len, uint32_t *w, uint32_t *h) {
    *w = 0; *h = 0;
    static const uint8_t sig[8] = { 137, 80, 78, 71, 13, 10, 26, 10 };
    if (len < 24 || memcmp(data, sig, 8) != 0) return;
    *w = ((uint32_t)data[16] << 24) | ((uint32_t)data[17] << 16) | ((uint32_t)data[18] << 8) | (uint32_t)data[19];
    *h = ((uint32_t)data[20] << 24) | ((uint32_t)data[21] << 16) | ((uint32_t)data[22] << 8) | (uint32_t)data[23];
}

static void parse_jpeg_dims(const uint8_t *data, size_t len, uint32_t *w, uint32_t *h) {
    *w = 0; *h = 0;
    if (len < 4 || data[0] != 0xFF || data[1] != 0xD8) return;
    size_t i = 2;
    while (i + 9 < len) {
        if (data[i] != 0xFF) { i++; continue; }
        while (i < len && data[i] == 0xFF) i++;
        if (i >= len) break;
        uint8_t marker = data[i++];
        if (marker == 0xD9 || marker == 0xDA) break;
        if (i + 2 > len) break;
        uint16_t seglen = (uint16_t)(((uint16_t)data[i] << 8) | data[i + 1]);
        if (seglen < 2 || i + seglen > len) break;
        if (marker == 0xC0 || marker == 0xC1 || marker == 0xC2) {
            if (i + 7 <= len) {
                *h = ((uint32_t)data[i + 3] << 8) | (uint32_t)data[i + 4];
                *w = ((uint32_t)data[i + 5] << 8) | (uint32_t)data[i + 6];
            }
            return;
        }
        i += seglen;
    }
}

static void make_preview(const char *mime, const uint8_t *data, size_t len, char *out, size_t cap) {
    if (strcmp(mime, "image/png") == 0) {
        uint32_t w = 0, h = 0;
        parse_png_dims(data, len, &w, &h);
        size_t kib = (len + 1023) / 1024;
        if (kib == 0) kib = 1;
        snprintf(out, cap, "[[ binary data %zu KiB png %ux%u ]]", kib, w, h);
        return;
    }
    if (strcmp(mime, "image/jpeg") == 0) {
        uint32_t w = 0, h = 0;
        parse_jpeg_dims(data, len, &w, &h);
        size_t kib = (len + 1023) / 1024;
        if (kib == 0) kib = 1;
        snprintf(out, cap, "[[ binary data %zu KiB jpg %ux%u ]]", kib, w, h);
        return;
    }
    size_t o = 0;
    bool last_sp = true;
    for (size_t i = 0; i < len && o + 1 < cap && o < MAX_PREVIEW_LEN; i++) {
        uint8_t b = data[i];
        if (b == '\r' || b == '\n' || b == '\t') {
            if (!last_sp) { out[o++] = ' '; last_sp = true; }
        } else if (b < 0x20 || b == 0x7F) {
            continue;
        } else if (b == ' ') {
            if (!last_sp) { out[o++] = ' '; last_sp = true; }
        } else {
            out[o++] = (char)b;
            last_sp = false;
        }
    }
    while (o > 0 && out[o - 1] == ' ') o--;
    /* Keep valid UTF-8 boundary when truncated */
    while (o > 0 && (((uint8_t)out[o - 1]) & 0xC0) == 0x80) o--;
    if (o > 0 && (((uint8_t)out[o - 1]) & 0x80) != 0) {
        uint8_t lead = (uint8_t)out[o - 1];
        if ((lead & 0xE0) == 0xC0 || (lead & 0xF0) == 0xE0 || (lead & 0xF8) == 0xF0) o--;
    }
    out[o] = '\0';
}

static void entry_file_path(const ClipCtx *ctx, const ClipEntry *e, char *out, size_t cap) {
    snprintf(out, cap, "%s/%llu.%s", ctx->items_dir, (unsigned long long)e->id, e->ext);
}

static void save_index(const ClipCtx *ctx) {
    size_t cap = ctx->count * 320 + 64;
    char *buf = malloc(cap);
    if (!buf) return;
    size_t off = 0;
    for (size_t i = 0; i < ctx->count; i++) {
        int n = snprintf(buf + off, cap - off, "%llu\t%s\n",
                         (unsigned long long)ctx->entries[i].id,
                         ctx->entries[i].preview);
        if (n > 0 && (size_t)n < cap - off) off += (size_t)n;
    }
    (void)write_file_atomic(ctx->index_path, (const uint8_t *)buf, off);
    free(buf);
}

static const char *ext_for_mime(const char *mime) {
    if (strcmp(mime, "image/png") == 0) return "png";
    if (strcmp(mime, "image/jpeg") == 0) return "jpg";
    return "txt";
}

static const char *mime_for_ext(const char *ext) {
    if (strcmp(ext, "png") == 0) return "image/png";
    if (strcmp(ext, "jpg") == 0) return "image/jpeg";
    return "text/plain;charset=utf-8";
}

static void load_index(ClipCtx *ctx) {
    size_t len = 0;
    uint8_t *raw = read_file_all(ctx->index_path, &len);
    if (!raw) return;
    char *s = malloc(len + 1);
    if (!s) { free(raw); return; }
    memcpy(s, raw, len);
    s[len] = '\0';
    free(raw);

    char *p = s;
    while (*p && ctx->count < MAX_HISTORY) {
        char *nl = strchr(p, '\n');
        if (nl) *nl = '\0';
        char *tab = strchr(p, '\t');
        if (tab) {
            *tab = '\0';
            uint64_t id = strtoull(p, NULL, 10);
            const char *prev = tab + 1;
            if (id > 0 && prev[0]) {
                const char *ext = "txt";
                if (strstr(prev, "[[ binary data ") && strstr(prev, " png ")) ext = "png";
                else if (strstr(prev, "[[ binary data ") && strstr(prev, " jpg ")) ext = "jpg";

                ClipEntry e;
                memset(&e, 0, sizeof(e));
                e.id = id;
                snprintf(e.ext, sizeof(e.ext), "%s", ext);
                snprintf(e.mime, sizeof(e.mime), "%s", mime_for_ext(ext));
                snprintf(e.preview, sizeof(e.preview), "%s", prev);

                char fpath[640];
                entry_file_path(ctx, &e, fpath, sizeof(fpath));
                struct stat st;
                if (stat(fpath, &st) == 0 && st.st_size > 0) {
                    e.byte_len = (size_t)st.st_size;
                    size_t flen = 0;
                    uint8_t *fdata = read_file_all(fpath, &flen);
                    if (fdata) {
                        e.hash = fnv1a64(fdata, flen);
                        free(fdata);
                    }
                    ctx->entries[ctx->count++] = e;
                    if (id >= ctx->next_id) ctx->next_id = id + 1;
                }
            }
        }
        if (!nl) break;
        p = nl + 1;
    }
    free(s);
}

static uint64_t store_entry(ClipCtx *ctx, const char *mime, const uint8_t *data, size_t len) {
    if (!data || len == 0 || len > MAX_CLIP_BYTES) return 0;
    const char *ext = ext_for_mime(mime);
    char preview[256];
    make_preview(mime, data, len, preview, sizeof(preview));
    if (preview[0] == '\0') return 0;

    uint64_t h = fnv1a64(data, len);
    /* Deduplicate: if identical entry already exists, move it to top */
    for (size_t i = 0; i < ctx->count; i++) {
        if (ctx->entries[i].hash == h && ctx->entries[i].byte_len == len && strcmp(ctx->entries[i].ext, ext) == 0) {
            ClipEntry found = ctx->entries[i];
            if (i > 0) {
                memmove(&ctx->entries[1], &ctx->entries[0], i * sizeof(ClipEntry));
                ctx->entries[0] = found;
                save_index(ctx);
            }
            return found.id;
        }
    }

    ClipEntry e;
    memset(&e, 0, sizeof(e));
    e.id = ctx->next_id++;
    snprintf(e.ext, sizeof(e.ext), "%s", ext);
    snprintf(e.mime, sizeof(e.mime), "%s", mime);
    snprintf(e.preview, sizeof(e.preview), "%s", preview);
    e.hash = h;
    e.byte_len = len;

    char fpath[640];
    entry_file_path(ctx, &e, fpath, sizeof(fpath));
    if (!write_file_atomic(fpath, data, len)) return 0;

    if (ctx->count == MAX_HISTORY) {
        char old_path[640];
        entry_file_path(ctx, &ctx->entries[MAX_HISTORY - 1], old_path, sizeof(old_path));
        unlink(old_path);
        ctx->count--;
    }
    if (ctx->count > 0) {
        memmove(&ctx->entries[1], &ctx->entries[0], ctx->count * sizeof(ClipEntry));
    }
    ctx->entries[0] = e;
    ctx->count++;
    save_index(ctx);
    return e.id;
}

static bool delete_entry_by_id(ClipCtx *ctx, uint64_t id) {
    for (size_t i = 0; i < ctx->count; i++) {
        if (ctx->entries[i].id == id) {
            char fpath[640];
            entry_file_path(ctx, &ctx->entries[i], fpath, sizeof(fpath));
            unlink(fpath);
            if (i + 1 < ctx->count) {
                memmove(&ctx->entries[i], &ctx->entries[i + 1], (ctx->count - i - 1) * sizeof(ClipEntry));
            }
            ctx->count--;
            save_index(ctx);
            return true;
        }
    }
    return false;
}

static void release_owned_selection(ClipCtx *ctx, bool clear_wayland) {
    if (!ctx) return;
    if (clear_wayland && ctx->dev) {
        ext_data_control_device_v1_set_selection(ctx->dev, NULL);
        if (ctx->dpy) wl_display_flush(ctx->dpy);
    }
    if (ctx->owned_src) {
        ext_data_control_source_v1_destroy(ctx->owned_src);
        ctx->owned_src = NULL;
    }
    free(ctx->owned_data);
    ctx->owned_data = NULL;
    ctx->owned_len = 0;
    ctx->owned_mime[0] = '\0';
}

static void clear_entries(ClipCtx *ctx) {
    for (size_t i = 0; i < ctx->count; i++) {
        char fpath[640];
        entry_file_path(ctx, &ctx->entries[i], fpath, sizeof(fpath));
        unlink(fpath);
    }
    ctx->count = 0;
    save_index(ctx);
    release_owned_selection(ctx, true);
}

/* ---- Wayland ext_data_control_source_v1 (selection ownership) ---- */

static void on_source_send(void *data, struct ext_data_control_source_v1 *src, const char *mime, int32_t fd) {
    (void)src; (void)mime;
    ClipCtx *ctx = (ClipCtx *)data;
    if (ctx && ctx->owned_data && ctx->owned_len > 0) {
        (void)write_all_fd(fd, ctx->owned_data, ctx->owned_len);
    }
    close(fd);
}

static void on_source_cancelled(void *data, struct ext_data_control_source_v1 *src) {
    ClipCtx *ctx = (ClipCtx *)data;
    if (ctx && ctx->owned_src == src) {
        ctx->owned_src = NULL;
        free(ctx->owned_data);
        ctx->owned_data = NULL;
        ctx->owned_len = 0;
        ctx->owned_mime[0] = '\0';
    }
    ext_data_control_source_v1_destroy(src);
}

static const struct ext_data_control_source_v1_listener g_source_listener = {
    .send = on_source_send,
    .cancelled = on_source_cancelled,
};

static bool set_wayland_selection(ClipCtx *ctx, const char *mime, const uint8_t *data, size_t len) {
    if (!ctx->mgr || !ctx->dev) return false;
    uint8_t *copy = malloc(len > 0 ? len : 1);
    if (!copy) return false;
    if (len > 0) memcpy(copy, data, len);

    if (ctx->owned_src) {
        ext_data_control_source_v1_destroy(ctx->owned_src);
        ctx->owned_src = NULL;
    }
    free(ctx->owned_data);
    ctx->owned_data = copy;
    ctx->owned_len = len;
    snprintf(ctx->owned_mime, sizeof(ctx->owned_mime), "%s", mime);

    struct ext_data_control_source_v1 *src = ext_data_control_manager_v1_create_data_source(ctx->mgr);
    if (!src) return false;
    ext_data_control_source_v1_add_listener(src, &g_source_listener, ctx);
    ext_data_control_source_v1_offer(src, "application/x-evoshell-clip-self");
    ext_data_control_source_v1_offer(src, mime);
    if (strncmp(mime, "text/plain", 10) == 0) {
        if (strcmp(mime, "text/plain;charset=utf-8") != 0) {
            ext_data_control_source_v1_offer(src, "text/plain;charset=utf-8");
        }
        if (strcmp(mime, "text/plain") != 0) {
            ext_data_control_source_v1_offer(src, "text/plain");
        }
        ext_data_control_source_v1_offer(src, "UTF8_STRING");
        ext_data_control_source_v1_offer(src, "STRING");
        ext_data_control_source_v1_offer(src, "TEXT");
    }
    ctx->owned_src = src;
    ext_data_control_device_v1_set_selection(ctx->dev, src);
    wl_display_flush(ctx->dpy);
    return true;
}

/* ---- Wayland ext_data_control_offer_v1 & device_v1 (selection watching) ---- */

static void on_offer_mime(void *data, struct ext_data_control_offer_v1 *offer, const char *mime) {
    (void)offer;
    OfferState *os = (OfferState *)data;
    if (!os || !mime) return;
    if (strcmp(mime, "application/x-evoshell-clip-self") == 0) os->is_self = true;
    else if (strcmp(mime, "x-kde-passwordManagerHint") == 0) os->is_sensitive = true;
    else if (strcmp(mime, "image/png") == 0) os->has_png = true;
    else if (strcmp(mime, "image/jpeg") == 0) os->has_jpeg = true;
    else if (strcmp(mime, "text/plain;charset=utf-8") == 0) os->has_utf8 = true;
    else if (strcmp(mime, "UTF8_STRING") == 0) os->has_utf8_string = true;
    else if (strcmp(mime, "text/plain") == 0) os->has_text = true;
}

static const struct ext_data_control_offer_v1_listener g_offer_listener = {
    .offer = on_offer_mime,
};

static void on_dev_data_offer(void *data, struct ext_data_control_device_v1 *dev, struct ext_data_control_offer_v1 *id) {
    (void)data; (void)dev;
    if (!id) return;
    OfferState *os = calloc(1, sizeof(OfferState));
    if (!os) return;
    os->offer = id;
    ext_data_control_offer_v1_add_listener(id, &g_offer_listener, os);
}

static uint8_t *receive_offer_bytes(ClipCtx *ctx, struct ext_data_control_offer_v1 *offer, const char *mime, size_t *out_len) {
    *out_len = 0;
    int fds[2];
    if (pipe2(fds, O_CLOEXEC) != 0) return NULL;
    int fl = fcntl(fds[0], F_GETFL, 0);
    if (fl >= 0) (void)fcntl(fds[0], F_SETFL, fl | O_NONBLOCK);

    ext_data_control_offer_v1_receive(offer, mime, fds[1]);
    close(fds[1]);
    wl_display_flush(ctx->dpy);

    size_t cap = 4096;
    size_t len = 0;
    uint8_t *buf = malloc(cap);
    if (!buf) { close(fds[0]); return NULL; }

    struct timespec t0;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    int64_t deadline_ms = (int64_t)t0.tv_sec * 1000 + t0.tv_nsec / 1000000 + 1500;

    for (;;) {
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        int64_t rem = deadline_ms - ((int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000);
        if (rem <= 0) break;

        struct pollfd p = { .fd = fds[0], .events = POLLIN };
        int r = poll(&p, 1, (int)rem);
        if (r < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (r == 0) break;
        for (;;) {
            if (len >= MAX_CLIP_BYTES) {
                free(buf);
                close(fds[0]);
                return NULL;
            }
            if (len + 4096 > cap) {
                size_t ncap = cap * 2;
                if (ncap > MAX_CLIP_BYTES) ncap = MAX_CLIP_BYTES;
                uint8_t *nb = realloc(buf, ncap);
                if (!nb) { free(buf); close(fds[0]); return NULL; }
                buf = nb;
                cap = ncap;
            }
            ssize_t n = read(fds[0], buf + len, cap - len);
            if (n > 0) {
                len += (size_t)n;
            } else if (n == 0) {
                close(fds[0]);
                *out_len = len;
                return buf;
            } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
                break;
            } else if (errno == EINTR) {
                continue;
            } else {
                free(buf);
                close(fds[0]);
                return NULL;
            }
        }
    }
    close(fds[0]);
    *out_len = len;
    return buf;
}

static void on_dev_selection(void *data, struct ext_data_control_device_v1 *dev, struct ext_data_control_offer_v1 *id) {
    (void)dev;
    ClipCtx *ctx = (ClipCtx *)data;
    if (!id) {
        release_owned_selection(ctx, false);
        return;
    }
    OfferState *os = ext_data_control_offer_v1_get_user_data(id);
    if (os && os->is_self) {
        ext_data_control_offer_v1_destroy(id);
        free(os);
        return;
    }
    // External app now owns selection — drop any stale owned buffer immediately
    release_owned_selection(ctx, false);
    if (ctx && os && !os->is_sensitive) {
        const char *pick_mime = NULL;
        const char *store_mime = NULL;
        if (os->has_png) { pick_mime = "image/png"; store_mime = "image/png"; }
        else if (os->has_jpeg) { pick_mime = "image/jpeg"; store_mime = "image/jpeg"; }
        else if (os->has_utf8) { pick_mime = "text/plain;charset=utf-8"; store_mime = "text/plain;charset=utf-8"; }
        else if (os->has_utf8_string) { pick_mime = "UTF8_STRING"; store_mime = "text/plain;charset=utf-8"; }
        else if (os->has_text) { pick_mime = "text/plain"; store_mime = "text/plain;charset=utf-8"; }

        if (pick_mime) {
            size_t len = 0;
            uint8_t *bytes = receive_offer_bytes(ctx, id, pick_mime, &len);
            if (bytes && len > 0) {
                (void)store_entry(ctx, store_mime, bytes, len);
            }
            free(bytes);
        }
    }
    ext_data_control_offer_v1_destroy(id);
    free(os);
}

static void on_dev_primary_selection(void *data, struct ext_data_control_device_v1 *dev, struct ext_data_control_offer_v1 *id) {
    (void)data; (void)dev;
    if (!id) return;
    OfferState *os = ext_data_control_offer_v1_get_user_data(id);
    ext_data_control_offer_v1_destroy(id);
    free(os);
}

static void on_dev_finished(void *data, struct ext_data_control_device_v1 *dev) {
    (void)data; (void)dev;
    g_stop = 1;
}

static const struct ext_data_control_device_v1_listener g_dev_listener = {
    .data_offer = on_dev_data_offer,
    .selection = on_dev_selection,
    .finished = on_dev_finished,
    .primary_selection = on_dev_primary_selection,
};

static void on_global(void *data, struct wl_registry *reg, uint32_t name, const char *iface, uint32_t ver) {
    ClipCtx *ctx = (ClipCtx *)data;
    if (!ctx) return;
    if (strcmp(iface, wl_seat_interface.name) == 0 && !ctx->seat) {
        ctx->seat = wl_registry_bind(reg, name, &wl_seat_interface, ver >= 1 ? 1 : ver);
    } else if (strcmp(iface, ext_data_control_manager_v1_interface.name) == 0 && !ctx->mgr) {
        ctx->mgr = wl_registry_bind(reg, name, &ext_data_control_manager_v1_interface, 1);
    }
}

static void on_global_remove(void *data, struct wl_registry *reg, uint32_t name) {
    (void)data; (void)reg; (void)name;
}

static const struct wl_registry_listener g_reg_listener = {
    .global = on_global,
    .global_remove = on_global_remove,
};

/* ---- Local Unix socket IPC server ---- */

static bool read_exact_fd(int fd, uint8_t *dst, size_t len) {
    size_t off = 0;
    while (off < len) {
        struct pollfd p = { .fd = fd, .events = POLLIN };
        int r = poll(&p, 1, 3000);
        if (r <= 0) {
            if (r < 0 && errno == EINTR) continue;
            return false;
        }
        ssize_t n = read(fd, dst + off, len - off);
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN) continue;
            return false;
        }
        if (n == 0) return false;
        off += (size_t)n;
    }
    return true;
}

static void handle_client(ClipCtx *ctx, int cfd) {
    char header[512];
    size_t hlen = 0;
    while (hlen + 1 < sizeof(header)) {
        struct pollfd p = { .fd = cfd, .events = POLLIN };
        int r = poll(&p, 1, 2000);
        if (r <= 0) {
            if (r < 0 && errno == EINTR) continue;
            return;
        }
        char ch;
        ssize_t n = read(cfd, &ch, 1);
        if (n <= 0) return;
        if (ch == '\n') break;
        if (ch != '\r') header[hlen++] = ch;
    }
    header[hlen] = '\0';

    if (strcmp(header, "PING") == 0) {
        const char *ok = "OK\n";
        (void)write_all_fd(cfd, (const uint8_t *)ok, strlen(ok));
        return;
    }

    if (strncmp(header, "COPY ", 5) == 0) {
        char mime[64] = {0};
        unsigned long long blen = 0;
        if (sscanf(header + 5, "%63s %llu", mime, &blen) != 2 || blen > MAX_CLIP_BYTES) {
            const char *err = "ERR bad_copy\n";
            (void)write_all_fd(cfd, (const uint8_t *)err, strlen(err));
            return;
        }
        uint8_t *buf = malloc(blen > 0 ? (size_t)blen : 1);
        if (!buf) {
            const char *err = "ERR oom\n";
            (void)write_all_fd(cfd, (const uint8_t *)err, strlen(err));
            return;
        }
        if (blen > 0 && !read_exact_fd(cfd, buf, (size_t)blen)) {
            free(buf);
            const char *err = "ERR short_read\n";
            (void)write_all_fd(cfd, (const uint8_t *)err, strlen(err));
            return;
        }
        uint64_t id = 0;
        if (blen > 0) {
            (void)set_wayland_selection(ctx, mime, buf, (size_t)blen);
            id = store_entry(ctx, mime, buf, (size_t)blen);
        }
        free(buf);
        char resp[64];
        int rn = snprintf(resp, sizeof(resp), "OK %llu\n", (unsigned long long)id);
        (void)write_all_fd(cfd, (const uint8_t *)resp, (size_t)rn);
        return;
    }

    if (strncmp(header, "COPY_ID ", 8) == 0) {
        uint64_t id = strtoull(header + 8, NULL, 10);
        for (size_t i = 0; i < ctx->count; i++) {
            if (ctx->entries[i].id == id) {
                char fpath[640];
                entry_file_path(ctx, &ctx->entries[i], fpath, sizeof(fpath));
                size_t len = 0;
                uint8_t *bytes = read_file_all(fpath, &len);
                if (bytes && len > 0) {
                    (void)set_wayland_selection(ctx, ctx->entries[i].mime, bytes, len);
                    if (i > 0) {
                        ClipEntry found = ctx->entries[i];
                        memmove(&ctx->entries[1], &ctx->entries[0], i * sizeof(ClipEntry));
                        ctx->entries[0] = found;
                        save_index(ctx);
                    }
                    free(bytes);
                    const char *ok = "OK\n";
                    (void)write_all_fd(cfd, (const uint8_t *)ok, strlen(ok));
                    return;
                }
                free(bytes);
                break;
            }
        }
        const char *err = "ERR not_found\n";
        (void)write_all_fd(cfd, (const uint8_t *)err, strlen(err));
        return;
    }

    if (strcmp(header, "PASTE") == 0) {
        if (ctx->owned_src && ctx->owned_data && ctx->owned_len > 0) {
            char hdr[128];
            int hn = snprintf(hdr, sizeof(hdr), "OK %s %zu\n", ctx->owned_mime, ctx->owned_len);
            if (write_all_fd(cfd, (const uint8_t *)hdr, (size_t)hn)) {
                (void)write_all_fd(cfd, ctx->owned_data, ctx->owned_len);
            }
            return;
        }
        if (ctx->count > 0) {
            char fpath[640];
            entry_file_path(ctx, &ctx->entries[0], fpath, sizeof(fpath));
            size_t len = 0;
            uint8_t *bytes = read_file_all(fpath, &len);
            if (bytes && len > 0) {
                char hdr[128];
                int hn = snprintf(hdr, sizeof(hdr), "OK %s %zu\n", ctx->entries[0].mime, len);
                if (write_all_fd(cfd, (const uint8_t *)hdr, (size_t)hn)) {
                    (void)write_all_fd(cfd, bytes, len);
                }
                free(bytes);
                return;
            }
            free(bytes);
        }
        const char *err = "ERR empty\n";
        (void)write_all_fd(cfd, (const uint8_t *)err, strlen(err));
        return;
    }

    if (strncmp(header, "LIST", 4) == 0) {
        size_t lim = MAX_HISTORY;
        if (header[4] == ' ') {
            unsigned long parsed = strtoul(header + 5, NULL, 10);
            if (parsed > 0 && parsed < lim) lim = (size_t)parsed;
        }
        if (lim > ctx->count) lim = ctx->count;
        for (size_t i = 0; i < lim; i++) {
            char line[320];
            int ln = snprintf(line, sizeof(line), "%llu\t%s\n",
                              (unsigned long long)ctx->entries[i].id,
                              ctx->entries[i].preview);
            if (ln > 0 && !write_all_fd(cfd, (const uint8_t *)line, (size_t)ln)) break;
        }
        return;
    }

    if (strncmp(header, "PREVIEW ", 8) == 0) {
        uint64_t id = strtoull(header + 8, NULL, 10);
        for (size_t i = 0; i < ctx->count; i++) {
            if (ctx->entries[i].id == id && (strcmp(ctx->entries[i].ext, "png") == 0 || strcmp(ctx->entries[i].ext, "jpg") == 0)) {
                char fpath[640];
                entry_file_path(ctx, &ctx->entries[i], fpath, sizeof(fpath));
                char line[660];
                int ln = snprintf(line, sizeof(line), "%s\n", fpath);
                (void)write_all_fd(cfd, (const uint8_t *)line, (size_t)ln);
                return;
            }
        }
        return;
    }

    if (strncmp(header, "DELETE ", 7) == 0) {
        uint64_t id = strtoull(header + 7, NULL, 10);
        const char *resp = delete_entry_by_id(ctx, id) ? "OK\n" : "ERR not_found\n";
        (void)write_all_fd(cfd, (const uint8_t *)resp, strlen(resp));
        return;
    }

    if (strcmp(header, "CLEAR") == 0) {
        clear_entries(ctx);
        const char *ok = "OK\n";
        (void)write_all_fd(cfd, (const uint8_t *)ok, strlen(ok));
        return;
    }

    const char *err = "ERR unknown\n";
    (void)write_all_fd(cfd, (const uint8_t *)err, strlen(err));
}

static int open_listen_socket(const char *path) {
    char dir[560];
    snprintf(dir, sizeof(dir), "%s", path);
    char *slash = strrchr(dir, '/');
    if (slash) {
        *slash = '\0';
        mkdir_p(dir, 0700);
    }
    unlink(path);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0) return -1;
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    if (strlen(path) >= sizeof(addr.sun_path)) {
        close(fd);
        return -1;
    }
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", path);
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        close(fd);
        return -1;
    }
    (void)chmod(path, 0600);
    if (listen(fd, 16) != 0) {
        unlink(path);
        close(fd);
        return -1;
    }
    return fd;
}

int main(void) {
    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);
    signal(SIGPIPE, SIG_IGN);
    prctl(PR_SET_PDEATHSIG, SIGTERM);

    const char *home = getenv("HOME");
    if (!home || !home[0]) {
        struct passwd *pw = getpwuid(geteuid());
        if (pw && pw->pw_dir && pw->pw_dir[0]) home = pw->pw_dir;
    }
    if (!home || !home[0]) {
        fprintf(stderr, "evo-clip-bridge: cannot determine HOME\n");
        return 1;
    }

    ClipCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.next_id = 1;
    ctx.sock_fd = -1;

    const char *evo_state = getenv("EVOSHELL_STATE");
    const char *xdg_state = getenv("XDG_STATE_HOME");
    if (evo_state && evo_state[0]) {
        snprintf(ctx.state_dir, sizeof(ctx.state_dir), "%s/clipboard", evo_state);
    } else if (xdg_state && xdg_state[0]) {
        snprintf(ctx.state_dir, sizeof(ctx.state_dir), "%s/evoshell/clipboard", xdg_state);
    } else {
        snprintf(ctx.state_dir, sizeof(ctx.state_dir), "%s/.local/state/evoshell/clipboard", home);
    }
    snprintf(ctx.items_dir, sizeof(ctx.items_dir), "%s/items", ctx.state_dir);
    snprintf(ctx.index_path, sizeof(ctx.index_path), "%s/index.tsv", ctx.state_dir);
    mkdir_p(ctx.items_dir, 0700);
    load_index(&ctx);

    const char *xdg_rt = getenv("XDG_RUNTIME_DIR");
    if (xdg_rt && xdg_rt[0]) {
        snprintf(ctx.sock_path, sizeof(ctx.sock_path), "%s/evoshell/clip.sock", xdg_rt);
    } else {
        snprintf(ctx.sock_path, sizeof(ctx.sock_path), "%s/clip.sock", ctx.state_dir);
    }

    ctx.dpy = wl_display_connect(NULL);
    if (!ctx.dpy) {
        fprintf(stderr, "evo-clip-bridge: cannot connect to Wayland\n");
        return 1;
    }
    ctx.reg = wl_display_get_registry(ctx.dpy);
    wl_registry_add_listener(ctx.reg, &g_reg_listener, &ctx);
    wl_display_roundtrip(ctx.dpy);

    if (!ctx.seat || !ctx.mgr) {
        fprintf(stderr, "evo-clip-bridge: compositor missing seat or ext-data-control-v1\n");
        wl_registry_destroy(ctx.reg);
        wl_display_disconnect(ctx.dpy);
        return 1;
    }

    ctx.dev = ext_data_control_manager_v1_get_data_device(ctx.mgr, ctx.seat);
    ext_data_control_device_v1_add_listener(ctx.dev, &g_dev_listener, &ctx);
    wl_display_flush(ctx.dpy);

    ctx.sock_fd = open_listen_socket(ctx.sock_path);
    if (ctx.sock_fd < 0) {
        fprintf(stderr, "evo-clip-bridge: cannot bind %s: %s\n", ctx.sock_path, strerror(errno));
        ext_data_control_device_v1_destroy(ctx.dev);
        ext_data_control_manager_v1_destroy(ctx.mgr);
        wl_seat_destroy(ctx.seat);
        wl_registry_destroy(ctx.reg);
        wl_display_disconnect(ctx.dpy);
        return 1;
    }

    int wl_fd = wl_display_get_fd(ctx.dpy);
    while (!g_stop) {
        while (wl_display_prepare_read(ctx.dpy) != 0) {
            if (wl_display_dispatch_pending(ctx.dpy) < 0) goto done;
        }
        if (wl_display_flush(ctx.dpy) < 0 && errno != EAGAIN) {
            wl_display_cancel_read(ctx.dpy);
            break;
        }
        struct pollfd pfds[2] = {
            { .fd = wl_fd, .events = POLLIN },
            { .fd = ctx.sock_fd, .events = POLLIN },
        };
        int r = poll(pfds, 2, 500);
        if (r > 0 && (pfds[0].revents & (POLLERR | POLLHUP | POLLNVAL))) {
            wl_display_cancel_read(ctx.dpy);
            break;
        }
        if (r > 0 && (pfds[0].revents & POLLIN)) {
            if (wl_display_read_events(ctx.dpy) < 0) break;
            if (wl_display_dispatch_pending(ctx.dpy) < 0) break;
        } else {
            wl_display_cancel_read(ctx.dpy);
            if (r < 0 && errno != EINTR) break;
        }
        if (r > 0 && (pfds[1].revents & POLLIN)) {
            for (;;) {
                int cfd = accept4(ctx.sock_fd, NULL, NULL, SOCK_CLOEXEC);
                if (cfd < 0) break;
                handle_client(&ctx, cfd);
                close(cfd);
            }
        }
    }

done:
    if (ctx.sock_fd >= 0) {
        close(ctx.sock_fd);
        unlink(ctx.sock_path);
    }
    if (ctx.owned_src) ext_data_control_source_v1_destroy(ctx.owned_src);
    free(ctx.owned_data);
    if (ctx.dev) ext_data_control_device_v1_destroy(ctx.dev);
    if (ctx.mgr) ext_data_control_manager_v1_destroy(ctx.mgr);
    if (ctx.seat) wl_seat_destroy(ctx.seat);
    if (ctx.reg) wl_registry_destroy(ctx.reg);
    if (ctx.dpy) wl_display_disconnect(ctx.dpy);
    return 0;
}
