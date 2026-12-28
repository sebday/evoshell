#define _GNU_SOURCE
#include <curl/curl.h>
#include <pthread.h>
#include <stdint.h>
#include <string.h>

/* ---- Audited libcurl HTTPS GET & general HTTP/HTTPS requests ---- */

typedef struct {
    uint8_t *buf;
    uint64_t cap;
    uint64_t len;
    int truncated;
} EvoWriteBuf;

static size_t evo_write_cb(char *ptr, size_t size, size_t nmemb, void *userdata) {
    EvoWriteBuf *wb = (EvoWriteBuf *)userdata;
    if (!wb || !wb->buf) return 0;
    size_t total = size * nmemb;
    if (total == 0) return 0;
    uint64_t room = wb->len < wb->cap ? (wb->cap - wb->len) : 0;
    uint64_t take = (uint64_t)total < room ? (uint64_t)total : room;
    if (take > 0) {
        memcpy(wb->buf + wb->len, ptr, (size_t)take);
        wb->len += take;
    }
    if ((uint64_t)total > take) {
        wb->truncated = 1;
        return 0; /* abort transfer cleanly if response exceeds bound */
    }
    return total;
}

static pthread_once_t g_curl_init_once = PTHREAD_ONCE_INIT;
static CURLcode g_curl_init_rc = CURLE_FAILED_INIT;

static void evo_curl_init_once(void) {
    g_curl_init_rc = curl_global_init(CURL_GLOBAL_DEFAULT);
}

static int has_crlf_or_nul(const uint8_t *s, uint64_t len) {
    for (uint64_t i = 0; i < len; i++) {
        uint8_t c = s[i];
        if (c == '\r' || c == '\n' || c == '\0') return 1;
    }
    return 0;
}

int64_t evo_sys_https_get(
    const uint8_t *url,
    uint64_t url_len,
    const uint8_t *bearer,
    uint64_t bearer_len,
    uint64_t timeout_ms,
    uint8_t *out_buf,
    uint64_t out_cap,
    int32_t *out_status,
    uint64_t out_status_len
) {
    if (out_status && out_status_len > 0) out_status[0] = 0;
    if (!url || url_len < 9 || url_len >= 2048 || !out_buf || out_cap == 0) {
        return -1;
    }
    if (has_crlf_or_nul(url, url_len)) {
        return -1;
    }
    if (memcmp(url, "https://", 8) != 0) {
        return -2;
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
    if (g_curl_init_rc != CURLE_OK) return -3;

    CURL *curl = curl_easy_init();
    if (!curl) return -3;

    struct curl_slist *headers = NULL;
    if (bearer && bearer_len > 0) {
        char auth_hdr[2100];
        memcpy(auth_hdr, "Authorization: Bearer ", 22);
        memcpy(auth_hdr + 22, bearer, (size_t)bearer_len);
        auth_hdr[22 + bearer_len] = '\0';
        struct curl_slist *next = curl_slist_append(headers, auth_hdr);
        explicit_bzero(auth_hdr, sizeof(auth_hdr));
        if (!next) {
            curl_easy_cleanup(curl);
            return -3;
        }
        headers = next;
    }
    struct curl_slist *accept_next = curl_slist_append(headers, "Accept: application/json");
    if (!accept_next) {
        for (struct curl_slist *h = headers; h; h = h->next) {
            if (h->data) explicit_bzero(h->data, strlen(h->data));
        }
        curl_slist_free_all(headers);
        curl_easy_cleanup(curl);
        return -3;
    }
    headers = accept_next;

    EvoWriteBuf wb = { .buf = out_buf, .cap = out_cap, .len = 0, .truncated = 0 };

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
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, evo_write_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &wb);

    CURLcode rc = curl_easy_perform(curl);
    long code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
    if (out_status && out_status_len > 0) out_status[0] = (int32_t)code;

    for (struct curl_slist *h = headers; h; h = h->next) {
        if (h->data) explicit_bzero(h->data, strlen(h->data));
    }
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);

    if (rc != CURLE_OK || wb.truncated) {
        return -4;
    }
    return (int64_t)wb.len;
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

int64_t evo_sys_http_request(
    int32_t is_post,
    const uint8_t *url,
    uint64_t url_len,
    const uint8_t *headers_blob,
    uint64_t headers_len,
    const uint8_t *body,
    uint64_t body_len,
    uint64_t timeout_ms,
    uint32_t flags,
    uint8_t *out_buf,
    uint64_t out_cap,
    int32_t *out_status,
    uint64_t out_status_len
) {
    if (out_status && out_status_len > 0) out_status[0] = 0;
    if (!url || url_len < 9 || url_len >= 4096 || !out_buf || out_cap == 0) {
        return -1;
    }
    if (has_crlf_or_nul(url, url_len)) {
        return -1;
    }
    char url_c[4096];
    memcpy(url_c, url, (size_t)url_len);
    url_c[url_len] = '\0';
    if (!evo_url_allowed(url_c, flags)) {
        return -2;
    }

    pthread_once(&g_curl_init_once, evo_curl_init_once);
    if (g_curl_init_rc != CURLE_OK) return -3;

    CURL *curl = curl_easy_init();
    if (!curl) return -3;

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
                for (struct curl_slist *h = headers; h; h = h->next) {
                    if (h->data) explicit_bzero(h->data, strlen(h->data));
                }
                curl_slist_free_all(headers);
                curl_easy_cleanup(curl);
                return -1;
            }
            char hline[4096];
            for (uint64_t k = 0; k < line_len; k++) {
                uint8_t c = headers_blob[start + k];
                if (c == '\r' || c == '\0') {
                    explicit_bzero(hline, sizeof(hline));
                    for (struct curl_slist *h = headers; h; h = h->next) {
                        if (h->data) explicit_bzero(h->data, strlen(h->data));
                    }
                    curl_slist_free_all(headers);
                    curl_easy_cleanup(curl);
                    return -1;
                }
                hline[k] = (char)c;
            }
            hline[line_len] = '\0';
            struct curl_slist *next = curl_slist_append(headers, hline);
            explicit_bzero(hline, sizeof(hline));
            if (!next) {
                for (struct curl_slist *h = headers; h; h = h->next) {
                    if (h->data) explicit_bzero(h->data, strlen(h->data));
                }
                curl_slist_free_all(headers);
                curl_easy_cleanup(curl);
                return -3;
            }
            headers = next;
        }
    }

    EvoWriteBuf wb = { .buf = out_buf, .cap = out_cap, .len = 0, .truncated = 0 };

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
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, evo_write_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &wb);

    CURLcode rc = curl_easy_perform(curl);
    long code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
    if (out_status && out_status_len > 0) out_status[0] = (int32_t)code;

    for (struct curl_slist *h = headers; h; h = h->next) {
        if (h->data) explicit_bzero(h->data, strlen(h->data));
    }
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);

    if (rc != CURLE_OK || wb.truncated) {
        return -4;
    }
    return (int64_t)wb.len;
}
