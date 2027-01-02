/*
 * evo-clip-bridge persistent history store, previews, and atomic file I/O.
 */
#include "clip_internal.h"

static uint64_t fnv1a64(const uint8_t *data, size_t len) {
    uint64_t h = 14695981039346656037ULL;
    for (size_t i = 0; i < len; i++) {
        h ^= (uint64_t)data[i];
        h *= 1099511628211ULL;
    }
    return h;
}

void clip_mkdir_p(const char *path, mode_t mode) {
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

bool clip_write_all_fd(int fd, const uint8_t *buf, size_t len) {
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
    bool ok = clip_write_all_fd(fd, data, len);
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

uint8_t *clip_read_file_all(const char *path, size_t *out_len) {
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
    /* Drop only an incomplete trailing UTF-8 sequence when truncated */
    if (o > 0 && (((uint8_t)out[o - 1]) & 0x80) != 0) {
        size_t cont = 0;
        while (cont < o && cont < 4 && (((uint8_t)out[o - 1 - cont]) & 0xC0) == 0x80) {
            cont++;
        }
        if (cont == o || cont >= 4) {
            o -= cont;
        } else {
            uint8_t lead = (uint8_t)out[o - 1 - cont];
            if (lead < 0x80) {
                o -= cont;
            } else {
                size_t need = 0;
                if (lead >= 0xC2 && lead <= 0xDF) need = 1;
                else if (lead >= 0xE0 && lead <= 0xEF) need = 2;
                else if (lead >= 0xF0 && lead <= 0xF4) need = 3;
                if (need == 0 || cont < need) {
                    o -= (cont + 1);
                }
            }
        }
    }
    while (o > 0 && out[o - 1] == ' ') o--;
    out[o] = '\0';
}

void clip_entry_file_path(const ClipCtx *ctx, const ClipEntry *e, char *out, size_t cap) {
    snprintf(out, cap, "%s/%llu.%s", ctx->items_dir, (unsigned long long)e->id, e->ext);
}

void clip_save_index(const ClipCtx *ctx) {
    size_t cap = ctx->count * 384 + 64;
    char *buf = malloc(cap);
    if (!buf) return;
    size_t off = 0;
    for (size_t i = 0; i < ctx->count; i++) {
        /* Space-separated metadata line (no tab) is ignored by legacy <id>\t<preview> parsers. */
        int m = snprintf(buf + off, cap - off, "#m %llu %016llx %zu\n",
                         (unsigned long long)ctx->entries[i].id,
                         (unsigned long long)ctx->entries[i].hash,
                         ctx->entries[i].byte_len);
        if (m > 0 && (size_t)m < cap - off) off += (size_t)m;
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

void clip_load_index(ClipCtx *ctx) {
    size_t len = 0;
    uint8_t *raw = clip_read_file_all(ctx->index_path, &len);
    if (!raw) return;
    char *s = malloc(len + 1);
    if (!s) { free(raw); return; }
    memcpy(s, raw, len);
    s[len] = '\0';
    free(raw);

    uint64_t meta_id = 0;
    uint64_t meta_hash = 0;
    size_t meta_len = 0;
    bool have_meta = false;
    bool need_upgrade = false;

    char *p = s;
    while (*p && ctx->count < MAX_HISTORY) {
        char *nl = strchr(p, '\n');
        if (nl) *nl = '\0';
        if (strncmp(p, "#m ", 3) == 0) {
            unsigned long long mid = 0;
            unsigned long long mh = 0;
            size_t mlen = 0;
            if (sscanf(p + 3, "%llu %llx %zu", &mid, &mh, &mlen) == 3 && mid > 0) {
                meta_id = (uint64_t)mid;
                meta_hash = (uint64_t)mh;
                meta_len = mlen;
                have_meta = true;
            } else {
                have_meta = false;
            }
            if (!nl) break;
            p = nl + 1;
            continue;
        }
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
                clip_entry_file_path(ctx, &e, fpath, sizeof(fpath));
                struct stat st;
                if (stat(fpath, &st) == 0 && st.st_size > 0) {
                    e.byte_len = (size_t)st.st_size;
                    if (have_meta && meta_id == id && meta_len == e.byte_len) {
                        e.hash = meta_hash;
                    } else {
                        size_t flen = 0;
                        uint8_t *fdata = clip_read_file_all(fpath, &flen);
                        if (fdata) {
                            e.hash = fnv1a64(fdata, flen);
                            free(fdata);
                        }
                        need_upgrade = true;
                    }
                    ctx->entries[ctx->count++] = e;
                    if (id >= ctx->next_id) ctx->next_id = id + 1;
                }
            }
        }
        have_meta = false;
        if (!nl) break;
        p = nl + 1;
    }
    free(s);
    if (need_upgrade && ctx->count > 0) {
        clip_save_index(ctx);
    }
}

uint64_t clip_store_entry(ClipCtx *ctx, const char *mime, const uint8_t *data, size_t len) {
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
                clip_save_index(ctx);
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
    clip_entry_file_path(ctx, &e, fpath, sizeof(fpath));
    if (!write_file_atomic(fpath, data, len)) return 0;

    if (ctx->count == MAX_HISTORY) {
        char old_path[640];
        clip_entry_file_path(ctx, &ctx->entries[MAX_HISTORY - 1], old_path, sizeof(old_path));
        unlink(old_path);
        ctx->count--;
    }
    if (ctx->count > 0) {
        memmove(&ctx->entries[1], &ctx->entries[0], ctx->count * sizeof(ClipEntry));
    }
    ctx->entries[0] = e;
    ctx->count++;
    clip_save_index(ctx);
    return e.id;
}

bool clip_delete_entry_by_id(ClipCtx *ctx, uint64_t id) {
    for (size_t i = 0; i < ctx->count; i++) {
        if (ctx->entries[i].id == id) {
            char fpath[640];
            clip_entry_file_path(ctx, &ctx->entries[i], fpath, sizeof(fpath));
            unlink(fpath);
            if (i + 1 < ctx->count) {
                memmove(&ctx->entries[i], &ctx->entries[i + 1], (ctx->count - i - 1) * sizeof(ClipEntry));
            }
            ctx->count--;
            clip_save_index(ctx);
            return true;
        }
    }
    return false;
}

void clip_release_owned_selection(ClipCtx *ctx, bool clear_wayland) {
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

void clip_clear_entries(ClipCtx *ctx) {
    for (size_t i = 0; i < ctx->count; i++) {
        char fpath[640];
        clip_entry_file_path(ctx, &ctx->entries[i], fpath, sizeof(fpath));
        unlink(fpath);
    }
    ctx->count = 0;
    clip_save_index(ctx);
    clip_release_owned_selection(ctx, true);
}
