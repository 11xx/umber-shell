#define _POSIX_C_SOURCE 200809L

#include <umber-shell/layer.h>

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void test_math_helpers(void) {
    assert(ush_layer_scale_pixels(0U, 120U) == 0U);
    assert(ush_layer_scale_pixels(100U, 0U) == 0U);
    assert(ush_layer_scale_pixels(200U, 120U) == 200U);
    assert(ush_layer_scale_pixels(200U, 150U) == 250U);
    assert(ush_layer_scale_pixels(100U, 180U) == 150U);
    assert(ush_layer_scale_pixels(1U, 1U) == 1U);
    assert(ush_layer_scale_pixels(132U, UINT32_MAX) == 0U);

    assert(ush_layer_rgba_to_premul_argb(0xFF0000FFU) == 0xFFFF0000U);
    assert(ush_layer_rgba_to_premul_argb(0xFF00FF00U) == 0xFF00FF00U);
    assert(ush_layer_rgba_to_premul_argb(0xFFFF0000U) == 0xFF0000FFU);
    assert(ush_layer_rgba_to_premul_argb(0x00123456U) == 0x00000000U);
    assert(ush_layer_rgba_to_premul_argb(0x80FFFFFFU) == 0x80808080U);
}

static void test_defaults_and_null_guards(void) {
    ush_layer_surface_config cfg = ush_layer_surface_config_default();
    assert(cfg.plane == USH_LAYER_OVERLAY);
    assert(cfg.keyboard == USH_LAYER_KEYBOARD_NONE);
    assert(cfg.input_mode == USH_LAYER_INPUT_NONE);

    assert(ush_layer_open(NULL, NULL) == USH_ERR_INVALID_ARG);
    ush_layer *bad = NULL;
    assert(ush_layer_open("ush-nonexistent-wayland-display-999999", &bad) == USH_ERR_UNAVAILABLE);
    assert(bad == NULL);

    ush_layer_close(NULL);
    ush_layer_surface_close(NULL);
    ush_layer_strip_close(NULL);
    ush_layer_cpu_target_close(NULL);
    ush_layer_cpu_target_shed(NULL);
    ush_layer_cpu_target_invalidate(NULL);
    assert(ush_layer_cpu_target_is_shed(NULL));
    assert(ush_layer_cpu_target_measure_core(NULL) == NULL);
    assert(ush_layer_cpu_target_cpu(NULL) == NULL);
    ush_layer_cpu_config ccfg = ush_layer_cpu_config_default();
    assert(ccfg.transparent && !ccfg.text_quarter && ccfg.face_count == 0);
    ush_layer_cpu_target *bad_cpu = NULL;
    assert(ush_layer_surface_open_cpu_target(NULL, &ccfg, &bad_cpu) == USH_ERR_INVALID_ARG);
    assert(ush_layer_cpu_target_resize(NULL, 120U) == USH_ERR_INVALID_ARG);
    assert(ush_layer_cpu_target_draw(NULL, NULL) == USH_ERR_INVALID_ARG);
    assert(ush_layer_cpu_target_restore(NULL, NULL) == USH_ERR_INVALID_ARG);
    ush_layer_cpu_stats cstats = {.frames_drawn = 99U};
    ush_layer_cpu_target_stats(NULL, &cstats);
    assert(cstats.frames_drawn == 0U);
    assert(ush_layer_display_fd(NULL) == -1);
    assert(!ush_layer_has_shell(NULL));
    assert(!ush_layer_has_subcompositor(NULL));
    ush_layer_surface *no_child = NULL;
    assert(ush_layer_child_open(NULL, 0, 0, 10U, 10U, &no_child) == USH_ERR_INVALID_ARG);
    assert(ush_layer_surface_parent(NULL) == NULL);
    assert(!ush_layer_has_shm(NULL));
    assert(!ush_layer_has_keyboard(NULL));
    assert(!ush_layer_has_cursor_shape(NULL));
    assert(!ush_layer_has_capture(NULL));
    assert(ush_layer_capture_protocol_best(NULL) == USH_LAYER_CAPTURE_NONE);
    ush_layer_capture_config cap_cfg = ush_layer_capture_config_default();
    assert(cap_cfg.timeout_ms > 0U && !cap_cfg.prefer_wlr_screencopy);
    ush_layer_capture *bad_cap = NULL;
    assert(ush_layer_capture_start(NULL, &cap_cfg, NULL, NULL, &bad_cap) == USH_ERR_INVALID_ARG);
    assert(ush_layer_capture_timeout_ms(NULL, 0U) == -1);
    ush_layer_capture_check_timeout(NULL, 0U);
    assert(ush_layer_capture_state_get(NULL) == USH_LAYER_CAPTURE_IDLE);
    ush_layer_capture_result cap_res = {0};
    assert(!ush_layer_capture_result_get(NULL, &cap_res));
    ush_layer_capture_close(NULL);
    ush_layer_rect lrect = {0};
    assert(!ush_layer_surface_logical_rect(NULL, &lrect));
    assert(ush_layer_cpu_target_capture_backdrop(NULL, 100U, NULL, NULL) == USH_ERR_INVALID_ARG);
    assert(ush_layer_cpu_target_capture_backdrop_region(NULL, &cap_cfg, NULL, NULL) == USH_ERR_INVALID_ARG);
    assert(ush_layer_cpu_target_backdrop_timeout_ms(NULL, 0U) == -1);
    ush_layer_cpu_target_check_backdrop_timeout(NULL, 0U);
    assert(ush_layer_cpu_target_wait_backdrop(NULL, 10U) == USH_ERR_INVALID_ARG);
    assert(ush_layer_cpu_target_backdrop_state(NULL) == USH_LAYER_CAPTURE_IDLE);
    assert(ush_layer_cpu_target_backdrop_protocol(NULL) == USH_LAYER_CAPTURE_NONE);
    assert(!ush_layer_cpu_target_has_backdrop(NULL));
    ush_layer_cpu_target_clear_backdrop(NULL);
    assert(ush_layer_surface_scale_num(NULL) == (uint32_t)USH_LAYER_SCALE_UNIT);
    assert(ush_layer_surface_open(NULL, &cfg, NULL) == USH_ERR_INVALID_ARG);
    assert(ush_layer_strip_open(NULL, NULL, NULL) == USH_ERR_INVALID_ARG);
    assert(ush_layer_surface_set_keyboard_interactivity(NULL, USH_LAYER_KEYBOARD_ON_DEMAND) == USH_ERR_INVALID_ARG);
    assert(ush_layer_surface_set_anchor(NULL, USH_LAYER_ANCHOR_TOP) == USH_ERR_INVALID_ARG);
    assert(ush_layer_surface_request_geometry(NULL, 0, 0, 32U, 16U) == USH_ERR_INVALID_ARG);
    ush_layer_geometry lgeom = {0};
    assert(!ush_layer_surface_applied_geometry(NULL, &lgeom));
    assert(!ush_layer_surface_pending_geometry(NULL, &lgeom));
    assert(!ush_layer_surface_geometry_pending(NULL));
    uint32_t ow = 123U;
    uint32_t oh = 456U;
    assert(!ush_layer_surface_output_size(NULL, &ow, &oh));
    assert(ow == 123U && oh == 456U);
    assert(ush_layer_surface_output_name(NULL) == NULL);
    assert(ush_layer_output_count(NULL) == 0U);
    ush_layer_output_info oi = {0};
    assert(!ush_layer_output_info_at(NULL, 0U, &oi));
    ush_layer_set_keyboard_callback(NULL, NULL, NULL);
    assert(ush_layer_repeat_timeout_ms(NULL, 1000ULL) == -1);
    ush_layer_dispatch_repeat(NULL, 1000ULL);
    assert(ush_layer_set_cursor_shape(NULL, 0U, USH_LAYER_CURSOR_DEFAULT) == USH_ERR_INVALID_ARG);

    ush_clipboard_ops clip = ush_layer_clipboard_ops();
    assert(clip.get_text != NULL && clip.set_text != NULL && clip.free_text != NULL);
    const char *orig_wl = getenv("WAYLAND_DISPLAY");
    char saved_wl[256] = "";
    if (orig_wl != NULL) {
        size_t n = strlen(orig_wl);
        if (n >= sizeof saved_wl) {
            n = sizeof saved_wl - 1U;
        }
        memcpy(saved_wl, orig_wl, n);
        saved_wl[n] = '\0';
    }
    assert(unsetenv("WAYLAND_DISPLAY") == 0);
    char *clip_text = NULL;
    size_t clip_len = 0U;
    assert(clip.get_text(clip.userdata, &clip_text, &clip_len) == USH_ERR_UNAVAILABLE);
    assert(clip.set_text(clip.userdata, "abc", 3U) == USH_ERR_UNAVAILABLE);
    assert(clip.set_text(clip.userdata, NULL, 1U) == USH_ERR_INVALID_ARG);
    if (orig_wl != NULL) {
        assert(setenv("WAYLAND_DISPLAY", saved_wl, 1) == 0);
    }
}

