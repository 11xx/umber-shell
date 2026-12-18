#include <umber-shell/controls.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

enum {
    USH_TA_EDIT_OTHER = 0,
    USH_TA_EDIT_TYPING = 1,
    USH_TA_EDIT_BACKSPACE = 2,
    USH_TA_EDIT_DELETE = 3,
    USH_TA_SEL_BATCH = 32,
};

static const uint64_t TA_UNDO_COALESCE_MS = 600ULL;
static const uint64_t TA_MULTICLICK_MS = 450ULL;
static const float TA_MULTICLICK_SLOP_PX = 6.0f;
static const float TA_FALLBACK_CHAR_W = 7.5f;
static const float TA_FALLBACK_LINE_H = 16.0f;
static const float TA_EMPTY_LINE_SEL_W = 6.0f;

typedef struct ta_undo_entry {
    char *text;
    size_t len;
    size_t caret;
    size_t anchor;
} ta_undo_entry;

struct ush_text_area {
    char *text;
    size_t len;
    size_t cap;
    size_t caret;
    size_t anchor;
    bool caret_affinity_end;
    float scroll_y;
    bool focused;
    bool dragging;

    bool has_preferred_x;
    float preferred_x;

    uint64_t last_click_ms;
    float last_click_x;
    float last_click_y;
    int click_count;

    uint64_t caret_reset_ms;
    uint64_t last_edit_ms;
    size_t last_edit_caret;
    uint8_t last_edit_kind;

    ta_undo_entry *undo_stack;
    size_t undo_count;
    size_t undo_cap;
    ta_undo_entry *redo_stack;
    size_t redo_count;
    size_t redo_cap;

    uint64_t text_rev;
    bool layout_valid;
    uint64_t layout_rev;
    float layout_viewport_w;
    umber_extent (*layout_measure_fn)(void *userdata, const char *text, uint32_t length, float wrap, uint32_t *breaks,
                                      uint32_t capacity);
    bool (*layout_caret_fn)(void *userdata, const char *text, uint32_t length, uint32_t byte_offset,
                            umber_text_caret_rect *out);
    void *layout_userdata;
    bool layout_is_umber;
    ush_text_measure_umber_ctx layout_umber_ctx;

    ush_text_area_line *lines;
    size_t line_count;
    size_t line_cap;
    float content_height;
    float default_line_height;

    uint32_t *breaks_scratch;
    uint32_t breaks_cap;
};

static umber_extent umber_area_measure(void *userdata, const char *text, uint32_t length, float wrap, uint32_t *breaks,
                                       uint32_t capacity) {
    ush_text_measure_umber_ctx *ctx = userdata;
    if (ctx == NULL || ctx->core == NULL) {
        return (umber_extent){0};
    }
    return umber_measure(ctx->core, text, length, ctx->size, ctx->weight, ctx->family, wrap, breaks, capacity);
}

static bool umber_area_hit(void *userdata, const char *text, uint32_t length, float x, umber_text_hit_result *out) {
    ush_text_measure_umber_ctx *ctx = userdata;
    if (ctx == NULL || ctx->core == NULL) {
        return false;
    }
    return umber_text_hit(ctx->core, text, length, ctx->size, ctx->weight, ctx->family, x, out);
}

static bool umber_area_caret(void *userdata, const char *text, uint32_t length, uint32_t byte_offset,
                             umber_text_caret_rect *out) {
    ush_text_measure_umber_ctx *ctx = userdata;
    if (ctx == NULL || ctx->core == NULL) {
        return false;
    }
    return umber_text_caret(ctx->core, text, length, ctx->size, ctx->weight, ctx->family, byte_offset, out);
}

static uint32_t umber_area_sel_rects(void *userdata, const char *text, uint32_t length, uint32_t start_byte,
                                     uint32_t end_byte, umber_text_sel_rect *out_rects, uint32_t capacity) {
    ush_text_measure_umber_ctx *ctx = userdata;
    if (ctx == NULL || ctx->core == NULL) {
        return 0U;
    }
    return umber_text_selection_rects(ctx->core, text, length, ctx->size, ctx->weight, ctx->family, start_byte,
                                      end_byte, out_rects, capacity);
}

