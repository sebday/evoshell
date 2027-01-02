#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

typedef struct {
    uint8_t *data;
    size_t len;
} SnapPngBuf;

static inline void write_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)((v >> 24) & 0xffu);
    p[1] = (uint8_t)((v >> 16) & 0xffu);
    p[2] = (uint8_t)((v >> 8) & 0xffu);
    p[3] = (uint8_t)(v & 0xffu);
}

static uint32_t crc32_span(const uint8_t *buf, size_t len) {
    uLong crc = crc32(0L, Z_NULL, 0u);
    size_t off = 0u;
    while (off < len) {
        size_t chunk = len - off;
        if (chunk > (1u << 30)) chunk = (1u << 30);
        crc = crc32(crc, buf + off, (uInt)chunk);
        off += chunk;
    }
    return (uint32_t)crc;
}

static int png_is_opaque(const uint8_t *rgba, size_t pixel_count) {
    for (size_t i = 0; i < pixel_count; i++) {
        if (rgba[i * 4u + 3u] != 255u) {
            return 0;
        }
    }
    return 1;
}

static int png_ensure_cap(uint8_t **buf, size_t *cap, size_t need) {
    if (need <= *cap) return 1;
    size_t next = *cap ? *cap : 65536u;
    while (next < need) {
        if (next > SIZE_MAX / 2u) return 0;
        next *= 2u;
    }
    uint8_t *grown = (uint8_t *)realloc(*buf, next);
    if (!grown) return 0;
    *buf = grown;
    *cap = next;
    return 1;
}

static void filter_row_sub_rgb(const uint8_t *src, uint8_t *dst, uint32_t w) {
    dst[0] = 1u;
    uint8_t pr = src[0];
    uint8_t pg = src[1];
    uint8_t pb = src[2];
    dst[1] = pr;
    dst[2] = pg;
    dst[3] = pb;
    uint8_t *out = dst + 4u;
    const uint8_t *in = src + 4u;
    for (uint32_t x = 1u; x < w; x++) {
        uint8_t r = in[0];
        uint8_t g = in[1];
        uint8_t b = in[2];
        out[0] = (uint8_t)(r - pr);
        out[1] = (uint8_t)(g - pg);
        out[2] = (uint8_t)(b - pb);
        pr = r;
        pg = g;
        pb = b;
        in += 4u;
        out += 3u;
    }
}

static void filter_row_sub_rgba(const uint8_t *src, uint8_t *dst, uint32_t w) {
    dst[0] = 1u;
    uint8_t pr = src[0];
    uint8_t pg = src[1];
    uint8_t pb = src[2];
    uint8_t pa = src[3];
    dst[1] = pr;
    dst[2] = pg;
    dst[3] = pb;
    dst[4] = pa;
    uint8_t *out = dst + 5u;
    const uint8_t *in = src + 4u;
    for (uint32_t x = 1u; x < w; x++) {
        uint8_t r = in[0];
        uint8_t g = in[1];
        uint8_t b = in[2];
        uint8_t a = in[3];
        out[0] = (uint8_t)(r - pr);
        out[1] = (uint8_t)(g - pg);
        out[2] = (uint8_t)(b - pb);
        out[3] = (uint8_t)(a - pa);
        pr = r;
        pg = g;
        pb = b;
        pa = a;
        in += 4u;
        out += 4u;
    }
}

