#include <umber-shell/common.h>
#include <umber-shell/controls.h>
#include <umber-shell/dsl.h>
#include <umber-shell/host.h>
#include <umber-shell/layer.h>
#include <umber-shell/media.h>
#include <umber-shell/plat.h>

#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>

int main() {
    assert(std::strcmp(ush_status_name(USH_OK), "ok") == 0);
    assert(std::strcmp(ush_status_name(USH_ERR_DENIED), "denied") == 0);
    assert(std::strcmp(ush_status_name(USH_ERR_TIMEOUT), "timeout") == 0);
    assert(std::strcmp(ush_status_name(USH_ERR_BUSY), "busy") == 0);

    ush_text_input *ti = nullptr;
    assert(ush_text_input_open(&ti) == USH_OK);
    bool changed = false;
    assert(ush_text_input_insert_utf8(ti, "hello", 5U, 10ULL, 200.0f, nullptr, &changed) == USH_OK && changed);
    assert(ush_text_input_text(ti).len == 5U);
    ush_text_input_close(ti);

    ush_text_area *ta = nullptr;
    assert(ush_text_area_open(&ta) == USH_OK);
    assert(ush_text_area_insert_utf8(ta, "a\nb", 3U, 10ULL, 200.0f, 100.0f, nullptr, &changed) == USH_OK && changed);
    assert(ush_text_area_line_count(ta) == 2U);
    ush_text_area_close(ta);

    ush_selection *sel = nullptr;
    assert(ush_selection_open(&sel) == USH_OK);
    assert(ush_selection_click(sel, 2U, 10U, USH_MOD_NONE) == USH_OK);
    assert(ush_selection_click(sel, 5U, 10U, USH_MOD_SHIFT | USH_MOD_CTRL) == USH_OK);
    assert(ush_selection_count(sel) == 4U);
    ush_selection_close(sel);

    ush_scroll *scroll = nullptr;
    assert(ush_scroll_open(&scroll) == USH_OK);
    ush_scroll_set_max_steps(scroll, USH_SCROLL_DEFAULT_MAX_STEPS);
    ush_scroll_close(scroll);
    ush_table_solve_policy columns = ush_table_solve_policy_default();
    assert(columns.snap_integer_widths);
    ush_marquee ticker = {};
    assert(ush_marquee_init(&ticker, nullptr) == USH_OK);
    assert(!ush_marquee_tick(&ticker, 0.0, 120.0f, 80.0f).active);
    ush_overlay_stack *overlays = nullptr;
    assert(ush_overlay_stack_open(&overlays) == USH_OK);
    assert(ush_overlay_stack_handle_escape(overlays, true, nullptr) == USH_OVERLAY_ESC_CANCEL_IME);
    ush_overlay_stack_close(overlays);
    ush_tooltip tooltip = {};
    ush_tooltip_init(&tooltip, nullptr);
    assert(tooltip.visible_key == 0U);
    ush_toast_stack *toasts = nullptr;
    assert(ush_toast_stack_open(3U, &toasts) == USH_OK);
    assert(ush_toast_stack_visible_count(toasts) == 0U);
    ush_toast_stack_close(toasts);
    ush_focus_modality modality = {};
    assert(ush_focus_modality_show_ring(&modality, true));

    ush_portal_config pcfg = {};
    pcfg.disable_dbus = true;
    ush_portal *portal = nullptr;
    assert(ush_portal_open_with_config(&pcfg, &portal) == USH_OK);
    assert(!ush_portal_is_available(portal));
    ush_portal_close(portal);

    ush_cover_cache_config ccfg = ush_cover_cache_config_default();
    ccfg.sync_decode = true;
    ush_cover_cache *cache = nullptr;
    assert(ush_cover_cache_open(&ccfg, &cache) == USH_OK);
    assert(ush_cover_cache_bytes_used(cache) == 0U);
    ush_cover_cache_close(cache);

    const char *src = "[glass bar]\nblur 2\n";
    ush_dsl_parse_opts opts = ush_dsl_opts_skin();
    ush_dsl_doc *doc = nullptr;
    assert(ush_dsl_parse(src, std::strlen(src), &opts, &doc, nullptr) == USH_OK);
    assert(ush_dsl_section_count(doc) == 1U);
    ush_dsl_doc_close(doc);

    assert(ush_snap_font_px(13.0f, 1.5f) == 20.0f);
    assert(ush_layer_scale_pixels(200U, 150U) == 250U);
    assert(ush_layer_rgba_to_premul_argb(0xFF0000FFU) == 0xFFFF0000U);
    ush_layer_cpu_config cpu_cfg = ush_layer_cpu_config_default();
    assert(cpu_cfg.transparent && !cpu_cfg.text_quarter);
    assert(ush_layer_cpu_target_is_shed(nullptr));
    assert(ush_layer_cpu_target_measure_core(nullptr) == nullptr);
    assert(ush_layer_cpu_target_cpu(nullptr) == nullptr);
    ush_layer_cpu_target_close(nullptr);
    assert(!ush_layer_has_keyboard(nullptr));
    assert(!ush_layer_has_cursor_shape(nullptr));
    assert(ush_layer_repeat_timeout_ms(nullptr, 0ULL) == -1);
    assert(!ush_layer_surface_output_size(nullptr, nullptr, nullptr));
    assert(ush_layer_surface_output_name(nullptr) == nullptr);
    ush_clipboard_ops lclip = ush_layer_clipboard_ops();
    assert(lclip.get_text != nullptr && lclip.set_text != nullptr);
    assert(ush_snap_text_scale(1001.0f / 801.0f, 801.0f, 1.0f) == 1.25f);
    assert(ush_snap_text_scale(1402.0f / 801.0f, 801.0f, 1.25f) == 1.75f);
    ush_host_config hcfg = ush_host_config_default();
    assert(!hcfg.enable_governor);
    hcfg.width = 64;
    hcfg.height = 64;
    hcfg.backend = USH_BACKEND_CPU;
    hcfg.offscreen = true;
    ush_host *host = nullptr;
    assert(ush_host_open(&hcfg, &host) == USH_OK);
    assert(!ush_host_governor_enabled(host));
    ush_host_set_governor_enabled(host, true);
    assert(ush_host_governor_enabled(host));
    ush_host_set_glass_mode(host, UMBER_GLASS_REDUCED);
    ush_host_clear_glass_override(host);
    ush_host_set_governor_enabled(host, false);
    ush_geometry_snapshot geom = ush_host_geometry(host);
    assert(geom.logical_w == 64 && geom.logical_h == 64 && geom.geometry_gen == 1U);
    assert(geom.text_scale == 1.0f && geom.viewport_w == 64.0f && geom.viewport_h == 64.0f);
    assert(ush_host_geometry_gen(host) == 1U);
    assert(ush_host_note_geometry_change(host, 801, 600, 1001, 750));
    geom = ush_host_geometry(host);
    assert(geom.geometry_gen == 2U && geom.text_scale == 1.25f);
    assert(geom.viewport_w > 800.7f && geom.viewport_w < 800.9f && geom.viewport_h == 600.0f);
    ush_host_set_wake_callback(host, nullptr, nullptr);
    ush_host_set_typed_wake_callback(host, nullptr, nullptr);
    assert(ush_host_take_wake_flags(host) == USH_WAKE_NONE);
    assert(ush_host_peek_wake_flags(host) == USH_WAKE_NONE);
    assert(ush_host_is_focused(host));
    assert(!ush_host_take_cancel_interaction(host));
    assert(!ush_host_has_image_error(host));
    assert(!ush_host_take_image_error(host, nullptr, nullptr, 0U));
    ush_host_purge_images(host);
    assert(ush_host_image_retire_seq(host) == 1U);
    assert(ush_host_take_wake_flags(host) == USH_WAKE_RETIREMENT);
    SDL_MouseWheelEvent wheel = {};
    wheel.y = 1.5f;
    assert(ush_event_classify_wheel(&wheel) == USH_WHEEL_DISCRETE);
    wheel.y = 0.25f;
    assert(ush_event_classify_wheel(&wheel) == USH_WHEEL_PRECISE);
    SDL_Event focus_lost = {};
    focus_lost.type = SDL_EVENT_WINDOW_FOCUS_LOST;
    assert(ush_event_cancels_interaction(&focus_lost, 0U));
    assert(!ush_event_wait_coalesced(nullptr, 0));
    umber_frame frame = {};
    frame.clear = ush_rgba_pack(12U, 34U, 56U, 255U);
    assert(ush_host_begin_frame(host, &geom));
    assert(ush_host_wait_idle_timeout(host, UINT64_C(100000000)) == USH_OK);
    assert(!ush_host_has_worker_failure(host));
    assert(!ush_host_take_worker_failure(host, nullptr, 0U, nullptr, nullptr));
    assert(!ush_host_take_redraw_needed(host));
    assert(!ush_host_present_pending(host));
    ush_host_set_gpu_timing_enabled(host, true);
    assert(ush_host_gpu_timing_enabled(host));
    ush_host_set_gpu_timing_enabled(host, false);
    assert(ush_host_submit_frame_for_geometry(host, &frame, &geom) == USH_OK);
    ush_host_stats stats = {};
    ush_host_stats_get(host, &stats);
    assert(stats.submitted_frames == 1U && stats.presented_frames == 1U);
    assert(stats.geometry_gen == 2U && stats.present_gen == 1U);
    assert(stats.present_wait_calls == 0U && stats.present_wait_timeouts == 0U);
    assert(stats.transient_skips == 0U && !stats.worker_failed);
    assert(stats.image_upload_errors == 0U && stats.retired_image_ops == 1U);
    ush_host_close(host);

    ush_see_through *st = nullptr;
    assert(ush_see_through_open(false, &st) == USH_OK);
    assert(ush_see_through_state_get(st) == USH_SEE_THROUGH_OFF);
    ush_see_through_close(st);

    ush_studio_window_config scfg = ush_studio_window_config_default();
    scfg.width = 128;
    scfg.height = 96;
    scfg.offscreen = true;
    ush_studio_window *sw = nullptr;
    assert(ush_studio_window_open(&scfg, &sw) == USH_OK);
    assert(ush_studio_window_id(sw) == 0U);
    ush_window_metrics sm = {};
    ush_studio_window_metrics(sw, &sm);
    assert(sm.logical_w == 128 && sm.logical_h == 96 && sm.scale_x == 1.0f && sm.scale_y == 1.0f);
    assert(sm.text_scale == 1.0f && sm.viewport_w == 128.0f && sm.viewport_h == 96.0f);
    bool sclose = false;
    bool sresized = false;
    SDL_Event sev = {};
    sev.type = SDL_EVENT_WINDOW_RESIZED;
    sev.window.data1 = 160;
    sev.window.data2 = 120;
    assert(ush_studio_window_handle_event(sw, &sev, &sclose, &sresized) && !sclose && sresized);
    assert(ush_studio_window_begin_frame(sw, &sm));
    assert(ush_studio_window_present(sw, &frame) == USH_OK);
    assert(ush_studio_window_presented_frames(sw) == 1U);
    assert(!ush_studio_window_needs_retry(sw));
    assert(!ush_studio_window_take_retry_needed(sw));
    ush_studio_window_close(sw);

    std::printf("OK: test_cpp26 passed\n");
    return 0;
}
