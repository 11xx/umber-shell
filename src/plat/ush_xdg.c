#define _POSIX_C_SOURCE 200809L

#include "ush_plat_internal.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct path_seg {
    const char *ptr;
    size_t len;
} path_seg;

static bool trim_bounds(const char *s, const char **out_start, size_t *out_len) {
    if (s == NULL) {
        return false;
    }
    while (*s != '\0' && isspace((unsigned char)*s)) {
        s++;
    }
    size_t len = strlen(s);
    while (len > 0U && isspace((unsigned char)s[len - 1U])) {
        len--;
    }
    if (len == 0U) {
        return false;
    }
    *out_start = s;
    *out_len = len;
    return true;
}

static char *expand_raw_path(const char *start, size_t len) {
    if (start[0] == '~' && (len == 1U || start[1] == '/')) {
        const char *home = getenv("HOME");
        if (home != NULL && home[0] != '\0') {
            size_t hlen = strlen(home);
            size_t rest = len - 1U;
            if (hlen > SIZE_MAX - rest - 1U) {
                return NULL;
            }
            char *buf = malloc(hlen + rest + 1U);
            if (buf == NULL) {
                return NULL;
            }
            memcpy(buf, home, hlen);
            if (rest > 0U) {
                memcpy(buf + hlen, start + 1U, rest);
            }
            buf[hlen + rest] = '\0';
            return buf;
        }
    }
    if (start[0] != '/') {
        size_t cwd_cap = 256U;
        char *cwd = NULL;
        for (;;) {
            char *grown = realloc(cwd, cwd_cap);
            if (grown == NULL) {
                free(cwd);
                return NULL;
            }
            cwd = grown;
            if (getcwd(cwd, cwd_cap) != NULL) {
                break;
            }
            if (errno != ERANGE || cwd_cap > SIZE_MAX / 2U) {
                free(cwd);
                return NULL;
            }
            cwd_cap *= 2U;
        }
        size_t clen = strlen(cwd);
        if (clen > SIZE_MAX - len - 2U) {
            free(cwd);
            return NULL;
        }
        char *buf = malloc(clen + 1U + len + 1U);
        if (buf == NULL) {
            free(cwd);
            return NULL;
        }
        memcpy(buf, cwd, clen);
        buf[clen] = '/';
        memcpy(buf + clen + 1U, start, len);
        buf[clen + 1U + len] = '\0';
        free(cwd);
        return buf;
    }
    char *buf = malloc(len + 1U);
    if (buf == NULL) {
        return NULL;
    }
    memcpy(buf, start, len);
    buf[len] = '\0';
    return buf;
}

static ush_status normalize_abs_path(const char *raw, char **out_path) {
    const char *start = NULL;
    size_t len = 0U;
    if (!trim_bounds(raw, &start, &len)) {
        return USH_ERR_INVALID_ARG;
    }
    char *expanded = expand_raw_path(start, len);
    if (expanded == NULL) {
        return USH_ERR_NO_MEMORY;
    }

    path_seg *segs = NULL;
    size_t seg_count = 0U;
    size_t seg_cap = 0U;
    const char *p = expanded;
    while (*p != '\0') {
        while (*p == '/') {
            p++;
        }
        if (*p == '\0') {
            break;
        }
        const char *s = p;
        while (*p != '\0' && *p != '/') {
            p++;
        }
        size_t slen = (size_t)(p - s);
        if (slen == 1U && s[0] == '.') {
            continue;
        }
        if (slen == 2U && s[0] == '.' && s[1] == '.') {
            if (seg_count > 0U) {
                seg_count--;
            }
            continue;
        }
        if (seg_count >= seg_cap) {
            size_t ncap = (seg_cap == 0U) ? 16U : seg_cap * 2U;
            if (ncap > SIZE_MAX / sizeof *segs) {
                free(segs);
                free(expanded);
                return USH_ERR_OVERFLOW;
            }
            path_seg *grown = realloc(segs, ncap * sizeof *grown);
            if (grown == NULL) {
                free(segs);
                free(expanded);
                return USH_ERR_NO_MEMORY;
            }
            segs = grown;
            seg_cap = ncap;
        }
        segs[seg_count++] = (path_seg){.ptr = s, .len = slen};
    }

    size_t total = (seg_count == 0U) ? 1U : 0U;
    for (size_t i = 0U; i < seg_count; i++) {
        if (total > SIZE_MAX - segs[i].len - 2U) {
            free(segs);
            free(expanded);
            return USH_ERR_OVERFLOW;
        }
        total += 1U + segs[i].len;
    }
    char *res = malloc(total + 1U);
    if (res == NULL) {
        free(segs);
        free(expanded);
        return USH_ERR_NO_MEMORY;
    }
    if (seg_count == 0U) {
        res[0] = '/';
        res[1] = '\0';
    } else {
        size_t pos = 0U;
        for (size_t i = 0U; i < seg_count; i++) {
            res[pos++] = '/';
            memcpy(res + pos, segs[i].ptr, segs[i].len);
            pos += segs[i].len;
        }
        res[pos] = '\0';
    }

    free(segs);
    free(expanded);
    *out_path = res;
    return USH_OK;
}

