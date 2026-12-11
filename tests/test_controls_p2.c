#include <umber-shell/controls.h>

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(USH_TEST_WRAP_ALLOC)
static bool forbid_alloc;

void *__real_malloc(size_t size);
void *__real_calloc(size_t count, size_t size);
void *__real_realloc(void *ptr, size_t size);
void *__wrap_malloc(size_t size);
void *__wrap_calloc(size_t count, size_t size);
void *__wrap_realloc(void *ptr, size_t size);

void *__wrap_malloc(size_t size) {
    assert(!forbid_alloc);
    return __real_malloc(size);
}

void *__wrap_calloc(size_t count, size_t size) {
    assert(!forbid_alloc);
    return __real_calloc(count, size);
}

void *__wrap_realloc(void *ptr, size_t size) {
    assert(!forbid_alloc);
    return __real_realloc(ptr, size);
}
#endif

static void expect_close(double actual, double expected) {
    assert(fabs(actual - expected) < 0.0001);
}

static void test_scroll_burst(void) {
    assert(USH_SCROLL_WHEEL_STEP_PX == 192.0);
    assert(USH_SCROLL_CALM_WHEEL_STEP_PX == 144.0);
    assert(USH_SCROLL_DEFAULT_MAX_STEPS == 32U);
    ush_scroll *sc = NULL;
    assert(ush_scroll_open(&sc) == USH_OK);
    double pos = 200.0;
    ush_scroll_set_max_steps(sc, 2U);
    assert(ush_scroll_apply_wheel(sc, &pos, 100.0, false, 1000.0, 10.0));
    assert(pos > 200.0 && pos < 300.0);
    assert(ush_scroll_apply_wheel(sc, &pos, 40.0, false, 1000.0, 10.0));
    assert(ush_scroll_apply_wheel(sc, &pos, -80.0, false, 1000.0, 10.0));
    expect_close(ush_scroll_position(sc), 300.0);
    expect_close(ush_scroll_pending_distance(sc), -40.0);
    ush_scroll_set_max_steps(sc, 1U);
    assert(ush_scroll_apply_wheel(sc, &pos, 20.0, false, 1000.0, 10.0));
    expect_close(ush_scroll_position(sc), 260.0);
    expect_close(ush_scroll_pending_distance(sc), 20.0);
    assert(ush_scroll_advance(sc, &pos, 1.0, 1000.0));
    expect_close(pos, 280.0);

    ush_scroll_set_max_steps(sc, 0U);
    for (size_t i = 0U; i < 40U; i++) {
        assert(ush_scroll_apply_wheel(sc, &pos, 10.0, false, 1000.0, 20.0));
    }
    assert(ush_scroll_position(sc) < 290.0);
    expect_close(ush_scroll_position(sc) + ush_scroll_pending_distance(sc), 680.0);

    ush_scroll_cancel(sc);
    pos = 90.0;
    ush_scroll_set_max_steps(sc, 1U);
    assert(ush_scroll_apply_wheel(sc, &pos, 30.0, false, 100.0, 30.0));
    assert(ush_scroll_apply_wheel(sc, &pos, -20.0, false, 100.0, 30.0));
    expect_close(ush_scroll_position(sc), 100.0);
    expect_close(ush_scroll_pending_distance(sc), -20.0);
    assert(ush_scroll_advance(sc, &pos, 1.0, 100.0));
    expect_close(pos, 80.0);
    ush_scroll_close(sc);
}

