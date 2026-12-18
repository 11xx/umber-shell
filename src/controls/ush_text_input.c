#include <umber-shell/controls.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

enum {
    USH_EDIT_OTHER = 0,
    USH_EDIT_TYPING = 1,
    USH_EDIT_BACKSPACE = 2,
    USH_EDIT_DELETE = 3,
};

static const uint64_t UNDO_COALESCE_MS = 600ULL;
static const uint64_t MULTICLICK_MS = 450ULL;
static const float MULTICLICK_SLOP_PX = 6.0f;
static const float CARET_RIGHT_MARGIN_PX = 4.0f;

typedef struct undo_entry {
    char *text;
    size_t len;
    size_t caret;
    size_t anchor;
} undo_entry;

struct ush_text_input {
    char *text;
    size_t len;
    size_t cap;
    size_t caret;
    size_t anchor;
    float scroll_x;
    bool focused;
    bool dragging;

    uint64_t last_click_ms;
    float last_click_x;
    int click_count;

    char *preedit;
    size_t preedit_len;
    size_t preedit_cap;
    int32_t preedit_cursor;
    int32_t preedit_sel_len;

    uint64_t caret_reset_ms;
    uint64_t last_edit_ms;
    size_t last_edit_caret;
    uint8_t last_edit_kind;

    undo_entry *undo_stack;
    size_t undo_count;
    size_t undo_cap;
    undo_entry *redo_stack;
    size_t redo_count;
    size_t redo_cap;

    uint64_t text_rev;
    bool advance_valid;
    uint64_t advance_rev;
    bool (*advance_caret_fn)(void *userdata, const char *text, uint32_t length, uint32_t byte_offset,
                             umber_text_caret_rect *out);
    void *advance_userdata;
    bool advance_is_umber;
    ush_text_measure_umber_ctx advance_umber_ctx;
    float cached_total_advance;
};

static bool umber_ops_hit(void *userdata, const char *text, uint32_t length, float x, umber_text_hit_result *out) {
    ush_text_measure_umber_ctx *ctx = userdata;
    if (ctx == NULL || ctx->core == NULL) {
        return false;
    }
    return umber_text_hit(ctx->core, text, length, ctx->size, ctx->weight, ctx->family, x, out);
}

static bool umber_ops_caret(void *userdata, const char *text, uint32_t length, uint32_t byte_offset,
                            umber_text_caret_rect *out) {
    ush_text_measure_umber_ctx *ctx = userdata;
    if (ctx == NULL || ctx->core == NULL) {
        return false;
    }
    return umber_text_caret(ctx->core, text, length, ctx->size, ctx->weight, ctx->family, byte_offset, out);
}

static uint32_t umber_ops_sel_rects(void *userdata, const char *text, uint32_t length, uint32_t start_byte,
                                    uint32_t end_byte, umber_text_sel_rect *out_rects, uint32_t capacity) {
    ush_text_measure_umber_ctx *ctx = userdata;
    if (ctx == NULL || ctx->core == NULL) {
        return 0U;
    }
    return umber_text_selection_rects(ctx->core, text, length, ctx->size, ctx->weight, ctx->family, start_byte,
                                      end_byte, out_rects, capacity);
}

ush_text_measure_ops ush_text_measure_ops_from_umber(ush_text_measure_umber_ctx *ctx) {
    return (ush_text_measure_ops){
        .hit = umber_ops_hit,
        .caret = umber_ops_caret,
        .selection_rects = umber_ops_sel_rects,
        .userdata = ctx,
    };
}

