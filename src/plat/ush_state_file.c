#define _POSIX_C_SOURCE 200809L

#include "ush_plat_internal.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static ush_status ensure_parent_dir(const char *path) {
    const char *slash = strrchr(path, '/');
    if (slash == NULL || slash == path) {
        return USH_OK;
    }
    size_t dlen = (size_t)(slash - path);
    char *dir = malloc(dlen + 1U);
    if (dir == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    memcpy(dir, path, dlen);
    dir[dlen] = '\0';
    ush_status st = ush_xdg_mkdir_p(dir, 0755U);
    free(dir);
    return st;
}

static ush_status write_all_fd(int fd, const unsigned char *data, size_t len) {
    size_t written = 0U;
    while (written < len) {
        ssize_t n = write(fd, data + written, len - written);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return USH_ERR_IO;
        }
        written += (size_t)n;
    }
    return USH_OK;
}

ush_status ush_file_write_atomic(const char *path, const void *data, size_t len) {
    if (path == NULL || path[0] == '\0' || (data == NULL && len > 0U)) {
        return USH_ERR_INVALID_ARG;
    }
    ush_status st = ensure_parent_dir(path);
    if (st != USH_OK) {
        return st;
    }

    size_t plen = strlen(path);
    if (plen > SIZE_MAX - 16U) {
        return USH_ERR_OVERFLOW;
    }
    char *tmpl = malloc(plen + 12U);
    if (tmpl == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    memcpy(tmpl, path, plen);
    memcpy(tmpl + plen, ".tmp.XXXXXX", 12U);

    int fd = mkstemp(tmpl);
    if (fd < 0) {
        free(tmpl);
        return USH_ERR_IO;
    }

    st = USH_OK;
    if (len > 0U) {
        st = write_all_fd(fd, (const unsigned char *)data, len);
    }
    if (st == USH_OK && fsync(fd) != 0) {
        st = USH_ERR_IO;
    }
    if (close(fd) != 0 && st == USH_OK) {
        st = USH_ERR_IO;
    }
    if (st == USH_OK && rename(tmpl, path) != 0) {
        st = USH_ERR_IO;
    }
    if (st != USH_OK) {
        (void)unlink(tmpl);
    }
    free(tmpl);
    return st;
}

ush_status ush_file_read_all(const char *path, size_t max_bytes, unsigned char **out_data, size_t *out_len) {
    if (path == NULL || path[0] == '\0' || out_data == NULL || out_len == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    FILE *fp = fopen(path, "rb");
    if (fp == NULL) {
        return USH_ERR_IO;
    }

    unsigned char *buf = NULL;
    size_t len = 0U;
    size_t cap = 0U;
    unsigned char chunk[4096];

    for (;;) {
        size_t rd = fread(chunk, 1U, sizeof chunk, fp);
        if (rd > 0U) {
            if (max_bytes > 0U && (rd > max_bytes || len > max_bytes - rd)) {
                free(buf);
                (void)fclose(fp);
                return USH_ERR_CAPACITY;
            }
            if (len > SIZE_MAX - rd - 1U) {
                free(buf);
                (void)fclose(fp);
                return USH_ERR_OVERFLOW;
            }
            if (len + rd + 1U > cap) {
                size_t ncap = (cap == 0U) ? 4096U : cap;
                while (ncap < len + rd + 1U) {
                    if (ncap > SIZE_MAX / 2U) {
                        ncap = len + rd + 1U;
                        break;
                    }
                    ncap *= 2U;
                }
                unsigned char *grown = realloc(buf, ncap);
                if (grown == NULL) {
                    free(buf);
                    (void)fclose(fp);
                    return USH_ERR_NO_MEMORY;
                }
                buf = grown;
                cap = ncap;
            }
            memcpy(buf + len, chunk, rd);
            len += rd;
        }
        if (rd < sizeof chunk) {
            break;
        }
    }
    bool io_err = ferror(fp) != 0;
    (void)fclose(fp);
    if (io_err) {
        free(buf);
        return USH_ERR_IO;
    }
    if (buf == NULL) {
        buf = malloc(1U);
        if (buf == NULL) {
            return USH_ERR_NO_MEMORY;
        }
    }
    buf[len] = '\0';
    *out_data = buf;
    *out_len = len;
    return USH_OK;
}

static bool parse_state_headers(const char *buf, size_t len, char **out_base_path, char out_sha[65],
                                size_t *out_body_start) {
    char *stored_path = NULL;
    out_sha[0] = '\0';
    size_t pos = 0U;
    size_t body_start = 0U;

    while (pos < len) {
        size_t ls = pos;
        while (pos < len && buf[pos] != '\n') {
            pos++;
        }
        size_t le = pos;
        if (pos < len && buf[pos] == '\n') {
            pos++;
        }
        if (le > ls && buf[le - 1U] == '\r') {
            le--;
        }
        if (le == ls || buf[ls] == '#') {
            body_start = pos;
            continue;
        }
        if (buf[ls] == '@') {
            size_t llen = le - ls;
            if (llen > 11U && strncmp(buf + ls, "@base_path ", 11U) == 0) {
                free(stored_path);
                size_t vlen = llen - 11U;
                stored_path = malloc(vlen + 1U);
                if (stored_path == NULL) {
                    return false;
                }
                memcpy(stored_path, buf + ls + 11U, vlen);
                stored_path[vlen] = '\0';
            } else if (llen > 13U && strncmp(buf + ls, "@base_sha256 ", 13U) == 0) {
                size_t vlen = llen - 13U;
                if (vlen > 64U) {
                    vlen = 64U;
                }
                memcpy(out_sha, buf + ls + 13U, vlen);
                out_sha[vlen] = '\0';
            }
            body_start = pos;
            continue;
        }
        body_start = ls;
        break;
    }

    *out_base_path = stored_path;
    *out_body_start = body_start;
    return true;
}

ush_status ush_state_file_load(const char *base_path, ush_byte_view fallback_base, const char *state_path,
                               ush_state_snapshot *out) {
    if (out == NULL || (fallback_base.data == NULL && fallback_base.len > 0U)) {
        return USH_ERR_INVALID_ARG;
    }
    ush_state_snapshot snap = {0};
    snap.kind = USH_STATE_BASE_ONLY;

    bool hashed = false;
    if (base_path != NULL && base_path[0] != '\0' && access(base_path, R_OK) == 0) {
        if (ush_sha256_file_hex(base_path, snap.base_sha256) == USH_OK) {
            hashed = true;
        }
    }
    if (!hashed) {
        ush_sha256_hex(fallback_base.data, fallback_base.len, snap.base_sha256);
    }

    if (state_path != NULL && state_path[0] != '\0' && access(state_path, R_OK) == 0) {
        unsigned char *raw = NULL;
        size_t raw_len = 0U;
        ush_status st = ush_file_read_all(state_path, 4U * 1024U * 1024U, &raw, &raw_len);
        if (st == USH_OK) {
            char *stored_path = NULL;
            char stored_sha[65] = "";
            size_t body_start = 0U;
            if (!parse_state_headers((const char *)raw, raw_len, &stored_path, stored_sha, &body_start)) {
                free(raw);
                return USH_ERR_NO_MEMORY;
            }
            bool sha_matches = (stored_sha[0] != '\0' && strcmp(stored_sha, snap.base_sha256) == 0);
            bool path_matches = (stored_path == NULL || stored_path[0] == '\0' || base_path == NULL ||
                                 strcmp(stored_path, base_path) == 0);
            if (sha_matches && path_matches) {
                size_t dlen = raw_len > body_start ? (raw_len - body_start) : 0U;
                char *delta = malloc(dlen + 1U);
                if (delta == NULL) {
                    free(stored_path);
                    free(raw);
                    return USH_ERR_NO_MEMORY;
                }
                if (dlen > 0U) {
                    memcpy(delta, raw + body_start, dlen);
                }
                delta[dlen] = '\0';
                snap.kind = USH_STATE_DELTA_APPLIED;
                snap.delta_data = delta;
                snap.delta_len = dlen;
            } else if (stored_sha[0] != '\0' && !sha_matches) {
                snap.kind = USH_STATE_BASE_HASH_CHANGED;
            }
            free(stored_path);
            free(raw);
        }
    }

    *out = snap;
    return USH_OK;
}

ush_status ush_state_file_save_delta(const char *state_path, const char *base_path, const char base_sha256[65],
                                     const void *delta_data, size_t delta_len) {
    if (state_path == NULL || state_path[0] == '\0' || base_sha256 == NULL || base_sha256[0] == '\0' ||
        (delta_data == NULL && delta_len > 0U)) {
        return USH_ERR_INVALID_ARG;
    }
    const char *bp = base_path != NULL ? base_path : "";
    int hdr_len =
        snprintf(NULL, 0U, "# umber-shell runtime state delta\n@base_path %s\n@base_sha256 %s\n", bp, base_sha256);
    if (hdr_len < 0) {
        return USH_ERR_OVERFLOW;
    }
    size_t hlen = (size_t)hdr_len;
    if (hlen > SIZE_MAX - delta_len - 1U) {
        return USH_ERR_OVERFLOW;
    }
    char *buf = malloc(hlen + delta_len + 1U);
    if (buf == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    (void)snprintf(buf, hlen + 1U, "# umber-shell runtime state delta\n@base_path %s\n@base_sha256 %s\n", bp,
                   base_sha256);
    if (delta_len > 0U) {
        memcpy(buf + hlen, delta_data, delta_len);
    }
    ush_status st = ush_file_write_atomic(state_path, buf, hlen + delta_len);
    free(buf);
    return st;
}

ush_status ush_state_file_save_base(const char *base_path, const char *state_path, const void *base_data,
                                    size_t base_len, char out_new_sha256[65]) {
    if (base_path == NULL || base_path[0] == '\0' || (base_data == NULL && base_len > 0U)) {
        return USH_ERR_INVALID_ARG;
    }
    ush_status st = ush_file_write_atomic(base_path, base_data, base_len);
    if (st != USH_OK) {
        return st;
    }
    char sha[65];
    ush_sha256_hex((const unsigned char *)base_data, base_len, sha);
    if (state_path != NULL && state_path[0] != '\0') {
        (void)ush_state_file_save_delta(state_path, base_path, sha, "", 0U);
    }
    if (out_new_sha256 != NULL) {
        memcpy(out_new_sha256, sha, 65U);
    }
    return USH_OK;
}

ush_status ush_state_file_reset(const char *state_path) {
    if (state_path == NULL || state_path[0] == '\0') {
        return USH_ERR_INVALID_ARG;
    }
    if (unlink(state_path) != 0 && errno != ENOENT) {
        return USH_ERR_IO;
    }
    return USH_OK;
}

void ush_state_snapshot_deinit(ush_state_snapshot *snap) {
    if (snap == NULL) {
        return;
    }
    free(snap->delta_data);
    *snap = (ush_state_snapshot){0};
}
