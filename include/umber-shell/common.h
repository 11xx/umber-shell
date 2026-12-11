#ifndef UMBER_SHELL_COMMON_H
#define UMBER_SHELL_COMMON_H

/*
 * umber-shell shared C11/C++26 vocabulary header.
 *
 * Standing defaults across all umber-shell headers:
 * - Ownership: opaque handles (`ush_*_open` / `ush_*_close`) own their heap
 *   storage and release it on close; closing NULL is a safe no-op. Caller-owned
 *   plain structs (`ush_*_init` / `ush_*_deinit`) store no hidden global state.
 * - Borrows: pointer inputs (UTF-8 slices, byte buffers, option arrays, ops
 *   tables) are borrowed only for the duration of the call unless explicitly
 *   documented otherwise.
 * - Nullability & out-parameters: pointer arguments must be non-null unless
 *   explicitly marked nullable. Out-parameters remain unchanged on failure.
 * - Threading: contexts are not internally synchronized unless explicitly
 *   documented (such as background workers in `ush_portal` and `ush_cover_cache`).
 * - Units: geometry coordinates and sizes are IEEE-754 32-bit floats in
 *   caller-defined layout pixels; timestamps are milliseconds unless suffixed
 *   `_sec`.
 * - Text & bytes: UTF-8 slices use `const char *` plus byte length; empty views
 *   may carry `{NULL, 0}`. Colors use straight RGBA (red in bits 0..7, alpha in
 *   bits 24..31), matching `umber`.
 */

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define USH_VERSION "0.1.0"
#define USH_VERSION_MAJOR 0
#define USH_VERSION_MINOR 1
#define USH_VERSION_PATCH 0

typedef enum ush_status {
    USH_OK = 0,
    USH_ERR_INVALID_ARG,
    USH_ERR_NO_MEMORY,
    USH_ERR_OVERFLOW,
    USH_ERR_CAPACITY,
    USH_ERR_IO,
    USH_ERR_SYNTAX,
    USH_ERR_UNAVAILABLE,
    USH_ERR_DENIED,
    USH_ERR_TIMEOUT,
    USH_ERR_BUSY,
} ush_status;

enum {
    USH_STATUS_COUNT = USH_ERR_BUSY + 1,
};

typedef struct ush_rect {
    float x;
    float y;
    float width;
    float height;
} ush_rect;

static_assert(sizeof(ush_rect) == 16, "ush_rect must remain 16 bytes");

typedef struct ush_text_view {
    const char *data;
    size_t len;
} ush_text_view;

typedef struct ush_byte_view {
    const unsigned char *data;
    size_t len;
} ush_byte_view;

static inline const char *ush_status_name(ush_status s) {
    switch (s) {
    case USH_OK:
        return "ok";
    case USH_ERR_INVALID_ARG:
        return "invalid_arg";
    case USH_ERR_NO_MEMORY:
        return "no_memory";
    case USH_ERR_OVERFLOW:
        return "overflow";
    case USH_ERR_CAPACITY:
        return "capacity";
    case USH_ERR_IO:
        return "io";
    case USH_ERR_SYNTAX:
        return "syntax";
    case USH_ERR_UNAVAILABLE:
        return "unavailable";
    case USH_ERR_DENIED:
        return "denied";
    case USH_ERR_TIMEOUT:
        return "timeout";
    case USH_ERR_BUSY:
        return "busy";
    }
    return "unknown";
}

static inline ush_rect ush_rect_make(float x, float y, float width, float height) {
    ush_rect r;
    r.x = x;
    r.y = y;
    r.width = width;
    r.height = height;
    return r;
}

static inline bool ush_rect_contains(ush_rect rect, float px, float py) {
    return px >= rect.x && px < (rect.x + rect.width) && py >= rect.y && py < (rect.y + rect.height);
}

static inline ush_text_view ush_text_view_make(const char *data, size_t len) {
    ush_text_view v;
    v.data = data;
    v.len = len;
    return v;
}

static inline ush_byte_view ush_byte_view_make(const unsigned char *data, size_t len) {
    ush_byte_view v;
    v.data = data;
    v.len = len;
    return v;
}

static inline uint32_t ush_rgba_pack(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    return (uint32_t)r | ((uint32_t)g << 8U) | ((uint32_t)b << 16U) | ((uint32_t)a << 24U);
}

#ifdef __cplusplus
}
#endif

#endif
