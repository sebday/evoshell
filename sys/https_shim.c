#define _GNU_SOURCE
#include <curl/curl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* ---- Audited libcurl HTTPS GET & general HTTP/HTTPS requests ---- */

typedef struct {
    uint8_t *buf;
    uint64_t cap;
    uint64_t len;
    uint64_t max_bytes;
    int truncated;
    int oom;
} EvoDynBuf;

static size_t evo_dyn_write_cb(char *ptr, size_t size, size_t nmemb, void *userdata) {
    EvoDynBuf *wb = (EvoDynBuf *)userdata;
    if (!wb) return 0;
    if (size != 0 && nmemb > SIZE_MAX / size) {
        wb->truncated = 1;
        return 0;
    }
    size_t total = size * nmemb;
    if (total == 0) return 0;
    if ((uint64_t)total > wb->max_bytes - wb->len) {
        wb->truncated = 1;
        return 0; /* abort transfer cleanly if response exceeds bound */
    }
    uint64_t need = wb->len + (uint64_t)total;
    if (need > wb->cap) {
        uint64_t ncap = wb->cap ? wb->cap : 4096u;
        while (ncap < need) {
            if (ncap >= wb->max_bytes / 2u) {
                ncap = wb->max_bytes;
                break;
            }
            ncap *= 2u;
        }
        if (ncap < need) ncap = need;
        if (ncap > wb->max_bytes) ncap = wb->max_bytes;
        uint8_t *nb = (uint8_t *)realloc(wb->buf, (size_t)ncap);
        if (!nb) {
            wb->oom = 1;
            return 0;
        }
        wb->buf = nb;
        wb->cap = ncap;
    }
    memcpy(wb->buf + wb->len, ptr, total);
    wb->len += (uint64_t)total;
    return total;
}

static pthread_once_t g_curl_init_once = PTHREAD_ONCE_INIT;
static CURLcode g_curl_init_rc = CURLE_FAILED_INIT;

static void evo_curl_init_once(void) {
    g_curl_init_rc = curl_global_init(CURL_GLOBAL_DEFAULT);
}

static pthread_mutex_t g_curl_mu = PTHREAD_MUTEX_INITIALIZER;
static CURL *g_curl_cached = NULL;

static CURL *evo_curl_acquire(void) {
    CURL *c = NULL;
    pthread_mutex_lock(&g_curl_mu);
    if (g_curl_cached) {
        c = g_curl_cached;
        g_curl_cached = NULL;
    }
    pthread_mutex_unlock(&g_curl_mu);
    if (c) {
        curl_easy_reset(c);
        return c;
    }
    return curl_easy_init();
}

static void evo_curl_release(CURL *c) {
    if (!c) return;
    curl_easy_reset(c);
    pthread_mutex_lock(&g_curl_mu);
    if (!g_curl_cached) {
        g_curl_cached = c;
        c = NULL;
    }
    pthread_mutex_unlock(&g_curl_mu);
    if (c) {
        curl_easy_cleanup(c);
    }
}

#define EVO_RESP_SLOTS 32

typedef struct {
    uint8_t *data;
    uint64_t len;
    int in_use;
} EvoRespSlot;

static pthread_mutex_t g_resp_mu = PTHREAD_MUTEX_INITIALIZER;
static EvoRespSlot g_resp_slots[EVO_RESP_SLOTS];

static int32_t evo_resp_store(uint8_t *data, uint64_t len) {
    pthread_mutex_lock(&g_resp_mu);
    for (int32_t i = 0; i < EVO_RESP_SLOTS; i++) {
        if (!g_resp_slots[i].in_use) {
            g_resp_slots[i].data = data;
            g_resp_slots[i].len = len;
            g_resp_slots[i].in_use = 1;
            pthread_mutex_unlock(&g_resp_mu);
            return i;
        }
    }
    pthread_mutex_unlock(&g_resp_mu);
    free(data);
    return -1;
}

int64_t evo_sys_http_resp_take(int32_t slot, uint8_t *out_buf, uint64_t out_cap) {
    if (slot < 0 || slot >= EVO_RESP_SLOTS) return -1;
    uint8_t *data = NULL;
    uint64_t len = 0;
    pthread_mutex_lock(&g_resp_mu);
    if (g_resp_slots[slot].in_use) {
        data = g_resp_slots[slot].data;
        len = g_resp_slots[slot].len;
        g_resp_slots[slot].data = NULL;
        g_resp_slots[slot].len = 0;
        g_resp_slots[slot].in_use = 0;
    }
    pthread_mutex_unlock(&g_resp_mu);
    if (!data) return -1;
    uint64_t take = len < out_cap ? len : out_cap;
    if (out_buf && take > 0) {
        memcpy(out_buf, data, (size_t)take);
    }
    free(data);
    return (int64_t)take;
}

