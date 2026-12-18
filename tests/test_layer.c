#define _POSIX_C_SOURCE 200809L

#include <umber-shell/layer.h>

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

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
    assert(ush_layer_display_fd(NULL) == -1);
    assert(!ush_layer_has_shell(NULL));
    assert(!ush_layer_has_subcompositor(NULL));
    assert(!ush_layer_has_shm(NULL));
    assert(ush_layer_surface_scale_num(NULL) == (uint32_t)USH_LAYER_SCALE_UNIT);
    assert(ush_layer_surface_open(NULL, &cfg, NULL) == USH_ERR_INVALID_ARG);
    assert(ush_layer_strip_open(NULL, NULL, NULL) == USH_ERR_INVALID_ARG);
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