static void test_scrollbar_axes(void) {
    ush_overlay_scrollbar_metrics metrics = ush_overlay_scrollbar_metrics_default();
    assert(metrics.ghost_zone_px == USH_OVERLAY_SB_GHOST_ZONE);
    assert(metrics.handle_thickness_px == USH_OVERLAY_SB_HANDLE_W);
    assert(metrics.idle_thickness_px == USH_OVERLAY_SB_IDLE_W);
    metrics.handle_thickness_px = 8.0f;
    metrics.min_length_px = 60.0f;
    metrics.ghost_zone_px = 22.0f;
    ush_rect viewport = ush_rect_make(10.0f, 20.0f, 220.0f, 100.0f);
    ush_rect handle;
    ush_scroll_axis axis = USH_SCROLL_AXIS_HORIZONTAL;
    assert(ush_overlay_scrollbar_handle_rect_axis(viewport, 330.0, 660.0, 220.0, axis, &metrics, &handle));
    assert(handle.x == 90.0f && handle.y == 112.0f && handle.width == 60.0f && handle.height == 8.0f);
    assert(!ush_overlay_scrollbar_handle_rect_axis(viewport, 0.0, 0.5, 220.0, axis, NULL, &handle));
    assert(ush_overlay_scrollbar_in_ghost_zone_axis(viewport, 660.0, 90.0f, 98.0f, axis, &metrics));
    assert(!ush_overlay_scrollbar_in_ghost_zone_axis(viewport, 660.0, 90.0f, 97.0f, axis, &metrics));
    assert(!ush_overlay_scrollbar_in_ghost_zone_axis(viewport, 660.0, 9.0f, 115.0f, axis, &metrics));

    ush_overlay_scrollbar sb;
    ush_overlay_scrollbar_init(&sb);
    ush_overlay_scrollbar_set_layout_axis(&sb, viewport, 660.0, 220.0, axis);
    double position = 330.0;
    bool redraw = false;
    assert(!ush_overlay_scrollbar_mouse_move_axis(&sb, NULL, &position, 100.0f, 98.0f, false, axis, &metrics, &redraw));
    assert(redraw && sb.hovered);
    assert(ush_overlay_scrollbar_mouse_down_axis(&sb, NULL, &position, 100.0f, 98.0f, axis, &metrics));
    assert(position == 330.0 && sb.dragging);
    redraw = false;
    assert(ush_overlay_scrollbar_mouse_move_axis(&sb, NULL, &position, 140.0f, 20.0f, true, axis, &metrics, &redraw));
    assert(redraw && position == 495.0);
    assert(ush_overlay_scrollbar_mouse_up(&sb));
    assert(ush_overlay_scrollbar_mouse_down_axis(&sb, NULL, &position, 15.0f, 115.0f, axis, &metrics));
    assert(position == 0.0);
    redraw = false;
    assert(!ush_overlay_scrollbar_mouse_move_axis(&sb, NULL, &position, 15.0f, 115.0f, false, axis, &metrics, &redraw));
    assert(redraw && !sb.dragging);

    ush_rect legacy;
    assert(ush_overlay_scrollbar_handle_rect(viewport, 45.0, 90.0, 100.0, &legacy));
    assert(
        ush_overlay_scrollbar_handle_rect_axis(viewport, 45.0, 90.0, 100.0, USH_SCROLL_AXIS_VERTICAL, NULL, &handle));
    assert(handle.x == legacy.x && handle.y == legacy.y && handle.width == legacy.width &&
           handle.height == legacy.height);
    metrics.fade_delay_sec = 0.5;
    metrics.fade_duration_sec = 0.25;
    assert(ush_overlay_scrollbar_fade_alpha(true, false, 10.0, &metrics) == 1.0f);
    assert(ush_overlay_scrollbar_fade_alpha(false, true, 10.0, &metrics) == 1.0f);
    assert(ush_overlay_scrollbar_fade_alpha(false, false, 0.5, &metrics) == 1.0f);
    assert(ush_overlay_scrollbar_fade_alpha(false, false, 0.625, &metrics) == 0.5f);
    assert(ush_overlay_scrollbar_fade_alpha(false, false, 0.75, &metrics) == 0.0f);
    assert(ush_overlay_scrollbar_fade_alpha(false, false, NAN, &metrics) == 1.0f);
    metrics.fade_duration_sec = 0.0;
    assert(ush_overlay_scrollbar_fade_alpha(false, false, 0.6, &metrics) == 0.0f);
    metrics.fade_duration_sec = NAN;
    assert(ush_overlay_scrollbar_fade_alpha(false, false, 0.625, &metrics) == 0.0f);
    metrics.fade_delay_sec = NAN;
    assert(ush_overlay_scrollbar_fade_alpha(false, false, 0.625, &metrics) == 1.0f);
}

static ush_table_col_item column(float width, float min, gishur_track_priority priority, uint32_t rank) {
    return (ush_table_col_item){
        .preferred_width = width,
        .min_width = min,
        .priority = priority,
        .drop_rank = rank,
        .visible = true,
    };
}

static void test_table_roles_and_trade(void) {
    ush_table_col_item items[] = {
        column(100.0f, 60.0f, GISHUR_TRACK_NORMAL, 0U),
        column(40.0f, 20.0f, GISHUR_TRACK_KEEP, 0U),
        column(100.0f, 20.0f, GISHUR_TRACK_KEEP, 0U),
    };
    items[0].mandatory = true;
    items[0].visible = false;
    items[0].role_mask = 1U;
    items[1].role_mask = 1U;
    items[2].absorber = true;
    ush_table_solve_policy policy = ush_table_solve_policy_default();
    policy.suppress_roles = 1U;
    ush_table_col_layout layouts[3];
    size_t count = 99U;
    bool hscroll = true;
    assert(ush_table_columns_solve_values(items, 3U, 260.0f, 6.0f, &policy, layouts, 2U, &count, &hscroll) ==
           USH_ERR_CAPACITY);
    assert(count == 99U && hscroll);
    assert(ush_table_columns_solve_values(items, 3U, 260.0f, 6.0f, &policy, layouts, 3U, &count, &hscroll) == USH_OK);
    assert(count == 2U && !hscroll && layouts[0].col_index == 0U && layouts[1].col_index == 2U);
    assert(layouts[0].x == 0.0f && layouts[0].width == 100.0f);
    assert(layouts[1].x == 106.0f && layouts[1].width == 154.0f);
    size_t grip = SIZE_MAX;
    assert(ush_table_columns_hit_grip_layouts(layouts, count, 6.0f, 2.0f, 105.0f, &grip) && grip == 0U);
    assert(!ush_table_columns_hit_grip_layouts(layouts, count, 6.0f, 2.0f, 260.0f, &grip));

    bool changed = false;
    assert(ush_table_columns_trade_pair_values(items, 3U, layouts, count, 1U, 3.0f, &policy, &changed) ==
           USH_ERR_INVALID_ARG);
    assert(ush_table_columns_trade_pair_values(items, 3U, layouts, count, SIZE_MAX, 3.0f, &policy, &changed) ==
           USH_ERR_INVALID_ARG);
    assert(ush_table_columns_trade_pair_values(items, 3U, layouts, count, 0U, 2.6f, &policy, &changed) == USH_OK &&
           changed);
    assert(items[0].preferred_width == 103.0f && items[2].preferred_width == 151.0f && layouts[1].x == 109.0f);
    assert(ush_table_columns_trade_pair_values(items, 3U, layouts, count, 0U, 500.0f, &policy, &changed) == USH_OK &&
           changed);
    assert(layouts[0].width == 234.0f && layouts[1].width == 20.0f && layouts[1].x + layouts[1].width == 260.0f);
    assert(ush_table_columns_trade_pair_values(items, 3U, layouts, count, 0U, 1.0f, &policy, &changed) == USH_OK &&
           !changed);
    assert(ush_table_columns_solve_values(items, 3U, 0.0f, 6.0f, &policy, layouts, 3U, &count, &hscroll) == USH_OK);
    assert(!hscroll && layouts[0].width == 234.0f && layouts[1].width == 20.0f);

    assert(ush_table_columns_solve_values(items, 3U, 10.0f, 6.0f, &policy, layouts, 3U, &count, &hscroll) == USH_OK);
    assert(count == 2U && hscroll && layouts[0].width == 60.0f);
    assert(ush_table_columns_solve_values(NULL, 0U, 20.0f, 0.0f, NULL, NULL, 0U, &count, &hscroll) == USH_OK);
    assert(count == 0U && !hscroll);
}