static ush_status reserve_buf(char **buf, size_t *cap, size_t need_bytes) {
    if (need_bytes == SIZE_MAX) {
        return USH_ERR_OVERFLOW;
    }
    size_t req = need_bytes + 1U;
    if (*buf != NULL && req <= *cap) {
        return USH_OK;
    }
    size_t ncap = (*cap == 0U) ? 64U : *cap;
    while (ncap < req) {
        if (ncap > SIZE_MAX / 2U) {
            ncap = req;
            break;
        }
        ncap *= 2U;
    }
    char *nb = realloc(*buf, ncap);
    if (nb == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    *buf = nb;
    *cap = ncap;
    return USH_OK;
}

static void free_undo_stack(undo_entry **stack, size_t *count, size_t *cap) {
    if (*stack != NULL) {
        for (size_t i = 0U; i < *count; i++) {
            free((*stack)[i].text);
        }
        free(*stack);
    }
    *stack = NULL;
    *count = 0U;
    *cap = 0U;
}

static ush_status push_undo_entry(undo_entry **stack, size_t *count, size_t *cap, const char *text, size_t len,
                                  size_t caret, size_t anchor) {
    if (*count >= *cap) {
        size_t ncap = (*cap == 0U) ? 16U : *cap;
        if (*cap > 0U) {
            if (ncap > SIZE_MAX / 2U) {
                return USH_ERR_OVERFLOW;
            }
            ncap *= 2U;
        }
        if (ncap > SIZE_MAX / sizeof **stack) {
            return USH_ERR_OVERFLOW;
        }
        undo_entry *ns = realloc(*stack, ncap * sizeof *ns);
        if (ns == NULL) {
            return USH_ERR_NO_MEMORY;
        }
        *stack = ns;
        *cap = ncap;
    }
    if (len == SIZE_MAX) {
        return USH_ERR_OVERFLOW;
    }
    char *copy = malloc(len + 1U);
    if (copy == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    if (len > 0U && text != NULL) {
        memcpy(copy, text, len);
    }
    copy[len] = '\0';
    (*stack)[*count] = (undo_entry){
        .text = copy,
        .len = len,
        .caret = caret,
        .anchor = anchor,
    };
    (*count)++;
    return USH_OK;
}

static void record_undo_checkpoint(ush_text_input *ti, uint8_t kind, uint64_t now_ms, bool allow_coalesce) {
    bool coalesce = false;
    if (allow_coalesce && kind != USH_EDIT_OTHER && ti->undo_count > 0U && ti->last_edit_kind == kind &&
        ti->caret == ti->anchor && ti->caret == ti->last_edit_caret && now_ms >= ti->last_edit_ms &&
        (now_ms - ti->last_edit_ms) <= UNDO_COALESCE_MS) {
        coalesce = true;
    }
    if (!coalesce) {
        const char *txt = ti->text != NULL ? ti->text : "";
        (void)push_undo_entry(&ti->undo_stack, &ti->undo_count, &ti->undo_cap, txt, ti->len, ti->caret, ti->anchor);
    }
    free_undo_stack(&ti->redo_stack, &ti->redo_count, &ti->redo_cap);
    ti->last_edit_kind = kind;
    ti->last_edit_ms = now_ms;
}

static size_t utf8_cp_index_to_byte(const char *s, size_t len, int32_t cp_idx) {
    if (s == NULL || len == 0U || cp_idx <= 0) {
        return 0U;
    }
    size_t pos = 0U;
    int32_t count = 0;
    while (pos < len && count < cp_idx) {
        unsigned char b = (unsigned char)s[pos];
        size_t adv = 1U;
        if ((b & 0xE0U) == 0xC0U) {
            adv = 2U;
        } else if ((b & 0xF0U) == 0xE0U) {
            adv = 3U;
        } else if ((b & 0xF8U) == 0xF0U) {
            adv = 4U;
        }
        if (adv > len - pos) {
            adv = len - pos;
        }
        pos += adv;
        count++;
    }
    return pos;
}

static bool geom_hit(const ush_text_measure_ops *ops, const char *text, size_t len, float x,
                     umber_text_hit_result *out) {
    *out = (umber_text_hit_result){0};
    if (text == NULL || len == 0U) {
        return true;
    }
    if (ops != NULL && ops->hit != NULL && len <= (size_t)UINT32_MAX) {
        return ops->hit(ops->userdata, text, (uint32_t)len, x, out);
    }
    const float approx_w = 7.5f;
    if (x <= 0.0f) {
        return true;
    }
    size_t pos = 0U;
    float cx = 0.0f;
    while (pos < len) {
        size_t next = umber_grapheme_next(text, len, pos);
        if (next <= pos) {
            break;
        }
        if (x < cx + approx_w * 0.5f) {
            out->byte_offset = (uint32_t)(pos <= (size_t)UINT32_MAX ? pos : (size_t)UINT32_MAX);
            out->caret_x = cx;
            out->trailing = false;
            return true;
        }
        cx += approx_w;
        if (x < cx) {
            out->byte_offset = (uint32_t)(next <= (size_t)UINT32_MAX ? next : (size_t)UINT32_MAX);
            out->caret_x = cx;
            out->trailing = true;
            return true;
        }
        pos = next;
    }
    out->byte_offset = (uint32_t)(len <= (size_t)UINT32_MAX ? len : (size_t)UINT32_MAX);
    out->caret_x = cx;
    out->trailing = true;
    return true;
}

static bool geom_caret(const ush_text_measure_ops *ops, const char *text, size_t len, size_t byte_off,
                       umber_text_caret_rect *out) {
    *out = (umber_text_caret_rect){0};
    if (byte_off > len) {
        byte_off = len;
    }
    if (ops != NULL && ops->caret != NULL && len <= (size_t)UINT32_MAX) {
        return ops->caret(ops->userdata, text != NULL ? text : "", (uint32_t)len, (uint32_t)byte_off, out);
    }
    const float approx_w = 7.5f;
    size_t pos = 0U;
    float cx = 0.0f;
    while (pos < byte_off && pos < len) {
        size_t next = umber_grapheme_next(text, len, pos);
        if (next <= pos) {
            break;
        }
        cx += approx_w;
        pos = next;
    }
    out->x = cx;
    out->y = 0.0f;
    out->height = 16.0f;
    return true;
}

static ush_status sanitize_single_line_alloc(const char *src, size_t src_len, char **out_buf, size_t *out_len) {
    if (src_len == SIZE_MAX) {
        return USH_ERR_OVERFLOW;
    }
    char *dst = malloc(src_len + 1U);
    if (dst == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    size_t w = 0U;
    for (size_t i = 0U; i < src_len; i++) {
        char ch = src[i];
        if (ch == '\0') {
            continue;
        }
        if (ch == '\r') {
            if (i + 1U < src_len && src[i + 1U] == '\n') {
                i++;
            }
            dst[w++] = ' ';
        } else if (ch == '\n' || ch == '\t') {
            dst[w++] = ' ';
        } else {
            dst[w++] = ch;
        }
    }
    dst[w] = '\0';
    *out_buf = dst;
    *out_len = w;
    return USH_OK;
}

static void invalidate_text_cache(ush_text_input *ti) {
    ti->text_rev++;
    ti->advance_valid = false;
}

static bool advance_cache_matches(const ush_text_input *ti, const ush_text_measure_ops *ops) {
    if (!ti->advance_valid || ti->advance_rev != ti->text_rev) {
        return false;
    }
    bool (*caret_fn)(void *, const char *, uint32_t, uint32_t, umber_text_caret_rect *) =
        ops != NULL ? ops->caret : NULL;
    void *ud = ops != NULL ? ops->userdata : NULL;
    if (ti->advance_caret_fn != caret_fn || ti->advance_userdata != ud) {
        return false;
    }
    if (ti->advance_is_umber && ud != NULL) {
        const ush_text_measure_umber_ctx *ctx = ud;
        if (ctx->core != ti->advance_umber_ctx.core || ctx->size != ti->advance_umber_ctx.size ||
            ctx->weight != ti->advance_umber_ctx.weight || ctx->family != ti->advance_umber_ctx.family) {
            return false;
        }
    }
    return true;
}

static void store_advance_cache(ush_text_input *ti, const ush_text_measure_ops *ops, float total_advance) {
    ti->advance_valid = true;
    ti->advance_rev = ti->text_rev;
    ti->advance_caret_fn = ops != NULL ? ops->caret : NULL;
    ti->advance_userdata = ops != NULL ? ops->userdata : NULL;
    ti->advance_is_umber = (ti->advance_caret_fn == umber_ops_caret && ti->advance_userdata != NULL);
    if (ti->advance_is_umber) {
        ti->advance_umber_ctx = *(const ush_text_measure_umber_ctx *)ti->advance_userdata;
    } else {
        ti->advance_umber_ctx = (ush_text_measure_umber_ctx){0};
    }
    ti->cached_total_advance = total_advance;
}

static bool delete_range_raw(ush_text_input *ti, size_t start, size_t end) {
    if (end <= start || end > ti->len || ti->text == NULL) {
        return false;
    }
    size_t tail = ti->len - end;
    if (tail > 0U) {
        memmove(ti->text + start, ti->text + end, tail);
    }
    ti->len -= (end - start);
    ti->text[ti->len] = '\0';
    ti->caret = start;
    ti->anchor = start;
    invalidate_text_cache(ti);
    return true;
}

ush_status ush_text_input_open(ush_text_input **out) {
    if (out == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    ush_text_input *ti = calloc(1U, sizeof *ti);
    if (ti == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    ush_status st = reserve_buf(&ti->text, &ti->cap, 0U);
    if (st != USH_OK) {
        ush_text_input_close(ti);
        return st;
    }
    ti->text[0] = '\0';
    *out = ti;
    return USH_OK;
}

void ush_text_input_close(ush_text_input *ti) {
    if (ti == NULL) {
        return;
    }
    free(ti->text);
    free(ti->preedit);
    free_undo_stack(&ti->undo_stack, &ti->undo_count, &ti->undo_cap);
    free_undo_stack(&ti->redo_stack, &ti->redo_count, &ti->redo_cap);
    free(ti);
}

ush_text_view ush_text_input_text(const ush_text_input *ti) {
    if (ti == NULL || ti->text == NULL) {
        return ush_text_view_make("", 0U);
    }
    return ush_text_view_make(ti->text, ti->len);
}

size_t ush_text_input_caret(const ush_text_input *ti) {
    return ti != NULL ? ti->caret : 0U;
}

size_t ush_text_input_anchor(const ush_text_input *ti) {
    return ti != NULL ? ti->anchor : 0U;
}

float ush_text_input_scroll_x(const ush_text_input *ti) {
    return ti != NULL ? ti->scroll_x : 0.0f;
}

bool ush_text_input_is_focused(const ush_text_input *ti) {
    return ti != NULL && ti->focused;
}

bool ush_text_input_has_selection(const ush_text_input *ti) {
    return ti != NULL && ti->caret != ti->anchor;
}

void ush_text_input_selection_range(const ush_text_input *ti, size_t *out_start, size_t *out_end) {
    if (ti == NULL) {
        if (out_start != NULL) {
            *out_start = 0U;
        }
        if (out_end != NULL) {
            *out_end = 0U;
        }
        return;
    }
    size_t a = ti->anchor <= ti->len ? ti->anchor : ti->len;
    size_t b = ti->caret <= ti->len ? ti->caret : ti->len;
    if (a <= b) {
        if (out_start != NULL) {
            *out_start = a;
        }
        if (out_end != NULL) {
            *out_end = b;
        }
    } else {
        if (out_start != NULL) {
            *out_start = b;
        }
        if (out_end != NULL) {
            *out_end = a;
        }
    }
}

uint64_t ush_text_input_caret_reset_ms(const ush_text_input *ti) {
    return ti != NULL ? ti->caret_reset_ms : 0ULL;
}

ush_status ush_text_input_set_text(ush_text_input *ti, const char *utf8, size_t len) {
    if (ti == NULL || (utf8 == NULL && len > 0U)) {
        return USH_ERR_INVALID_ARG;
    }
    char *clean = NULL;
    size_t clean_len = 0U;
    ush_status st = sanitize_single_line_alloc(utf8 != NULL ? utf8 : "", len, &clean, &clean_len);
    if (st != USH_OK) {
        return st;
    }
    st = reserve_buf(&ti->text, &ti->cap, clean_len);
    if (st != USH_OK) {
        free(clean);
        return st;
    }
    if (clean_len > 0U) {
        memcpy(ti->text, clean, clean_len);
    }
    ti->text[clean_len] = '\0';
    ti->len = clean_len;
    ti->caret = clean_len;
    ti->anchor = clean_len;
    ti->scroll_x = 0.0f;
    ti->dragging = false;
    ti->last_edit_kind = USH_EDIT_OTHER;
    ti->last_edit_caret = clean_len;
    invalidate_text_cache(ti);
    ush_text_input_clear_preedit(ti);
    free_undo_stack(&ti->undo_stack, &ti->undo_count, &ti->undo_cap);
    free_undo_stack(&ti->redo_stack, &ti->redo_count, &ti->redo_cap);
    free(clean);
    return USH_OK;
}

ush_status ush_text_input_clear(ush_text_input *ti, bool *out_changed) {
    if (ti == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    ush_text_input_clear_preedit(ti);
    if (ti->len == 0U) {
        ti->caret = 0U;
        ti->anchor = 0U;
        ti->scroll_x = 0.0f;
        if (out_changed != NULL) {
            *out_changed = false;
        }
        return USH_OK;
    }
    record_undo_checkpoint(ti, USH_EDIT_OTHER, 0ULL, false);
    if (ti->text != NULL) {
        ti->text[0] = '\0';
    }
    ti->len = 0U;
    ti->caret = 0U;
    ti->anchor = 0U;
    ti->scroll_x = 0.0f;
    ti->last_edit_caret = 0U;
    invalidate_text_cache(ti);
    if (out_changed != NULL) {
        *out_changed = true;
    }
    return USH_OK;
}

void ush_text_input_select_all(ush_text_input *ti) {
    if (ti == NULL) {
        return;
    }
    ti->anchor = 0U;
    ti->caret = ti->len;
    ti->last_edit_kind = USH_EDIT_OTHER;
}

void ush_text_input_set_focused(ush_text_input *ti, bool focused, uint64_t now_ms) {
    if (ti == NULL || ti->focused == focused) {
        return;
    }
    ti->focused = focused;
    if (focused) {
        ti->caret_reset_ms = now_ms;
    } else {
        ti->dragging = false;
        ush_text_input_clear_preedit(ti);
    }
}

void ush_text_input_clear_preedit(ush_text_input *ti) {
    if (ti == NULL) {
        return;
    }
    if (ti->preedit_len > 0U) {
        invalidate_text_cache(ti);
    }
    ti->preedit_len = 0U;
    ti->preedit_cursor = 0;
    ti->preedit_sel_len = 0;
    if (ti->preedit != NULL) {
        ti->preedit[0] = '\0';
    }
}

ush_text_view ush_text_input_preedit(const ush_text_input *ti) {
    if (ti == NULL || ti->preedit == NULL || ti->preedit_len == 0U) {
        return ush_text_view_make("", 0U);
    }
    return ush_text_view_make(ti->preedit, ti->preedit_len);
}

size_t ush_text_input_preedit_cursor_byte(const ush_text_input *ti) {
    if (ti == NULL || ti->preedit == NULL || ti->preedit_len == 0U) {
        return 0U;
    }
    if (ti->preedit_cursor < 0) {
        return ti->preedit_len;
    }
    return utf8_cp_index_to_byte(ti->preedit, ti->preedit_len, ti->preedit_cursor);
}

ush_status ush_text_input_compose_alloc(const ush_text_input *ti, char **out_utf8, size_t *out_len,
                                        size_t *out_preedit_start, size_t *out_preedit_end, size_t *out_caret_byte) {
    if (ti == NULL || out_utf8 == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    size_t caret = ti->caret <= ti->len ? ti->caret : ti->len;
    size_t plen = (ti->preedit != NULL) ? ti->preedit_len : 0U;
    if (ti->len > SIZE_MAX - plen || ti->len + plen == SIZE_MAX) {
        return USH_ERR_OVERFLOW;
    }
    size_t total = ti->len + plen;
    char *buf = malloc(total + 1U);
    if (buf == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    if (caret > 0U && ti->text != NULL) {
        memcpy(buf, ti->text, caret);
    }
    if (plen > 0U) {
        memcpy(buf + caret, ti->preedit, plen);
    }
    size_t tail = ti->len - caret;
    if (tail > 0U && ti->text != NULL) {
        memcpy(buf + caret + plen, ti->text + caret, tail);
    }
    buf[total] = '\0';
    *out_utf8 = buf;
    if (out_len != NULL) {
        *out_len = total;
    }
    if (out_preedit_start != NULL) {
        *out_preedit_start = caret;
    }
    if (out_preedit_end != NULL) {
        *out_preedit_end = caret + plen;
    }
    if (out_caret_byte != NULL) {
        *out_caret_byte = (plen > 0U) ? (caret + ush_text_input_preedit_cursor_byte(ti)) : caret;
    }
    return USH_OK;
}

void ush_text_input_ensure_caret_visible(ush_text_input *ti, float viewport_w, const ush_text_measure_ops *ops) {
    if (ti == NULL || viewport_w <= 1.0f) {
        return;
    }
    const char *disp = ti->text != NULL ? ti->text : "";
    size_t disp_len = ti->len;
    size_t caret_byte = ti->caret <= ti->len ? ti->caret : ti->len;
    char *composed = NULL;
    if (ti->preedit_len > 0U && ti->preedit != NULL) {
        if (ush_text_input_compose_alloc(ti, &composed, &disp_len, NULL, NULL, &caret_byte) == USH_OK) {
            disp = composed;
        }
    }

    bool end_cached = advance_cache_matches(ti, ops);
    umber_text_caret_rect cr = {0};
    float end_x = 0.0f;
    if (caret_byte == disp_len && end_cached) {
        cr.x = ti->cached_total_advance;
        end_x = ti->cached_total_advance;
    } else {
        (void)geom_caret(ops, disp, disp_len, caret_byte, &cr);
        if (end_cached) {
            end_x = ti->cached_total_advance;
        } else if (caret_byte == disp_len) {
            end_x = cr.x;
            store_advance_cache(ti, ops, end_x);
        } else {
            umber_text_caret_rect end_cr = {0};
            (void)geom_caret(ops, disp, disp_len, disp_len, &end_cr);
            end_x = end_cr.x;
            store_advance_cache(ti, ops, end_x);
        }
    }
    free(composed);

    float usable_w = viewport_w - CARET_RIGHT_MARGIN_PX;
    if (usable_w < 8.0f) {
        usable_w = viewport_w;
    }
    if (end_x <= usable_w) {
        ti->scroll_x = 0.0f;
        return;
    }
    if (cr.x < ti->scroll_x) {
        ti->scroll_x = cr.x;
    } else if (cr.x > ti->scroll_x + usable_w) {
        ti->scroll_x = cr.x - usable_w;
    }
    float max_scroll = end_x - usable_w;
    if (max_scroll < 0.0f) {
        max_scroll = 0.0f;
    }
    if (ti->scroll_x < 0.0f) {
        ti->scroll_x = 0.0f;
    }
    if (ti->scroll_x > max_scroll) {
        ti->scroll_x = max_scroll;
    }
}

ush_status ush_text_input_set_preedit(ush_text_input *ti, const char *preedit, size_t preedit_len, int32_t cursor_cp,
                                      int32_t sel_len_cp, float viewport_w, const ush_text_measure_ops *ops,
                                      bool *out_changed) {
    if (ti == NULL || (preedit == NULL && preedit_len > 0U)) {
        return USH_ERR_INVALID_ARG;
    }
    if (preedit == NULL || preedit_len == 0U) {
        bool had = (ti->preedit_len > 0U);
        ush_text_input_clear_preedit(ti);
        if (had) {
            ush_text_input_ensure_caret_visible(ti, viewport_w, ops);
        }
        if (out_changed != NULL) {
            *out_changed = had;
        }
        return USH_OK;
    }
    char *clean = NULL;
    size_t clean_len = 0U;
    ush_status st = sanitize_single_line_alloc(preedit, preedit_len, &clean, &clean_len);
    if (st != USH_OK) {
        return st;
    }
    st = reserve_buf(&ti->preedit, &ti->preedit_cap, clean_len);
    if (st != USH_OK) {
        free(clean);
        return st;
    }
    if (clean_len > 0U) {
        memcpy(ti->preedit, clean, clean_len);
    }
    ti->preedit[clean_len] = '\0';
    ti->preedit_len = clean_len;
    ti->preedit_cursor = cursor_cp;
    ti->preedit_sel_len = sel_len_cp;
    invalidate_text_cache(ti);
    free(clean);
    ush_text_input_ensure_caret_visible(ti, viewport_w, ops);
    if (out_changed != NULL) {
        *out_changed = true;
    }
    return USH_OK;
}

static size_t snap_utf8_down(const char *s, size_t off) {
    while (off > 0U && (((unsigned char)s[off] & 0xC0U) == 0x80U)) {
        off--;
    }
    return off;
}

static size_t snap_utf8_up(const char *s, size_t len, size_t off) {
    while (off < len && (((unsigned char)s[off] & 0xC0U) == 0x80U)) {
        off++;
    }
    return off;
}

ush_status ush_text_input_delete_around(ush_text_input *ti, size_t before_bytes, size_t after_bytes, uint64_t now_ms,
                                        float viewport_w, const ush_text_measure_ops *ops, bool *out_changed) {
    if (ti == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    ush_text_input_clear_preedit(ti);
    if ((before_bytes == 0U && after_bytes == 0U) || ti->len == 0U || ti->text == NULL) {
        if (out_changed != NULL) {
            *out_changed = false;
        }
        return USH_OK;
    }
    size_t caret = ti->caret <= ti->len ? ti->caret : ti->len;
    size_t start = (before_bytes >= caret) ? 0U : (caret - before_bytes);
    size_t rem = ti->len - caret;
    size_t end = (after_bytes >= rem) ? ti->len : (caret + after_bytes);
    start = snap_utf8_down(ti->text, start);
    end = snap_utf8_up(ti->text, ti->len, end);
    if (end <= start) {
        if (out_changed != NULL) {
            *out_changed = false;
        }
        return USH_OK;
    }
    record_undo_checkpoint(ti, USH_EDIT_OTHER, now_ms, false);
    bool deleted = delete_range_raw(ti, start, end);
    ti->last_edit_caret = ti->caret;
    ti->caret_reset_ms = now_ms;
    ush_text_input_ensure_caret_visible(ti, viewport_w, ops);
    if (out_changed != NULL) {
        *out_changed = deleted;
    }
    return USH_OK;
}

static ush_status insert_utf8_internal(ush_text_input *ti, const char *utf8, size_t len, uint64_t now_ms,
                                       float viewport_w, const ush_text_measure_ops *ops, bool is_paste,
                                       bool *out_changed) {
    if (ti == NULL || (utf8 == NULL && len > 0U)) {
        return USH_ERR_INVALID_ARG;
    }
    if (len == 0U) {
        if (out_changed != NULL) {
            *out_changed = false;
        }
        return USH_OK;
    }
    char *clean = NULL;
    size_t clean_len = 0U;
    ush_status st = sanitize_single_line_alloc(utf8, len, &clean, &clean_len);
    if (st != USH_OK) {
        return st;
    }
    if (clean_len == 0U) {
        free(clean);
        if (out_changed != NULL) {
            *out_changed = false;
        }
        return USH_OK;
    }

    size_t sel_s = 0U;
    size_t sel_e = 0U;
    ush_text_input_selection_range(ti, &sel_s, &sel_e);
    size_t kept = ti->len - (sel_e - sel_s);
    if (kept > SIZE_MAX - clean_len) {
        free(clean);
        return USH_ERR_OVERFLOW;
    }
    st = reserve_buf(&ti->text, &ti->cap, kept + clean_len);
    if (st != USH_OK) {
        free(clean);
        return st;
    }

    ush_text_input_clear_preedit(ti);
    bool had_sel = (sel_e > sel_s);
    bool single_grapheme = (umber_grapheme_next(clean, clean_len, 0U) == clean_len);
    bool is_ws = (clean_len == 1U && clean[0] == ' ');
    uint8_t kind = (!is_paste && !had_sel && single_grapheme && !is_ws) ? USH_EDIT_TYPING : USH_EDIT_OTHER;
    record_undo_checkpoint(ti, kind, now_ms, kind == USH_EDIT_TYPING);

    size_t tail = ti->len - sel_e;
    if (tail > 0U && sel_s + clean_len != sel_e) {
        memmove(ti->text + sel_s + clean_len, ti->text + sel_e, tail);
    }
    memcpy(ti->text + sel_s, clean, clean_len);
    ti->len = kept + clean_len;
    ti->text[ti->len] = '\0';
    ti->caret = sel_s + clean_len;
    ti->anchor = ti->caret;
    ti->last_edit_caret = ti->caret;
    ti->caret_reset_ms = now_ms;
    invalidate_text_cache(ti);
    free(clean);

    ush_text_input_ensure_caret_visible(ti, viewport_w, ops);
    if (out_changed != NULL) {
        *out_changed = true;
    }
    return USH_OK;
}

ush_status ush_text_input_insert_utf8(ush_text_input *ti, const char *utf8, size_t len, uint64_t now_ms,
                                      float viewport_w, const ush_text_measure_ops *ops, bool *out_changed) {
    return insert_utf8_internal(ti, utf8, len, now_ms, viewport_w, ops, false, out_changed);
}

static ush_status apply_history_transfer(ush_text_input *ti, undo_entry **from_stack, size_t *from_count,
                                         undo_entry **to_stack, size_t *to_count, size_t *to_cap, uint64_t now_ms,
                                         float viewport_w, const ush_text_measure_ops *ops, bool *out_changed) {
    if (ti == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    if (*from_count == 0U) {
        if (out_changed != NULL) {
            *out_changed = false;
        }
        return USH_OK;
    }
    undo_entry e = (*from_stack)[*from_count - 1U];
    ush_status st = reserve_buf(&ti->text, &ti->cap, e.len);
    if (st != USH_OK) {
        return st;
    }
    const char *cur = ti->text != NULL ? ti->text : "";
    st = push_undo_entry(to_stack, to_count, to_cap, cur, ti->len, ti->caret, ti->anchor);
    if (st != USH_OK) {
        return st;
    }
    ush_text_input_clear_preedit(ti);
    (*from_count)--;
    if (e.len > 0U && e.text != NULL) {
        memcpy(ti->text, e.text, e.len);
    }
    ti->text[e.len] = '\0';
    ti->len = e.len;
    ti->caret = e.caret <= ti->len ? e.caret : ti->len;
    ti->anchor = e.anchor <= ti->len ? e.anchor : ti->len;
    ti->last_edit_kind = USH_EDIT_OTHER;
    ti->last_edit_caret = ti->caret;
    ti->caret_reset_ms = now_ms;
    invalidate_text_cache(ti);
    free(e.text);
    ush_text_input_ensure_caret_visible(ti, viewport_w, ops);
    if (out_changed != NULL) {
        *out_changed = true;
    }
    return USH_OK;
}

ush_status ush_text_input_undo(ush_text_input *ti, uint64_t now_ms, float viewport_w, const ush_text_measure_ops *ops,
                               bool *out_changed) {
    if (ti == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    return apply_history_transfer(ti, &ti->undo_stack, &ti->undo_count, &ti->redo_stack, &ti->redo_count, &ti->redo_cap,
                                  now_ms, viewport_w, ops, out_changed);
}

ush_status ush_text_input_redo(ush_text_input *ti, uint64_t now_ms, float viewport_w, const ush_text_measure_ops *ops,
                               bool *out_changed) {
    if (ti == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    return apply_history_transfer(ti, &ti->redo_stack, &ti->redo_count, &ti->undo_stack, &ti->undo_count, &ti->undo_cap,
                                  now_ms, viewport_w, ops, out_changed);
}

ush_status ush_text_input_copy(const ush_text_input *ti, const ush_clipboard_ops *clip) {
    if (ti == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    if (clip == NULL || clip->set_text == NULL) {
        return USH_ERR_UNAVAILABLE;
    }
    if (!ush_text_input_has_selection(ti) || ti->text == NULL) {
        return USH_OK;
    }
    size_t s = 0U;
    size_t e = 0U;
    ush_text_input_selection_range(ti, &s, &e);
    if (e <= s) {
        return USH_OK;
    }
    return clip->set_text(clip->userdata, ti->text + s, e - s);
}

ush_status ush_text_input_cut(ush_text_input *ti, const ush_clipboard_ops *clip, uint64_t now_ms, float viewport_w,
                              const ush_text_measure_ops *ops, bool *out_changed) {
    if (ti == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    if (!ush_text_input_has_selection(ti)) {
        if (out_changed != NULL) {
            *out_changed = false;
        }
        return USH_OK;
    }
    if (clip != NULL && clip->set_text != NULL) {
        ush_status st = ush_text_input_copy(ti, clip);
        if (st != USH_OK) {
            return st;
        }
    }
    size_t s = 0U;
    size_t e = 0U;
    ush_text_input_selection_range(ti, &s, &e);
    record_undo_checkpoint(ti, USH_EDIT_OTHER, now_ms, false);
    bool deleted = delete_range_raw(ti, s, e);
    ti->last_edit_caret = ti->caret;
    ti->caret_reset_ms = now_ms;
    ush_text_input_ensure_caret_visible(ti, viewport_w, ops);
    if (out_changed != NULL) {
        *out_changed = deleted;
    }
    return USH_OK;
}

ush_status ush_text_input_paste(ush_text_input *ti, const ush_clipboard_ops *clip, uint64_t now_ms, float viewport_w,
                                const ush_text_measure_ops *ops, bool *out_changed) {
    if (ti == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    if (clip == NULL || clip->get_text == NULL) {
        return USH_ERR_UNAVAILABLE;
    }
    char *utf8 = NULL;
    size_t clen = 0U;
    ush_status st = clip->get_text(clip->userdata, &utf8, &clen);
    if (st != USH_OK) {
        return st;
    }
    bool changed = false;
    if (utf8 != NULL && clen > 0U) {
        st = insert_utf8_internal(ti, utf8, clen, now_ms, viewport_w, ops, true, &changed);
    }
    if (utf8 != NULL) {
        if (clip->free_text != NULL) {
            clip->free_text(clip->userdata, utf8);
        } else {
            free(utf8);
        }
    }
    if (st == USH_OK && out_changed != NULL) {
        *out_changed = changed;
    }
    return st;
}

static bool delete_backward_or_forward(ush_text_input *ti, bool forward, bool word, uint64_t now_ms, float viewport_w,
                                       const ush_text_measure_ops *ops) {
    ush_text_input_clear_preedit(ti);
    size_t s = 0U;
    size_t e = 0U;
    ush_text_input_selection_range(ti, &s, &e);
    const char *txt = ti->text != NULL ? ti->text : "";
    bool changed = false;

    if (e > s) {
        record_undo_checkpoint(ti, USH_EDIT_OTHER, now_ms, false);
        changed = delete_range_raw(ti, s, e);
    } else if (!forward && ti->caret > 0U) {
        size_t prev = word ? umber_word_prev(txt, ti->len, ti->caret) : umber_grapheme_prev(txt, ti->len, ti->caret);
        if (prev < ti->caret) {
            record_undo_checkpoint(ti, word ? USH_EDIT_OTHER : USH_EDIT_BACKSPACE, now_ms, !word);
            changed = delete_range_raw(ti, prev, ti->caret);
        }
    } else if (forward && ti->caret < ti->len) {
        size_t next = word ? umber_word_next(txt, ti->len, ti->caret) : umber_grapheme_next(txt, ti->len, ti->caret);
        if (next > ti->caret) {
            record_undo_checkpoint(ti, word ? USH_EDIT_OTHER : USH_EDIT_DELETE, now_ms, !word);
            changed = delete_range_raw(ti, ti->caret, next);
        }
    }
    if (changed) {
        ti->last_edit_caret = ti->caret;
        ti->caret_reset_ms = now_ms;
        ush_text_input_ensure_caret_visible(ti, viewport_w, ops);
    }
    return changed;
}

static bool handle_ctrl_key(ush_text_input *ti, ush_key key, bool shift, const ush_clipboard_ops *clip, uint64_t now_ms,
                            float viewport_w, const ush_text_measure_ops *ops, bool *out_changed) {
    const char *txt = ti->text != NULL ? ti->text : "";
    bool ch = false;
    switch (key) {
    case USH_KEY_A:
        ush_text_input_select_all(ti);
        ti->caret_reset_ms = now_ms;
        ush_text_input_ensure_caret_visible(ti, viewport_w, ops);
        return true;
    case USH_KEY_C:
        (void)ush_text_input_copy(ti, clip);
        return true;
    case USH_KEY_X:
        (void)ush_text_input_cut(ti, clip, now_ms, viewport_w, ops, &ch);
        *out_changed = ch;
        return true;
    case USH_KEY_V:
        (void)ush_text_input_paste(ti, clip, now_ms, viewport_w, ops, &ch);
        *out_changed = ch;
        return true;
    case USH_KEY_Z:
        if (shift) {
            (void)ush_text_input_redo(ti, now_ms, viewport_w, ops, &ch);
        } else {
            (void)ush_text_input_undo(ti, now_ms, viewport_w, ops, &ch);
        }
        *out_changed = ch;
        return true;
    case USH_KEY_Y:
        (void)ush_text_input_redo(ti, now_ms, viewport_w, ops, &ch);
        *out_changed = ch;
        return true;
    case USH_KEY_LEFT:
        ti->caret = umber_word_prev(txt, ti->len, ti->caret);
        if (!shift) {
            ti->anchor = ti->caret;
        }
        ti->last_edit_kind = USH_EDIT_OTHER;
        ti->caret_reset_ms = now_ms;
        ush_text_input_ensure_caret_visible(ti, viewport_w, ops);
        return true;
    case USH_KEY_RIGHT:
        ti->caret = umber_word_next(txt, ti->len, ti->caret);
        if (!shift) {
            ti->anchor = ti->caret;
        }
        ti->last_edit_kind = USH_EDIT_OTHER;
        ti->caret_reset_ms = now_ms;
        ush_text_input_ensure_caret_visible(ti, viewport_w, ops);
        return true;
    case USH_KEY_BACKSPACE:
        *out_changed = delete_backward_or_forward(ti, false, true, now_ms, viewport_w, ops);
        return true;
    case USH_KEY_DELETE:
        *out_changed = delete_backward_or_forward(ti, true, true, now_ms, viewport_w, ops);
        return true;
    default:
        return false;
    }
}

bool ush_text_input_handle_key(ush_text_input *ti, ush_key_event event, const ush_clipboard_ops *clip, uint64_t now_ms,
                               float viewport_w, const ush_text_measure_ops *ops, bool *out_text_changed) {
    if (out_text_changed != NULL) {
        *out_text_changed = false;
    }
    if (ti == NULL || (event.mods & USH_MOD_ALT) != 0U) {
        return false;
    }
    bool ctrl = (event.mods & USH_MOD_CTRL) != 0U;
    bool shift = (event.mods & USH_MOD_SHIFT) != 0U;
    bool changed = false;

    if (ctrl) {
        bool consumed = handle_ctrl_key(ti, event.key, shift, clip, now_ms, viewport_w, ops, &changed);
        if (out_text_changed != NULL) {
            *out_text_changed = changed;
        }
        return consumed;
    }

    const char *txt = ti->text != NULL ? ti->text : "";
    size_t s = 0U;
    size_t e = 0U;
    switch (event.key) {
    case USH_KEY_LEFT:
        ush_text_input_selection_range(ti, &s, &e);
        if (!shift && e > s) {
            ti->caret = s;
            ti->anchor = s;
        } else if (ti->caret > 0U) {
            ti->caret = umber_grapheme_prev(txt, ti->len, ti->caret);
            if (!shift) {
                ti->anchor = ti->caret;
            }
        }
        break;
    case USH_KEY_RIGHT:
        ush_text_input_selection_range(ti, &s, &e);
        if (!shift && e > s) {
            ti->caret = e;
            ti->anchor = e;
        } else if (ti->caret < ti->len) {
            ti->caret = umber_grapheme_next(txt, ti->len, ti->caret);
            if (!shift) {
                ti->anchor = ti->caret;
            }
        }
        break;
    case USH_KEY_HOME:
        ti->caret = 0U;
        if (!shift) {
            ti->anchor = 0U;
        }
        break;
    case USH_KEY_END:
        ti->caret = ti->len;
        if (!shift) {
            ti->anchor = ti->len;
        }
        break;
    case USH_KEY_BACKSPACE:
        changed = delete_backward_or_forward(ti, false, false, now_ms, viewport_w, ops);
        if (out_text_changed != NULL) {
            *out_text_changed = changed;
        }
        return true;
    case USH_KEY_DELETE:
        changed = delete_backward_or_forward(ti, true, false, now_ms, viewport_w, ops);
        if (out_text_changed != NULL) {
            *out_text_changed = changed;
        }
        return true;
    default:
        return false;
    }

    ti->last_edit_kind = USH_EDIT_OTHER;
    ti->caret_reset_ms = now_ms;
    ush_text_input_ensure_caret_visible(ti, viewport_w, ops);
    return true;
}

bool ush_text_input_mouse_down(ush_text_input *ti, float local_x, float viewport_w, bool shift, uint64_t now_ms,
                               const ush_text_measure_ops *ops) {
    if (ti == NULL) {
        return false;
    }
    ush_text_input_clear_preedit(ti);
    ti->focused = true;
    ti->caret_reset_ms = now_ms;
    ti->last_edit_kind = USH_EDIT_OTHER;

    if (!shift && now_ms >= ti->last_click_ms && (now_ms - ti->last_click_ms) <= MULTICLICK_MS &&
        fabsf(local_x - ti->last_click_x) <= MULTICLICK_SLOP_PX) {
        ti->click_count = (ti->click_count % 3) + 1;
    } else {
        ti->click_count = 1;
    }
    ti->last_click_ms = now_ms;
    ti->last_click_x = local_x;

    const char *txt = ti->text != NULL ? ti->text : "";
    umber_text_hit_result hit = {0};
    (void)geom_hit(ops, txt, ti->len, local_x + ti->scroll_x, &hit);
    size_t snapped = umber_grapheme_snap(txt, ti->len, (size_t)hit.byte_offset);

    if (ti->click_count == 1) {
        ti->caret = snapped;
        if (!shift) {
            ti->anchor = snapped;
        }
        ti->dragging = true;
    } else if (ti->click_count == 2) {
        size_t ws = snapped;
        size_t we = snapped;
        umber_word_bounds(txt, ti->len, snapped, &ws, &we);
        ti->anchor = ws;
        ti->caret = we;
        ti->dragging = false;
    } else {
        ti->anchor = 0U;
        ti->caret = ti->len;
        ti->dragging = false;
    }

    ush_text_input_ensure_caret_visible(ti, viewport_w, ops);
    return true;
}

bool ush_text_input_mouse_move(ush_text_input *ti, float local_x, float viewport_w, const ush_text_measure_ops *ops) {
    if (ti == NULL || !ti->dragging) {
        return false;
    }
    float prev_scroll = ti->scroll_x;
    if (local_x < 0.0f) {
        ti->scroll_x += local_x * 0.45f;
        if (ti->scroll_x < 0.0f) {
            ti->scroll_x = 0.0f;
        }
    } else if (viewport_w > 1.0f && local_x > viewport_w) {
        ti->scroll_x += (local_x - viewport_w) * 0.45f;
    }
    const char *txt = ti->text != NULL ? ti->text : "";
    umber_text_hit_result hit = {0};
    (void)geom_hit(ops, txt, ti->len, local_x + ti->scroll_x, &hit);
    size_t snapped = umber_grapheme_snap(txt, ti->len, (size_t)hit.byte_offset);
    if (snapped == ti->caret && ti->scroll_x == prev_scroll) {
        return true;
    }
    ti->caret = snapped;
    ush_text_input_ensure_caret_visible(ti, viewport_w, ops);
    return true;
}

bool ush_text_input_mouse_up(ush_text_input *ti) {
    if (ti == NULL || !ti->dragging) {
        return false;
    }
    ti->dragging = false;
    return true;
}