uint64_t evosnap_png_encode_begin(
    const uint8_t *rgba,
    uint64_t rgba_len,
    uint32_t w,
    uint32_t h,
    uint64_t *out_len,
    uint64_t out_len_cap
) {
    if (!rgba || !out_len || out_len_cap < 1u) return 0u;
    if (w == 0u || h == 0u || w > 32768u || h > 32768u) return 0u;
    uint64_t pixels = (uint64_t)w * (uint64_t)h;
    if (rgba_len < pixels * 4u) return 0u;

    int opaque = png_is_opaque(rgba, (size_t)pixels);
    uint32_t bpp = opaque ? 3u : 4u;
    size_t row_bytes = 1u + (size_t)w * (size_t)bpp;
    uint8_t *row_buf = (uint8_t *)malloc(row_bytes);
    if (!row_buf) return 0u;

    size_t init_cap = (size_t)pixels / 2u + 4096u;
    if (init_cap < 65536u) init_cap = 65536u;
    if (init_cap > 8u * 1024u * 1024u) init_cap = 8u * 1024u * 1024u;
    uint8_t *out = (uint8_t *)malloc(init_cap);
    if (!out) {
        free(row_buf);
        return 0u;
    }
    size_t cap = init_cap;

    static const uint8_t PNG_SIG[8] = { 0x89u, 'P', 'N', 'G', '\r', '\n', 0x1au, '\n' };
    memcpy(out, PNG_SIG, 8u);
    /* IHDR chunk: 4 len + 4 tag + 13 payload + 4 crc = 25 bytes (offsets 8..33) */
    write_be32(out + 8u, 13u);
    out[12] = 'I'; out[13] = 'H'; out[14] = 'D'; out[15] = 'R';
    write_be32(out + 16u, w);
    write_be32(out + 20u, h);
    out[24] = 8u;
    out[25] = opaque ? 2u : 6u;
    out[26] = 0u;
    out[27] = 0u;
    out[28] = 0u;
    write_be32(out + 29u, crc32_span(out + 12u, 17u));

    /* IDAT chunk header: 4 len (backfilled) + 4 tag (offsets 33..41) */
    const size_t idat_len_pos = 33u;
    out[37] = 'I'; out[38] = 'D'; out[39] = 'A'; out[40] = 'T';
    size_t pos = 41u;

    z_stream zs;
    memset(&zs, 0, sizeof(zs));
    if (deflateInit(&zs, Z_BEST_SPEED) != Z_OK) {
        free(out);
        free(row_buf);
        return 0u;
    }

    size_t src_stride = (size_t)w * 4u;
    int ok = 1;
    for (uint32_t y = 0u; y < h && ok; y++) {
        const uint8_t *srow = rgba + (size_t)y * src_stride;
        if (opaque) {
            filter_row_sub_rgb(srow, row_buf, w);
        } else {
            filter_row_sub_rgba(srow, row_buf, w);
        }
        zs.next_in = (Bytef *)row_buf;
        zs.avail_in = (uInt)row_bytes;
        int flush = (y + 1u == h) ? Z_FINISH : Z_NO_FLUSH;

        for (;;) {
            if (cap - pos < 16384u) {
                if (!png_ensure_cap(&out, &cap, pos + 65536u)) {
                    ok = 0;
                    break;
                }
            }
            size_t avail = cap - pos;
            if (avail > (size_t)UINT_MAX) avail = (size_t)UINT_MAX;
            zs.next_out = out + pos;
            zs.avail_out = (uInt)avail;
            int ret = deflate(&zs, flush);
            if ((ret != Z_OK && ret != Z_STREAM_END && ret != Z_BUF_ERROR) ||
                (ret == Z_BUF_ERROR && zs.avail_out == avail)) {
                ok = 0;
                break;
            }
            pos += avail - (size_t)zs.avail_out;
            if (flush == Z_FINISH) {
                if (ret == Z_STREAM_END) break;
            } else {
                if (zs.avail_in == 0u && zs.avail_out > 0u) break;
            }
        }
    }

    deflateEnd(&zs);
    free(row_buf);

    size_t idat_len = pos - 41u;
    if (!ok || idat_len > (size_t)UINT32_MAX || !png_ensure_cap(&out, &cap, pos + 16u)) {
        free(out);
        return 0u;
    }

    write_be32(out + idat_len_pos, (uint32_t)idat_len);
    write_be32(out + pos, crc32_span(out + idat_len_pos + 4u, 4u + idat_len));
    pos += 4u;

    /* IEND chunk: 12 bytes */
    static const uint8_t IEND_CHUNK[12] = {
        0x00u, 0x00u, 0x00u, 0x00u, 'I', 'E', 'N', 'D', 0xaeu, 0x42u, 0x60u, 0x82u,
    };
    memcpy(out + pos, IEND_CHUNK, 12u);
    pos += 12u;

    SnapPngBuf *res = (SnapPngBuf *)malloc(sizeof(SnapPngBuf));
    if (!res) {
        free(out);
        return 0u;
    }
    res->data = out;
    res->len = pos;
    out_len[0] = (uint64_t)pos;
    return (uint64_t)(uintptr_t)res;
}

uint64_t evosnap_png_encode_read(uint64_t handle, uint8_t *dst, uint64_t dst_len) {
    if (handle == 0u || !dst) return 0u;
    SnapPngBuf *buf = (SnapPngBuf *)(uintptr_t)handle;
    size_t n = buf->len < (size_t)dst_len ? buf->len : (size_t)dst_len;
    memcpy(dst, buf->data, n);
    return (uint64_t)n;
}

void evosnap_png_encode_free(uint64_t handle) {
    if (handle == 0u) return;
    SnapPngBuf *buf = (SnapPngBuf *)(uintptr_t)handle;
    free(buf->data);
    free(buf);
}
