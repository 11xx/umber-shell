#define _POSIX_C_SOURCE 200809L

#include <umber-shell/controls.h>

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef struct mock_clipboard {
    char buf[256];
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

static void test_text_input(void) {
    ush_text_input *ti = NULL;
    assert(ush_text_input_open(&ti) == USH_OK);
    assert(ush_text_input_text(ti).len == 0U);

    mock_clipboard mc = {0};
    ush_clipboard_ops clip = {
        .get_text = mock_clip_get,
        .set_text = mock_clip_set,
        .free_text = mock_clip_free,
        .userdata = &mc,
    };

    bool changed = false;
    assert(ush_text_input_insert_utf8(ti, "a", 1U, 100ULL, 200.0f, NULL, &changed) == USH_OK && changed);
    assert(ush_text_input_insert_utf8(ti, "b", 1U, 200ULL, 200.0f, NULL, &changed) == USH_OK && changed);
    assert(ush_text_input_insert_utf8(ti, "c", 1U, 300ULL, 200.0f, NULL, &changed) == USH_OK && changed);
    assert(strcmp(ush_text_input_text(ti).data, "abc") == 0);

    /* Coalesced typing burst undoes in a single step, then redoes cleanly. */
    assert(ush_text_input_undo(ti, 400ULL, 200.0f, NULL, &changed) == USH_OK && changed);
    assert(ush_text_input_text(ti).len == 0U);
    assert(ush_text_input_redo(ti, 500ULL, 200.0f, NULL, &changed) == USH_OK && changed);
    assert(strcmp(ush_text_input_text(ti).data, "abc") == 0);

    /* UAX #29 Thai cluster + regional indicator flag via umber_grapheme_*. */
    const char *utf8_sample = "hi \xE0\xB8\x9C\xE0\xB8\xB9\xE0\xB9\x89 \xF0\x9F\x87\xA7\xF0\x9F\x87\xB7";
    assert(ush_text_input_set_text(ti, utf8_sample, strlen(utf8_sample)) == USH_OK);
    assert(ush_text_input_handle_key(ti, (ush_key_event){USH_KEY_BACKSPACE, USH_MOD_NONE}, &clip, 600ULL, 200.0f, NULL,
                                     &changed));
    assert(changed);
    assert(strcmp(ush_text_input_text(ti).data, "hi \xE0\xB8\x9C\xE0\xB8\xB9\xE0\xB9\x89 ") == 0);

    /* IME preedit splicing and Wayland delete_around(before, after). */
    assert(ush_text_input_set_text(ti, "hello world", 11U) == USH_OK);
    for (int i = 0; i < 6; i++) {
        assert(ush_text_input_handle_key(ti, (ush_key_event){USH_KEY_LEFT, USH_MOD_NONE}, &clip, 700ULL, 200.0f, NULL,
                                         NULL));
    }
    assert(ush_text_input_caret(ti) == 5U);
    assert(ush_text_input_set_preedit(ti, "\xE6\x97\xA5\xE6\x9C\xAC", 6U, 1, 0, 200.0f, NULL, &changed) == USH_OK &&
           changed);
    char *composed = NULL;
    size_t comp_len = 0U;
    size_t ps = 0U;
    size_t pe = 0U;
    size_t cb = 0U;
    assert(ush_text_input_compose_alloc(ti, &composed, &comp_len, &ps, &pe, &cb) == USH_OK);
    assert(ps == 5U && pe == 11U && cb == 8U && comp_len == 17U);
    free(composed);

    assert(ush_text_input_delete_around(ti, 2U, 3U, 800ULL, 200.0f, NULL, &changed) == USH_OK && changed);
    assert(strcmp(ush_text_input_text(ti).data, "helrld") == 0);
    assert(ush_text_input_caret(ti) == 3U);

    /* Clipboard copy/cut/paste and multi-click selection. */
    assert(ush_text_input_set_text(ti, "alpha beta gamma", 16U) == USH_OK);
    assert(ush_text_input_mouse_down(ti, 60.0f, 200.0f, false, 1000ULL, NULL));
    assert(ush_text_input_mouse_down(ti, 60.0f, 200.0f, false, 1100ULL, NULL));
    assert(ush_text_input_has_selection(ti));
    assert(ush_text_input_cut(ti, &clip, 1200ULL, 200.0f, NULL, &changed) == USH_OK && changed);
    assert(strcmp(mc.buf, "beta") == 0);
    assert(ush_text_input_paste(ti, &clip, 1300ULL, 200.0f, NULL, &changed) == USH_OK && changed);
    assert(strcmp(ush_text_input_text(ti).data, "alpha beta gamma") == 0);

    /* Triple-click selects all. */
    assert(ush_text_input_mouse_down(ti, 10.0f, 200.0f, false, 2000ULL, NULL));
    assert(ush_text_input_mouse_down(ti, 10.0f, 200.0f, false, 2100ULL, NULL));
    assert(ush_text_input_mouse_down(ti, 10.0f, 200.0f, false, 2200ULL, NULL));
    size_t s = 0U;
    size_t e = 0U;
    ush_text_input_selection_range(ti, &s, &e);
    assert(s == 0U && e == 16U);

    ush_text_input_close(ti);
}

static void test_umber_measure_ops_integration(void) {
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

    ush_text_measure_umber_ctx mctx = {.core = core, .size = 16.0f, .weight = 400, .family = 0U};
    ush_text_measure_ops ops = ush_text_measure_ops_from_umber(&mctx);
    ush_text_input *ti = NULL;
    assert(ush_text_input_open(&ti) == USH_OK);
    assert(ush_text_input_set_text(ti, "Hello Umber", 11U) == USH_OK);
    assert(ush_text_input_mouse_down(ti, 25.0f, 200.0f, false, 100ULL, &ops));
    assert(ush_text_input_caret(ti) > 0U && ush_text_input_caret(ti) < 11U);
    ush_text_input_ensure_caret_visible(ti, 30.0f, &ops);
    assert(ush_text_input_scroll_x(ti) >= 0.0f);

    ush_text_input_close(ti);
    umber_close(core);
}

static void test_password(void) {
    char secret[32];
    memset(secret, 'X', sizeof secret);
    ush_password pw;
    assert(ush_password_init(&pw, secret, sizeof secret) == USH_OK);
    for (size_t i = 0U; i < sizeof secret; i++) {
        assert(secret[i] == 0);
    }

    ush_password_input_hints hints = ush_password_input_hints_default();
    assert(strcmp(hints.sdl_type_prop, "SDL.textinput.type") == 0);
    assert(hints.sdl_type_value == 4);
    assert(hints.wayland_content_purpose == USH_WL_CONTENT_PURPOSE_PASSWORD);
    assert((hints.wayland_content_hint & USH_WL_CONTENT_HINT_HIDDEN_TEXT) != 0U);
    assert((hints.wayland_content_hint & USH_WL_CONTENT_HINT_SENSITIVE_DATA) != 0U);

    const char *pass = "p\xC3\xA4ss\xF0\x9F\x94\x92";
    assert(ush_password_insert_utf8(&pw, pass, strlen(pass)) == USH_OK);
    assert(ush_password_grapheme_count(&pw) == 5U);

    /* Reject control characters and invalid UTF-8. */
    assert(ush_password_insert_utf8(&pw, "a\nb", 3U) == USH_ERR_INVALID_ARG);
    assert(ush_password_insert_utf8(&pw, "\xFF\xFE", 2U) == USH_ERR_SYNTAX);

    /* Copy and cut refuse plaintext export. */
    assert(ush_password_select_all(&pw) == USH_OK);
    assert(ush_password_copy(&pw) == USH_ERR_DENIED);
    assert(ush_password_handle_key(&pw, (ush_key_event){USH_KEY_C, USH_MOD_CTRL}) == USH_ERR_DENIED);

    char masked[32];
    size_t mlen = 0U;
    assert(ush_password_format_masked(&pw, masked, 4U, &mlen) == USH_ERR_CAPACITY);
    assert(ush_password_format_masked(&pw, masked, sizeof masked, &mlen) == USH_OK);
    assert(mlen == 15U);

    ush_password_snapshot snap = {0};
    assert(ush_password_snapshot_read(&pw, &snap) == USH_OK);
    assert(snap.is_protected && snap.masked_length == 5U && snap.sel_start == 0U && snap.sel_end == 5U);

    /* Cut deletes selection and wipes bytes while returning USH_ERR_DENIED. */
    assert(ush_password_cut(&pw) == USH_ERR_DENIED);
    assert(pw.byte_len == 0U);
    for (size_t i = 0U; i < sizeof secret; i++) {
        assert(secret[i] == 0);
    }

    assert(ush_password_insert_utf8(&pw, "topsecret", 9U) == USH_OK);
    ush_password_deinit(&pw);
    for (size_t i = 0U; i < sizeof secret; i++) {
        assert(secret[i] == 0);
    }
}

static void test_scroll_and_scrollbar(void) {
    ush_scroll *sc = NULL;
    assert(ush_scroll_open(&sc) == USH_OK);
    assert(ush_scroll_step_progress(10.0, 0.30, 0.0) == 0.0);
    assert(ush_scroll_step_progress(10.0, 0.30, 0.30) == 1.0);

    /* Precision touchpad immediate 1:1 bypass. */
    double pos = 0.0;
    assert(ush_scroll_apply_wheel(sc, &pos, 42.5, true, 1000.0, 100.0));
    assert(fabs(pos - 42.5) < 1e-6);
    assert(!ush_scroll_is_active(sc));

    /* Smooth wheel glide with > 40 rapid steps (no 32-step cap). */
    pos = 0.0;
    for (int i = 0; i < 40; i++) {
        assert(ush_scroll_apply_wheel(sc, &pos, 20.0, false, 5000.0, 100.0 + (double)i * 2.0));
    }
    assert(ush_scroll_is_active(sc));
    for (int t = 0; t < 40; t++) {
        (void)ush_scroll_advance(sc, &pos, 0.016, 5000.0);
    }
    assert(!ush_scroll_is_active(sc));
    assert(fabs(pos - 800.0) <= 1.0);

    /* Overlay scrollbar geometry, ghost zone, and drag. */
    ush_overlay_scrollbar sb;
    ush_overlay_scrollbar_init(&sb);
    ush_rect vp = ush_rect_make(0.0f, 0.0f, 400.0f, 300.0f);
    ush_overlay_scrollbar_set_layout(&sb, vp, 900.0, 300.0);
    ush_rect hr = {0};
    assert(ush_overlay_scrollbar_handle_rect(vp, 0.0, 900.0, 300.0, &hr));
    assert(fabsf(hr.height - 75.0f) < 1.0f);
    assert(ush_overlay_scrollbar_in_ghost_zone(vp, 900.0, 395.0f, 10.0f));
    assert(!ush_overlay_scrollbar_in_ghost_zone(vp, 900.0, 100.0f, 10.0f));

    pos = 0.0;
    assert(ush_overlay_scrollbar_mouse_down(&sb, sc, &pos, 395.0f, 20.0f));
    bool redraw = false;
    assert(ush_overlay_scrollbar_mouse_move(&sb, sc, &pos, 395.0f, 132.5f, true, &redraw));
    assert(redraw && fabs(pos - 450.0) < 2.0);
    assert(ush_overlay_scrollbar_mouse_up(&sb));
    ush_scroll_close(sc);
}

static void test_paging_direction(void) {
    ush_scroll *sc = NULL;
    assert(ush_scroll_open(&sc) == USH_OK);
    ush_paging paging = {0};
    ush_paging_input in = {.content_id = 5, .viewport_px = 400, .has_more = true};
    double pos = 0;
    assert(!ush_scroll_apply_wheel(sc, &pos, 100, true, 0, 0));
    assert(pos == 0);
    assert(!ush_paging_update(&paging, &in, USH_PAGING_PASSIVE));
    assert(!ush_paging_update(&paging, &in, USH_PAGING_REVERSE));
    uint64_t ticket = ush_paging_update(&paging, &in, USH_PAGING_TOWARD_END);
    assert(ticket);
    assert(!ush_paging_update(&paging, &in, USH_PAGING_REVERSE));
    assert(!ush_paging_settle(&paging, &in, ticket, true));

    /* A snapped user step and a restored position can have identical geometry. */
    assert(ush_scroll_apply_wheel(sc, &pos, 700, true, 1000, 1));
    in.remaining_px = 1000 - pos;
    assert(in.remaining_px == 300);
    assert(!ush_paging_update(&paging, &in, USH_PAGING_PASSIVE));
    ticket = ush_paging_update(&paging, &in, USH_PAGING_TOWARD_END);
    assert(ticket);
    in.viewport_px = 800;
    in.remaining_px = 0;
    assert(!ush_paging_update(&paging, &in, USH_PAGING_PASSIVE));
    assert(!ush_paging_settle(&paging, &in, ticket, true));
    ush_scroll_close(sc);
}

static void test_paging_lead(void) {
    ush_paging paging = {0};
    ush_paging_input in = {.remaining_px = 301, .viewport_px = 400, .has_more = true};
    assert(!ush_paging_update(&paging, &in, USH_PAGING_TOWARD_END));
    in.velocity_px_per_sec = -400;
    assert(!ush_paging_update(&paging, &in, USH_PAGING_TOWARD_END));
    in.velocity_px_per_sec = 400;
    in.remaining_px = 401;
    assert(!ush_paging_update(&paging, &in, USH_PAGING_TOWARD_END));
    in.remaining_px = 400;
    uint64_t ticket = ush_paging_update(&paging, &in, USH_PAGING_TOWARD_END);
    assert(ticket);
    in.remaining_px = 401;
    assert(!ush_paging_settle(&paging, &in, ticket, true));

    in.velocity_px_per_sec = 50000;
    in.remaining_px = 801;
    assert(!ush_paging_update(&paging, &in, USH_PAGING_TOWARD_END));
    in.remaining_px = 800;
    assert(!ush_paging_update(&paging, &in, USH_PAGING_PASSIVE));
    ticket = ush_paging_update(&paging, &in, USH_PAGING_TOWARD_END);
    assert(ticket);
    in.has_more = false;
    assert(!ush_paging_settle(&paging, &in, ticket, true));
    assert(!ush_paging_update(&paging, &in, USH_PAGING_MANUAL));
    assert(!ush_paging_update(&paging, &in, USH_PAGING_TOWARD_END));

    in.has_more = true;
    in.viewport_px = 0;
    in.remaining_px = 0;
    assert(!ush_paging_update(&paging, &in, USH_PAGING_TOWARD_END));
    in.viewport_px = 400;
    in.remaining_px = -1;
    assert(!ush_paging_update(&paging, &in, USH_PAGING_TOWARD_END));
    in.remaining_px = 0;
    in.velocity_px_per_sec = INFINITY;
    assert(!ush_paging_update(&paging, &in, USH_PAGING_TOWARD_END));
}

static void test_paging_settle(void) {
    ush_paging paging = {0};
    ush_paging_input in = {.content_id = 3, .viewport_px = 600, .has_more = true};
    uint64_t first = ush_paging_update(&paging, &in, USH_PAGING_TOWARD_END);
    assert(first);
    for (int i = 0; i < 50; i++) {
        assert(!ush_paging_update(&paging, &in, USH_PAGING_TOWARD_END));
    }
    assert(!ush_paging_update(&paging, &in, USH_PAGING_MANUAL));
    uint64_t second = ush_paging_settle(&paging, &in, first, true);
    assert(second && second != first);
    assert(!ush_paging_settle(&paging, &in, first, false));
    assert(!ush_paging_update(&paging, &in, USH_PAGING_TOWARD_END));
    assert(!ush_paging_settle(&paging, &in, second, true));
    assert(!ush_paging_settle(&paging, &in, second, true));

    uint64_t stalled = ush_paging_update(&paging, &in, USH_PAGING_TOWARD_END);
    assert(stalled);
    assert(!ush_paging_settle(&paging, &in, stalled, false));
    assert(!ush_paging_update(&paging, &in, USH_PAGING_REVERSE));
    assert(!ush_paging_update(&paging, &in, USH_PAGING_TOWARD_END));
    in.remaining_px = 9000;
    uint64_t retry = ush_paging_update(&paging, &in, USH_PAGING_MANUAL);
    assert(retry);
    in.remaining_px = 0;
    assert(!ush_paging_settle(&paging, &in, retry, false));
    assert(!ush_paging_update(&paging, &in, USH_PAGING_TOWARD_END));
    retry = ush_paging_update(&paging, &in, USH_PAGING_MANUAL);
    assert(retry);
    assert(!ush_paging_settle(&paging, &in, retry, true));
    assert(ush_paging_update(&paging, &in, USH_PAGING_TOWARD_END));
}

static void test_paging_identity(void) {
    ush_paging paging = {0};
    ush_paging_input in = {.content_id = 1, .viewport_px = 600, .has_more = true};
    uint64_t old = ush_paging_update(&paging, &in, USH_PAGING_TOWARD_END);
    assert(old);
    ush_paging_reset(&paging, in.content_id);
    uint64_t current = ush_paging_update(&paging, &in, USH_PAGING_TOWARD_END);
    assert(current && old != current);
    assert(!ush_paging_settle(&paging, &in, old, false));
    ush_paging_input other = in;
    other.content_id++;
    assert(!ush_paging_settle(&paging, &other, current, false));
    assert(!ush_paging_update(&paging, &in, USH_PAGING_MANUAL));
    assert(!ush_paging_update(&paging, &other, USH_PAGING_PASSIVE));
    assert(!ush_paging_settle(&paging, &in, current, true));
    uint64_t next = ush_paging_update(&paging, &other, USH_PAGING_TOWARD_END);
    assert(next);
    assert(!ush_paging_settle(&paging, &other, next, false));
    assert(ush_paging_update(&paging, &in, USH_PAGING_TOWARD_END));

    /* Custom lookahead lead/cap expands prefetch distance without breaking default behavior. */
    ush_paging tuned = {0};
    ush_paging_input far_def = {.content_id = 7, .remaining_px = 900.0, .viewport_px = 600.0, .has_more = true};
    assert(!ush_paging_update(&tuned, &far_def, USH_PAGING_TOWARD_END));
    ush_paging_input far_wide = far_def;
    far_wide.lead_viewports = 1.75;
    far_wide.max_lead_viewports = 3.75;
    uint64_t wide_t = ush_paging_update(&tuned, &far_wide, USH_PAGING_TOWARD_END);
    assert(wide_t != 0U);
    far_wide.remaining_px = 2300.0;
    far_wide.velocity_px_per_sec = 6000.0;
    assert(!ush_paging_settle(&tuned, &far_wide, wide_t, true));
    far_wide.remaining_px = 2200.0;
    assert(ush_paging_update(&tuned, &far_wide, USH_PAGING_TOWARD_END) != 0U);
}

static void test_selection(void) {
    ush_selection *sel = NULL;
    assert(ush_selection_open(&sel) == USH_OK);

    assert(ush_selection_click(sel, 500U, 100U, USH_MOD_NONE) == USH_ERR_INVALID_ARG);
    assert(ush_selection_click(sel, 5U, 2000U, USH_MOD_NONE) == USH_OK);
    assert(ush_selection_count(sel) == 1U && ush_selection_contains(sel, 5U));

    /* Shift-click selects contiguous range [5..12]. */
    assert(ush_selection_click(sel, 12U, 2000U, USH_MOD_SHIFT) == USH_OK);
    assert(ush_selection_count(sel) == 8U);
    assert(ush_selection_contains(sel, 5U) && ush_selection_contains(sel, 12U));

    /* Ctrl-click toggles 8 off and 20 on. */
    assert(ush_selection_click(sel, 8U, 2000U, USH_MOD_CTRL) == USH_OK);
    assert(!ush_selection_contains(sel, 8U) && ush_selection_count(sel) == 7U);
    assert(ush_selection_click(sel, 20U, 2000U, USH_MOD_CTRL) == USH_OK);
    assert(ush_selection_contains(sel, 20U) && ush_selection_count(sel) == 8U);

    /* Select all beyond any small fixed cap. */
    assert(ush_selection_select_all(sel, 1500U) == USH_OK);
    size_t cnt = 0U;
    const size_t *ids = ush_selection_indices(sel, &cnt);
    assert(cnt == 1500U && ids[0] == 0U && ids[1499] == 1499U);

    ush_selection_clear(sel);
    assert(ush_selection_count(sel) == 0U);
    ush_selection_close(sel);
}

static void test_table_columns_and_forms(void) {
    ush_table_columns *tc = NULL;
    assert(ush_table_columns_open(&tc) == USH_OK);

    const ush_table_col_spec cols[] = {
        {"title", "Title", 300.0f, 120.0f, GISHUR_TRACK_KEEP, 9U, true, true, false},
        {"artist", "Artist", 180.0f, 80.0f, GISHUR_TRACK_NORMAL, 5U, false, true, false},
        {"album", "Album", 180.0f, 80.0f, GISHUR_TRACK_NORMAL, 4U, false, true, false},
        {"year", "Year", 70.0f, 50.0f, GISHUR_TRACK_HIDE_EARLY, 1U, false, true, true},
    };
    for (size_t i = 0U; i < 4U; i++) {
        assert(ush_table_columns_add(tc, &cols[i]) == USH_OK);
    }

    bool hscroll = false;
    assert(ush_table_columns_solve(tc, 900.0f, 0.0f, &hscroll) == USH_OK);
    assert(!hscroll);
    size_t scount = 0U;
    const ush_table_col_layout *lay = ush_table_columns_solved(tc, &scount);
    assert(scount == 4U);
    /* Absorber takes surplus: 300 + (900 - 730) = 470. */
    assert(fabsf(lay[0].width - 470.0f) < 1.0f);

    /* Grip hit test and neighbor trade via gishur_tracks_resize_pair. */
    size_t grip_pos = 99U;
    assert(ush_table_columns_hit_grip(tc, 6.0f, 470.0f, &grip_pos) && grip_pos == 0U);
    assert(!ush_table_columns_hit_grip(tc, 6.0f, 900.0f, &grip_pos));
    float total_before = lay[0].width + lay[1].width;
    bool resized = false;
    assert(ush_table_columns_resize_pair(tc, 0U, 50.0f, &resized) == USH_OK && resized);
    lay = ush_table_columns_solved(tc, &scount);
    assert(fabsf((lay[0].width + lay[1].width) - total_before) < 0.1f);

    /* Exact fit at 500 keeps all 4 (absorber shrinks to min 120); 480 drops HIDE_EARLY year. */
    assert(ush_table_columns_solve(tc, 500.0f, 0.0f, &hscroll) == USH_OK);
    lay = ush_table_columns_solved(tc, &scount);
    assert(scount == 4U && !hscroll);
    assert(ush_table_columns_solve(tc, 480.0f, 0.0f, &hscroll) == USH_OK);
    lay = ush_table_columns_solved(tc, &scount);
    assert(scount == 3U && lay[0].col_index == 0U && lay[1].col_index == 1U && lay[2].col_index == 2U);
    ush_table_columns_close(tc);

    /* Forms: toggle, uncapped select with popover flip, clamped numeric stepper. */
    ush_toggle tog;
    assert(ush_toggle_init(&tog, 1ULL, ush_text_view_make("Dark", 4U), false) == USH_OK);
    ush_toggle_set_focused(&tog, true);
    assert(ush_toggle_handle_key(&tog, (ush_key_event){USH_KEY_SPACE, USH_MOD_NONE}) && tog.checked);

    ush_text_view opts[24];
    for (size_t i = 0U; i < 24U; i++) {
        opts[i] = ush_text_view_make("Option", 6U);
    }
    ush_select sel;
    assert(ush_select_init(&sel, 2ULL, ush_text_view_make("Pick", 4U), opts, 24U, 0U) == USH_OK);
    ush_rect pop = {0};
    assert(ush_select_place_popover(&sel, ush_rect_make(10.0f, 560.0f, 160.0f, 30.0f),
                                    ush_rect_make(0.0f, 0.0f, 800.0f, 600.0f), 24.0f, 4.0f, 4.0f, &pop) == USH_OK);
    assert(sel.popover_flipped && pop.y + pop.height <= 557.0f);

    ush_numeric num;
    ush_numeric_config ncfg = {
        .id = 3ULL,
        .label = ush_text_view_make("Gain", 4U),
        .initial_value = 50.0,
        .min_value = 0.0,
        .max_value = 100.0,
        .step = 5.0,
        .precision = 1U,
        .is_integer = true,
    };
    assert(ush_numeric_init(&num, &ncfg) == USH_OK);
    assert(ush_numeric_set_text(&num, "250", 3U) == USH_OK);
    assert(ush_numeric_commit(&num) == USH_OK);
    assert(num.value == 100.0 && num.clamped && num.clamp_note_len > 0U);
    assert(ush_numeric_set_text(&num, "abc", 3U) == USH_OK);
    assert(ush_numeric_commit(&num) == USH_ERR_SYNTAX && num.parse_error && num.value == 100.0);
}

int main(void) {
    test_text_input();
    test_umber_measure_ops_integration();
    test_password();
    test_scroll_and_scrollbar();
    test_paging_direction();
    test_paging_lead();
    test_paging_settle();
    test_paging_identity();
    test_selection();
    test_table_columns_and_forms();
    printf("OK: test_controls passed\n");
    return 0;
}
