/*
 * Native libwebp + XRGB8888 disk cache for evodesk's wl_shm wallpaper shim.
 *
 * Cache key hashes (path, mtime, size, bg_rgb24, dst_w, dst_h) via FNV-1a 64-bit
 * into `$EVOSHELL_CACHE/wp-cache/wp-<hex16>-<w>x<h>.xrgb`. Warm hits read the
 * pre-scaled XRGB8888 framebuffer straight into wl_shm in ~2-3ms (zero decode,
 * zero scaling, zero retained RAM). Cold WebP misses decode multi-threaded with
 * native crop+scale in one SIMD pass via libwebp, fixing 8K wallpapers as well.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <webp/decode.h>

static uint64_t fnv1a_update(uint64_t h, const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    for (size_t i = 0; i < len; i++) {
        h ^= (uint64_t)p[i];
        h *= 1099511628211ULL;
    }
    return h;
}

static void mkdir_p_one(const char *dir) {
    if (!dir || !*dir) return;
    char tmp[512];
    size_t len = strlen(dir);
    if (len == 0 || len >= sizeof(tmp)) return;
    memcpy(tmp, dir, len + 1);
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            (void)mkdir(tmp, 0700);
            *p = '/';
        }
    }
    (void)mkdir(tmp, 0700);
}

static bool build_cache_path(
    char *out, size_t out_sz,
    const char *cache_dir, const char *img_path,
    uint32_t dst_w, uint32_t dst_h, uint32_t bg_rgb24
) {
    if (!cache_dir || !*cache_dir || !img_path || !*img_path) return false;
    struct stat st;
    if (stat(img_path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0) return false;
    uint64_t h = 14695981039346656037ULL;
    h = fnv1a_update(h, img_path, strlen(img_path));
    int64_t mt = (int64_t)st.st_mtim.tv_sec;
    int64_t mt_ns = (int64_t)st.st_mtim.tv_nsec;
    int64_t sz = (int64_t)st.st_size;
    h = fnv1a_update(h, &mt, sizeof(mt));
    h = fnv1a_update(h, &mt_ns, sizeof(mt_ns));
    h = fnv1a_update(h, &sz, sizeof(sz));
    h = fnv1a_update(h, &bg_rgb24, sizeof(bg_rgb24));
    h = fnv1a_update(h, &dst_w, sizeof(dst_w));
    h = fnv1a_update(h, &dst_h, sizeof(dst_h));
    int n = snprintf(out, out_sz, "%s/wp-%016llx-%ux%u.xrgb",
                     cache_dir, (unsigned long long)h, dst_w, dst_h);
    return n > 0 && (size_t)n < out_sz;
}

static bool read_exact_fd(int fd, void *dst, size_t need) {
    uint8_t *p = (uint8_t *)dst;
    size_t got = 0;
    while (got < need) {
        ssize_t r = read(fd, p + got, need - got);
        if (r < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (r == 0) return false;
        got += (size_t)r;
    }
    return true;
}

static bool write_exact_fd(int fd, const void *src, size_t need) {
    const uint8_t *p = (const uint8_t *)src;
    size_t sent = 0;
    while (sent < need) {
        ssize_t w = write(fd, p + sent, need - sent);
        if (w < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (w == 0) return false;
        sent += (size_t)w;
    }
    return true;
}

void evo_wp_store_cache(
    const uint32_t *src_xrgb, uint32_t dst_w, uint32_t dst_h,
    uint32_t bg_rgb24, const char *img_path, const char *cache_dir
) {
    char cpath[576];
    if (!src_xrgb || !build_cache_path(cpath, sizeof(cpath), cache_dir, img_path, dst_w, dst_h, bg_rgb24)) {
        return;
    }
    mkdir_p_one(cache_dir);
    char tpath[608];
    int n = snprintf(tpath, sizeof(tpath), "%s.tmp.%d", cpath, (int)getpid());
    if (n <= 0 || (size_t)n >= sizeof(tpath)) return;
    int fd = open(tpath, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) return;
    size_t need = (size_t)dst_w * (size_t)dst_h * 4u;
    bool ok = write_exact_fd(fd, src_xrgb, need);
    close(fd);
    if (ok) {
        if (rename(tpath, cpath) != 0) (void)unlink(tpath);
    } else {
        (void)unlink(tpath);
    }
}

static bool decode_webp_cover_xrgb(
    uint32_t *dst_xrgb, uint32_t dst_w, uint32_t dst_h,
    uint32_t bg_rgb24, const char *img_path
) {
    int fd = open(img_path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    struct stat st;
    if (fstat(fd, &st) != 0 || st.st_size < 16 || st.st_size > 128 * 1024 * 1024) {
        close(fd);
        return false;
    }
    size_t fsz = (size_t)st.st_size;
    /* Peek the 12-byte RIFF....WEBP header before reading multi-MB non-WebP files into RAM */
    uint8_t hdr[12];
    if (!read_exact_fd(fd, hdr, sizeof(hdr)) || memcmp(hdr, "RIFF", 4) != 0 || memcmp(hdr + 8, "WEBP", 4) != 0) {
        close(fd);
        return false;
    }
    uint8_t *raw = (uint8_t *)malloc(fsz);
    if (!raw) { close(fd); return false; }
    memcpy(raw, hdr, sizeof(hdr));
    bool r_ok = read_exact_fd(fd, raw + sizeof(hdr), fsz - sizeof(hdr));
    close(fd);
    if (!r_ok) { free(raw); return false; }

    WebPDecoderConfig cfg;
    if (!WebPInitDecoderConfig(&cfg)) { free(raw); return false; }
    if (WebPGetFeatures(raw, fsz, &cfg.input) != VP8_STATUS_OK || cfg.input.width <= 0 || cfg.input.height <= 0) {
        free(raw);
        return false;
    }

    int sw = cfg.input.width;
    int sh = cfg.input.height;
    /* Aspect-preserving center crop in source coords before SIMD scale to (dst_w, dst_h) */
    double src_ar = (double)sw / (double)sh;
    double dst_ar = (double)dst_w / (double)dst_h;
    int cw = sw, ch = sh, cx = 0, cy = 0;
    if (src_ar > dst_ar) {
        cw = (int)((double)sh * dst_ar + 0.5);
        if (cw < 1) cw = 1;
        if (cw > sw) cw = sw;
        cx = (sw - cw) / 2;
    } else if (src_ar < dst_ar) {
        ch = (int)((double)sw / dst_ar + 0.5);
        if (ch < 1) ch = 1;
        if (ch > sh) ch = sh;
        cy = (sh - ch) / 2;
    }
    if (cx > 0 || cy > 0 || cw != sw || ch != sh) {
        cfg.options.use_cropping = 1;
        cfg.options.crop_left = cx;
        cfg.options.crop_top = cy;
        cfg.options.crop_width = cw;
        cfg.options.crop_height = ch;
    }
    cfg.options.use_threads = 1;
    cfg.options.use_scaling = 1;
    cfg.options.scaled_width = (int)dst_w;
    cfg.options.scaled_height = (int)dst_h;

    size_t stride = (size_t)dst_w * 4u;
    size_t buf_sz = stride * (size_t)dst_h;
    cfg.output.colorspace = MODE_BGRA;
    cfg.output.is_external_memory = 1;
    cfg.output.u.RGBA.rgba = (uint8_t *)dst_xrgb;
    cfg.output.u.RGBA.stride = (int)stride;
    cfg.output.u.RGBA.size = buf_sz;

    VP8StatusCode rc = WebPDecode(raw, fsz, &cfg);
    free(raw);
    if (rc != VP8_STATUS_OK) return false;

    /* Blend over bg_rgb24 only if the WebP carries transparency; opaque BGRA is already XRGB8888 on little-endian */
    if (cfg.input.has_alpha) {
        uint32_t bg_r = (bg_rgb24 >> 16) & 0xFFu;
        uint32_t bg_g = (bg_rgb24 >> 8) & 0xFFu;
        uint32_t bg_b = bg_rgb24 & 0xFFu;
        size_t count = (size_t)dst_w * (size_t)dst_h;
        for (size_t i = 0; i < count; i++) {
            uint32_t p = dst_xrgb[i];
            uint32_t a = p >> 24;
            if (a == 255u) continue;
            uint32_t b = p & 0xFFu;
            uint32_t g = (p >> 8) & 0xFFu;
            uint32_t r = (p >> 16) & 0xFFu;
            uint32_t inv = 255u - a;
            uint32_t or_ = (r * a + bg_r * inv + 127u) / 255u;
            uint32_t og = (g * a + bg_g * inv + 127u) / 255u;
            uint32_t ob = (b * a + bg_b * inv + 127u) / 255u;
            dst_xrgb[i] = 0xFF000000u | (or_ << 16) | (og << 8) | ob;
        }
    }
    return true;
}

bool evo_wp_load_cached_or_webp(
    uint32_t *dst_xrgb, uint32_t dst_w, uint32_t dst_h,
    uint32_t bg_rgb24, const char *img_path, const char *cache_dir
) {
    char cpath[576];
    size_t need = (size_t)dst_w * (size_t)dst_h * 4u;
    if (build_cache_path(cpath, sizeof(cpath), cache_dir, img_path, dst_w, dst_h, bg_rgb24)) {
        int fd = open(cpath, O_RDONLY | O_CLOEXEC);
        if (fd >= 0) {
            struct stat st;
            bool ok = (fstat(fd, &st) == 0 && (size_t)st.st_size == need && read_exact_fd(fd, dst_xrgb, need));
            close(fd);
            if (ok) return true;
        }
    }
    if (decode_webp_cover_xrgb(dst_xrgb, dst_w, dst_h, bg_rgb24, img_path)) {
        evo_wp_store_cache(dst_xrgb, dst_w, dst_h, bg_rgb24, img_path, cache_dir);
        return true;
    }
    return false;
}
