#include <umber-shell/host.h>

#include <assert.h>
#include <stdio.h>

int main(void) {
    assert(ush_snap_font_px(13.0f, 1.25f) == 16.0f);
    assert(ush_snap_text_scale(1001.0f / 801.0f, 801.0f, 1.0f) == 1.25f);

    ush_host_config cfg = ush_host_config_default();
    cfg.width = 64;
    cfg.height = 64;
    cfg.backend = USH_BACKEND_CPU;
    cfg.offscreen = true;

    ush_host *h = NULL;
    assert(ush_host_open(&cfg, &h) == USH_OK);
    ush_geometry_snapshot geom = {0};
    assert(ush_host_begin_frame(h, &geom));
    umber_frame frame = {.clear = ush_rgba_pack(10U, 20U, 30U, 255U)};
    assert(ush_host_submit_frame_for_geometry(h, &frame, &geom) == USH_OK);
    assert(ush_host_wait_idle_timeout(h, UINT64_C(100000000)) == USH_OK);
    assert(!ush_host_has_worker_failure(h));
    assert(!ush_host_has_image_error(h));
    ush_host_purge_images(h);
    assert(ush_host_image_retire_seq(h) == 1U);
    assert((ush_host_take_wake_flags(h) & (uint32_t)USH_WAKE_RETIREMENT) != 0U);
    assert(!ush_event_wait_coalesced(NULL, 0));
    SDL_MouseWheelEvent wheel = {.y = 1.5f};
    assert(ush_event_classify_wheel(&wheel) == USH_WHEEL_DISCRETE);

    ush_host_stats st = {0};
    ush_host_stats_get(h, &st);
    assert(st.submitted_frames == 1U && st.presented_frames == 1U);
    ush_host_close(h);

    ush_see_through *see = NULL;
    assert(ush_see_through_open(false, &see) == USH_OK);
    assert(ush_see_through_state_get(see) == USH_SEE_THROUGH_OFF);
    ush_see_through_close(see);

    printf("OK: test_install_host_c11 passed\n");
    return 0;
}
