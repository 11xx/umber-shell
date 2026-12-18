#define _POSIX_C_SOURCE 200809L

#include <umber-shell/controls.h>

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

typedef struct mock_clipboard {
    char buf[1024];
    size_t len;
} mock_clipboard;

static ush_status mock_clip_get(void *userdata, char **out_utf8, size_t *out_len) {
    mock_clipboard *mc = userdata;
    char *copy = malloc(mc->len + 1U);
    if (copy == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    if (mc->len > 0U) {
        memcpy(copy, mc->buf, mc->len);
    }
    copy[mc->len] = '\0';
    *out_utf8 = copy;
    *out_len = mc->len;
    return USH_OK;
}

static ush_status mock_clip_set(void *userdata, const char *utf8, size_t len) {
    mock_clipboard *mc = userdata;
    if (len >= sizeof mc->buf) {
        return USH_ERR_CAPACITY;
    }
    if (len > 0U) {
        memcpy(mc->buf, utf8, len);
    }
    mc->buf[len] = '\0';
    mc->len = len;
    return USH_OK;
}

static void mock_clip_free(void *userdata, char *utf8) {
    (void)userdata;
    free(utf8);
}

typedef struct counting_single_ops {
    uint32_t hit_calls;
    uint32_t caret_calls;
    uint32_t end_caret_calls;
} counting_single_ops;

static bool count_single_hit(void *userdata, const char *text, uint32_t length, float x, umber_text_hit_result *out) {
    counting_single_ops *c = userdata;
    c->hit_calls++;
    (void)text;
    float clamped = x < 0.0f ? 0.0f : x;
    uint32_t off = (uint32_t)(clamped / 8.0f + 0.5f);
    if (off > length) {
        off = length;
    }
    out->byte_offset = off;
    out->caret_x = (float)off * 8.0f;
    out->trailing = false;
    return true;
}

static bool count_single_caret(void *userdata, const char *text, uint32_t length, uint32_t byte_offset,
                               umber_text_caret_rect *out) {
    counting_single_ops *c = userdata;
    c->caret_calls++;
    if (byte_offset == length) {
        c->end_caret_calls++;
    }
    (void)text;
    out->x = (float)byte_offset * 8.0f;
    out->y = 0.0f;
    out->height = 16.0f;
    return true;
}

static void test_single_line_drag_polish(void) {
    ush_text_input *ti = NULL;
    assert(ush_text_input_open(&ti) == USH_OK);
    const char *sample = "abcdefghijklmnopqrstuvwxyz0123456789";
    assert(ush_text_input_set_text(ti, sample, strlen(sample)) == USH_OK);

    counting_single_ops cnt = {0};
    ush_text_measure_ops ops = {
        .hit = count_single_hit,
        .caret = count_single_caret,
        .selection_rects = NULL,
        .userdata = &cnt,
    };

    assert(ush_text_input_mouse_down(ti, 8.0f, 100.0f, false, 100ULL, &ops));
    assert(cnt.end_caret_calls == 1U);

    uint32_t caret_before = cnt.caret_calls;
    /* Repeated moves on the same caret byte skip ensure_caret_visible entirely. */
    for (int i = 0; i < 10; i++) {
        assert(ush_text_input_mouse_move(ti, 8.1f + (float)i * 0.1f, 100.0f, &ops));
    }
    assert(cnt.caret_calls == caret_before);

    /* Sweeping across multiple characters reuses cached total advance (no extra end-of-line calls). */
    for (int i = 2; i <= 10; i++) {
        assert(ush_text_input_mouse_move(ti, (float)i * 8.0f, 100.0f, &ops));
    }
    assert(cnt.end_caret_calls == 1U);
    assert(ush_text_input_mouse_up(ti));

    /* Modifying text invalidates the total-advance cache. */
    bool changed = false;
    assert(ush_text_input_insert_utf8(ti, "!", 1U, 200ULL, 100.0f, &ops, &changed) == USH_OK && changed);
    assert(cnt.end_caret_calls == 2U);

    ush_text_input_close(ti);
}

typedef struct counting_area_ops {
    ush_text_area_ops inner;
    uint32_t measure_calls;
    uint32_t sel_calls;
    uint32_t max_sel_len;
} counting_area_ops;

static umber_extent wrap_count_measure(void *userdata, const char *text, uint32_t length, float wrap, uint32_t *breaks,
                                       uint32_t capacity) {
    counting_area_ops *c = userdata;
    c->measure_calls++;
    return c->inner.measure(c->inner.userdata, text, length, wrap, breaks, capacity);
}

static bool wrap_count_hit(void *userdata, const char *text, uint32_t length, float x, umber_text_hit_result *out) {
    counting_area_ops *c = userdata;
    return c->inner.hit(c->inner.userdata, text, length, x, out);
}

static bool wrap_count_caret(void *userdata, const char *text, uint32_t length, uint32_t byte_offset,
                             umber_text_caret_rect *out) {
    counting_area_ops *c = userdata;
    return c->inner.caret(c->inner.userdata, text, length, byte_offset, out);
}

static uint32_t wrap_count_sel(void *userdata, const char *text, uint32_t length, uint32_t start_byte,
                               uint32_t end_byte, umber_text_sel_rect *out_rects, uint32_t capacity) {
    counting_area_ops *c = userdata;
    c->sel_calls++;
    if (length > c->max_sel_len) {
        c->max_sel_len = length;
    }
    return c->inner.selection_rects(c->inner.userdata, text, length, start_byte, end_byte, out_rects, capacity);
}

static void test_text_area_editing_and_keys(void) {
    ush_text_area *ta = NULL;
    assert(ush_text_area_open(&ta) == USH_OK);
    assert(ush_text_area_text(ta).len == 0U);
    assert(!ush_text_area_is_focused(ta));
    ush_text_area_set_focused(ta, true, 50ULL);
    assert(ush_text_area_is_focused(ta));
    assert(ush_text_area_caret_reset_ms(ta) == 50ULL);

    mock_clipboard mc = {0};
    ush_clipboard_ops clip = {
        .get_text = mock_clip_get,
        .set_text = mock_clip_set,
        .free_text = mock_clip_free,
        .userdata = &mc,
    };

    /* Normalize \r\n and \r to \n while preserving \n. */
    assert(ush_text_area_set_text(ta, "one\r\ntwo\rthree\nfour", 19U) == USH_OK);
    assert(strcmp(ush_text_area_text(ta).data, "one\ntwo\nthree\nfour") == 0);
    ush_text_area_ensure_layout(ta, 300.0f, NULL);
    assert(ush_text_area_line_count(ta) == 4U);
    assert(ush_text_area_content_height(ta) == 64.0f);

    /* Ctrl+Enter MUST remain unconsumed (returns false, text unchanged). */
    bool changed = true;
    assert(!ush_text_area_handle_key(ta, (ush_key_event){USH_KEY_ENTER, USH_MOD_CTRL}, &clip, 100ULL, 300.0f, 100.0f,
                                     NULL, &changed));
    assert(!changed);
    assert(strcmp(ush_text_area_text(ta).data, "one\ntwo\nthree\nfour") == 0);

    /* Plain Enter inserts \n. */
    assert(ush_text_area_handle_key(ta, (ush_key_event){USH_KEY_ENTER, USH_MOD_NONE}, &clip, 110ULL, 300.0f, 100.0f,
                                    NULL, &changed));
    assert(changed);
    assert(strcmp(ush_text_area_text(ta).data, "one\ntwo\nthree\nfour\n") == 0);
    assert(ush_text_area_line_count(ta) == 5U);

    /* Coalesced typing + undo/redo. */
    assert(ush_text_area_clear(ta, &changed) == USH_OK && changed);
    assert(ush_text_area_insert_utf8(ta, "h", 1U, 200ULL, 300.0f, 100.0f, NULL, &changed) == USH_OK && changed);
    assert(ush_text_area_insert_utf8(ta, "i", 1U, 300ULL, 300.0f, 100.0f, NULL, &changed) == USH_OK && changed);
    assert(strcmp(ush_text_area_text(ta).data, "hi") == 0);
    assert(ush_text_area_undo(ta, 400ULL, 300.0f, 100.0f, NULL, &changed) == USH_OK && changed);
    assert(ush_text_area_text(ta).len == 0U);
    assert(ush_text_area_redo(ta, 500ULL, 300.0f, 100.0f, NULL, &changed) == USH_OK && changed);
    assert(strcmp(ush_text_area_text(ta).data, "hi") == 0);

    /* Sticky preferred X across vertical navigation (long -> short -> long). */
    const char *sticky_doc = "abcdefghij\nxy\n0123456789";
    assert(ush_text_area_set_text(ta, sticky_doc, strlen(sticky_doc)) == USH_OK);
    /* Ctrl+Home to doc start, then Right 8 times -> byte 8 on line 0. */
    assert(ush_text_area_handle_key(ta, (ush_key_event){USH_KEY_HOME, USH_MOD_CTRL}, &clip, 600ULL, 300.0f, 100.0f,
                                    NULL, NULL));
    assert(ush_text_area_caret(ta) == 0U);
    for (int i = 0; i < 8; i++) {
        assert(ush_text_area_handle_key(ta, (ush_key_event){USH_KEY_RIGHT, USH_MOD_NONE}, &clip, 610ULL, 300.0f, 100.0f,
                                        NULL, NULL));
    }
    assert(ush_text_area_caret(ta) == 8U);
    /* Down onto short line "xy" (bytes 11..13) -> clamps to byte 13. */
    assert(ush_text_area_handle_key(ta, (ush_key_event){USH_KEY_DOWN, USH_MOD_NONE}, &clip, 620ULL, 300.0f, 100.0f,
                                    NULL, NULL));
    assert(ush_text_area_caret(ta) == 13U);
    /* Down onto line 2 "0123456789" (bytes 14..24) -> restores col 8 (byte 22)! */
    assert(ush_text_area_handle_key(ta, (ush_key_event){USH_KEY_DOWN, USH_MOD_NONE}, &clip, 630ULL, 300.0f, 100.0f,
                                    NULL, NULL));
    assert(ush_text_area_caret(ta) == 22U);

    /* Visual line Home/End vs Ctrl+Home/End + Shift selection + Copy/Cut/Paste. */
    assert(ush_text_area_handle_key(ta, (ush_key_event){USH_KEY_HOME, USH_MOD_NONE}, &clip, 640ULL, 300.0f, 100.0f,
                                    NULL, NULL));
    assert(ush_text_area_caret(ta) == 14U);
    assert(ush_text_area_handle_key(ta, (ush_key_event){USH_KEY_END, USH_MOD_SHIFT}, &clip, 650ULL, 300.0f, 100.0f,
                                    NULL, NULL));
    size_t s = 0U;
    size_t e = 0U;
    ush_text_area_selection_range(ta, &s, &e);
    assert(s == 14U && e == 24U);
    assert(ush_text_area_handle_key(ta, (ush_key_event){USH_KEY_C, USH_MOD_CTRL}, &clip, 660ULL, 300.0f, 100.0f, NULL,
                                    NULL));
    assert(strcmp(mc.buf, "0123456789") == 0);
    assert(ush_text_area_handle_key(ta, (ush_key_event){USH_KEY_X, USH_MOD_CTRL}, &clip, 670ULL, 300.0f, 100.0f, NULL,
                                    &changed));
    assert(changed);
    assert(strcmp(ush_text_area_text(ta).data, "abcdefghij\nxy\n") == 0);
    assert(ush_text_area_handle_key(ta, (ush_key_event){USH_KEY_V, USH_MOD_CTRL}, &clip, 680ULL, 300.0f, 100.0f, NULL,
                                    &changed));
    assert(changed);
    assert(strcmp(ush_text_area_text(ta).data, sticky_doc) == 0);

    /* Ctrl+Left/Right + Ctrl+Backspace/Delete. */
    assert(ush_text_area_set_text(ta, "alpha beta gamma", 16U) == USH_OK);
    assert(ush_text_area_handle_key(ta, (ush_key_event){USH_KEY_LEFT, USH_MOD_CTRL}, &clip, 700ULL, 300.0f, 100.0f,
                                    NULL, NULL));
    assert(ush_text_area_caret(ta) == 11U);
    assert(ush_text_area_handle_key(ta, (ush_key_event){USH_KEY_BACKSPACE, USH_MOD_CTRL}, &clip, 710ULL, 300.0f, 100.0f,
                                    NULL, &changed));
    assert(changed);
    assert(strcmp(ush_text_area_text(ta).data, "alpha gamma") == 0);
    assert(ush_text_area_handle_key(ta, (ush_key_event){USH_KEY_DELETE, USH_MOD_CTRL}, &clip, 720ULL, 300.0f, 100.0f,
                                    NULL, &changed));
    assert(changed);
    assert(strcmp(ush_text_area_text(ta).data, "alpha ") == 0);

    ush_text_area_close(ta);
}

static void test_text_area_wrapping_mouse_and_scroll(void) {
    ush_text_area *ta = NULL;
    assert(ush_text_area_open(&ta) == USH_OK);

    /* Fallback char width = 7.5px, line height = 16px; width 75px fits ~10 chars per line. */
    const char *doc = "hello world again today\nsecond line here\nthird\nfourth\nfifth\nsixth";
    assert(ush_text_area_set_text(ta, doc, strlen(doc)) == USH_OK);
    ush_text_area_ensure_layout(ta, 75.0f, NULL);
    assert(ush_text_area_line_count(ta) >= 8U);

    ush_text_area_line ln0 = {0};
    ush_text_area_line ln1 = {0};
    assert(ush_text_area_line_at(ta, 0U, &ln0));
    assert(ush_text_area_line_at(ta, 1U, &ln1));
    assert(ln0.byte_start == 0U && ln0.byte_end > 0U && !ln0.hard_break);
    assert(ln1.byte_start == ln0.byte_end && ln1.y == ln0.height);

    /* Mouse wheel scrolling clamped to [0, max_scroll]. */
    float vp_h = 48.0f;
    float max_scroll = ush_text_area_content_height(ta) - vp_h;
    assert(max_scroll > 0.0f);
    assert(ush_text_area_scroll_wheel(ta, 30.0f, vp_h));
    assert(fabsf(ush_text_area_scroll_y(ta) - 30.0f) < 0.01f);
    assert(ush_text_area_scroll_wheel(ta, 9999.0f, vp_h));
    assert(fabsf(ush_text_area_scroll_y(ta) - max_scroll) < 0.01f);
    assert(!ush_text_area_scroll_wheel(ta, 10.0f, vp_h));
    ush_text_area_set_scroll_y(ta, 0.0f, vp_h);
    assert(ush_text_area_scroll_y(ta) == 0.0f);

    /* Click + drag across lines + bottom-edge auto-scroll. */
    assert(ush_text_area_mouse_down(ta, 15.0f, 8.0f, 75.0f, vp_h, false, 1000ULL, NULL));
    size_t start_pos = ush_text_area_caret(ta);
    assert(start_pos == 2U);
    assert(ush_text_area_mouse_move(ta, 22.0f, vp_h + 40.0f, 75.0f, vp_h, NULL));
    assert(ush_text_area_scroll_y(ta) > 0.0f);
    assert(ush_text_area_has_selection(ta));
    assert(ush_text_area_caret(ta) > start_pos);
    assert(ush_text_area_mouse_up(ta));

    /* PageUp / PageDown move by viewport lines. */
    float scroll_before_pgup = ush_text_area_scroll_y(ta);
    size_t caret_before_pgup = ush_text_area_caret(ta);
    assert(ush_text_area_handle_key(ta, (ush_key_event){USH_KEY_PAGE_UP, USH_MOD_NONE}, NULL, 1100ULL, 75.0f, vp_h,
                                    NULL, NULL));
    assert(ush_text_area_caret(ta) < caret_before_pgup);
    assert(ush_text_area_scroll_y(ta) < scroll_before_pgup);
    assert(ush_text_area_handle_key(ta, (ush_key_event){USH_KEY_PAGE_UP, USH_MOD_NONE}, NULL, 1150ULL, 75.0f, vp_h,
                                    NULL, NULL));
    assert(ush_text_area_scroll_y(ta) == 0.0f);
    assert(ush_text_area_handle_key(ta, (ush_key_event){USH_KEY_PAGE_DOWN, USH_MOD_NONE}, NULL, 1200ULL, 75.0f, vp_h,
                                    NULL, NULL));
    assert(ush_text_area_caret(ta) > start_pos);

    /* Double-click selects word; triple-click selects paragraph. */
    ush_text_area_set_scroll_y(ta, 0.0f, vp_h);
    assert(ush_text_area_mouse_down(ta, 15.0f, 8.0f, 75.0f, vp_h, false, 2000ULL, NULL));
    assert(ush_text_area_mouse_down(ta, 15.0f, 8.0f, 75.0f, vp_h, false, 2100ULL, NULL));
    size_t s = 0U;
    size_t e = 0U;
    ush_text_area_selection_range(ta, &s, &e);
    assert(s == 0U && e == 5U); /* "hello" */
    assert(ush_text_area_mouse_down(ta, 15.0f, 8.0f, 75.0f, vp_h, false, 2200ULL, NULL));
    ush_text_area_selection_range(ta, &s, &e);
    assert(s == 0U && e == 23U); /* "hello world again today" */

    /* Caret rect & selection rects are viewport-relative and culled to visible lines. */
    ush_rect cr = {0};
    assert(ush_text_area_caret_rect(ta, 75.0f, NULL, &cr));
    assert(cr.height == 16.0f);
    ush_text_area_select_all(ta);
    ush_text_area_set_scroll_y(ta, 0.0f, vp_h);
    ush_rect srects[16];
    size_t nrects = ush_text_area_selection_rects(ta, 75.0f, vp_h, NULL, srects, 16U);
    assert(nrects == 3U); /* 48px viewport / 16px line height = 3 visible lines */
    assert(srects[0].y == 0.0f && srects[1].y == 16.0f && srects[2].y == 32.0f);

    ush_text_area_close(ta);
}

static void test_text_area_umber_and_perf(void) {
    static const char *const fonts[] = {
        "/usr/share/fonts/noto/NotoSans-Regular.ttf",
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
    };
    const char *font_path = NULL;
    for (size_t i = 0U; i < sizeof fonts / sizeof *fonts; i++) {
        if (access(fonts[i], R_OK) == 0) {
            font_path = fonts[i];
            break;
        }
    }
    if (font_path == NULL) {
        return;
    }
    umber_face face = {.path = font_path, .weight = 400, .family = 0, .group = 0};
    char why[128] = "";
    umber *core = umber_open(NULL, &face, 1, why, sizeof why);
    assert(core != NULL);

    ush_text_measure_umber_ctx mctx = {.core = core, .size = 15.0f, .weight = 400, .family = 0U};
    counting_area_ops wrap = {
        .inner = ush_text_area_ops_from_umber(&mctx),
    };
    ush_text_area_ops ops = {
        .measure = wrap_count_measure,
        .hit = wrap_count_hit,
        .caret = wrap_count_caret,
        .selection_rects = wrap_count_sel,
        .userdata = &wrap,
    };

    /* Build a ~60-paragraph wrapped document (~6 KB). */
    char big[8192];
    size_t pos = 0U;
    const char *para = "The quick brown fox jumps over the lazy dog while wrapping cleanly across lines.\n";
    size_t plen = strlen(para);
    for (int i = 0; i < 80 && pos + plen < sizeof big; i++) {
        memcpy(big + pos, para, plen);
        pos += plen;
    }
    big[pos] = '\0';

    ush_text_area *ta = NULL;
    assert(ush_text_area_open(&ta) == USH_OK);
    assert(ush_text_area_set_text(ta, big, pos) == USH_OK);
    ush_text_area_ensure_layout(ta, 240.0f, &ops);
    size_t lines = ush_text_area_line_count(ta);
    assert(lines > 160U);
    uint32_t initial_measures = wrap.measure_calls;

    /* Drag sweep and selection rect queries reuse cached layout (0 extra measure calls). */
    struct timespec t0 = {0};
    struct timespec t1 = {0};
    clock_gettime(CLOCK_MONOTONIC, &t0);

    assert(ush_text_area_mouse_down(ta, 12.0f, 10.0f, 240.0f, 160.0f, false, 100ULL, &ops));
    ush_rect rects[32];
    for (int step = 0; step < 120; step++) {
        float lx = (float)((step * 17) % 220);
        float ly = 10.0f + (float)(step % 140);
        assert(ush_text_area_mouse_move(ta, lx, ly, 240.0f, 160.0f, &ops));
        size_t nr = ush_text_area_selection_rects(ta, 240.0f, 160.0f, &ops, rects, 32U);
        assert(nr <= 32U);
    }
    assert(ush_text_area_mouse_up(ta));
    clock_gettime(CLOCK_MONOTONIC, &t1);

    assert(wrap.measure_calls == initial_measures);
    /* selection_rects always operates on single wrapped lines, never the full document. */
    assert(wrap.sel_calls > 0U);
    assert(wrap.max_sel_len < 128U && wrap.max_sel_len < pos / 10U);

    double elapsed_ms = ((double)(t1.tv_sec - t0.tv_sec) * 1000.0) + ((double)(t1.tv_nsec - t0.tv_nsec) / 1e6);
    assert(elapsed_ms < 2000.0);

    ush_text_area_close(ta);
    umber_close(core);
}

int main(void) {
    test_single_line_drag_polish();
    test_text_area_editing_and_keys();
    test_text_area_wrapping_mouse_and_scroll();
    test_text_area_umber_and_perf();
    puts("test_text_area: OK");
    return 0;
}