ush_status ush_xdg_join_path(const char *base, const char *sub, char **out_path) {
    if (base == NULL || base[0] == '\0' || sub == NULL || out_path == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    size_t blen = strlen(base);
    while (blen > 1U && base[blen - 1U] == '/') {
        blen--;
    }
    while (*sub == '/') {
        sub++;
    }
    size_t slen = strlen(sub);
    if (slen == 0U) {
        char *copy = malloc(blen + 1U);
        if (copy == NULL) {
            return USH_ERR_NO_MEMORY;
        }
        memcpy(copy, base, blen);
        copy[blen] = '\0';
        *out_path = copy;
        return USH_OK;
    }
    bool need_sep = !(blen == 1U && base[0] == '/');
    size_t extra = need_sep ? 2U : 1U;
    if (blen > SIZE_MAX - slen - extra) {
        return USH_ERR_OVERFLOW;
    }
    char *buf = malloc(blen + slen + extra);
    if (buf == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    memcpy(buf, base, blen);
    size_t pos = blen;
    if (need_sep) {
        buf[pos++] = '/';
    }
    memcpy(buf + pos, sub, slen);
    buf[pos + slen] = '\0';
    *out_path = buf;
    return USH_OK;
}

static ush_status resolve_category(const char *override_val, const char *combined_root, const char *root_sub,
                                   const char *xdg_env, const char *home_suffix, const char *app_name,
                                   char **out_path) {
    if (override_val != NULL && override_val[0] != '\0') {
        return normalize_abs_path(override_val, out_path);
    }
    if (combined_root != NULL && combined_root[0] != '\0') {
        char *norm_root = NULL;
        ush_status st = normalize_abs_path(combined_root, &norm_root);
        if (st != USH_OK) {
            return st;
        }
        st = ush_xdg_join_path(norm_root, root_sub, out_path);
        free(norm_root);
        return st;
    }
    const char *env = getenv(xdg_env);
    char *base = NULL;
    if (env != NULL && env[0] != '\0') {
        ush_status st = normalize_abs_path(env, &base);
        if (st != USH_OK) {
            return st;
        }
    } else if (home_suffix != NULL) {
        const char *home = getenv("HOME");
        if (home == NULL || home[0] == '\0') {
            return USH_ERR_UNAVAILABLE;
        }
        char *joined = NULL;
        ush_status st = ush_xdg_join_path(home, home_suffix, &joined);
        if (st != USH_OK) {
            return st;
        }
        st = normalize_abs_path(joined, &base);
        free(joined);
        if (st != USH_OK) {
            return st;
        }
    } else {
        base = ush_plat_strdup("/tmp");
        if (base == NULL) {
            return USH_ERR_NO_MEMORY;
        }
    }
    ush_status st = ush_xdg_join_path(base, app_name, out_path);
    free(base);
    return st;
}

ush_status ush_xdg_resolve(const char *app_name, const ush_xdg_overrides *overrides, ush_xdg_dirs *out) {
    if (app_name == NULL || app_name[0] == '\0' || out == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    ush_xdg_dirs dirs = {0};
    const char *root = overrides != NULL ? overrides->combined_root : NULL;

    ush_status st = resolve_category(overrides != NULL ? overrides->config_dir : NULL, root, "config",
                                     "XDG_CONFIG_HOME", ".config", app_name, &dirs.config_dir);
    if (st == USH_OK) {
        st = resolve_category(overrides != NULL ? overrides->data_dir : NULL, root, "data", "XDG_DATA_HOME",
                              ".local/share", app_name, &dirs.data_dir);
    }
    if (st == USH_OK) {
        st = resolve_category(overrides != NULL ? overrides->state_dir : NULL, root, "state", "XDG_STATE_HOME",
                              ".local/state", app_name, &dirs.state_dir);
    }
    if (st == USH_OK) {
        st = resolve_category(overrides != NULL ? overrides->cache_dir : NULL, root, "cache", "XDG_CACHE_HOME",
                              ".cache", app_name, &dirs.cache_dir);
    }
    if (st == USH_OK) {
        st = resolve_category(overrides != NULL ? overrides->runtime_dir : NULL, root, "runtime", "XDG_RUNTIME_DIR",
                              NULL, app_name, &dirs.runtime_dir);
    }
    if (st != USH_OK) {
        ush_xdg_dirs_deinit(&dirs);
        return st;
    }

    *out = dirs;
    return USH_OK;
}

void ush_xdg_dirs_deinit(ush_xdg_dirs *dirs) {
    if (dirs == NULL) {
        return;
    }
    free(dirs->config_dir);
    free(dirs->data_dir);
    free(dirs->state_dir);
    free(dirs->cache_dir);
    free(dirs->runtime_dir);
    *dirs = (ush_xdg_dirs){0};
}

ush_status ush_xdg_mkdir_p(const char *path, uint32_t mode) {
    if (path == NULL || path[0] == '\0') {
        return USH_ERR_INVALID_ARG;
    }
    char *tmp = ush_plat_strdup(path);
    if (tmp == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    size_t len = strlen(tmp);
    while (len > 1U && tmp[len - 1U] == '/') {
        tmp[--len] = '\0';
    }
    for (size_t i = 1U; i < len; i++) {
        if (tmp[i] == '/') {
            tmp[i] = '\0';
            if (mkdir(tmp, (mode_t)mode) != 0 && errno != EEXIST) {
                free(tmp);
                return USH_ERR_IO;
            }
            tmp[i] = '/';
        }
    }
    if (mkdir(tmp, (mode_t)mode) != 0 && errno != EEXIST) {
        free(tmp);
        return USH_ERR_IO;
    }
    free(tmp);
    return USH_OK;
}

char *ush_plat_session_bus_address(const char *override_addr) {
    if (override_addr != NULL && override_addr[0] != '\0') {
        return ush_plat_strdup(override_addr);
    }
    const char *address = getenv("DBUS_SESSION_BUS_ADDRESS");
    if (address != NULL && address[0] != '\0') {
        return ush_plat_strdup(address);
    }
    const char *runtime = getenv("XDG_RUNTIME_DIR");
    if (runtime == NULL || runtime[0] != '/') {
        return NULL;
    }
    size_t length = strlen(runtime);
    if (length > (SIZE_MAX - 24U) / 3U) {
        return NULL;
    }
    char *path = malloc(length + 5U);
    if (path == NULL) {
        return NULL;
    }
    memcpy(path, runtime, length);
    memcpy(path + length, "/bus", 5U);
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISSOCK(st.st_mode)) {
        free(path);
        return NULL;
    }
    length += 4U;
    char *resolved = malloc(10U + length * 3U + 1U);
    if (resolved != NULL) {
        memcpy(resolved, "unix:path=", 10U);
        size_t at = 10U;
        static const char hex[] = "0123456789abcdef";
        for (size_t i = 0U; i < length; i++) {
            unsigned char c = (unsigned char)path[i];
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '/' || c == '-' ||
                c == '_' || c == '.') {
                resolved[at++] = (char)c;
            } else {
                resolved[at++] = '%';
                resolved[at++] = hex[c >> 4U];
                resolved[at++] = hex[c & 15U];
            }
        }
        resolved[at] = '\0';
    }
    free(path);
    return resolved;
}