static void noop_key_cb(void *user_data, const ush_layer_key_event *event) {
    (void)user_data;
    (void)event;
}

static void test_live_wayland_layer_and_strips(void) {
    const char *wl = getenv("WAYLAND_DISPLAY");
    if (wl == NULL || wl[0] == '\0') {
        return;
    }
    ush_layer *layer = NULL;
    if (ush_layer_open(NULL, &layer) != USH_OK) {
        return;
    }
    assert(ush_layer_display_fd(layer) >= 0);
    assert(ush_layer_roundtrip(layer) == USH_OK);
    if (!ush_layer_has_shell(layer)) {
        ush_layer_close(layer);
        return;
    }
    size_t out_n = ush_layer_output_count(layer);
    ush_layer_output_info oi = {0};
    assert(!ush_layer_output_info_at(layer, out_n, &oi));
    for (size_t i = 0U; i < out_n; ++i) {
        assert(ush_layer_output_info_at(layer, i, &oi));
        assert(oi.logical_w > 0U && oi.logical_h > 0U);
    }

    ush_layer_surface_config def = ush_layer_surface_config_default();
    ush_layer_surface *def_surf = NULL;
    assert(ush_layer_surface_open(layer, &def, &def_surf) == USH_OK);
    assert(ush_layer_roundtrip(layer) == USH_OK);
    assert(ush_layer_surface_is_configured(def_surf));
    ush_layer_surface_close(def_surf);

    ush_layer_surface_config bad = def;
    bad.width = 0U;
    ush_layer_surface *bad_surf = NULL;
    assert(ush_layer_surface_open(layer, &bad, &bad_surf) == USH_ERR_INVALID_ARG);
    bad = def;
    bad.plane = (ush_layer_plane)7;
    assert(ush_layer_surface_open(layer, &bad, &bad_surf) == USH_ERR_INVALID_ARG);
    bad = def;
    bad.anchor = 0x20U;
    assert(ush_layer_surface_open(layer, &bad, &bad_surf) == USH_ERR_INVALID_ARG);
    bad = def;
    bad.output_name = "USH-NO-SUCH-MONITOR-999";
    assert(ush_layer_surface_open(layer, &bad, &bad_surf) == USH_ERR_UNAVAILABLE);
    assert(ush_layer_roundtrip(layer) == USH_OK);

    ush_layer_surface_config cfg = ush_layer_surface_config_default();
    cfg.namespace_name = "ush-layer-test";
    cfg.plane = USH_LAYER_OVERLAY;
    cfg.anchor = USH_LAYER_ANCHOR_TOP | USH_LAYER_ANCHOR_LEFT;
    cfg.margins = (ush_layer_margins){.top = 8, .left = 8};
    cfg.width = 32U;
    cfg.height = 16U;
    cfg.keyboard = USH_LAYER_KEYBOARD_NONE;
    cfg.input_mode = USH_LAYER_INPUT_NONE;

    ush_layer_surface *surf = NULL;
    assert(ush_layer_surface_open(layer, &cfg, &surf) == USH_OK);
    assert(ush_layer_surface_set_size(surf, 0U, 16U) == USH_ERR_INVALID_ARG);
    assert(ush_layer_roundtrip(layer) == USH_OK);
    assert(ush_layer_surface_is_configured(surf));
    assert(!ush_layer_surface_is_closed(surf));
    assert(ush_layer_surface_scale_num(surf) >= (uint32_t)USH_LAYER_SCALE_UNIT);

    uint32_t lw = 0U;
    uint32_t lh = 0U;
    ush_layer_surface_logical_size(surf, &lw, &lh);
    assert(lw == 32U && lh == 16U);

    ush_layer_rect hit = {.x = 0, .y = 0, .width = 16, .height = 16};
    assert(ush_layer_surface_set_input_region(surf, USH_LAYER_INPUT_RECTS, &hit, 1U) == USH_OK);
    assert(ush_layer_surface_set_margin(surf, (ush_layer_margins){.top = 12, .left = 12}) == USH_OK);

    /* Dynamic keyboard interactivity & anchor updates. */
    assert(ush_layer_surface_set_keyboard_interactivity(surf, (ush_layer_keyboard)99) == USH_ERR_INVALID_ARG);
    assert(ush_layer_surface_set_keyboard_interactivity(surf, USH_LAYER_KEYBOARD_ON_DEMAND) == USH_OK);
    assert(ush_layer_surface_set_anchor(surf, 0x40U) == USH_ERR_INVALID_ARG);
    assert(ush_layer_surface_set_anchor(surf, USH_LAYER_ANCHOR_BOTTOM | USH_LAYER_ANCHOR_RIGHT) == USH_OK);
    assert(ush_layer_surface_commit(surf) == USH_OK);
    assert(ush_layer_roundtrip(layer) == USH_OK);
    assert(ush_layer_surface_set_keyboard_interactivity(surf, USH_LAYER_KEYBOARD_NONE) == USH_OK);
    assert(ush_layer_surface_commit(surf) == USH_OK);
    assert(ush_layer_roundtrip(layer) == USH_OK);

    /* Keyboard callback, repeat polling, and cursor shape validation. */
    ush_layer_set_keyboard_callback(layer, noop_key_cb, NULL);
    assert(ush_layer_repeat_timeout_ms(layer, 1000ULL) == -1);
    ush_layer_dispatch_repeat(layer, 1000ULL);
    assert(ush_layer_set_cursor_shape(layer, 0U, (ush_layer_cursor)99) == USH_ERR_INVALID_ARG);
    ush_status cur_st = ush_layer_set_cursor_shape(layer, 0U, USH_LAYER_CURSOR_TEXT);
    assert(cur_st == (ush_layer_has_cursor_shape(layer) ? USH_OK : USH_ERR_UNAVAILABLE));

    /* Output logical size query when output is resolved. */
    uint32_t out_w = 0U;
    uint32_t out_h = 0U;
    if (ush_layer_surface_output_size(surf, &out_w, &out_h)) {
        assert(out_w > 0U && out_h > 0U);
    }

    if (ush_layer_has_subcompositor(layer) && ush_layer_has_shm(layer)) {
        ush_layer_strip_spec spec = {
            .x = -2,
            .y = -2,
            .width = 36,
            .height = 2,
            .rgba = 0xE030B0FFU,
            .visible = true,
        };
        ush_layer_strip *strip = NULL;
        assert(ush_layer_strip_open(surf, &spec, &strip) == USH_OK);
        spec.rgba = 0xE0FF8020U;
        assert(ush_layer_strip_update(strip, &spec) == USH_OK);
        spec.visible = false;
        assert(ush_layer_strip_update(strip, &spec) == USH_OK);
        assert(ush_layer_surface_commit(surf) == USH_OK);
        assert(ush_layer_roundtrip(layer) == USH_OK);
        ush_layer_strip_close(strip);

        /* A child surface sits outside the parent's box, moves and resizes through request_geometry,
         * and closes with its parent's surfaces intact. */
        ush_layer_surface *child = NULL;
        assert(ush_layer_child_open(surf, 4, -40, 30U, 36U, &child) == USH_OK);
        assert(ush_layer_surface_parent(child) == surf);
        assert(ush_layer_surface_is_configured(child));
        ush_layer_surface *grandchild = NULL;
        assert(ush_layer_child_open(child, 0, 0, 4U, 4U, &grandchild) == USH_ERR_INVALID_ARG);
        assert(ush_layer_surface_request_geometry(child, 6, -44, 30U, 36U) == USH_OK);
        ush_layer_geometry cg = {0};
        assert(ush_layer_surface_applied_geometry(child, &cg));
        assert(cg.margins.left == 6 && cg.margins.top == -44 && cg.width == 30U && cg.height == 36U);
        assert(ush_layer_surface_request_geometry(child, 6, -60, 30U, 52U) == USH_OK);
        assert(!ush_layer_surface_geometry_pending(child));
        assert(ush_layer_surface_applied_geometry(child, &cg));
        assert(cg.height == 52U && cg.margins.top == -60);
        assert(ush_layer_surface_scale_num(child) == ush_layer_surface_scale_num(surf));
        assert(ush_layer_surface_commit(surf) == USH_OK);
        assert(ush_layer_roundtrip(layer) == USH_OK);
        ush_layer_surface_close(child);
        assert(ush_layer_surface_commit(surf) == USH_OK);
        assert(ush_layer_roundtrip(layer) == USH_OK);
    }

    ush_layer_surface_close(surf);
    ush_layer_close(layer);
}

int main(void) {
    test_math_helpers();
    test_defaults_and_null_guards();
    test_live_wayland_layer_and_strips();
    puts("test_layer: OK");
    return 0;
}
