#include "ush_controls_internal.h"

#include <string.h>

static void secure_zero_impl(void *ptr, size_t len) {
    volatile unsigned char *p = ptr;
    for (size_t i = 0U; i < len; i++) {
        p[i] = 0U;
    }
}

void ush_secure_zero(void *ptr, size_t len) {
    if (ptr == NULL || len == 0U) {
        return;
    }
    void (*volatile wipe)(void *, size_t) = secure_zero_impl;
    wipe(ptr, len);
}

static bool utf8_decode_next(const char *s, size_t len, size_t offset, uint32_t *out_cp, size_t *out_next) {
    if (s == NULL || offset >= len) {
        return false;
    }
    const unsigned char *u = (const unsigned char *)s;
    unsigned char b0 = u[offset];

    if (b0 < 0x80U) {
        *out_cp = (uint32_t)b0;
        *out_next = offset + 1U;
        return true;
    }
    if ((b0 & 0xE0U) == 0xC0U) {
        if (offset + 2U > len || (u[offset + 1U] & 0xC0U) != 0x80U) {
            return false;
        }
        uint32_t cp = ((uint32_t)(b0 & 0x1FU) << 6U) | (uint32_t)(u[offset + 1U] & 0x3FU);
        if (cp < 0x80U) {
            return false;
        }
        *out_cp = cp;
        *out_next = offset + 2U;
        return true;
    }
    if ((b0 & 0xF0U) == 0xE0U) {
        if (offset + 3U > len || (u[offset + 1U] & 0xC0U) != 0x80U || (u[offset + 2U] & 0xC0U) != 0x80U) {
            return false;
        }
        uint32_t cp = ((uint32_t)(b0 & 0x0FU) << 12U) | ((uint32_t)(u[offset + 1U] & 0x3FU) << 6U) |
                      (uint32_t)(u[offset + 2U] & 0x3FU);
        if (cp < 0x800U || (cp >= 0xD800U && cp <= 0xDFFFU)) {
            return false;
        }
        *out_cp = cp;
        *out_next = offset + 3U;
        return true;
    }
    if ((b0 & 0xF8U) == 0xF0U) {
        if (offset + 4U > len || (u[offset + 1U] & 0xC0U) != 0x80U || (u[offset + 2U] & 0xC0U) != 0x80U ||
            (u[offset + 3U] & 0xC0U) != 0x80U) {
            return false;
        }
        uint32_t cp = ((uint32_t)(b0 & 0x07U) << 18U) | ((uint32_t)(u[offset + 1U] & 0x3FU) << 12U) |
                      ((uint32_t)(u[offset + 2U] & 0x3FU) << 6U) | (uint32_t)(u[offset + 3U] & 0x3FU);
        if (cp < 0x10000U || cp > 0x10FFFFU) {
            return false;
        }
        *out_cp = cp;
        *out_next = offset + 4U;
        return true;
    }
    return false;
}

