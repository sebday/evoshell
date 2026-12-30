/*
 * Unix socket IPC client, JSON object field extractors, and UTF-8 sanitization
 * for evoplayer's MPRIS2 bridge.
 */
#include "bridge_internal.h"

char mpris_socket_path[512];

uint64_t mpris_monotonic_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)(ts.tv_nsec / 1000000L);
}

double mpris_clamp_double(double v, double lo, double hi) {
    if (!isfinite(v)) return 0.0;
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

dbus_int64_t mpris_seconds_to_us(double sec) {
    if (!isfinite(sec) || sec <= 0.0) return 0;
    if (sec > MAX_TIME_SEC) sec = MAX_TIME_SEC;
    return (dbus_int64_t)(sec * 1000000.0);
}

int mpris_ipc_call_dyn(const char *method, const char *params, char **out_buf) {
    *out_buf = NULL;
    struct sockaddr_un addr;
    size_t slen = strlen(mpris_socket_path);
    if (slen == 0 || slen >= sizeof(addr.sun_path)) return -1;

    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    struct timeval tv = { .tv_sec = 2, .tv_usec = 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    memcpy(addr.sun_path, mpris_socket_path, slen + 1);
    while (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        if (errno == EINTR) continue;
        if (errno == EISCONN) break;
        close(fd);
        return -1;
    }
    char req[1024];
    int req_len = snprintf(req, sizeof(req), "{\"id\":1,\"method\":\"%s\",\"params\":%s}\n", method, params ? params : "null");
    if (req_len < 0 || (size_t)req_len >= sizeof(req)) {
        close(fd);
        return -1;
    }
    size_t sent = 0;
    while (sent < (size_t)req_len) {
        ssize_t w = send(fd, req + sent, (size_t)req_len - sent, MSG_NOSIGNAL);
        if (w < 0) {
            if (errno == EINTR) continue;
            close(fd);
            return -1;
        }
        if (w == 0) {
            close(fd);
            return -1;
        }
        sent += (size_t)w;
    }
    size_t cap = 16384;
    size_t n = 0;
    char *buf = malloc(cap);
    if (!buf) {
        close(fd);
        return -1;
    }
    for (;;) {
        if (n + 4096 >= cap) {
            if (cap >= MAX_IPC_BYTES) break;
            size_t next_cap = cap * 2;
            if (next_cap > MAX_IPC_BYTES) next_cap = MAX_IPC_BYTES;
            char *grown = realloc(buf, next_cap);
            if (!grown) {
                free(buf);
                close(fd);
                return -1;
            }
            buf = grown;
            cap = next_cap;
        }
        ssize_t got = read(fd, buf + n, cap - n - 1);
        if (got < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (got == 0) break;
        size_t prev_n = n;
        n += (size_t)got;
        char *nl = memchr(buf + prev_n, '\n', (size_t)got);
        if (nl) {
            *nl = 0;
            close(fd);
            *out_buf = buf;
            return 0;
        }
    }
    free(buf);
    close(fd);
    return -1;
}

void mpris_sub_init(MprisSub *sub) {
    sub->fd = -1;
    sub->buf = NULL;
    sub->len = 0;
    sub->cap = 0;
}

void mpris_sub_close(MprisSub *sub) {
    if (sub->fd >= 0) {
        close(sub->fd);
        sub->fd = -1;
    }
    sub->len = 0;
}

int mpris_sub_connect(MprisSub *sub) {
    mpris_sub_close(sub);
    struct sockaddr_un addr;
    size_t slen = strlen(mpris_socket_path);
    if (slen == 0 || slen >= sizeof(addr.sun_path)) return -1;

    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    struct timeval tv = { .tv_sec = 2, .tv_usec = 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    memcpy(addr.sun_path, mpris_socket_path, slen + 1);
    while (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        if (errno == EINTR) continue;
        if (errno == EISCONN) break;
        close(fd);
        return -1;
    }
    static const char req[] = "{\"id\":1,\"method\":\"state.subscribe\",\"params\":null}\n";
    size_t req_len = sizeof(req) - 1;
    size_t sent = 0;
    while (sent < req_len) {
        ssize_t w = send(fd, req + sent, req_len - sent, MSG_NOSIGNAL);
        if (w < 0) {
            if (errno == EINTR) continue;
            close(fd);
            return -1;
        }
        if (w == 0) {
            close(fd);
            return -1;
        }
        sent += (size_t)w;
    }
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
        close(fd);
        return -1;
    }
    if (!sub->buf) {
        sub->cap = 16384;
        sub->buf = malloc(sub->cap);
        if (!sub->buf) {
            sub->cap = 0;
            close(fd);
            return -1;
        }
    }
    sub->len = 0;
    sub->fd = fd;
    return 0;
}

int mpris_sub_pump(MprisSub *sub, mpris_line_cb cb, void *ctx) {
    if (sub->fd < 0 || !sub->buf) return -1;
    int eof_or_err = 0;
    for (;;) {
        if (sub->len + 4096 >= sub->cap) {
            if (sub->cap >= MAX_IPC_BYTES) {
                eof_or_err = 1;
                break;
            }
            size_t next_cap = sub->cap * 2;
            if (next_cap > MAX_IPC_BYTES) next_cap = MAX_IPC_BYTES;
            char *grown = realloc(sub->buf, next_cap);
            if (!grown) {
                eof_or_err = 1;
                break;
            }
            sub->buf = grown;
            sub->cap = next_cap;
        }
        ssize_t got = read(sub->fd, sub->buf + sub->len, sub->cap - sub->len - 1);
        if (got < 0) {
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            eof_or_err = 1;
            break;
        }
        if (got == 0) {
            eof_or_err = 1;
            break;
        }
        sub->len += (size_t)got;
    }
    size_t pos = 0;
    while (pos < sub->len) {
        char *nl = memchr(sub->buf + pos, '\n', sub->len - pos);
        if (!nl) break;
        *nl = '\0';
        if (nl > sub->buf + pos && nl[-1] == '\r') nl[-1] = '\0';
        cb(sub->buf + pos, ctx);
        pos = (size_t)(nl - sub->buf) + 1;
    }
    if (pos > 0) {
        size_t rem = sub->len - pos;
        if (rem > 0) memmove(sub->buf, sub->buf + pos, rem);
        sub->len = rem;
    }
    if (sub->len >= MAX_IPC_BYTES) return -1;
    return eof_or_err ? -1 : 0;
}

static const char *skip_ws(const char *p) {
    while (p && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
    return p;
}

static const char *skip_json_value(const char *p);

static const char *skip_json_string(const char *p) {
    if (!p || *p != '"') return p;
    p++;
    while (*p && *p != '"') {
        if (*p == '\\' && p[1]) p += 2;
        else p++;
    }
    return *p == '"' ? p + 1 : p;
}

static const char *skip_json_value(const char *p) {
    p = skip_ws(p);
    if (!p || !*p) return p;
    if (*p == '"') return skip_json_string(p);
    if (*p == '{' || *p == '[') {
        int depth = 1;
        p++;
        while (*p && depth > 0) {
            if (*p == '"') p = skip_json_string(p);
            else {
                if (*p == '{' || *p == '[') depth++;
                else if (*p == '}' || *p == ']') depth--;
                p++;
            }
        }
        return p;
    }
    while (*p && *p != ',' && *p != '}' && *p != ']' && !isspace((unsigned char)*p)) p++;
    return p;
}

/* Finds a direct key inside a JSON object starting at `obj` (pointing at '{'). */
const char *mpris_json_obj_find(const char *obj, const char *key) {
    if (!obj) return NULL;
    const char *p = skip_ws(obj);
    if (*p != '{') return NULL;
    p = skip_ws(p + 1);
    size_t klen = strlen(key);
    while (*p && *p != '}') {
        if (*p != '"') return NULL;
        const char *kstart = p + 1;
        const char *kend = skip_json_string(p);
        if (kend <= kstart) return NULL;
        size_t len = (size_t)(kend - kstart - 1);
        p = skip_ws(kend);
        if (*p != ':') return NULL;
        p = skip_ws(p + 1);
        if (len == klen && memcmp(kstart, key, klen) == 0) {
            return p;
        }
        p = skip_ws(skip_json_value(p));
        if (*p == ',') p = skip_ws(p + 1);
    }
    return NULL;
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static size_t append_utf8(char *out, size_t i, size_t out_len, unsigned int cp) {
    if (cp == 0u || (cp >= 0xD800u && cp <= 0xDFFFu) || cp > 0x10FFFFu) {
        cp = 0xFFFDu;
    }
    if (cp < 0x80u) {
        if (i + 1 < out_len) out[i++] = (char)cp;
    } else if (cp < 0x800u) {
        if (i + 2 < out_len) {
            out[i++] = (char)(0xC0u | (cp >> 6));
            out[i++] = (char)(0x80u | (cp & 0x3Fu));
        }
    } else if (cp < 0x10000u) {
        if (i + 3 < out_len) {
            out[i++] = (char)(0xE0u | (cp >> 12));
            out[i++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
            out[i++] = (char)(0x80u | (cp & 0x3Fu));
        }
    } else {
        if (i + 4 < out_len) {
            out[i++] = (char)(0xF0u | (cp >> 18));
            out[i++] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
            out[i++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
            out[i++] = (char)(0x80u | (cp & 0x3Fu));
        }
    }
    return i;
}

static int parse_hex4(const char *p, unsigned int *out_cp) {
    int h0 = hex_val(p[0]);
    int h1 = (h0 >= 0) ? hex_val(p[1]) : -1;
    int h2 = (h1 >= 0) ? hex_val(p[2]) : -1;
    int h3 = (h2 >= 0) ? hex_val(p[3]) : -1;
    if (h3 < 0) return 0;
    *out_cp = (unsigned int)((h0 << 12) | (h1 << 8) | (h2 << 4) | h3);
    return 1;
}

void mpris_sanitize_utf8_buf(const char *src, char *dst, size_t dst_len) {
    if (dst_len == 0) return;
    if (!src) {
        dst[0] = 0;
        return;
    }
    const unsigned char *p = (const unsigned char *)src;
    size_t i = 0;
    while (*p && i + 1 < dst_len) {
        unsigned char c = *p;
        if (c < 0x80u) {
            dst[i++] = (char)c;
            p++;
            continue;
        }
        unsigned int cp = 0;
        size_t len = 0;
        if ((c & 0xE0u) == 0xC0u && (p[1] & 0xC0u) == 0x80u) {
            cp = ((unsigned int)(c & 0x1Fu) << 6) | (unsigned int)(p[1] & 0x3Fu);
            if (cp >= 0x80u) len = 2;
        } else if ((c & 0xF0u) == 0xE0u && (p[1] & 0xC0u) == 0x80u && (p[2] & 0xC0u) == 0x80u) {
            cp = ((unsigned int)(c & 0x0Fu) << 12) | ((unsigned int)(p[1] & 0x3Fu) << 6) | (unsigned int)(p[2] & 0x3Fu);
            if (cp >= 0x800u && !(cp >= 0xD800u && cp <= 0xDFFFu)) len = 3;
        } else if ((c & 0xF8u) == 0xF0u && (p[1] & 0xC0u) == 0x80u && (p[2] & 0xC0u) == 0x80u && (p[3] & 0xC0u) == 0x80u) {
            cp = ((unsigned int)(c & 0x07u) << 18) | ((unsigned int)(p[1] & 0x3Fu) << 12) |
                 ((unsigned int)(p[2] & 0x3Fu) << 6) | (unsigned int)(p[3] & 0x3Fu);
            if (cp >= 0x10000u && cp <= 0x10FFFFu) len = 4;
        }
        if (len > 0) {
            if (i + len >= dst_len) break;
            memcpy(dst + i, p, len);
            i += len;
            p += len;
        } else {
            size_t next_i = append_utf8(dst, i, dst_len, 0xFFFDu);
            if (next_i == i) break;
            i = next_i;
            p++;
        }
    }
    dst[i] = 0;
}

static size_t trim_incomplete_utf8(const char *s, size_t len) {
    if (len == 0) return 0;
    size_t back = 0;
    while (back < len && back < 4 && (((unsigned char)s[len - 1 - back]) & 0xC0u) == 0x80u) {
        back++;
    }
    if (back == len) return 0;
    unsigned char lead = (unsigned char)s[len - 1 - back];
    size_t need = 1;
    if ((lead & 0x80u) == 0) need = 1;
    else if ((lead & 0xE0u) == 0xC0u) need = 2;
    else if ((lead & 0xF0u) == 0xE0u) need = 3;
    else if ((lead & 0xF8u) == 0xF0u) need = 4;
    else return len - 1 - back;
    if (back + 1 < need) return len - 1 - back;
    return len;
}

void mpris_json_str_field(const char *data_obj, const char *key, char *out, size_t out_len) {
    if (out_len == 0) return;
    out[0] = 0;
    const char *at = mpris_json_obj_find(data_obj, key);
    if (!at || *at != '"') return;
    at++;
    size_t i = 0;
    while (*at && *at != '"' && i + 1 < out_len) {
        if (*at == '\\' && at[1]) {
            at++;
            switch (*at) {
                case '"': out[i++] = '"'; at++; break;
                case '\\': out[i++] = '\\'; at++; break;
                case '/': out[i++] = '/'; at++; break;
                case 'b': out[i++] = '\b'; at++; break;
                case 'f': out[i++] = '\f'; at++; break;
                case 'n': out[i++] = '\n'; at++; break;
                case 'r': out[i++] = '\r'; at++; break;
                case 't': out[i++] = '\t'; at++; break;
                case 'u': {
                    unsigned int cp = 0;
                    if (parse_hex4(at + 1, &cp)) {
                        at += 5;
                        if (cp >= 0xD800u && cp <= 0xDBFFu && at[0] == '\\' && at[1] == 'u') {
                            unsigned int low = 0;
                            if (parse_hex4(at + 2, &low) && low >= 0xDC00u && low <= 0xDFFFu) {
                                cp = 0x10000u + (((cp - 0xD800u) << 10) | (low - 0xDC00u));
                                at += 6;
                            }
                        }
                        if (cp == 0u) {
                            /* Reject \u0000: libdbus forbids embedded NULs in strings. */
                            break;
                        }
                        size_t next_i = append_utf8(out, i, out_len, cp);
                        if (next_i == i) goto done;
                        i = next_i;
                    } else {
                        at++;
                    }
                    break;
                }
                default: out[i++] = *at++; break;
            }
        } else {
            out[i++] = *at++;
        }
    }
done:
    i = trim_incomplete_utf8(out, i);
    out[i] = 0;
    if (!dbus_validate_utf8(out, NULL)) {
        char clean[2048];
        size_t cap = out_len < sizeof(clean) ? out_len : sizeof(clean);
        mpris_sanitize_utf8_buf(out, clean, cap);
        snprintf(out, out_len, "%s", clean);
    }
}

double mpris_json_num_field(const char *data_obj, const char *key) {
    const char *at = mpris_json_obj_find(data_obj, key);
    if (!at) return 0.0;
    return strtod(at, NULL);
}

int mpris_json_bool_field(const char *data_obj, const char *key) {
    const char *at = mpris_json_obj_find(data_obj, key);
    if (!at) return 0;
    return strncmp(at, "true", 4) == 0;
}

const char *mpris_playback_status(const char *state) {
    if (strcmp(state, "playing") == 0) return "Playing";
    if (strcmp(state, "paused") == 0) return "Paused";
    return "Stopped";
}