static void test_table_drop_and_size(void) {
    ush_table_col_item items[] = {
        column(80.0f, 40.0f, GISHUR_TRACK_KEEP, 0U),       column(50.0f, 20.0f, GISHUR_TRACK_NORMAL, 0U),
        column(40.0f, 20.0f, GISHUR_TRACK_HIDE_EARLY, 5U), column(40.0f, 20.0f, GISHUR_TRACK_HIDE_EARLY, 5U),
        column(40.0f, 20.0f, GISHUR_TRACK_HIDE_EARLY, 1U),
    };
    ush_table_col_layout layouts[5];
    size_t count = 0U;
    bool hscroll = true;
    assert(ush_table_columns_solve_values(items, 5U, 230.0f, 6.0f, NULL, layouts, 5U, &count, &hscroll) == USH_OK);
    assert(count == 4U && !hscroll && layouts[3].col_index == 3U && layouts[3].width == 42.0f);
    assert(ush_table_columns_solve_values(items, 5U, 200.0f, 6.0f, NULL, layouts, 5U, &count, &hscroll) == USH_OK);
    assert(count == 3U && !hscroll && layouts[2].col_index == 2U && layouts[2].width == 58.0f);
    assert(ush_table_columns_solve_values(items, 5U, 130.0f, 6.0f, NULL, layouts, 5U, &count, &hscroll) == USH_OK);
    assert(count == 1U && !hscroll && layouts[0].col_index == 0U && layouts[0].width == 130.0f);
    items[0] = column(10.0f, 1.0f, GISHUR_TRACK_HIDE_EARLY, 0U);
    items[1] = column(40.0f, 1.0f, GISHUR_TRACK_HIDE_EARLY, 0U);
    ush_table_solve_policy policy = ush_table_solve_policy_default();
    policy.fallback_to_preferred_when_zero_width = false;
    assert(ush_table_columns_solve_values(items, 2U, 0.0f, 0.0f, &policy, layouts, 5U, &count, &hscroll) == USH_OK);
    assert(count == 2U && hscroll && layouts[0].width == 16.0f && layouts[1].width == 16.0f);
    policy.min_avail_net_px = 0.0f;
    assert(ush_table_columns_solve_values(items, 2U, 0.0f, 0.0f, &policy, layouts, 5U, &count, &hscroll) == USH_OK);
    assert(count == 1U && hscroll && layouts[0].col_index == 0U && layouts[0].width == 16.0f);

    for (size_t i = 0U; i < 3U; i++) {
        items[i] = column(100.0f, 50.0f, GISHUR_TRACK_KEEP, 0U);
    }
    items[0].absorber = true;
    assert(ush_table_columns_solve_values(items, 3U, 181.0f, 0.0f, NULL, layouts, 5U, &count, &hscroll) == USH_OK);
    assert(count == 3U && !hscroll && layouts[0].width == 50.0f && layouts[1].width == 66.0f &&
           layouts[2].width == 65.0f);
    assert(layouts[2].x == 116.0f);
    assert(ush_table_columns_solve_values(items, 3U, 149.5f, 0.0f, NULL, layouts, 5U, &count, &hscroll) == USH_OK);
    assert(!hscroll && layouts[2].width == 50.0f);
    assert(ush_table_columns_solve_values(items, 3U, 149.4f, 0.0f, NULL, layouts, 5U, &count, &hscroll) == USH_OK);
    assert(hscroll);
    policy.snap_integer_widths = false;
    assert(ush_table_columns_solve_values(items, 3U, 180.5f, 0.0f, &policy, layouts, 5U, &count, &hscroll) == USH_OK);
    assert(layouts[0].width == 50.0f && layouts[1].width == 65.25f && layouts[2].width == 65.25f);
    policy.proportional_shrink = false;
    assert(ush_table_columns_solve_values(items, 3U, 180.5f, 0.0f, &policy, layouts, 5U, &count, &hscroll) == USH_OK);
    assert(layouts[0].width == 50.0f && layouts[1].width == 100.0f && layouts[2].width == 100.0f);
}