static int has_crlf_or_nul(const uint8_t *s, uint64_t len) {
    for (uint64_t i = 0; i < len; i++) {
        uint8_t c = s[i];
        if (c == '\r' || c == '\n' || c == '\0') return 1;
    }
    return 0;
}

static void zero_and_free_headers(struct curl_slist *headers) {
    for (struct curl_slist *h = headers; h; h = h->next) {
        if (h->data) explicit_bzero(h->data, strlen(h->data));
    }
    curl_slist_free_all(headers);
}

static void set_meta(int64_t *out_meta, uint64_t out_meta_len, int64_t status, int64_t len_or_err) {
    if (!out_meta) return;
    if (out_meta_len > 0) out_meta[0] = status;
    if (out_meta_len > 1) out_meta[1] = len_or_err;
}

int32_t evo_sys_https_get_dyn(
    const uint8_t *url,
    uint64_t url_len,
    const uint8_t *bearer,
    uint64_t bearer_len,
    uint64_t timeout_ms,
    uint64_t max_bytes,
    int64_t *out_meta,
    uint64_t out_meta_len
) {
    set_meta(out_meta, out_meta_len, 0, -1);
    if (!url || url_len < 9 || url_len >= 2048 || max_bytes == 0) {
        return -1;
    }
    if (has_crlf_or_nul(url, url_len)) {
        return -1;
    }
    if (memcmp(url, "https://", 8) != 0) {
        set_meta(out_meta, out_meta_len, 0, -2);
        return -1;
    }
    if (bearer_len > 0) {
        if (!bearer || bearer_len >= 2048 || has_crlf_or_nul(bearer, bearer_len)) {
            return -1;
        }
    }
    char url_c[2048];
    memcpy(url_c, url, (size_t)url_len);
    url_c[url_len] = '\0';

    pthread_once(&g_curl_init_once, evo_curl_init_once);
    if (g_curl_init_rc != CURLE_OK) {
        set_meta(out_meta, out_meta_len, 0, -3);
        return -1;
    }

    CURL *curl = evo_curl_acquire();
    if (!curl) {
        set_meta(out_meta, out_meta_len, 0, -3);
        return -1;
    }

    struct curl_slist *headers = NULL;
    if (bearer && bearer_len > 0) {
        char auth_hdr[2100];
        memcpy(auth_hdr, "Authorization: Bearer ", 22);
        memcpy(auth_hdr + 22, bearer, (size_t)bearer_len);
        auth_hdr[22 + bearer_len] = '\0';
        struct curl_slist *next = curl_slist_append(headers, auth_hdr);
        explicit_bzero(auth_hdr, sizeof(auth_hdr));
        if (!next) {
            evo_curl_release(curl);
            set_meta(out_meta, out_meta_len, 0, -3);
            return -1;
        }
        headers = next;
    }
    struct curl_slist *accept_next = curl_slist_append(headers, "Accept: application/json");
    if (!accept_next) {
        zero_and_free_headers(headers);
        evo_curl_release(curl);
        set_meta(out_meta, out_meta_len, 0, -3);
        return -1;
    }
    headers = accept_next;

    EvoDynBuf wb = { .buf = NULL, .cap = 0, .len = 0, .max_bytes = max_bytes, .truncated = 0, .oom = 0 };

    curl_easy_setopt(curl, CURLOPT_URL, url_c);
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "https");
    curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS_STR, "https");
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 3L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, (long)(timeout_ms > 0 ? timeout_ms : 15000));
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, 5000L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, evo_dyn_write_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &wb);

    CURLcode rc = curl_easy_perform(curl);
    long code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);

    zero_and_free_headers(headers);
    evo_curl_release(curl);

    if (rc != CURLE_OK || wb.truncated || wb.oom) {
        free(wb.buf);
        set_meta(out_meta, out_meta_len, (int64_t)code, wb.oom ? -3 : -4);
        return -1;
    }
    if (wb.len == 0) {
        free(wb.buf);
        set_meta(out_meta, out_meta_len, (int64_t)code, 0);
        return -1;
    }
    int32_t slot = evo_resp_store(wb.buf, wb.len);
    if (slot < 0) {
        set_meta(out_meta, out_meta_len, (int64_t)code, -3);
        return -1;
    }
    set_meta(out_meta, out_meta_len, (int64_t)code, (int64_t)wb.len);
    return slot;
}

