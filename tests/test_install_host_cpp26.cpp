#include <umber-shell/host.h>

#include <cassert>
#include <cstdio>

int main() {
    assert(ush_snap_font_px(13.0f, 1.5f) == 20.0f);
    assert(ush_snap_text_scale(1001.0f / 801.0f, 801.0f, 1.0f) == 1.25f);

    ush_host_config cfg = ush_host_config_default();
    cfg.width = 64;
    cfg.height = 64;
    cfg.backend = USH_BACKEND_CPU;
    cfg.offscreen = true;

    ush_host *h = nullptr;
    assert(ush_host_open(&cfg, &h) == USH_OK);
    ush_geometry_snapshot geom = {};
    assert(ush_host_begin_frame(h, &geom));
    umber_frame frame = {};
    frame.clear = ush_rgba_pack(40U, 50U, 60U, 255U);
    assert(ush_host_submit_frame_for_geometry(h, &frame, &geom) == USH_OK);
    assert(ush_host_wait_idle_timeout(h, UINT64_C(100000000)) == USH_OK);
    assert(!ush_host_has_worker_failure(h));
    assert(!ush_host_has_image_error(h));
    ush_host_purge_images(h);
    assert(ush_host_image_retire_seq(h) == 1U);
    assert((ush_host_take_wake_flags(h) & static_cast<uint32_t>(USH_WAKE_RETIREMENT)) != 0U);
    assert(!ush_event_wait_coalesced(nullptr, 0));
    SDL_MouseWheelEvent wheel = {};
    wheel.y = 0.25f;
    assert(ush_event_classify_wheel(&wheel) == USH_WHEEL_PRECISE);

    ush_host_stats st = {};
    ush_host_stats_get(h, &st);
    assert(st.submitted_frames == 1U && st.presented_frames == 1U);
    ush_host_close(h);

    ush_see_through *see = nullptr;
    assert(ush_see_through_open(false, &see) == USH_OK);
    assert(ush_see_through_state_get(see) == USH_SEE_THROUGH_OFF);
    ush_see_through_close(see);

    std::printf("OK: test_install_host_cpp26 passed\n");
    return 0;
}