static void test_table_allocations(void) {
    ush_table_columns *tc = NULL;
    assert(ush_table_columns_open(&tc) == USH_OK);
    const ush_table_col_spec spec = {
        .key = "column",
        .preferred_width = 100.0f,
        .min_width = 50.0f,
        .priority = GISHUR_TRACK_KEEP,
        .visible = true,
    };
    assert(ush_table_columns_add(tc, &spec) == USH_OK);
    assert(ush_table_columns_solve(tc, 100.0f, 0.0f, NULL) == USH_OK);
    const ush_table_col_item item = column(100.0f, 50.0f, GISHUR_TRACK_KEEP, 0U);
    ush_table_col_layout layout;
    size_t count;
#if defined(USH_TEST_WRAP_ALLOC)
    forbid_alloc = true;
#endif
    assert(ush_table_columns_solve_values(&item, 1U, 70.0f, 0.0f, NULL, &layout, 1U, &count, NULL) == USH_OK);
    assert(count == 1U && layout.width == 70.0f);
    assert(ush_table_columns_solve(tc, 75.0f, 0.0f, NULL) == USH_OK);
    const ush_table_col_layout *solved = ush_table_columns_solved(tc, &count);
    assert(count == 1U && solved[0].width == 75.0f);
#if defined(USH_TEST_WRAP_ALLOC)
    forbid_alloc = false;
#endif
    ush_table_columns_close(tc);
}

static void test_marquee(void) {
    ush_marquee_reset(NULL);
    ush_marquee_set_engagement(NULL, true, false, false);
    ush_marquee_set_reduced_motion(NULL, true);
    ush_marquee_frame missing = ush_marquee_tick(NULL, 1.0, 200.0f, 100.0f);
    assert(missing.offset_x == 0.0f && !missing.active && !missing.needs_redraw);
    ush_marquee_config config = ush_marquee_config_default();
    assert(config.max_laps == 2U);
    config.start_dwell_sec = 1.0;
    config.end_dwell_sec = 0.5;
    config.velocity_px_per_sec = 5.0f;
    config.min_velocity_px_per_sec = 10.0f;
    config.gap_px = 10.0f;
    config.max_laps = 1U;
    ush_marquee m;
    assert(ush_marquee_init(&m, &config) == USH_OK);
    ush_marquee_frame frame = ush_marquee_tick(&m, 2.0, 100.0f, 80.0f);
    assert(!frame.active && !frame.needs_redraw && frame.offset_x == 0.0f);
    ush_marquee_set_engagement(&m, true, false, false);
    frame = ush_marquee_tick(&m, 0.5, 100.0f, 80.0f);
    assert(frame.active && frame.needs_redraw && frame.offset_x == 0.0f);
    frame = ush_marquee_tick(&m, 1.0, 100.0f, 80.0f);
    assert(frame.active && frame.needs_redraw && frame.offset_x == -5.0f);
    frame = ush_marquee_tick(&m, 1.5, 100.0f, 80.0f);
    assert(frame.offset_x == -20.0f);
    frame = ush_marquee_tick(&m, 0.5, 100.0f, 80.0f);
    assert(frame.active && !frame.needs_redraw && frame.offset_x == -20.0f);
    frame = ush_marquee_tick(&m, 0.5, 100.0f, 80.0f);
    assert(frame.offset_x == -25.0f);
    frame = ush_marquee_tick(&m, 8.5, 100.0f, 80.0f);
    assert(!frame.active && frame.needs_redraw && frame.offset_x == 0.0f);
    assert(!ush_marquee_tick(&m, 100.0, 100.0f, 80.0f).active);

    ush_marquee_set_engagement(&m, false, false, true);
    ush_marquee_set_engagement(&m, false, false, false);
    assert(ush_marquee_tick(&m, 2.0, 100.0f, 80.0f).offset_x == -10.0f);
    ush_marquee_set_reduced_motion(&m, true);
    frame = ush_marquee_tick(&m, 0.0, 100.0f, 80.0f);
    assert(!frame.active && frame.needs_redraw && frame.offset_x == 0.0f);
    ush_marquee_set_reduced_motion(&m, false);
    assert(!ush_marquee_tick(&m, 2.0, 100.0f, 80.0f).active);
    ush_marquee_set_engagement(&m, false, true, false);
    assert(!ush_marquee_tick(&m, 2.0, 50.0f, 80.0f).active);
    assert(ush_marquee_tick(&m, 2.0, 100.0f, 80.0f).offset_x == -10.0f);
    assert(ush_marquee_tick(&m, 0.0, 101.0f, 80.0f).offset_x == 0.0f);
    assert(ush_marquee_tick(&m, 2.0, 101.0f, 80.0f).offset_x == -10.0f);
    ush_marquee_reset(&m);
    assert(ush_marquee_tick(&m, 0.0, 101.0f, 80.0f).offset_x == 0.0f);

    config.max_laps = 0U;
    assert(ush_marquee_init(&m, &config) == USH_OK);
    ush_marquee_set_engagement(&m, false, true, false);
    frame = ush_marquee_tick(&m, 12502.0, 100.0f, 80.0f);
    assert(frame.active && frame.offset_x == -10.0f);
}

static ush_marquee_sample sample_at(ush_marquee_run *run, ush_marquee_input *in, uint64_t ms) {
    in->visible_ns = ms * UINT64_C(1000000);
    return ush_marquee_update(run, in);
}