static int evo_url_allowed(const char *url, uint32_t flags) {
    if (strncmp(url, "https://", 8) == 0) return 1;
    if ((flags & 1u) != 0) {
        if (strncmp(url, "http://localhost:", 17) == 0
            || strncmp(url, "http://localhost/", 17) == 0
            || strcmp(url, "http://localhost") == 0
            || strncmp(url, "http://127.0.0.1:", 17) == 0
            || strncmp(url, "http://127.0.0.1/", 17) == 0
            || strcmp(url, "http://127.0.0.1") == 0) {
            return 1;
        }
    }
    return 0;
}

int32_t evo_sys_http_request_dyn(
    int32_t is_post,
    const uint8_t *url,
    uint64_t url_len,
    const uint8_t *headers_blob,
    uint64_t headers_len,
    const uint8_t *body,
    uint64_t body_len,
    uint64_t timeout_ms,
    uint32_t flags,
    uint64_t max_bytes,
    int64_t *out_meta,
    uint64_t out_meta_len
) {
    set_meta(out_meta, out_meta_len, 0, -1);
    if (!url || url_len < 9 || url_len >= 4096 || max_bytes == 0) {
        return -1;
    }
    if (has_crlf_or_nul(url, url_len)) {
        return -1;
    }
    char url_c[4096];
    memcpy(url_c, url, (size_t)url_len);
    url_c[url_len] = '\0';
    if (!evo_url_allowed(url_c, flags)) {
        set_meta(out_meta, out_meta_len, 0, -2);
        return -1;
    }

    pthread_once(&g_curl_init_once, evo_curl_init_once);
    if (g_curl_init_rc != CURLE_OK) {
        set_meta(out_meta, out_meta_len, 0, -3);
        return -1;
    }

    CURL *curl = evo_curl_acquire();
    if (!curl) {
        set_meta(out_meta, out_meta_len, 0, -3);
        return -1;
    }

    struct curl_slist *headers = NULL;
    if (headers_blob && headers_len > 0) {
        uint64_t i = 0;
        while (i < headers_len) {
            uint64_t start = i;
            while (i < headers_len && headers_blob[i] != '\n') i++;
            uint64_t line_len = i - start;
            if (i < headers_len && headers_blob[i] == '\n') i++;
            if (line_len == 0) continue;
            if (line_len >= 4096) {
                zero_and_free_headers(headers);
                evo_curl_release(curl);
                return -1;
            }
            char hline[4096];
            for (uint64_t k = 0; k < line_len; k++) {
                uint8_t c = headers_blob[start + k];
                if (c == '\r' || c == '\0') {
                    explicit_bzero(hline, sizeof(hline));
                    zero_and_free_headers(headers);
                    evo_curl_release(curl);
                    return -1;
                }
                hline[k] = (char)c;
            }
            hline[line_len] = '\0';
            struct curl_slist *next = curl_slist_append(headers, hline);
            explicit_bzero(hline, sizeof(hline));
            if (!next) {
                zero_and_free_headers(headers);
                evo_curl_release(curl);
                set_meta(out_meta, out_meta_len, 0, -3);
                return -1;
            }
            headers = next;
        }
    }

    EvoDynBuf wb = { .buf = NULL, .cap = 0, .len = 0, .max_bytes = max_bytes, .truncated = 0, .oom = 0 };

    curl_easy_setopt(curl, CURLOPT_URL, url_c);
    if (headers) {
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    }
    if ((flags & 1u) != 0) {
        curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "https,http");
        curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS_STR, "https,http");
    } else {
        curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "https");
        curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS_STR, "https");
    }
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    if ((flags & 2u) != 0) {
        curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
    } else {
        curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
        curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 3L);
    }
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, (long)(timeout_ms > 0 ? timeout_ms : 15000));
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, 5000L);
    if (is_post) {
        curl_easy_setopt(curl, CURLOPT_POST, 1L);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body ? (const char *)body : "");
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE_LARGE, (curl_off_t)body_len);
    }
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, evo_dyn_write_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &wb);

    CURLcode rc = curl_easy_perform(curl);
    long code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);

    zero_and_free_headers(headers);
    evo_curl_release(curl);

    if (rc != CURLE_OK || wb.truncated || wb.oom) {
        free(wb.buf);
        set_meta(out_meta, out_meta_len, (int64_t)code, wb.oom ? -3 : -4);
        return -1;
    }
    if (wb.len == 0) {
        free(wb.buf);
        set_meta(out_meta, out_meta_len, (int64_t)code, 0);
        return -1;
    }
    int32_t slot = evo_resp_store(wb.buf, wb.len);
    if (slot < 0) {
        set_meta(out_meta, out_meta_len, (int64_t)code, -3);
        return -1;
    }
    set_meta(out_meta, out_meta_len, (int64_t)code, (int64_t)wb.len);
    return slot;
}
