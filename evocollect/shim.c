#define _GNU_SOURCE
#include <ft2build.h>
#include FT_FREETYPE_H
#include <hb.h>
#include <hb-ft.h>
#include <openssl/evp.h>
#include <sqlite3.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- 1. OpenSSL AES-128-CBC decrypt with PKCS#7 unpadding (Electron safeStorage) ---- */

int64_t evo_col_aes128_cbc_decrypt(
    const uint8_t *key,
    uint64_t key_len,
    const uint8_t *iv,
    uint64_t iv_len,
    const uint8_t *cipher,
    uint64_t cipher_len,
    uint8_t *out,
    uint64_t out_cap
) {
    if (!key || key_len != 16 || !iv || iv_len != 16 || !cipher || cipher_len == 0 || (cipher_len % 16) != 0 || !out || out_cap < cipher_len) {
        return -1;
    }
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    if (!ctx) return -2;
    int len1 = 0, len2 = 0;
    int ok = EVP_DecryptInit_ex(ctx, EVP_aes_128_cbc(), NULL, key, iv)
        && EVP_DecryptUpdate(ctx, out, &len1, cipher, (int)cipher_len)
        && EVP_DecryptFinal_ex(ctx, out + len1, &len2);
    EVP_CIPHER_CTX_free(ctx);
    if (!ok) return -3;
    return (int64_t)(len1 + len2);
}

/* ---- 2. Read-only SQLite ItemTable value lookup (Cursor state.vscdb) ---- */

static int64_t query_item_with_uri(const char *uri, const char *key_c, uint8_t *out, uint64_t out_cap) {
    sqlite3 *db = NULL;
    int rc = sqlite3_open_v2(uri, &db, SQLITE_OPEN_READONLY | SQLITE_OPEN_URI, NULL);
    if (rc != SQLITE_OK || !db) {
        if (db) sqlite3_close(db);
        return -1;
    }
    sqlite3_busy_timeout(db, 1500);
    sqlite3_stmt *stmt = NULL;
    rc = sqlite3_prepare_v2(db, "SELECT value FROM ItemTable WHERE key = ?1", -1, &stmt, NULL);
    if (rc != SQLITE_OK || !stmt) {
        sqlite3_close(db);
        return -2;
    }
    sqlite3_bind_text(stmt, 1, key_c, -1, SQLITE_TRANSIENT);
    int64_t res = -3;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        const void *blob = sqlite3_column_blob(stmt, 0);
        int n = sqlite3_column_bytes(stmt, 0);
        if (blob && n >= 0 && (uint64_t)n <= out_cap) {
            if (n > 0) memcpy(out, blob, (size_t)n);
            res = (int64_t)n;
        }
    }
    sqlite3_finalize(stmt);
    sqlite3_close(db);
    return res;
}

int64_t evo_col_sqlite_item_value(
    const uint8_t *db_path,
    uint64_t path_len,
    const uint8_t *key,
    uint64_t key_len,
    uint8_t *out,
    uint64_t out_cap
) {
    if (!db_path || path_len == 0 || path_len >= 3800 || !key || key_len == 0 || key_len >= 256 || !out || out_cap == 0) {
        return -1;
    }
    char path_c[3800];
    memcpy(path_c, db_path, (size_t)path_len);
    path_c[path_len] = '\0';
    char key_c[256];
    memcpy(key_c, key, (size_t)key_len);
    key_c[key_len] = '\0';

    char uri[4096];
    snprintf(uri, sizeof(uri), "file:%s?mode=ro", path_c);
    int64_t r = query_item_with_uri(uri, key_c, out, out_cap);
    if (r >= 0) return r;
    snprintf(uri, sizeof(uri), "file:%s?immutable=1", path_c);
    return query_item_with_uri(uri, key_c, out, out_cap);
}

/* ---- 3. Cached FreeType + HarfBuzz emoji sequence -> glyph ID shaper ---- */

static FT_Library g_ft_lib = NULL;
static FT_Face g_ft_face = NULL;
static hb_font_t *g_hb_font = NULL;
static char g_font_path[4096] = {0};

int64_t evo_col_emoji_shape_glyph(
    const uint8_t *font_path,
    uint64_t path_len,
    const uint8_t *utf8,
    uint64_t utf8_len
) {
    if (!font_path || path_len == 0 || path_len >= sizeof(g_font_path) || !utf8 || utf8_len == 0) {
        return -1;
    }
    if (!g_hb_font || strlen(g_font_path) != (size_t)path_len || memcmp(g_font_path, font_path, (size_t)path_len) != 0) {
        if (g_hb_font) { hb_font_destroy(g_hb_font); g_hb_font = NULL; }
        if (g_ft_face) { FT_Done_Face(g_ft_face); g_ft_face = NULL; }
        if (!g_ft_lib && FT_Init_FreeType(&g_ft_lib) != 0) return -2;
        memcpy(g_font_path, font_path, (size_t)path_len);
        g_font_path[path_len] = '\0';
        if (FT_New_Face(g_ft_lib, g_font_path, 0, &g_ft_face) != 0) {
            g_font_path[0] = '\0';
            return -3;
        }
        (void)FT_Select_Size(g_ft_face, 0);
        g_hb_font = hb_ft_font_create_referenced(g_ft_face);
        if (!g_hb_font) return -4;
    }
    hb_buffer_t *buf = hb_buffer_create();
    if (!buf) return -5;
    hb_buffer_add_utf8(buf, (const char *)utf8, (int)utf8_len, 0, (int)utf8_len);
    hb_buffer_guess_segment_properties(buf);
    hb_shape(g_hb_font, buf, NULL, 0);
    unsigned int count = 0;
    hb_glyph_info_t *infos = hb_buffer_get_glyph_infos(buf, &count);
    int64_t gid = -1;
    if (infos && count == 1 && infos[0].codepoint > 0) {
        gid = (int64_t)infos[0].codepoint;
    }
    hb_buffer_destroy(buf);
    return gid;
}