ush_status ush_controls_validate_utf8_single_line(const char *s, size_t len) {
    if (len == 0U) {
        return USH_OK;
    }
    if (s == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    size_t pos = 0U;
    while (pos < len) {
        uint32_t cp = 0U;
        size_t next = 0U;
        if (!utf8_decode_next(s, len, pos, &cp, &next)) {
            return USH_ERR_SYNTAX;
        }
        if (cp < 0x20U || cp == 0x7FU) {
            return USH_ERR_INVALID_ARG;
        }
        pos = next;
    }
    return USH_OK;
}

uint32_t ush_controls_count_graphemes(const char *s, size_t len) {
    if (s == NULL || len == 0U) {
        return 0U;
    }
    uint32_t count = 0U;
    size_t pos = 0U;
    while (pos < len) {
        size_t next = umber_grapheme_next(s, len, pos);
        if (next <= pos) {
            break;
        }
        pos = next;
        count++;
    }
    return count;
}

uint32_t ush_controls_grapheme_index_at(const char *s, size_t len, size_t byte_offset) {
    if (s == NULL || len == 0U || byte_offset == 0U) {
        return 0U;
    }
    size_t target = byte_offset > len ? len : byte_offset;
    uint32_t idx = 0U;
    size_t pos = 0U;
    while (pos < target) {
        size_t next = umber_grapheme_next(s, len, pos);
        if (next <= pos) {
            break;
        }
        pos = next;
        idx++;
    }
    return idx;
}

static void password_selection_bytes(const ush_password *pw, size_t *out_start, size_t *out_end) {
    if (pw->anchor_byte <= pw->caret_byte) {
        *out_start = pw->anchor_byte;
        *out_end = pw->caret_byte;
    } else {
        *out_start = pw->caret_byte;
        *out_end = pw->anchor_byte;
    }
}

static bool password_delete_range(ush_password *pw, size_t start, size_t end) {
    if (end <= start || end > pw->byte_len) {
        return false;
    }
    size_t old_len = pw->byte_len;
    size_t removed = end - start;
    size_t tail = old_len - end;
    if (tail > 0U) {
        memmove(pw->backing_buf + start, pw->backing_buf + end, tail);
    }
    size_t new_len = old_len - removed;
    ush_secure_zero(pw->backing_buf + new_len, removed);
    pw->byte_len = new_len;
    pw->caret_byte = start;
    pw->anchor_byte = start;
    return true;
}

ush_password_input_hints ush_password_input_hints_default(void) {
    return (ush_password_input_hints){
        .sdl_type_prop = "SDL.textinput.type",
        .sdl_type_value = 4,
        .sdl_autocorrect_prop = "SDL.textinput.autocorrect",
        .sdl_autocorrect_value = false,
        .sdl_capitalization_prop = "SDL.textinput.capitalization",
        .sdl_capitalization_value = 0,
        .sdl_multiline_prop = "SDL.textinput.multiline",
        .sdl_multiline_value = false,
        .wayland_content_hint = USH_WL_CONTENT_HINT_HIDDEN_TEXT | USH_WL_CONTENT_HINT_SENSITIVE_DATA,
        .wayland_content_purpose = USH_WL_CONTENT_PURPOSE_PASSWORD,
    };
}

ush_status ush_password_init(ush_password *pw, char *backing_buf, size_t backing_cap) {
    if (pw == NULL || backing_buf == NULL || backing_cap == 0U) {
        return USH_ERR_INVALID_ARG;
    }
    ush_secure_zero(backing_buf, backing_cap);
    *pw = (ush_password){
        .backing_buf = backing_buf,
        .backing_cap = backing_cap,
        .byte_len = 0U,
        .caret_byte = 0U,
        .anchor_byte = 0U,
        .focused = false,
        .reveal = false,
    };
    return USH_OK;
}

void ush_password_clear(ush_password *pw) {
    if (pw == NULL) {
        return;
    }
    ush_secure_zero(pw->backing_buf, pw->backing_cap);
    pw->byte_len = 0U;
    pw->caret_byte = 0U;
    pw->anchor_byte = 0U;
}

void ush_password_deinit(ush_password *pw) {
    if (pw == NULL) {
        return;
    }
    ush_secure_zero(pw->backing_buf, pw->backing_cap);
    ush_secure_zero(pw, sizeof *pw);
}

void ush_password_set_focused(ush_password *pw, bool focused) {
    if (pw != NULL) {
        pw->focused = focused;
    }
}

void ush_password_set_reveal(ush_password *pw, bool reveal) {
    if (pw != NULL) {
        pw->reveal = reveal;
    }
}

ush_status ush_password_insert_utf8(ush_password *pw, const char *utf8, size_t len) {
    if (pw == NULL || pw->backing_buf == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    ush_status valid = ush_controls_validate_utf8_single_line(utf8, len);
    if (valid != USH_OK) {
        return valid;
    }
    size_t sel_start = 0U;
    size_t sel_end = 0U;
    password_selection_bytes(pw, &sel_start, &sel_end);
    size_t kept = pw->byte_len - (sel_end - sel_start);
    if (len > pw->backing_cap || kept > pw->backing_cap - len) {
        return USH_ERR_CAPACITY;
    }

    size_t old_len = pw->byte_len;
    size_t tail = old_len - sel_end;
    size_t new_len = kept + len;
    if (tail > 0U && sel_start + len != sel_end) {
        memmove(pw->backing_buf + sel_start + len, pw->backing_buf + sel_end, tail);
    }
    if (len > 0U) {
        memcpy(pw->backing_buf + sel_start, utf8, len);
    }
    if (new_len < old_len) {
        ush_secure_zero(pw->backing_buf + new_len, old_len - new_len);
    }
    pw->byte_len = new_len;
    pw->caret_byte = sel_start + len;
    pw->anchor_byte = pw->caret_byte;
    return USH_OK;
}

ush_status ush_password_backspace(ush_password *pw) {
    if (pw == NULL || pw->backing_buf == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    size_t sel_start = 0U;
    size_t sel_end = 0U;
    password_selection_bytes(pw, &sel_start, &sel_end);
    if (sel_end > sel_start) {
        (void)password_delete_range(pw, sel_start, sel_end);
        return USH_OK;
    }
    if (pw->caret_byte == 0U) {
        return USH_OK;
    }
    size_t prev = umber_grapheme_prev(pw->backing_buf, pw->byte_len, pw->caret_byte);
    (void)password_delete_range(pw, prev, pw->caret_byte);
    return USH_OK;
}

ush_status ush_password_delete(ush_password *pw) {
    if (pw == NULL || pw->backing_buf == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    size_t sel_start = 0U;
    size_t sel_end = 0U;
    password_selection_bytes(pw, &sel_start, &sel_end);
    if (sel_end > sel_start) {
        (void)password_delete_range(pw, sel_start, sel_end);
        return USH_OK;
    }
    if (pw->caret_byte >= pw->byte_len) {
        return USH_OK;
    }
    size_t next = umber_grapheme_next(pw->backing_buf, pw->byte_len, pw->caret_byte);
    (void)password_delete_range(pw, pw->caret_byte, next);
    return USH_OK;
}

ush_status ush_password_move_left(ush_password *pw, bool extend_selection) {
    if (pw == NULL || pw->backing_buf == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    size_t sel_start = 0U;
    size_t sel_end = 0U;
    password_selection_bytes(pw, &sel_start, &sel_end);
    if (!extend_selection && sel_end > sel_start) {
        pw->caret_byte = sel_start;
        pw->anchor_byte = sel_start;
        return USH_OK;
    }
    if (pw->caret_byte > 0U) {
        pw->caret_byte = umber_grapheme_prev(pw->backing_buf, pw->byte_len, pw->caret_byte);
    }
    if (!extend_selection) {
        pw->anchor_byte = pw->caret_byte;
    }
    return USH_OK;
}

ush_status ush_password_move_right(ush_password *pw, bool extend_selection) {
    if (pw == NULL || pw->backing_buf == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    size_t sel_start = 0U;
    size_t sel_end = 0U;
    password_selection_bytes(pw, &sel_start, &sel_end);
    if (!extend_selection && sel_end > sel_start) {
        pw->caret_byte = sel_end;
        pw->anchor_byte = sel_end;
        return USH_OK;
    }
    if (pw->caret_byte < pw->byte_len) {
        pw->caret_byte = umber_grapheme_next(pw->backing_buf, pw->byte_len, pw->caret_byte);
    }
    if (!extend_selection) {
        pw->anchor_byte = pw->caret_byte;
    }
    return USH_OK;
}

ush_status ush_password_move_home(ush_password *pw, bool extend_selection) {
    if (pw == NULL || pw->backing_buf == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    pw->caret_byte = 0U;
    if (!extend_selection) {
        pw->anchor_byte = 0U;
    }
    return USH_OK;
}

ush_status ush_password_move_end(ush_password *pw, bool extend_selection) {
    if (pw == NULL || pw->backing_buf == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    pw->caret_byte = pw->byte_len;
    if (!extend_selection) {
        pw->anchor_byte = pw->byte_len;
    }
    return USH_OK;
}

ush_status ush_password_select_all(ush_password *pw) {
    if (pw == NULL || pw->backing_buf == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    pw->anchor_byte = 0U;
    pw->caret_byte = pw->byte_len;
    return USH_OK;
}

ush_status ush_password_copy(const ush_password *pw) {
    if (pw == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    return USH_ERR_DENIED;
}

ush_status ush_password_cut(ush_password *pw) {
    if (pw == NULL || pw->backing_buf == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    size_t sel_start = 0U;
    size_t sel_end = 0U;
    password_selection_bytes(pw, &sel_start, &sel_end);
    if (sel_end > sel_start) {
        (void)password_delete_range(pw, sel_start, sel_end);
    }
    return USH_ERR_DENIED;
}

ush_status ush_password_handle_key(ush_password *pw, ush_key_event event) {
    if (pw == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    bool ctrl = (event.mods & USH_MOD_CTRL) != 0U;
    bool shift = (event.mods & USH_MOD_SHIFT) != 0U;

    if (ctrl) {
        if (event.key == USH_KEY_C) {
            return ush_password_copy(pw);
        }
        if (event.key == USH_KEY_X) {
            return ush_password_cut(pw);
        }
        if (event.key == USH_KEY_A) {
            return ush_password_select_all(pw);
        }
        return USH_OK;
    }

    switch (event.key) {
    case USH_KEY_BACKSPACE:
        return ush_password_backspace(pw);
    case USH_KEY_DELETE:
        return ush_password_delete(pw);
    case USH_KEY_LEFT:
        return ush_password_move_left(pw, shift);
    case USH_KEY_RIGHT:
        return ush_password_move_right(pw, shift);
    case USH_KEY_HOME:
        return ush_password_move_home(pw, shift);
    case USH_KEY_END:
        return ush_password_move_end(pw, shift);
    default:
        return USH_OK;
    }
}

uint32_t ush_password_grapheme_count(const ush_password *pw) {
    if (pw == NULL || pw->backing_buf == NULL) {
        return 0U;
    }
    return ush_controls_count_graphemes(pw->backing_buf, pw->byte_len);
}

ush_status ush_password_format_masked(const ush_password *pw, char *out_buf, size_t cap, size_t *out_len) {
    if (pw == NULL || out_buf == NULL || cap == 0U) {
        return USH_ERR_INVALID_ARG;
    }
    static const char bullet[3] = {'\xE2', '\x80', '\xA2'};
    size_t count = ush_password_grapheme_count(pw);
    if (count > (SIZE_MAX - 1U) / sizeof bullet) {
        return USH_ERR_OVERFLOW;
    }
    size_t needed = count * sizeof bullet;
    if (needed + 1U > cap) {
        return USH_ERR_CAPACITY;
    }
    for (size_t i = 0U; i < count; i++) {
        memcpy(out_buf + i * sizeof bullet, bullet, sizeof bullet);
    }
    out_buf[needed] = '\0';
    if (out_len != NULL) {
        *out_len = needed;
    }
    return USH_OK;
}

ush_status ush_password_snapshot_read(const ush_password *pw, ush_password_snapshot *out_snap) {
    if (pw == NULL || out_snap == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    size_t sel_start_b = 0U;
    size_t sel_end_b = 0U;
    password_selection_bytes(pw, &sel_start_b, &sel_end_b);
    *out_snap = (ush_password_snapshot){
        .is_protected = true,
        .focused = pw->focused,
        .revealed = pw->reveal,
        .masked_length = ush_password_grapheme_count(pw),
        .caret_index = ush_controls_grapheme_index_at(pw->backing_buf, pw->byte_len, pw->caret_byte),
        .sel_start = ush_controls_grapheme_index_at(pw->backing_buf, pw->byte_len, sel_start_b),
        .sel_end = ush_controls_grapheme_index_at(pw->backing_buf, pw->byte_len, sel_end_b),
    };
    return USH_OK;
}