ush_text_area_ops ush_text_area_ops_from_umber(ush_text_measure_umber_ctx *ctx) {
    return (ush_text_area_ops){
        .measure = umber_area_measure,
        .hit = umber_area_hit,
        .caret = umber_area_caret,
        .selection_rects = umber_area_sel_rects,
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
    size_t ncap = (*cap == 0U) ? 128U : *cap;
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

static void invalidate_layout(ush_text_area *ta) {
    ta->text_rev++;
    ta->layout_valid = false;
}

static void free_undo_stack(ta_undo_entry **stack, size_t *count, size_t *cap) {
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

static ush_status push_undo_entry(ta_undo_entry **stack, size_t *count, size_t *cap, const char *text, size_t len,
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
        ta_undo_entry *ns = realloc(*stack, ncap * sizeof *ns);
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
    (*stack)[*count] = (ta_undo_entry){
        .text = copy,
        .len = len,
        .caret = caret,
        .anchor = anchor,
    };
    (*count)++;
    return USH_OK;
}

static void record_undo_checkpoint(ush_text_area *ta, uint8_t kind, uint64_t now_ms, bool allow_coalesce) {
    bool coalesce = false;
    if (allow_coalesce && kind != USH_TA_EDIT_OTHER && ta->undo_count > 0U && ta->last_edit_kind == kind &&
        ta->caret == ta->anchor && ta->caret == ta->last_edit_caret && now_ms >= ta->last_edit_ms &&
        (now_ms - ta->last_edit_ms) <= TA_UNDO_COALESCE_MS) {
        coalesce = true;
    }
    if (!coalesce) {
        const char *txt = ta->text != NULL ? ta->text : "";
        (void)push_undo_entry(&ta->undo_stack, &ta->undo_count, &ta->undo_cap, txt, ta->len, ta->caret, ta->anchor);
    }
    free_undo_stack(&ta->redo_stack, &ta->redo_count, &ta->redo_cap);
    ta->last_edit_kind = kind;
    ta->last_edit_ms = now_ms;
}

static ush_status sanitize_multiline_alloc(const char *src, size_t src_len, char **out_buf, size_t *out_len) {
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
            dst[w++] = '\n';
        } else {
            dst[w++] = ch;
        }
    }
    dst[w] = '\0';
    *out_buf = dst;
    *out_len = w;
    return USH_OK;
}

static bool geom_hit(const ush_text_area_ops *ops, const char *text, size_t len, float x, umber_text_hit_result *out) {
    *out = (umber_text_hit_result){0};
    if (text == NULL || len == 0U) {
        return true;
    }
    if (ops != NULL && ops->hit != NULL && len <= (size_t)UINT32_MAX) {
        return ops->hit(ops->userdata, text, (uint32_t)len, x, out);
    }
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
        if (x < cx + TA_FALLBACK_CHAR_W * 0.5f) {
            out->byte_offset = (uint32_t)(pos <= (size_t)UINT32_MAX ? pos : (size_t)UINT32_MAX);
            out->caret_x = cx;
            out->trailing = false;
            return true;
        }
        cx += TA_FALLBACK_CHAR_W;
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

static bool geom_caret(const ush_text_area_ops *ops, const char *text, size_t len, size_t byte_off,
                       umber_text_caret_rect *out) {
    *out = (umber_text_caret_rect){0};
    if (byte_off > len) {
        byte_off = len;
    }
    if (ops != NULL && ops->caret != NULL && len <= (size_t)UINT32_MAX) {
        return ops->caret(ops->userdata, text != NULL ? text : "", (uint32_t)len, (uint32_t)byte_off, out);
    }
    size_t pos = 0U;
    float cx = 0.0f;
    while (pos < byte_off && pos < len) {
        size_t next = umber_grapheme_next(text, len, pos);
        if (next <= pos) {
            break;
        }
        cx += TA_FALLBACK_CHAR_W;
        pos = next;
    }
    out->x = cx;
    out->y = 0.0f;
    out->height = TA_FALLBACK_LINE_H;
    return true;
}

static float geom_line_width(const ush_text_area_ops *ops, const char *text, size_t len) {
    if (text == NULL || len == 0U) {
        return 0.0f;
    }
    if (ops != NULL && ops->caret != NULL && len <= (size_t)UINT32_MAX) {
        umber_text_caret_rect cr = {0};
        if (ops->caret(ops->userdata, text, (uint32_t)len, (uint32_t)len, &cr)) {
            return cr.x;
        }
    }
    if (ops != NULL && ops->measure != NULL && len <= (size_t)UINT32_MAX) {
        umber_extent ext = ops->measure(ops->userdata, text, (uint32_t)len, 0.0f, NULL, 0U);
        return ext.width;
    }
    umber_text_caret_rect cr = {0};
    (void)geom_caret(NULL, text, len, len, &cr);
    return cr.x;
}

static float probe_default_line_height(const ush_text_area_ops *ops) {
    if (ops != NULL && ops->measure != NULL) {
        umber_extent ext = ops->measure(ops->userdata, "M", 1U, 0.0f, NULL, 0U);
        if (ext.line > 0.0f) {
            return ext.line;
        }
    }
    if (ops != NULL && ops->caret != NULL) {
        umber_text_caret_rect cr = {0};
        if (ops->caret(ops->userdata, "", 0U, 0U, &cr) && cr.height > 0.0f) {
            return cr.height;
        }
    }
    return TA_FALLBACK_LINE_H;
}

static bool push_line(ush_text_area *ta, ush_text_area_line line) {
    if (ta->line_count >= ta->line_cap) {
        size_t ncap = (ta->line_cap == 0U) ? 16U : ta->line_cap;
        if (ta->line_cap > 0U) {
            if (ncap > SIZE_MAX / 2U) {
                return false;
            }
            ncap *= 2U;
        }
        if (ncap > SIZE_MAX / sizeof *ta->lines) {
            return false;
        }
        ush_text_area_line *nl = realloc(ta->lines, ncap * sizeof *nl);
        if (nl == NULL) {
            return false;
        }
        ta->lines = nl;
        ta->line_cap = ncap;
    }
    ta->lines[ta->line_count++] = line;
    return true;
}

static bool ensure_breaks_scratch(ush_text_area *ta, uint32_t need) {
    if (need <= ta->breaks_cap) {
        return true;
    }
    size_t ncap = (ta->breaks_cap == 0U) ? 32U : (size_t)ta->breaks_cap;
    while (ncap < (size_t)need) {
        if (ncap > (size_t)UINT32_MAX / 2U) {
            ncap = (size_t)need;
            break;
        }
        ncap *= 2U;
    }
    if (ncap > SIZE_MAX / sizeof *ta->breaks_scratch) {
        return false;
    }
    uint32_t *nb = realloc(ta->breaks_scratch, ncap * sizeof *nb);
    if (nb == NULL) {
        return false;
    }
    ta->breaks_scratch = nb;
    ta->breaks_cap = (uint32_t)ncap;
    return true;
}

static void wrap_paragraph_fallback(ush_text_area *ta, const char *txt, size_t para_start, size_t para_len,
                                    float wrap_w, float lh, float *io_y) {
    size_t line_start = 0U;
    while (line_start < para_len) {
        size_t pos = line_start;
        size_t last_space_end = 0U;
        float line_w = 0.0f;
        float w_at_space = 0.0f;
        while (pos < para_len) {
            size_t next = umber_grapheme_next(txt + para_start, para_len, pos);
            if (next <= pos) {
                next = pos + 1U;
            }
            float nw = line_w + TA_FALLBACK_CHAR_W;
            if (wrap_w > 0.0f && nw > wrap_w && pos > line_start) {
                break;
            }
            line_w = nw;
            pos = next;
            if (txt[para_start + pos - 1U] == ' ' || txt[para_start + pos - 1U] == '\t') {
                last_space_end = pos;
                w_at_space = line_w;
            }
        }
        size_t line_end = pos;
        float final_w = line_w;
        if (line_end < para_len && last_space_end > line_start) {
            line_end = last_space_end;
            final_w = w_at_space;
        }
        ush_text_area_line ln = {
            .byte_start = para_start + line_start,
            .byte_end = para_start + line_end,
            .y = *io_y,
            .height = lh,
            .width = final_w,
            .hard_break = (line_end >= para_len),
        };
        if (!push_line(ta, ln)) {
            return;
        }
        *io_y += lh;
        line_start = line_end;
    }
}

static void wrap_paragraph_measured(ush_text_area *ta, const ush_text_area_ops *ops, const char *txt, size_t para_start,
                                    size_t para_len, float wrap_w, float default_lh, float *io_y) {
    if (ta->breaks_cap == 0U) {
        (void)ensure_breaks_scratch(ta, 32U);
    }
    umber_extent ext =
        ops->measure(ops->userdata, txt + para_start, (uint32_t)para_len, wrap_w, ta->breaks_scratch, ta->breaks_cap);
    if (ext.breaks > ta->breaks_cap && ensure_breaks_scratch(ta, ext.breaks)) {
        ext = ops->measure(ops->userdata, txt + para_start, (uint32_t)para_len, wrap_w, ta->breaks_scratch,
                           ta->breaks_cap);
    }
    float lh = ext.line > 0.0f ? ext.line : default_lh;
    uint32_t bcount = ext.breaks <= ta->breaks_cap ? ext.breaks : ta->breaks_cap;
    for (uint32_t k = 0U; k <= bcount; k++) {
        size_t rel_s = (k == 0U) ? 0U : (size_t)ta->breaks_scratch[k - 1U];
        size_t rel_e = (k < bcount) ? (size_t)ta->breaks_scratch[k] : para_len;
        if (rel_s > para_len) {
            rel_s = para_len;
        }
        if (rel_e > para_len) {
            rel_e = para_len;
        }
        if (rel_e < rel_s) {
            rel_e = rel_s;
        }
        float lw = (bcount == 0U) ? ext.width : geom_line_width(ops, txt + para_start + rel_s, rel_e - rel_s);
        ush_text_area_line ln = {
            .byte_start = para_start + rel_s,
            .byte_end = para_start + rel_e,
            .y = *io_y,
            .height = lh,
            .width = lw,
            .hard_break = (k == bcount),
        };
        if (!push_line(ta, ln)) {
            return;
        }
        *io_y += lh;
    }
}

static bool layout_cache_matches(const ush_text_area *ta, float viewport_w, const ush_text_area_ops *ops) {
    if (!ta->layout_valid || ta->layout_rev != ta->text_rev || ta->layout_viewport_w != viewport_w) {
        return false;
    }
    umber_extent (*mfn)(void *, const char *, uint32_t, float, uint32_t *, uint32_t) =
        ops != NULL ? ops->measure : NULL;
    bool (*cfn)(void *, const char *, uint32_t, uint32_t, umber_text_caret_rect *) = ops != NULL ? ops->caret : NULL;
    void *ud = ops != NULL ? ops->userdata : NULL;
    if (ta->layout_measure_fn != mfn || ta->layout_caret_fn != cfn || ta->layout_userdata != ud) {
        return false;
    }
    if (ta->layout_is_umber && ud != NULL) {
        const ush_text_measure_umber_ctx *ctx = ud;
        if (ctx->core != ta->layout_umber_ctx.core || ctx->size != ta->layout_umber_ctx.size ||
            ctx->weight != ta->layout_umber_ctx.weight || ctx->family != ta->layout_umber_ctx.family) {
            return false;
        }
    }
    return true;
}

static void store_layout_cache_key(ush_text_area *ta, float viewport_w, const ush_text_area_ops *ops) {
    ta->layout_valid = true;
    ta->layout_rev = ta->text_rev;
    ta->layout_viewport_w = viewport_w;
    ta->layout_measure_fn = ops != NULL ? ops->measure : NULL;
    ta->layout_caret_fn = ops != NULL ? ops->caret : NULL;
    ta->layout_userdata = ops != NULL ? ops->userdata : NULL;
    ta->layout_is_umber = (ta->layout_measure_fn == umber_area_measure && ta->layout_userdata != NULL);
    if (ta->layout_is_umber) {
        ta->layout_umber_ctx = *(const ush_text_measure_umber_ctx *)ta->layout_userdata;
    } else {
        ta->layout_umber_ctx = (ush_text_measure_umber_ctx){0};
    }
}

void ush_text_area_ensure_layout(ush_text_area *ta, float viewport_w, const ush_text_area_ops *ops) {
    if (ta == NULL) {
        return;
    }
    float wrap_w = (isfinite(viewport_w) && viewport_w > 0.0f) ? viewport_w : 0.0f;
    if (layout_cache_matches(ta, wrap_w, ops)) {
        return;
    }
    ta->line_count = 0U;
    ta->default_line_height = probe_default_line_height(ops);
    const char *txt = ta->text != NULL ? ta->text : "";
    float cur_y = 0.0f;
    size_t pos = 0U;
    for (;;) {
        size_t para_start = pos;
        while (pos < ta->len && txt[pos] != '\n') {
            pos++;
        }
        size_t para_len = pos - para_start;
        if (para_len == 0U) {
            ush_text_area_line ln = {
                .byte_start = para_start,
                .byte_end = para_start,
                .y = cur_y,
                .height = ta->default_line_height,
                .width = 0.0f,
                .hard_break = true,
            };
            (void)push_line(ta, ln);
            cur_y += ta->default_line_height;
        } else if (ops != NULL && ops->measure != NULL && para_len <= (size_t)UINT32_MAX) {
            wrap_paragraph_measured(ta, ops, txt, para_start, para_len, wrap_w, ta->default_line_height, &cur_y);
        } else {
            wrap_paragraph_fallback(ta, txt, para_start, para_len, wrap_w, ta->default_line_height, &cur_y);
        }
        if (pos < ta->len && txt[pos] == '\n') {
            pos++;
            continue;
        }
        break;
    }
    ta->content_height = cur_y;
    store_layout_cache_key(ta, wrap_w, ops);
}

static size_t find_caret_line(const ush_text_area *ta) {
    if (ta->line_count == 0U) {
        return 0U;
    }
    size_t caret = ta->caret <= ta->len ? ta->caret : ta->len;
    size_t lo = 0U;
    size_t hi = ta->line_count;
    while (lo + 1U < hi) {
        size_t mid = lo + (hi - lo) / 2U;
        if (ta->lines[mid].byte_start <= caret) {
            lo = mid;
        } else {
            hi = mid;
        }
    }
    if (ta->caret_affinity_end && lo > 0U && caret == ta->lines[lo].byte_start &&
        ta->lines[lo - 1U].byte_end == caret && !ta->lines[lo - 1U].hard_break) {
        return lo - 1U;
    }
    return lo;
}

static size_t find_line_at_y(const ush_text_area *ta, float content_y) {
    if (ta->line_count == 0U || content_y <= 0.0f) {
        return 0U;
    }
    size_t lo = 0U;
    size_t hi = ta->line_count - 1U;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2U;
        if (content_y < ta->lines[mid].y + ta->lines[mid].height) {
            hi = mid;
        } else {
            lo = mid + 1U;
        }
    }
    return lo;
}

static float clamp_scroll_y(const ush_text_area *ta, float sy, float viewport_h) {
    if (!isfinite(sy) || sy < 0.0f) {
        return 0.0f;
    }
    if (!isfinite(viewport_h) || viewport_h <= 0.0f) {
        return sy;
    }
    float max_scroll = ta->content_height - viewport_h;
    if (max_scroll < 0.0f) {
        max_scroll = 0.0f;
    }
    return sy > max_scroll ? max_scroll : sy;
}

static void paragraph_bounds(const char *txt, size_t len, size_t offset, size_t *out_start, size_t *out_end) {
    if (offset > len) {
        offset = len;
    }
    size_t s = offset;
    while (s > 0U && txt[s - 1U] != '\n') {
        s--;
    }
    size_t e = offset;
    while (e < len && txt[e] != '\n') {
        e++;
    }
    *out_start = s;
    *out_end = e;
}

static float caret_x_on_line(const ush_text_area *ta, size_t line_idx, const ush_text_area_ops *ops) {
    if (line_idx >= ta->line_count) {
        return 0.0f;
    }
    const ush_text_area_line *ln = &ta->lines[line_idx];
    size_t slice_len = ln->byte_end - ln->byte_start;
    size_t rel = (ta->caret > ln->byte_start) ? (ta->caret - ln->byte_start) : 0U;
    if (rel > slice_len) {
        rel = slice_len;
    }
    const char *txt = ta->text != NULL ? ta->text : "";
    umber_text_caret_rect cr = {0};
    (void)geom_caret(ops, txt + ln->byte_start, slice_len, rel, &cr);
    return cr.x;
}

static size_t hit_line(const ush_text_area *ta, size_t line_idx, float local_x, const ush_text_area_ops *ops,
                       bool *out_affinity_end) {
    if (line_idx >= ta->line_count) {
        if (out_affinity_end != NULL) {
            *out_affinity_end = false;
        }
        return ta->len;
    }
    const ush_text_area_line *ln = &ta->lines[line_idx];
    size_t slice_len = ln->byte_end - ln->byte_start;
    const char *txt = ta->text != NULL ? ta->text : "";
    umber_text_hit_result hit = {0};
    (void)geom_hit(ops, txt + ln->byte_start, slice_len, local_x, &hit);
    size_t rel = umber_grapheme_snap(txt + ln->byte_start, slice_len, (size_t)hit.byte_offset);
    if (out_affinity_end != NULL) {
        *out_affinity_end = (!ln->hard_break && rel == slice_len && slice_len > 0U);
    }
    return ln->byte_start + rel;
}

static bool delete_range_raw(ush_text_area *ta, size_t start, size_t end) {
    if (end <= start || end > ta->len || ta->text == NULL) {
        return false;
    }
    size_t tail = ta->len - end;
    if (tail > 0U) {
        memmove(ta->text + start, ta->text + end, tail);
    }
    ta->len -= (end - start);
    ta->text[ta->len] = '\0';
    ta->caret = start;
    ta->anchor = start;
    ta->caret_affinity_end = false;
    ta->has_preferred_x = false;
    invalidate_layout(ta);
    return true;
}

ush_status ush_text_area_open(ush_text_area **out) {
    if (out == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    ush_text_area *ta = calloc(1U, sizeof *ta);
    if (ta == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    ush_status st = reserve_buf(&ta->text, &ta->cap, 0U);
    if (st != USH_OK) {
        ush_text_area_close(ta);
        return st;
    }
    ta->text[0] = '\0';
    ta->default_line_height = TA_FALLBACK_LINE_H;
    *out = ta;
    return USH_OK;
}

void ush_text_area_close(ush_text_area *ta) {
    if (ta == NULL) {
        return;
    }
    free(ta->text);
    free(ta->lines);
    free(ta->breaks_scratch);
    free_undo_stack(&ta->undo_stack, &ta->undo_count, &ta->undo_cap);
    free_undo_stack(&ta->redo_stack, &ta->redo_count, &ta->redo_cap);
    free(ta);
}

ush_text_view ush_text_area_text(const ush_text_area *ta) {
    if (ta == NULL || ta->text == NULL) {
        return ush_text_view_make("", 0U);
    }
    return ush_text_view_make(ta->text, ta->len);
}

size_t ush_text_area_caret(const ush_text_area *ta) {
    return ta != NULL ? ta->caret : 0U;
}

size_t ush_text_area_anchor(const ush_text_area *ta) {
    return ta != NULL ? ta->anchor : 0U;
}

bool ush_text_area_has_selection(const ush_text_area *ta) {
    return ta != NULL && ta->caret != ta->anchor;
}

void ush_text_area_selection_range(const ush_text_area *ta, size_t *out_start, size_t *out_end) {
    if (ta == NULL) {
        if (out_start != NULL) {
            *out_start = 0U;
        }
        if (out_end != NULL) {
            *out_end = 0U;
        }
        return;
    }
    size_t a = ta->anchor <= ta->len ? ta->anchor : ta->len;
    size_t b = ta->caret <= ta->len ? ta->caret : ta->len;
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

bool ush_text_area_is_focused(const ush_text_area *ta) {
    return ta != NULL && ta->focused;
}

uint64_t ush_text_area_caret_reset_ms(const ush_text_area *ta) {
    return ta != NULL ? ta->caret_reset_ms : 0ULL;
}

float ush_text_area_scroll_y(const ush_text_area *ta) {
    return ta != NULL ? ta->scroll_y : 0.0f;
}

void ush_text_area_set_scroll_y(ush_text_area *ta, float scroll_y, float viewport_h) {
    if (ta == NULL) {
        return;
    }
    ta->scroll_y = clamp_scroll_y(ta, scroll_y, viewport_h);
}

float ush_text_area_content_height(const ush_text_area *ta) {
    return ta != NULL ? ta->content_height : 0.0f;
}

ush_status ush_text_area_set_text(ush_text_area *ta, const char *utf8, size_t len) {
    if (ta == NULL || (utf8 == NULL && len > 0U)) {
        return USH_ERR_INVALID_ARG;
    }
    char *clean = NULL;
    size_t clean_len = 0U;
    ush_status st = sanitize_multiline_alloc(utf8 != NULL ? utf8 : "", len, &clean, &clean_len);
    if (st != USH_OK) {
        return st;
    }
    st = reserve_buf(&ta->text, &ta->cap, clean_len);
    if (st != USH_OK) {
        free(clean);
        return st;
    }
    if (clean_len > 0U) {
        memcpy(ta->text, clean, clean_len);
    }
    ta->text[clean_len] = '\0';
    ta->len = clean_len;
    ta->caret = clean_len;
    ta->anchor = clean_len;
    ta->caret_affinity_end = false;
    ta->scroll_y = 0.0f;
    ta->dragging = false;
    ta->has_preferred_x = false;
    ta->last_edit_kind = USH_TA_EDIT_OTHER;
    ta->last_edit_caret = clean_len;
    invalidate_layout(ta);
    free_undo_stack(&ta->undo_stack, &ta->undo_count, &ta->undo_cap);
    free_undo_stack(&ta->redo_stack, &ta->redo_count, &ta->redo_cap);
    free(clean);
    return USH_OK;
}

ush_status ush_text_area_clear(ush_text_area *ta, bool *out_changed) {
    if (ta == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    if (ta->len == 0U) {
        ta->caret = 0U;
        ta->anchor = 0U;
        ta->caret_affinity_end = false;
        ta->scroll_y = 0.0f;
        ta->has_preferred_x = false;
        if (out_changed != NULL) {
            *out_changed = false;
        }
        return USH_OK;
    }
    record_undo_checkpoint(ta, USH_TA_EDIT_OTHER, 0ULL, false);
    if (ta->text != NULL) {
        ta->text[0] = '\0';
    }
    ta->len = 0U;
    ta->caret = 0U;
    ta->anchor = 0U;
    ta->caret_affinity_end = false;
    ta->scroll_y = 0.0f;
    ta->has_preferred_x = false;
    ta->last_edit_caret = 0U;
    invalidate_layout(ta);
    if (out_changed != NULL) {
        *out_changed = true;
    }
    return USH_OK;
}

void ush_text_area_select_all(ush_text_area *ta) {
    if (ta == NULL) {
        return;
    }
    ta->anchor = 0U;
    ta->caret = ta->len;
    ta->caret_affinity_end = false;
    ta->has_preferred_x = false;
    ta->last_edit_kind = USH_TA_EDIT_OTHER;
}

void ush_text_area_set_focused(ush_text_area *ta, bool focused, uint64_t now_ms) {
    if (ta == NULL || ta->focused == focused) {
        return;
    }
    ta->focused = focused;
    if (focused) {
        ta->caret_reset_ms = now_ms;
    } else {
        ta->dragging = false;
    }
}

void ush_text_area_ensure_caret_visible(ush_text_area *ta, float viewport_w, float viewport_h,
                                        const ush_text_area_ops *ops) {
    if (ta == NULL) {
        return;
    }
    ush_text_area_ensure_layout(ta, viewport_w, ops);
    if (!isfinite(viewport_h) || viewport_h <= 1.0f || ta->line_count == 0U) {
        return;
    }
    size_t idx = find_caret_line(ta);
    const ush_text_area_line *ln = &ta->lines[idx];
    if (ln->y < ta->scroll_y) {
        ta->scroll_y = ln->y;
    } else if (ln->y + ln->height > ta->scroll_y + viewport_h) {
        ta->scroll_y = (ln->y + ln->height) - viewport_h;
    }
    ta->scroll_y = clamp_scroll_y(ta, ta->scroll_y, viewport_h);
}

static ush_status insert_utf8_internal(ush_text_area *ta, const char *utf8, size_t len, uint64_t now_ms,
                                       float viewport_w, float viewport_h, const ush_text_area_ops *ops, bool is_paste,
                                       bool *out_changed) {
    if (ta == NULL || (utf8 == NULL && len > 0U)) {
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
    ush_status st = sanitize_multiline_alloc(utf8, len, &clean, &clean_len);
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
    ush_text_area_selection_range(ta, &sel_s, &sel_e);
    size_t kept = ta->len - (sel_e - sel_s);
    if (kept > SIZE_MAX - clean_len) {
        free(clean);
        return USH_ERR_OVERFLOW;
    }
    st = reserve_buf(&ta->text, &ta->cap, kept + clean_len);
    if (st != USH_OK) {
        free(clean);
        return st;
    }

    bool had_sel = (sel_e > sel_s);
    bool single_grapheme = (umber_grapheme_next(clean, clean_len, 0U) == clean_len);
    bool is_break_char = (clean_len == 1U && (clean[0] == ' ' || clean[0] == '\n' || clean[0] == '\t'));
    uint8_t kind =
        (!is_paste && !had_sel && single_grapheme && !is_break_char) ? USH_TA_EDIT_TYPING : USH_TA_EDIT_OTHER;
    record_undo_checkpoint(ta, kind, now_ms, kind == USH_TA_EDIT_TYPING);

    size_t tail = ta->len - sel_e;
    if (tail > 0U && sel_s + clean_len != sel_e) {
        memmove(ta->text + sel_s + clean_len, ta->text + sel_e, tail);
    }
    memcpy(ta->text + sel_s, clean, clean_len);
    ta->len = kept + clean_len;
    ta->text[ta->len] = '\0';
    ta->caret = sel_s + clean_len;
    ta->anchor = ta->caret;
    ta->caret_affinity_end = false;
    ta->has_preferred_x = false;
    ta->last_edit_caret = ta->caret;
    ta->caret_reset_ms = now_ms;
    invalidate_layout(ta);
    free(clean);

    ush_text_area_ensure_caret_visible(ta, viewport_w, viewport_h, ops);
    if (out_changed != NULL) {
        *out_changed = true;
    }
    return USH_OK;
}

ush_status ush_text_area_insert_utf8(ush_text_area *ta, const char *utf8, size_t len, uint64_t now_ms, float viewport_w,
                                     float viewport_h, const ush_text_area_ops *ops, bool *out_changed) {
    return insert_utf8_internal(ta, utf8, len, now_ms, viewport_w, viewport_h, ops, false, out_changed);
}

static ush_status apply_history_transfer(ush_text_area *ta, ta_undo_entry **from_stack, size_t *from_count,
                                         ta_undo_entry **to_stack, size_t *to_count, size_t *to_cap, uint64_t now_ms,
                                         float viewport_w, float viewport_h, const ush_text_area_ops *ops,
                                         bool *out_changed) {
    if (ta == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    if (*from_count == 0U) {
        if (out_changed != NULL) {
            *out_changed = false;
        }
        return USH_OK;
    }
    ta_undo_entry e = (*from_stack)[*from_count - 1U];
    ush_status st = reserve_buf(&ta->text, &ta->cap, e.len);
    if (st != USH_OK) {
        return st;
    }
    const char *cur = ta->text != NULL ? ta->text : "";
    st = push_undo_entry(to_stack, to_count, to_cap, cur, ta->len, ta->caret, ta->anchor);
    if (st != USH_OK) {
        return st;
    }
    (*from_count)--;
    if (e.len > 0U && e.text != NULL) {
        memcpy(ta->text, e.text, e.len);
    }
    ta->text[e.len] = '\0';
    ta->len = e.len;
    ta->caret = e.caret <= ta->len ? e.caret : ta->len;
    ta->anchor = e.anchor <= ta->len ? e.anchor : ta->len;
    ta->caret_affinity_end = false;
    ta->has_preferred_x = false;
    ta->last_edit_kind = USH_TA_EDIT_OTHER;
    ta->last_edit_caret = ta->caret;
    ta->caret_reset_ms = now_ms;
    invalidate_layout(ta);
    free(e.text);
    ush_text_area_ensure_caret_visible(ta, viewport_w, viewport_h, ops);
    if (out_changed != NULL) {
        *out_changed = true;
    }
    return USH_OK;
}

ush_status ush_text_area_undo(ush_text_area *ta, uint64_t now_ms, float viewport_w, float viewport_h,
                              const ush_text_area_ops *ops, bool *out_changed) {
    if (ta == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    return apply_history_transfer(ta, &ta->undo_stack, &ta->undo_count, &ta->redo_stack, &ta->redo_count, &ta->redo_cap,
                                  now_ms, viewport_w, viewport_h, ops, out_changed);
}

ush_status ush_text_area_redo(ush_text_area *ta, uint64_t now_ms, float viewport_w, float viewport_h,
                              const ush_text_area_ops *ops, bool *out_changed) {
    if (ta == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    return apply_history_transfer(ta, &ta->redo_stack, &ta->redo_count, &ta->undo_stack, &ta->undo_count, &ta->undo_cap,
                                  now_ms, viewport_w, viewport_h, ops, out_changed);
}

ush_status ush_text_area_copy(const ush_text_area *ta, const ush_clipboard_ops *clip) {
    if (ta == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    if (clip == NULL || clip->set_text == NULL) {
        return USH_ERR_UNAVAILABLE;
    }
    if (!ush_text_area_has_selection(ta) || ta->text == NULL) {
        return USH_OK;
    }
    size_t s = 0U;
    size_t e = 0U;
    ush_text_area_selection_range(ta, &s, &e);
    if (e <= s) {
        return USH_OK;
    }
    return clip->set_text(clip->userdata, ta->text + s, e - s);
}

ush_status ush_text_area_cut(ush_text_area *ta, const ush_clipboard_ops *clip, uint64_t now_ms, float viewport_w,
                             float viewport_h, const ush_text_area_ops *ops, bool *out_changed) {
    if (ta == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    if (!ush_text_area_has_selection(ta)) {
        if (out_changed != NULL) {
            *out_changed = false;
        }
        return USH_OK;
    }
    if (clip != NULL && clip->set_text != NULL) {
        ush_status st = ush_text_area_copy(ta, clip);
        if (st != USH_OK) {
            return st;
        }
    }
    size_t s = 0U;
    size_t e = 0U;
    ush_text_area_selection_range(ta, &s, &e);
    record_undo_checkpoint(ta, USH_TA_EDIT_OTHER, now_ms, false);
    bool deleted = delete_range_raw(ta, s, e);
    ta->last_edit_caret = ta->caret;
    ta->caret_reset_ms = now_ms;
    ush_text_area_ensure_caret_visible(ta, viewport_w, viewport_h, ops);
    if (out_changed != NULL) {
        *out_changed = deleted;
    }
    return USH_OK;
}

ush_status ush_text_area_paste(ush_text_area *ta, const ush_clipboard_ops *clip, uint64_t now_ms, float viewport_w,
                               float viewport_h, const ush_text_area_ops *ops, bool *out_changed) {
    if (ta == NULL) {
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
        st = insert_utf8_internal(ta, utf8, clen, now_ms, viewport_w, viewport_h, ops, true, &changed);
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

static bool delete_backward_or_forward(ush_text_area *ta, bool forward, bool word, uint64_t now_ms, float viewport_w,
                                       float viewport_h, const ush_text_area_ops *ops) {
    size_t s = 0U;
    size_t e = 0U;
    ush_text_area_selection_range(ta, &s, &e);
    const char *txt = ta->text != NULL ? ta->text : "";
    bool changed = false;

    if (e > s) {
        record_undo_checkpoint(ta, USH_TA_EDIT_OTHER, now_ms, false);
        changed = delete_range_raw(ta, s, e);
    } else if (!forward && ta->caret > 0U) {
        size_t prev = word ? umber_word_prev(txt, ta->len, ta->caret) : umber_grapheme_prev(txt, ta->len, ta->caret);
        if (prev < ta->caret) {
            record_undo_checkpoint(ta, word ? USH_TA_EDIT_OTHER : USH_TA_EDIT_BACKSPACE, now_ms, !word);
            changed = delete_range_raw(ta, prev, ta->caret);
        }
    } else if (forward && ta->caret < ta->len) {
        size_t next = word ? umber_word_next(txt, ta->len, ta->caret) : umber_grapheme_next(txt, ta->len, ta->caret);
        if (next > ta->caret) {
            record_undo_checkpoint(ta, word ? USH_TA_EDIT_OTHER : USH_TA_EDIT_DELETE, now_ms, !word);
            changed = delete_range_raw(ta, ta->caret, next);
        }
    }
    if (changed) {
        ta->last_edit_caret = ta->caret;
        ta->caret_reset_ms = now_ms;
        ush_text_area_ensure_caret_visible(ta, viewport_w, viewport_h, ops);
    }
    return changed;
}

static void move_vertical(ush_text_area *ta, int delta_lines, bool shift, float viewport_w, float viewport_h,
                          const ush_text_area_ops *ops) {
    ush_text_area_ensure_layout(ta, viewport_w, ops);
    if (ta->line_count == 0U) {
        return;
    }
    size_t cur_line = find_caret_line(ta);
    if (!ta->has_preferred_x) {
        ta->preferred_x = caret_x_on_line(ta, cur_line, ops);
        ta->has_preferred_x = true;
    }
    size_t target = cur_line;
    if (delta_lines < 0) {
        size_t up = (size_t)(-(int64_t)delta_lines);
        target = (up >= cur_line) ? 0U : (cur_line - up);
    } else if (delta_lines > 0) {
        size_t dn = (size_t)delta_lines;
        target = (cur_line + dn >= ta->line_count) ? (ta->line_count - 1U) : (cur_line + dn);
    }
    if (target != cur_line) {
        bool aff = false;
        ta->caret = hit_line(ta, target, ta->preferred_x, ops, &aff);
        ta->caret_affinity_end = aff;
    }
    if (!shift) {
        ta->anchor = ta->caret;
    }
    ta->last_edit_kind = USH_TA_EDIT_OTHER;
    ush_text_area_ensure_caret_visible(ta, viewport_w, viewport_h, ops);
}

static bool handle_ctrl_key(ush_text_area *ta, ush_key key, bool shift, const ush_clipboard_ops *clip, uint64_t now_ms,
                            float viewport_w, float viewport_h, const ush_text_area_ops *ops, bool *out_changed) {
    const char *txt = ta->text != NULL ? ta->text : "";
    bool ch = false;
    switch (key) {
    case USH_KEY_A:
        ush_text_area_select_all(ta);
        ta->caret_reset_ms = now_ms;
        ush_text_area_ensure_caret_visible(ta, viewport_w, viewport_h, ops);
        return true;
    case USH_KEY_C:
        (void)ush_text_area_copy(ta, clip);
        return true;
    case USH_KEY_X:
        (void)ush_text_area_cut(ta, clip, now_ms, viewport_w, viewport_h, ops, &ch);
        *out_changed = ch;
        return true;
    case USH_KEY_V:
        (void)ush_text_area_paste(ta, clip, now_ms, viewport_w, viewport_h, ops, &ch);
        *out_changed = ch;
        return true;
    case USH_KEY_Z:
        if (shift) {
            (void)ush_text_area_redo(ta, now_ms, viewport_w, viewport_h, ops, &ch);
        } else {
            (void)ush_text_area_undo(ta, now_ms, viewport_w, viewport_h, ops, &ch);
        }
        *out_changed = ch;
        return true;
    case USH_KEY_Y:
        (void)ush_text_area_redo(ta, now_ms, viewport_w, viewport_h, ops, &ch);
        *out_changed = ch;
        return true;
    case USH_KEY_LEFT:
        ta->caret = umber_word_prev(txt, ta->len, ta->caret);
        ta->caret_affinity_end = false;
        ta->has_preferred_x = false;
        if (!shift) {
            ta->anchor = ta->caret;
        }
        ta->last_edit_kind = USH_TA_EDIT_OTHER;
        ta->caret_reset_ms = now_ms;
        ush_text_area_ensure_caret_visible(ta, viewport_w, viewport_h, ops);
        return true;
    case USH_KEY_RIGHT:
        ta->caret = umber_word_next(txt, ta->len, ta->caret);
        ta->caret_affinity_end = false;
        ta->has_preferred_x = false;
        if (!shift) {
            ta->anchor = ta->caret;
        }
        ta->last_edit_kind = USH_TA_EDIT_OTHER;
        ta->caret_reset_ms = now_ms;
        ush_text_area_ensure_caret_visible(ta, viewport_w, viewport_h, ops);
        return true;
    case USH_KEY_HOME:
        ta->caret = 0U;
        ta->caret_affinity_end = false;
        ta->has_preferred_x = false;
        if (!shift) {
            ta->anchor = 0U;
        }
        ta->last_edit_kind = USH_TA_EDIT_OTHER;
        ta->caret_reset_ms = now_ms;
        ush_text_area_ensure_caret_visible(ta, viewport_w, viewport_h, ops);
        return true;
    case USH_KEY_END:
        ta->caret = ta->len;
        ta->caret_affinity_end = false;
        ta->has_preferred_x = false;
        if (!shift) {
            ta->anchor = ta->len;
        }
        ta->last_edit_kind = USH_TA_EDIT_OTHER;
        ta->caret_reset_ms = now_ms;
        ush_text_area_ensure_caret_visible(ta, viewport_w, viewport_h, ops);
        return true;
    case USH_KEY_BACKSPACE:
        *out_changed = delete_backward_or_forward(ta, false, true, now_ms, viewport_w, viewport_h, ops);
        return true;
    case USH_KEY_DELETE:
        *out_changed = delete_backward_or_forward(ta, true, true, now_ms, viewport_w, viewport_h, ops);
        return true;
    default:
        return false;
    }
}

static bool handle_nav_key(ush_text_area *ta, ush_key key, bool shift, uint64_t now_ms, float viewport_w,
                           float viewport_h, const ush_text_area_ops *ops) {
    const char *txt = ta->text != NULL ? ta->text : "";
    size_t s = 0U;
    size_t e = 0U;
    switch (key) {
    case USH_KEY_LEFT:
        ush_text_area_selection_range(ta, &s, &e);
        if (!shift && e > s) {
            ta->caret = s;
            ta->anchor = s;
        } else if (ta->caret > 0U) {
            ta->caret = umber_grapheme_prev(txt, ta->len, ta->caret);
            if (!shift) {
                ta->anchor = ta->caret;
            }
        }
        ta->caret_affinity_end = false;
        ta->has_preferred_x = false;
        break;
    case USH_KEY_RIGHT:
        ush_text_area_selection_range(ta, &s, &e);
        if (!shift && e > s) {
            ta->caret = e;
            ta->anchor = e;
        } else if (ta->caret < ta->len) {
            ta->caret = umber_grapheme_next(txt, ta->len, ta->caret);
            if (!shift) {
                ta->anchor = ta->caret;
            }
        }
        ta->caret_affinity_end = false;
        ta->has_preferred_x = false;
        break;
    case USH_KEY_UP:
        ta->caret_reset_ms = now_ms;
        move_vertical(ta, -1, shift, viewport_w, viewport_h, ops);
        return true;
    case USH_KEY_DOWN:
        ta->caret_reset_ms = now_ms;
        move_vertical(ta, 1, shift, viewport_w, viewport_h, ops);
        return true;
    case USH_KEY_PAGE_UP:
    case USH_KEY_PAGE_DOWN: {
        ush_text_area_ensure_layout(ta, viewport_w, ops);
        float lh = ta->default_line_height > 1.0f ? ta->default_line_height : TA_FALLBACK_LINE_H;
        int page = (isfinite(viewport_h) && viewport_h > lh) ? (int)(viewport_h / lh) : 1;
        if (page < 1) {
            page = 1;
        }
        ta->caret_reset_ms = now_ms;
        move_vertical(ta, key == USH_KEY_PAGE_UP ? -page : page, shift, viewport_w, viewport_h, ops);
        return true;
    }
    case USH_KEY_HOME: {
        ush_text_area_ensure_layout(ta, viewport_w, ops);
        size_t idx = find_caret_line(ta);
        ta->caret = (idx < ta->line_count) ? ta->lines[idx].byte_start : 0U;
        ta->caret_affinity_end = false;
        ta->has_preferred_x = false;
        if (!shift) {
            ta->anchor = ta->caret;
        }
        break;
    }
    case USH_KEY_END: {
        ush_text_area_ensure_layout(ta, viewport_w, ops);
        size_t idx = find_caret_line(ta);
        if (idx < ta->line_count) {
            ta->caret = ta->lines[idx].byte_end;
            ta->caret_affinity_end = !ta->lines[idx].hard_break;
        } else {
            ta->caret = ta->len;
            ta->caret_affinity_end = false;
        }
        ta->has_preferred_x = false;
        if (!shift) {
            ta->anchor = ta->caret;
        }
        break;
    }
    default:
        return false;
    }
    ta->last_edit_kind = USH_TA_EDIT_OTHER;
    ta->caret_reset_ms = now_ms;
    ush_text_area_ensure_caret_visible(ta, viewport_w, viewport_h, ops);
    return true;
}

bool ush_text_area_handle_key(ush_text_area *ta, ush_key_event event, const ush_clipboard_ops *clip, uint64_t now_ms,
                              float viewport_w, float viewport_h, const ush_text_area_ops *ops,
                              bool *out_text_changed) {
    if (out_text_changed != NULL) {
        *out_text_changed = false;
    }
    if (ta == NULL || (event.mods & (USH_MOD_ALT | USH_MOD_SUPER)) != 0U) {
        return false;
    }
    bool ctrl = (event.mods & USH_MOD_CTRL) != 0U;
    bool shift = (event.mods & USH_MOD_SHIFT) != 0U;
    bool changed = false;

    if (ctrl) {
        if (event.key == USH_KEY_ENTER) {
            return false;
        }
        bool consumed = handle_ctrl_key(ta, event.key, shift, clip, now_ms, viewport_w, viewport_h, ops, &changed);
        if (out_text_changed != NULL) {
            *out_text_changed = changed;
        }
        return consumed;
    }

    if (event.key == USH_KEY_ENTER) {
        (void)insert_utf8_internal(ta, "\n", 1U, now_ms, viewport_w, viewport_h, ops, false, &changed);
        if (out_text_changed != NULL) {
            *out_text_changed = changed;
        }
        return true;
    }
    if (event.key == USH_KEY_BACKSPACE || event.key == USH_KEY_DELETE) {
        changed =
            delete_backward_or_forward(ta, event.key == USH_KEY_DELETE, false, now_ms, viewport_w, viewport_h, ops);
        if (out_text_changed != NULL) {
            *out_text_changed = changed;
        }
        return true;
    }
    return handle_nav_key(ta, event.key, shift, now_ms, viewport_w, viewport_h, ops);
}

bool ush_text_area_mouse_down(ush_text_area *ta, float local_x, float local_y, float viewport_w, float viewport_h,
                              bool shift, uint64_t now_ms, const ush_text_area_ops *ops) {
    if (ta == NULL) {
        return false;
    }
    ush_text_area_ensure_layout(ta, viewport_w, ops);
    ta->focused = true;
    ta->caret_reset_ms = now_ms;
    ta->last_edit_kind = USH_TA_EDIT_OTHER;
    ta->has_preferred_x = false;

    if (!shift && now_ms >= ta->last_click_ms && (now_ms - ta->last_click_ms) <= TA_MULTICLICK_MS &&
        fabsf(local_x - ta->last_click_x) <= TA_MULTICLICK_SLOP_PX &&
        fabsf(local_y - ta->last_click_y) <= TA_MULTICLICK_SLOP_PX) {
        ta->click_count = (ta->click_count % 3) + 1;
    } else {
        ta->click_count = 1;
    }
    ta->last_click_ms = now_ms;
    ta->last_click_x = local_x;
    ta->last_click_y = local_y;

    size_t line_idx = find_line_at_y(ta, local_y + ta->scroll_y);
    bool aff = false;
    size_t snapped = hit_line(ta, line_idx, local_x, ops, &aff);
    const char *txt = ta->text != NULL ? ta->text : "";

    if (ta->click_count == 1) {
        ta->caret = snapped;
        ta->caret_affinity_end = aff;
        if (!shift) {
            ta->anchor = snapped;
        }
        ta->dragging = true;
    } else if (ta->click_count == 2) {
        size_t ps = 0U;
        size_t pe = 0U;
        paragraph_bounds(txt, ta->len, snapped, &ps, &pe);
        size_t ws = snapped - ps;
        size_t we = snapped - ps;
        umber_word_bounds(txt + ps, pe - ps, snapped - ps, &ws, &we);
        ta->anchor = ps + ws;
        ta->caret = ps + we;
        ta->caret_affinity_end = false;
        ta->dragging = false;
    } else {
        size_t ps = 0U;
        size_t pe = 0U;
        paragraph_bounds(txt, ta->len, snapped, &ps, &pe);
        ta->anchor = ps;
        ta->caret = pe;
        ta->caret_affinity_end = false;
        ta->dragging = false;
    }

    ush_text_area_ensure_caret_visible(ta, viewport_w, viewport_h, ops);
    return true;
}

bool ush_text_area_mouse_move(ush_text_area *ta, float local_x, float local_y, float viewport_w, float viewport_h,
                              const ush_text_area_ops *ops) {
    if (ta == NULL || !ta->dragging) {
        return false;
    }
    ush_text_area_ensure_layout(ta, viewport_w, ops);
    float prev_scroll = ta->scroll_y;
    if (local_y < 0.0f) {
        ta->scroll_y = clamp_scroll_y(ta, ta->scroll_y + local_y * 0.45f, viewport_h);
    } else if (viewport_h > 1.0f && local_y > viewport_h) {
        ta->scroll_y = clamp_scroll_y(ta, ta->scroll_y + (local_y - viewport_h) * 0.45f, viewport_h);
    }

    size_t line_idx = find_line_at_y(ta, local_y + ta->scroll_y);
    bool aff = false;
    size_t snapped = hit_line(ta, line_idx, local_x, ops, &aff);
    if (snapped == ta->caret && aff == ta->caret_affinity_end && ta->scroll_y == prev_scroll) {
        return true;
    }
    ta->caret = snapped;
    ta->caret_affinity_end = aff;
    ta->has_preferred_x = false;
    ush_text_area_ensure_caret_visible(ta, viewport_w, viewport_h, ops);
    return true;
}

bool ush_text_area_mouse_up(ush_text_area *ta) {
    if (ta == NULL || !ta->dragging) {
        return false;
    }
    ta->dragging = false;
    return true;
}

bool ush_text_area_scroll_wheel(ush_text_area *ta, float delta_y, float viewport_h) {
    if (ta == NULL || !isfinite(delta_y)) {
        return false;
    }
    float next = clamp_scroll_y(ta, ta->scroll_y + delta_y, viewport_h);
    if (next == ta->scroll_y) {
        return false;
    }
    ta->scroll_y = next;
    return true;
}

size_t ush_text_area_line_count(const ush_text_area *ta) {
    return ta != NULL ? ta->line_count : 0U;
}

bool ush_text_area_line_at(const ush_text_area *ta, size_t index, ush_text_area_line *out_line) {
    if (ta == NULL || out_line == NULL || index >= ta->line_count) {
        return false;
    }
    *out_line = ta->lines[index];
    return true;
}

bool ush_text_area_caret_rect(ush_text_area *ta, float viewport_w, const ush_text_area_ops *ops, ush_rect *out_rect) {
    if (ta == NULL || out_rect == NULL) {
        return false;
    }
    ush_text_area_ensure_layout(ta, viewport_w, ops);
    if (ta->line_count == 0U) {
        *out_rect = ush_rect_make(0.0f, -ta->scroll_y, 1.0f, ta->default_line_height);
        return true;
    }
    size_t idx = find_caret_line(ta);
    const ush_text_area_line *ln = &ta->lines[idx];
    float cx = caret_x_on_line(ta, idx, ops);
    *out_rect = ush_rect_make(cx, ln->y - ta->scroll_y, 1.0f, ln->height);
    return true;
}

static size_t emit_line_sel_rects(const ush_text_area_ops *ops, const char *slice, size_t slice_len, size_t ls,
                                  size_t le, float line_y, float line_h, ush_rect *out_rects, size_t capacity,
                                  size_t total) {
    if (ops != NULL && ops->selection_rects != NULL && slice_len <= (size_t)UINT32_MAX) {
        umber_text_sel_rect tmp[USH_TA_SEL_BATCH];
        uint32_t need = ops->selection_rects(ops->userdata, slice, (uint32_t)slice_len, (uint32_t)ls, (uint32_t)le, tmp,
                                             (uint32_t)USH_TA_SEL_BATCH);
        umber_text_sel_rect *buf = tmp;
        umber_text_sel_rect *heap = NULL;
        if (need > (uint32_t)USH_TA_SEL_BATCH) {
            heap = malloc((size_t)need * sizeof *heap);
            if (heap != NULL) {
                need = ops->selection_rects(ops->userdata, slice, (uint32_t)slice_len, (uint32_t)ls, (uint32_t)le, heap,
                                            need);
                buf = heap;
            } else {
                need = (uint32_t)USH_TA_SEL_BATCH;
            }
        }
        for (uint32_t i = 0U; i < need; i++) {
            if (out_rects != NULL && total < capacity) {
                float h = buf[i].height > 0.0f ? buf[i].height : line_h;
                out_rects[total] = ush_rect_make(buf[i].x, line_y + buf[i].y, buf[i].width, h);
            }
            total++;
        }
        free(heap);
        return total;
    }
    umber_text_caret_rect cs = {0};
    umber_text_caret_rect ce = {0};
    (void)geom_caret(ops, slice, slice_len, ls, &cs);
    (void)geom_caret(ops, slice, slice_len, le, &ce);
    float x0 = cs.x < ce.x ? cs.x : ce.x;
    float w = fabsf(ce.x - cs.x);
    if (w > 0.0f) {
        if (out_rects != NULL && total < capacity) {
            out_rects[total] = ush_rect_make(x0, line_y, w, line_h);
        }
        total++;
    }
    return total;
}

size_t ush_text_area_selection_rects(ush_text_area *ta, float viewport_w, float viewport_h,
                                     const ush_text_area_ops *ops, ush_rect *out_rects, size_t capacity) {
    if (ta == NULL || !ush_text_area_has_selection(ta) || !isfinite(viewport_h) || viewport_h <= 0.0f) {
        return 0U;
    }
    ush_text_area_ensure_layout(ta, viewport_w, ops);
    if (ta->line_count == 0U) {
        return 0U;
    }
    size_t sel_s = 0U;
    size_t sel_e = 0U;
    ush_text_area_selection_range(ta, &sel_s, &sel_e);
    const char *txt = ta->text != NULL ? ta->text : "";

    size_t first = find_line_at_y(ta, ta->scroll_y);
    float vis_bottom = ta->scroll_y + viewport_h;
    size_t total = 0U;
    for (size_t i = first; i < ta->line_count; i++) {
        const ush_text_area_line *ln = &ta->lines[i];
        if (ln->y >= vis_bottom) {
            break;
        }
        if (ln->y + ln->height <= ta->scroll_y) {
            continue;
        }
        if (ln->byte_end < sel_s) {
            continue;
        }
        if (ln->byte_start > sel_e) {
            break;
        }
        float vy = ln->y - ta->scroll_y;
        size_t slice_len = ln->byte_end - ln->byte_start;
        if (slice_len == 0U) {
            if (sel_s <= ln->byte_start && ln->byte_end < sel_e) {
                if (out_rects != NULL && total < capacity) {
                    out_rects[total] = ush_rect_make(0.0f, vy, TA_EMPTY_LINE_SEL_W, ln->height);
                }
                total++;
            }
            continue;
        }
        size_t ls = (sel_s > ln->byte_start) ? (sel_s - ln->byte_start) : 0U;
        size_t le = (sel_e < ln->byte_end) ? (sel_e - ln->byte_start) : slice_len;
        if (le > ls) {
            total = emit_line_sel_rects(ops, txt + ln->byte_start, slice_len, ls, le, vy, ln->height, out_rects,
                                        capacity, total);
        } else if (ln->hard_break && sel_s <= ln->byte_end && sel_e > ln->byte_end) {
            if (out_rects != NULL && total < capacity) {
                out_rects[total] = ush_rect_make(ln->width, vy, TA_EMPTY_LINE_SEL_W, ln->height);
            }
            total++;
        }
    }
    return total;
}