static void test_automatic_marquee(void) {
    ush_marquee_input in = {
        .config = {.start_dwell_sec = 3.0, .velocity_px_per_sec = 10.0f, .gap_px = 20.0f},
        .automatic = true,
        .content_w = 100.0f,
        .viewport_w = 100.0f,
    };
    ush_marquee_run run = {0};
    assert(sample_at(&run, &in, 0).wake == USH_MARQUEE_IDLE);
    in.viewport_w = 99.0f;
    ush_marquee_sample s = sample_at(&run, &in, 95000);
    assert(s.active && s.needs_redraw && s.offset_x == 0.0f && s.wrap_x == 120.0f);
    assert(s.wake == USH_MARQUEE_REST && s.wait_ns == UINT64_C(3000000000));
    s = sample_at(&run, &in, 97500);
    assert(!s.needs_redraw && s.wait_ns == UINT64_C(500000000));
    s = sample_at(&run, &in, 98000);
    assert(s.wake == USH_MARQUEE_FRAME && s.wait_ns == 0U && !s.needs_redraw);
    s = sample_at(&run, &in, 109000);
    assert(s.offset_x == -110.0f && s.wrap_x == 10.0f && s.needs_redraw);
    assert(!sample_at(&run, &in, 109000).needs_redraw);
    s = sample_at(&run, &in, 110000);
    assert(s.wake == USH_MARQUEE_REST && s.offset_x == 0.0f && s.wrap_x == 120.0f);
    assert(sample_at(&run, &in, 309000).offset_x == -10.0f);

    in.content_id++;
    s = sample_at(&run, &in, 320000);
    assert(s.needs_redraw && s.wait_ns == UINT64_C(3000000000));
    in.content_w++;
    assert(sample_at(&run, &in, 325000).offset_x == 0.0f);
    in.viewport_w--;
    assert(sample_at(&run, &in, 330000).offset_x == 0.0f);
    assert(sample_at(&run, &in, 334000).offset_x == -10.0f);
    in.reduced_motion = true;
    s = sample_at(&run, &in, 334000);
    assert(!s.active && s.needs_redraw && s.wake == USH_MARQUEE_IDLE && s.offset_x == 0.0f);
    assert(!sample_at(&run, &in, 345000).needs_redraw);
    in.reduced_motion = false;
    assert(sample_at(&run, &in, 390000).wait_ns == UINT64_C(3000000000));
    assert(sample_at(&run, &in, 100).wait_ns == UINT64_C(3000000000));

    in.config.max_laps = 2U;
    in.config.end_dwell_sec = 0.5;
    in.content_w = 100.0f;
    in.viewport_w = 80.0f;
    assert(sample_at(&run, &in, 1000).active);
    s = sample_at(&run, &in, 6000);
    assert(s.offset_x == -20.0f && s.wake == USH_MARQUEE_REST && s.wait_ns == UINT64_C(500000000));
    assert(sample_at(&run, &in, 6500).wake == USH_MARQUEE_FRAME);
    s = sample_at(&run, &in, 32000);
    assert(!s.active && s.needs_redraw && s.wake == USH_MARQUEE_IDLE);
    assert(!sample_at(&run, &in, 50000).active);
    in.focused = true;
    assert(sample_at(&run, &in, 51000).wait_ns == UINT64_C(3000000000));
    assert(!sample_at(&run, &in, 82000).active);
    in.config.gap_px = NAN;
    assert(!sample_at(&run, &in, 83000).active);
}

static void test_engaged_marquee(void) {
    ush_marquee_input in = {
        .config = {.start_dwell_sec = 3.0, .velocity_px_per_sec = 10.0f, .gap_px = 20.0f, .max_laps = 2U},
        .content_w = 100.0f,
        .viewport_w = 80.0f,
    };
    ush_marquee_run run = {0};
    assert(sample_at(&run, &in, 0).wake == USH_MARQUEE_IDLE);
    in.tapped = true;
    assert(sample_at(&run, &in, 50000).wait_ns == UINT64_C(3000000000));
    in.tapped = false;
    assert(sample_at(&run, &in, 69000).offset_x == -10.0f);
    in.hovered = true;
    assert(sample_at(&run, &in, 70000).offset_x == -20.0f);
    in.focused = true;
    in.tapped = true;
    assert(sample_at(&run, &in, 71000).offset_x == -30.0f);
    in.hovered = false;
    in.tapped = false;
    assert(sample_at(&run, &in, 100000).offset_x == -20.0f);
    in.focused = false;
    ush_marquee_sample s = sample_at(&run, &in, 100000);
    assert(!s.active && s.needs_redraw && s.offset_x == 0.0f);
    in.tapped = true;
    assert(sample_at(&run, &in, 110000).active);
    assert(sample_at(&run, &in, 115000).offset_x == 0.0f);
    in.tapped = false;
    assert(sample_at(&run, &in, 119000).offset_x == -10.0f);
    assert(!sample_at(&run, &in, 145000).active);
    in.hovered = true;
    assert(sample_at(&run, &in, 160000).wait_ns == UINT64_C(3000000000));
    assert(sample_at(&run, &in, 164000).offset_x == -10.0f);
    in.viewport_w = 0.0f;
    assert(sample_at(&run, &in, 165000).wake == USH_MARQUEE_IDLE);
    in.viewport_w = 80.0f;
    in.hovered = false;
    in.tapped = true;
    assert(sample_at(&run, &in, 166000).active);
    in.tapped = false;
    in.focused = true;
    assert(sample_at(&run, &in, 200000).wait_ns == UINT64_C(3000000000));
}

static void test_overlay_stack(void) {
    ush_overlay_stack *st = NULL;
    assert(ush_overlay_stack_open(&st) == USH_OK);
    assert(!ush_overlay_stack_pop(st, NULL));
    ush_overlay_layer modal = {
        .id = 1U,
        .kind = USH_OVERLAY_MODAL,
        .opener_id = 101U,
        .bounds = {10.0f, 10.0f, 100.0f, 100.0f},
        .blocks_input = true,
        .suppress_background_hover = true,
        .trap_focus = true,
    };
    ush_overlay_layer menu = {
        .id = 2U,
        .kind = USH_OVERLAY_MENU,
        .opener_id = 102U,
        .bounds = {20.0f, 20.0f, 30.0f, 30.0f},
        .dismiss_on_outside_click = true,
        .trap_focus = true,
    };
    ush_overlay_layer tooltip = {
        .id = 3U,
        .kind = USH_OVERLAY_TOOLTIP,
        .bounds = {0.0f, 0.0f, 300.0f, 300.0f},
    };
    assert(ush_overlay_stack_push(st, NULL) == USH_ERR_INVALID_ARG);
    assert(ush_overlay_stack_push(NULL, &modal) == USH_ERR_INVALID_ARG);
    assert(!ush_overlay_stack_pop(NULL, NULL));
    assert(ush_overlay_stack_count(NULL) == 0U);
    assert(!ush_overlay_stack_get(NULL, 0U, &modal));
    assert(!ush_overlay_stack_set_bounds(NULL, 1U, modal.bounds));
    ush_overlay_click_result missing = ush_overlay_stack_click(NULL, 0.0f, 0.0f);
    assert(missing.action == USH_OVERLAY_CLICK_PASS && missing.id == 0U && missing.opener_id == 0U);
    assert(!ush_overlay_stack_suppresses_background_hover(NULL));
    assert(ush_overlay_stack_focus_trap(NULL) == 0U);
    assert(ush_overlay_stack_handle_escape(NULL, false, NULL) == USH_OVERLAY_ESC_PASS);
    assert(ush_overlay_stack_push(st, &modal) == USH_OK);
    assert(ush_overlay_stack_push(st, &modal) == USH_ERR_INVALID_ARG);
    assert(ush_overlay_stack_push(st, &menu) == USH_OK);
    assert(ush_overlay_stack_push(st, &tooltip) == USH_OK);
    assert(ush_overlay_stack_count(st) == 3U && ush_overlay_stack_suppresses_background_hover(st));
    assert(ush_overlay_stack_focus_trap(st) == 2U);
    assert(ush_overlay_stack_set_bounds(st, 2U, ush_rect_make(20.0f, 20.0f, 35.0f, 35.0f)));
    assert(!ush_overlay_stack_set_bounds(st, 9U, menu.bounds));
    ush_overlay_layer layer;
    assert(ush_overlay_stack_get(st, 1U, &layer) && layer.id == 2U && layer.bounds.width == 35.0f);
    assert(!ush_overlay_stack_get(st, 1U, NULL));
    assert(!ush_overlay_stack_get(st, 3U, &layer));
    ush_overlay_click_result click = ush_overlay_stack_click(st, 54.0f, 25.0f);
    assert(click.action == USH_OVERLAY_CLICK_HIT && click.id == 2U);
    ush_overlay_dismissal restored = {0};
    assert(ush_overlay_stack_handle_escape(st, true, &restored) == USH_OVERLAY_ESC_CANCEL_IME);
    assert(ush_overlay_stack_count(st) == 3U && restored.id == 0U);
    click = ush_overlay_stack_click(st, 90.0f, 90.0f);
    assert(click.action == USH_OVERLAY_CLICK_DISMISS && click.id == 2U && click.opener_id == 102U);
    assert(ush_overlay_stack_count(st) == 1U && ush_overlay_stack_focus_trap(st) == 1U);
    click = ush_overlay_stack_click(st, 0.0f, 0.0f);
    assert(click.action == USH_OVERLAY_CLICK_BLOCK && click.id == 1U);
    assert(ush_overlay_stack_handle_escape(st, false, &restored) == USH_OVERLAY_ESC_DISMISS);
    assert(restored.id == 1U && restored.opener_id == 101U);
    assert(ush_overlay_stack_handle_escape(st, false, NULL) == USH_OVERLAY_ESC_PASS);
    assert(!ush_overlay_stack_suppresses_background_hover(st) && ush_overlay_stack_focus_trap(st) == 0U);
    assert(ush_overlay_stack_click(st, 10.0f, 10.0f).action == USH_OVERLAY_CLICK_PASS);

    for (uint64_t id = 10U; id < 20U; id++) {
        tooltip.id = id;
        assert(ush_overlay_stack_push(st, &tooltip) == USH_OK);
    }
    assert(ush_overlay_stack_pop(st, &restored) && restored.id == 19U && restored.opener_id == 0U);
    assert(ush_overlay_stack_count(st) == 9U);
    ush_overlay_stack_close(st);
}

static void test_overlay_place(void) {
    ush_rect viewport = ush_rect_make(10.0f, 20.0f, 100.0f, 80.0f);
    ush_rect anchor = ush_rect_make(95.0f, 85.0f, 10.0f, 10.0f);
    ush_overlay_size size = {.width = 200.0f, .height = 200.0f};
    ush_rect placed;
    ush_overlay_side side;
    bool flipped;
    assert(ush_overlay_place(anchor, size, viewport, USH_OVERLAY_BELOW, true, &placed, &side, &flipped) == USH_OK);
    assert(flipped && side == USH_OVERLAY_ABOVE);
    assert(placed.x == 10.0f && placed.y == 20.0f && placed.width == 100.0f && placed.height == 65.0f);
    assert(ush_overlay_place(anchor, size, viewport, USH_OVERLAY_RIGHT, true, &placed, &side, &flipped) == USH_OK);
    assert(flipped && side == USH_OVERLAY_LEFT);
    assert(placed.x == 10.0f && placed.y == 20.0f && placed.width == 85.0f && placed.height == 80.0f);
    assert(ush_overlay_place(anchor, size, viewport, USH_OVERLAY_BELOW, false, &placed, &side, &flipped) == USH_OK);
    assert(!flipped && side == USH_OVERLAY_BELOW && placed.y == 95.0f && placed.height == 5.0f);
    anchor = ush_rect_make(-10.0f, 25.0f, 2.0f, 10.0f);
    size = (ush_overlay_size){.width = 40.0f, .height = 15.0f};
    assert(ush_overlay_place(anchor, size, viewport, USH_OVERLAY_LEFT, true, &placed, &side, &flipped) == USH_OK);
    assert(flipped && side == USH_OVERLAY_RIGHT && placed.x == 10.0f && placed.width == 40.0f);
    assert(ush_overlay_place(anchor, size, viewport, USH_OVERLAY_ABOVE, true, &placed, &side, &flipped) == USH_OK);
    assert(flipped && side == USH_OVERLAY_BELOW && placed.y == 35.0f && placed.height == 15.0f);
    size.width = -1.0f;
    assert(ush_overlay_place(anchor, size, viewport, USH_OVERLAY_BELOW, false, &placed, NULL, NULL) ==
           USH_ERR_INVALID_ARG);
}

static void test_navigation(void) {
    const bool disabled[] = {true, false, true, false, true};
    size_t highlight = SIZE_MAX;
    bool activate = true;
    assert(ush_menu_nav_key((ush_key_event){.key = USH_KEY_DOWN}, disabled, 5U, &highlight, &activate));
    assert(highlight == 1U && !activate);
    assert(ush_menu_nav_key((ush_key_event){.key = USH_KEY_UP}, disabled, 5U, &highlight, &activate));
    assert(highlight == 3U);
    assert(ush_menu_nav_key((ush_key_event){.key = USH_KEY_HOME}, disabled, 5U, &highlight, NULL));
    assert(highlight == 1U);
    assert(ush_menu_nav_key((ush_key_event){.key = USH_KEY_END}, disabled, 5U, &highlight, NULL));
    assert(highlight == 3U);
    assert(ush_menu_nav_key((ush_key_event){.key = USH_KEY_SPACE}, disabled, 5U, &highlight, &activate) && activate);
    highlight = 0U;
    assert(ush_menu_nav_key((ush_key_event){.key = USH_KEY_ENTER}, disabled, 5U, &highlight, &activate) && !activate);
    assert(ush_menu_nav_key((ush_key_event){.key = USH_KEY_UP}, disabled, 1U, &highlight, &activate));
    assert(highlight == SIZE_MAX);
    assert(!ush_menu_nav_key((ush_key_event){.key = USH_KEY_LEFT}, NULL, 0U, &highlight, &activate));

    const uint64_t ids[] = {30U, 40U, 50U};
    uint64_t out = 0U;
    assert(!ush_menu_nav_key((ush_key_event){.key = USH_KEY_DOWN}, NULL, 1U, NULL, NULL));
    assert(!ush_focus_trap_step((ush_key_event){.key = USH_KEY_TAB}, NULL, 1U, 30U, &out));
    assert(!ush_focus_trap_step((ush_key_event){.key = USH_KEY_TAB}, ids, 3U, 30U, NULL));
    ush_focus_modality_on_key(NULL);
    ush_focus_modality_on_pointer(NULL);
    assert(!ush_focus_modality_show_ring(NULL, true));
    assert(ush_focus_trap_step((ush_key_event){.key = USH_KEY_TAB}, ids, 3U, 0U, &out) && out == 30U);
    assert(ush_focus_trap_step((ush_key_event){.key = USH_KEY_TAB}, ids, 3U, 50U, &out) && out == 30U);
    assert(ush_focus_trap_step((ush_key_event){.key = USH_KEY_TAB, .mods = USH_MOD_SHIFT}, ids, 3U, 30U, &out) &&
           out == 50U);
    assert(!ush_focus_trap_step((ush_key_event){.key = USH_KEY_TAB, .mods = USH_MOD_CTRL}, ids, 3U, 30U, &out));
    ush_focus_modality fm = {0};
    assert(ush_focus_modality_show_ring(&fm, true) && !ush_focus_modality_show_ring(&fm, false));
    ush_focus_modality_on_key(&fm);
    assert(ush_focus_modality_show_ring(&fm, false));
    ush_focus_modality_on_pointer(&fm);
    assert(ush_focus_modality_show_ring(&fm, true) && !ush_focus_modality_show_ring(&fm, false));
}

static void test_tooltip(void) {
    ush_tooltip_init(NULL, NULL);
    assert(!ush_tooltip_pointer_move(NULL, 1U, 0U));
    assert(!ush_tooltip_pointer_enter(NULL, 1U, 0U));
    assert(!ush_tooltip_pointer_leave(NULL, 0U));
    assert(!ush_tooltip_revalidate(NULL, true, 0U));
    ush_tooltip_config config = ush_tooltip_config_default();
    config.show_delay_ms = 100U;
    config.hide_delay_ms = 30U;
    config.warm_window_ms = 80U;
    ush_tooltip tt;
    ush_tooltip_init(&tt, &config);
    assert(!ush_tooltip_pointer_enter(&tt, 10U, 0U));
    assert(!ush_tooltip_pointer_move(&tt, 10U, 99U));
    assert(ush_tooltip_revalidate(&tt, true, 100U) && tt.visible_key == 10U);
    assert(ush_tooltip_pointer_move(&tt, 20U, 101U) && tt.visible_key == 20U);
    assert(!ush_tooltip_pointer_leave(&tt, 105U) && tt.visible_key == 20U);
    assert(ush_tooltip_revalidate(&tt, true, 135U) && tt.visible_key == 0U);
    assert(ush_tooltip_pointer_enter(&tt, 30U, 136U) && tt.visible_key == 30U);
    assert(ush_tooltip_revalidate(&tt, false, 137U) && tt.visible_key == 0U && tt.key == 0U);
    assert(!ush_tooltip_pointer_enter(&tt, 30U, 138U));
    assert(!ush_tooltip_revalidate(&tt, false, 250U) && tt.visible_key == 0U);
    assert(!ush_tooltip_pointer_enter(&tt, 30U, 251U));
    assert(ush_tooltip_revalidate(&tt, true, 351U));
    assert(!ush_tooltip_pointer_leave(&tt, 352U));
    assert(ush_tooltip_pointer_enter(&tt, 40U, 433U) && tt.visible_key == 0U);
    assert(ush_tooltip_revalidate(&tt, true, 533U) && tt.visible_key == 40U);

    config.reduced_motion = true;
    ush_tooltip_init(&tt, &config);
    assert(!ush_tooltip_pointer_enter(&tt, 1U, 0U));
    assert(ush_tooltip_revalidate(&tt, true, 100U));
    assert(ush_tooltip_pointer_leave(&tt, 101U) && tt.visible_key == 0U);
}

static void test_toasts(void) {
    ush_toast_stack *st = NULL;
    assert(ush_toast_stack_open(2U, &st) == USH_OK);
    char message[] = "Saved";
    const ush_toast_spec spec = {
        .level = USH_TOAST_SUCCESS,
        .message = {message, 5U},
        .action_label = {"Undo", 4U},
        .action_tag = 46U,
        .ttl_ms = 100U,
    };
    uint64_t a, b, c;
    assert(ush_toast_stack_push(st, NULL, 0U, NULL) == USH_ERR_INVALID_ARG);
    assert(ush_toast_stack_push(st, &spec, 0U, &a) == USH_OK);
    assert(ush_toast_stack_push(st, &spec, 0U, &b) == USH_OK);
    assert(ush_toast_stack_push(st, &spec, 0U, &c) == USH_OK);
    assert(a < b && b < c && ush_toast_stack_visible_count(st) == 2U);
    message[0] = 'R';
    ush_toast_view view;
    assert(ush_toast_stack_visible_count(NULL) == 0U);
    assert(!ush_toast_stack_get_visible(NULL, 0U, &view));
    assert(ush_toast_stack_tick(NULL, 1U) == 0U);
    assert(ush_toast_stack_push(NULL, &spec, 0U, NULL) == USH_ERR_INVALID_ARG);
    assert(!ush_toast_stack_set_hovered(NULL, 1U, true, 0U));
    assert(!ush_toast_stack_dismiss(NULL, 1U, 0U));
    assert(!ush_toast_stack_trigger_action(NULL, 1U, 0U, NULL));
    assert(ush_toast_stack_get_visible(st, 0U, &view));
    assert(view.id == a && view.level == USH_TOAST_SUCCESS && view.message.len == 5U &&
           memcmp(view.message.data, "Saved", 5U) == 0 && view.action_label.len == 4U &&
           memcmp(view.action_label.data, "Undo", 4U) == 0);
    assert(!ush_toast_stack_get_visible(st, 0U, NULL));
    assert(!ush_toast_stack_get_visible(st, 2U, &view));
    assert(!ush_toast_stack_trigger_action(st, c, 10U, NULL));
    assert(ush_toast_stack_set_hovered(st, a, true, 25U));
    assert(!ush_toast_stack_set_hovered(st, c, true, 25U));
    assert(ush_toast_stack_tick(st, 100U) == 1U);
    assert(ush_toast_stack_get_visible(st, 1U, &view) && view.id == c);
    assert(ush_toast_stack_set_hovered(st, a, false, 125U));
    assert(ush_toast_stack_tick(st, 199U) == 0U);
    assert(ush_toast_stack_tick(st, 200U) == 2U);
    assert(!ush_toast_stack_dismiss(st, b, 200U));

    uint64_t action_id;
    assert(ush_toast_stack_push(st, &spec, 210U, &action_id) == USH_OK && action_id > c);
    ush_toast_action action = {0};
    assert(ush_toast_stack_trigger_action(st, action_id, 250U, &action));
    assert(action.id == action_id && action.action_tag == 46U && ush_toast_stack_visible_count(st) == 0U);
    ush_toast_stack_close(st);

    assert(ush_toast_stack_open(0U, &st) == USH_OK);
    const ush_toast_spec persistent = {.level = USH_TOAST_INFO, .message = {"Ready", 5U}};
    for (size_t i = 0U; i < 10U; i++) {
        assert(ush_toast_stack_push(st, &persistent, 0U, &a) == USH_OK);
    }
    assert(ush_toast_stack_tick(st, UINT64_MAX) == 0U && ush_toast_stack_visible_count(st) == 10U);
    assert(!ush_toast_stack_trigger_action(st, a, UINT64_MAX, &action) && action.id == action_id);
    assert(ush_toast_stack_dismiss(st, a, UINT64_MAX) && ush_toast_stack_visible_count(st) == 9U);
    ush_toast_stack_close(st);
}

int main(void) {
    test_scroll_burst();
    test_scrollbar_axes();
    test_table_roles_and_trade();
    test_table_drop_and_size();
    test_table_allocations();
    test_marquee();
    test_automatic_marquee();
    test_engaged_marquee();
    test_overlay_stack();
    test_overlay_place();
    test_navigation();
    test_tooltip();
    test_toasts();
    puts("OK: test_controls_p2 passed");
    return 0;
}
