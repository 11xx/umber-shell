#define _GNU_SOURCE

#include "../src/host/ush_host_internal.h"

#include <umber-shell/host.h>
#include <umber-shell/media.h>
#include <umber-shell/plat.h>

#include <assert.h>
#include <dlfcn.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <umber/gate.h>
#include <umber_vulkan.h>
#include <unistd.h>

static void test_snap_font_px(void) {
    assert(ush_snap_font_px(14.0f, 1.0f) == 14.0f);
    assert(ush_snap_font_px(13.0f, 1.25f) == 16.0f);
    assert(ush_snap_font_px(14.0f, 1.25f) == 18.0f);
    assert(ush_snap_font_px(13.0f, 1.5f) == 20.0f);
    assert(ush_snap_font_px(15.0f, 1.5f) == 23.0f);
    assert(ush_snap_font_px(13.0f, 2.0f) == 26.0f);
    assert(ush_snap_font_px(0.25f, 1.0f) == 1.0f);
    assert(ush_snap_font_px(-10.0f, 2.0f) == 1.0f);
    assert(ush_snap_font_px(0.0f, 2.0f) == 1.0f);
    assert(ush_snap_font_px(NAN, 1.5f) == 1.0f);
    assert(ush_snap_font_px(INFINITY, 1.5f) == 1.0f);
    assert(ush_snap_font_px(14.0f, 0.0f) == 14.0f);
    assert(ush_snap_font_px(14.0f, -1.5f) == 14.0f);
    assert(ush_snap_font_px(14.0f, NAN) == 14.0f);
    assert(ush_snap_font_px(14.0f, INFINITY) == 14.0f);
}

static size_t count_dark_pixels(const uint8_t *rgba, int w, int h, int x0, int y0, int x1, int y1) {
    size_t dark = 0U;
    for (int y = y0; y < y1 && y < h; y++) {
        for (int x = x0; x < x1 && x < w; x++) {
            const uint8_t *p = rgba + ((size_t)y * (size_t)w + (size_t)x) * 4U;
            if (p[0] < 200U && p[1] < 200U && p[2] < 200U) {
                dark++;
            }
        }
    }
    return dark;
}

static void fill_solid_rgba(uint8_t *buf, int w, int h, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    size_t n = (size_t)w * (size_t)h;
    for (size_t i = 0U; i < n; i++) {
        buf[i * 4U + 0U] = r;
        buf[i * 4U + 1U] = g;
        buf[i * 4U + 2U] = b;
        buf[i * 4U + 3U] = a;
    }
}

static void test_backend_capture_optics_and_images(const ush_font_set *fonts) {
    const uint32_t high_slot = 320U;
    uint8_t tex[16U * 16U * 4U];
    fill_solid_rgba(tex, 16, 16, 220U, 40U, 60U, 255U);

    umber_command cmds[3] = {
        {
            .kind = UMBER_FILL,
            .x = 0.0f,
            .y = 0.0f,
            .w = 256.0f,
            .h = 128.0f,
            .colour = ush_rgba_pack(245U, 245U, 245U, 255U),
        },
        {
            .kind = UMBER_IMAGE,
            .x = 16.0f,
            .y = 16.0f,
            .w = 32.0f,
            .h = 32.0f,
            .colour = ush_rgba_pack(255U, 255U, 255U, 255U),
            .ref = high_slot,
        },
        {
            .kind = UMBER_TEXT,
            .x = 64.0f,
            .y = 24.0f,
            .w = 180.0f,
            .h = 40.0f,
            .colour = ush_rgba_pack(20U, 24U, 28U, 255U),
            .p = {20.0f, 400.0f, 0.0f, 0.0f},
            .ref = USH_FONT_FAMILY_SANS,
            .length = 11U,
            .text = "Umber Shell",
        },
    };
    umber_frame frame = {
        .commands = cmds,
        .count = 3U,
        .clear = ush_rgba_pack(245U, 245U, 245U, 255U),
    };

    ush_host_config cpu_cfg = ush_host_config_default();
    cpu_cfg.width = 256;
    cpu_cfg.height = 128;
    cpu_cfg.backend = USH_BACKEND_CPU;
    cpu_cfg.offscreen = true;
    cpu_cfg.use_render_thread = false;
    cpu_cfg.faces = fonts->faces;
    cpu_cfg.face_count = fonts->count;
    cpu_cfg.text_optics = (umber_text_optics){0};

    ush_host *cpu_host = NULL;
    assert(ush_host_open(&cpu_cfg, &cpu_host) == USH_OK);
    assert(ush_host_cpu(cpu_host) != NULL);
    assert(ush_host_measure_core(cpu_host) != NULL);
    assert(ush_host_window(cpu_host) == NULL);

    umber_text_optics def_opt = umber_text_optics_default();
    umber_text_optics cpu_opt = umber_cpu_text_optics_get(ush_host_cpu(cpu_host));
    assert(fabsf(cpu_opt.gamma - def_opt.gamma) < 1e-4f);
    assert(fabsf(cpu_opt.contrast - def_opt.contrast) < 1e-4f);

    assert(ush_host_set_image(cpu_host, high_slot, 16, 16, tex) == USH_OK);
    assert(ush_host_submit_frame(cpu_host, &frame) == USH_OK);

    uint8_t *cpu_rgba = NULL;
    int cw = 0;
    int ch = 0;
    assert(ush_host_capture_rgba(cpu_host, &frame, &cpu_rgba, &cw, &ch) == USH_OK);
    assert(cw == 256 && ch == 128 && cpu_rgba != NULL);

    const uint8_t *img_px = cpu_rgba + ((size_t)24U * 256U + 24U) * 4U;
    assert(img_px[0] > 200U && img_px[1] < 60U && img_px[2] < 80U && img_px[3] == 255U);
    size_t cpu_dark = count_dark_pixels(cpu_rgba, cw, ch, 60, 16, 240, 72);
    assert(cpu_dark > 20U);

    char dir_tmpl[] = "/tmp/ush-host-test-XXXXXX";
    char *tmp_dir = mkdtemp(dir_tmpl);
    assert(tmp_dir != NULL);
    char png_path[256];
    int pn = snprintf(png_path, sizeof png_path, "%s/cpu.png", tmp_dir);
    assert(pn > 0 && (size_t)pn < sizeof png_path);
    assert(ush_host_save_png(cpu_host, cpu_rgba, cw, ch, png_path) == USH_OK);

    ush_image decoded = {0};
    assert(ush_image_decode_file(png_path, NULL, &decoded) == USH_OK);
    assert(decoded.width == 256U && decoded.height == 128U);
    assert(memcmp(decoded.rgba, cpu_rgba, (size_t)cw * (size_t)ch * 4U) == 0);
    ush_image_deinit(&decoded);
    (void)unlink(png_path);

    /* Custom text optics propagation on CPU host. */
    umber_text_optics custom_opt = {.gamma = 2.0f, .contrast = 0.5f};
    ush_host_set_text_optics(cpu_host, custom_opt);
    cpu_opt = umber_cpu_text_optics_get(ush_host_cpu(cpu_host));
    assert(fabsf(cpu_opt.gamma - 2.0f) < 1e-4f);
    assert(fabsf(cpu_opt.contrast - 0.5f) < 1e-4f);
    ush_host_drop_image(cpu_host, high_slot);

    /* Vulkan offscreen backend parity, image slot > 256, and <= 1.0 ms draw timing. */
    ush_host_config vk_cfg = cpu_cfg;
    vk_cfg.backend = USH_BACKEND_VULKAN;
    vk_cfg.enable_governor = true;
    vk_cfg.frame_budget_ns = UINT64_C(1000000);

    ush_host *vk_host = NULL;
    assert(ush_host_open(&vk_cfg, &vk_host) == USH_OK);
    assert(ush_host_vk_core(vk_host) != NULL);

    umber_text_optics vk_opt = umber_text_optics_get(ush_host_vk_core(vk_host));
    assert(fabsf(vk_opt.gamma - def_opt.gamma) < 1e-4f);
    assert(fabsf(vk_opt.contrast - def_opt.contrast) < 1e-4f);

    assert(ush_host_set_image(vk_host, high_slot, 16, 16, tex) == USH_OK);

    uint8_t *vk_rgba = NULL;
    int vw = 0;
    int vh = 0;
    assert(ush_host_capture_rgba(vk_host, &frame, &vk_rgba, &vw, &vh) == USH_OK);
    assert(vw == 256 && vh == 128 && vk_rgba != NULL);

    const uint8_t *vk_px = vk_rgba + ((size_t)24U * 256U + 24U) * 4U;
    assert(vk_px[0] > 200U && vk_px[1] < 60U && vk_px[2] < 80U && vk_px[3] == 255U);
    size_t vk_dark = count_dark_pixels(vk_rgba, vw, vh, 60, 16, 240, 72);
    assert(vk_dark > 20U);

    /* Warmup pipelines, then verify steady-state Vulkan offscreen draw timing <= 1.0 ms. */
    for (int i = 0; i < 4; i++) {
        assert(ush_host_submit_frame(vk_host, &frame) == USH_OK);
    }
    uint64_t total_gpu_ns = 0U;
    uint64_t total_wall_ns = 0U;
    uint64_t min_wall_ns = UINT64_MAX;
    const int samples = 16;
    for (int i = 0; i < samples; i++) {
        assert(ush_host_submit_frame(vk_host, &frame) == USH_OK);
        ush_host_stats st = {0};
        ush_host_stats_get(vk_host, &st);
        assert(st.vulkan_active && !st.wsi_direct);
        total_gpu_ns += st.last_gpu_ns;
        total_wall_ns += st.last_wall_ns;
        if (st.last_wall_ns < min_wall_ns) {
            min_wall_ns = st.last_wall_ns;
        }
    }
    double avg_gpu_ms = (double)total_gpu_ns / ((double)samples * 1e6);
    double avg_wall_ms = (double)total_wall_ns / ((double)samples * 1e6);
    double min_wall_ms = (double)min_wall_ns / 1e6;
    printf(
        "INFO: vulkan offscreen 256x128 avg_gpu=%.3f ms avg_wall=%.3f ms min_wall=%.3f ms (cpu_dark=%zu vk_dark=%zu)\n",
        avg_gpu_ms, avg_wall_ms, min_wall_ms, cpu_dark, vk_dark);
    assert(avg_gpu_ms <= 1.0);
    assert(avg_wall_ms <= 1.0 || min_wall_ms <= 1.0);

    ush_host_set_text_optics(vk_host, custom_opt);
    vk_opt = umber_text_optics_get(ush_host_vk_core(vk_host));
    assert(fabsf(vk_opt.gamma - 2.0f) < 1e-4f);
    assert(fabsf(vk_opt.contrast - 0.5f) < 1e-4f);
    ush_host_drop_image(vk_host, high_slot);

    free(vk_rgba);
    free(cpu_rgba);
    (void)rmdir(tmp_dir);
    ush_host_close(vk_host);
    ush_host_close(cpu_host);
}

static void test_render_thread_and_occlusion(const ush_font_set *fonts) {
    ush_host_config cfg = ush_host_config_default();
    cfg.width = 160;
    cfg.height = 96;
    cfg.backend = USH_BACKEND_CPU;
    cfg.offscreen = true;
    cfg.use_render_thread = true;
    cfg.faces = fonts->faces;
    cfg.face_count = fonts->count;

    ush_host *h = NULL;
    assert(ush_host_open(&cfg, &h) == USH_OK);
    assert(ush_host_is_drawable(h));
    assert(!ush_host_has_pending_retry(h));

    uint8_t blue[8U * 8U * 4U];
    fill_solid_rgba(blue, 8, 8, 25U, 90U, 230U, 255U);
    assert(ush_host_set_image(h, 512U, 8, 8, blue) == USH_OK);

    /* Rapid burst of 48 frames exercises non-blocking submission and frame superseding. */
    for (int i = 0; i < 48; i++) {
        umber_command cmds[2] = {
            {
                .kind = UMBER_FILL,
                .x = 0.0f,
                .y = 0.0f,
                .w = 160.0f,
                .h = 96.0f,
                .colour = ush_rgba_pack((uint8_t)(i * 4), 20U, 30U, 255U),
            },
            {
                .kind = UMBER_IMAGE,
                .x = 12.0f,
                .y = 12.0f,
                .w = 24.0f,
                .h = 24.0f,
                .colour = ush_rgba_pack(255U, 255U, 255U, 255U),
                .ref = 512U,
            },
        };
        umber_frame frame = {
            .commands = cmds,
            .count = 2U,
            .clear = ush_rgba_pack(0U, 0U, 0U, 255U),
        };
        assert(ush_host_submit_frame(h, &frame) == USH_OK);
    }
    assert(ush_host_wait_idle(h) == USH_OK);

    ush_host_stats st = {0};
    ush_host_stats_get(h, &st);
    assert(st.submitted_frames == 48U);
    assert(st.presented_frames >= 1U && st.presented_frames <= 48U);
    printf("INFO: render_thread burst submitted=%llu presented=%llu\n", (unsigned long long)st.submitted_frames,
           (unsigned long long)st.presented_frames);

    /* Occlusion / hide / minimize -> drawable == false; show / restore / expose / focus -> drawable == true. */
    const Uint32 hide_events[3] = {
        SDL_EVENT_WINDOW_OCCLUDED,
        SDL_EVENT_WINDOW_HIDDEN,
        SDL_EVENT_WINDOW_MINIMIZED,
    };
    const Uint32 show_events[4] = {
        SDL_EVENT_WINDOW_SHOWN,
        SDL_EVENT_WINDOW_RESTORED,
        SDL_EVENT_WINDOW_EXPOSED,
        SDL_EVENT_WINDOW_FOCUS_GAINED,
    };
    for (size_t i = 0U; i < 3U; i++) {
        SDL_Event ev = {0};
        ev.type = hide_events[i];
        bool redraw = true;
        assert(ush_host_observe_window_event(h, &ev, &redraw));
        assert(!ush_host_is_drawable(h));
        assert(!redraw);

        /* Submitting while hidden must not enqueue or draw. */
        uint64_t before_sub = 0U;
        ush_host_stats_get(h, &st);
        before_sub = st.submitted_frames;
        umber_frame empty = {.clear = ush_rgba_pack(10U, 10U, 10U, 255U)};
        assert(ush_host_submit_frame(h, &empty) == USH_OK);
        ush_host_stats_get(h, &st);
        assert(st.submitted_frames == before_sub);

        ev.type = show_events[i];
        redraw = false;
        assert(ush_host_observe_window_event(h, &ev, &redraw));
        assert(ush_host_is_drawable(h));
        assert(redraw);
    }

    SDL_Event focus_hide = {.type = SDL_EVENT_WINDOW_OCCLUDED};
    bool redraw = false;
    assert(ush_host_observe_window_event(h, &focus_hide, &redraw));
    assert(!ush_host_is_drawable(h));
    SDL_Event focus_gain = {.type = SDL_EVENT_WINDOW_FOCUS_GAINED};
    assert(ush_host_observe_window_event(h, &focus_gain, &redraw));
    assert(ush_host_is_drawable(h) && redraw);

    SDL_Event resize_ev = {0};
    resize_ev.type = SDL_EVENT_WINDOW_RESIZED;
    resize_ev.window.data1 = 320;
    resize_ev.window.data2 = 200;
    redraw = false;
    assert(ush_host_observe_window_event(h, &resize_ev, &redraw));
    assert(redraw);
    int lw = 0;
    int lh = 0;
    int pw = 0;
    int ph = 0;
    ush_host_size(h, &lw, &lh, &pw, &ph);
    assert(lw == 320 && lh == 200 && pw == 320 && ph == 200);
    float sx = 0.0f;
    float sy = 0.0f;
    ush_host_scale(h, &sx, &sy);
    assert(fabsf(sx - 1.0f) < 1e-4f && fabsf(sy - 1.0f) < 1e-4f);
    assert(ush_host_refresh_hz(h) >= 60.0 && ush_host_refresh_hz(h) <= 360.0);

    /* Non-window event is ignored cleanly. */
    SDL_Event key_ev = {.type = SDL_EVENT_KEY_DOWN};
    assert(!ush_host_observe_window_event(h, &key_ev, &redraw));
    assert(!redraw);

    ush_host_drop_image(h, 512U);
    assert(ush_host_wait_idle(h) == USH_OK);
    ush_host_close(h);

    /* Vulkan offscreen render thread with clips, materials, studio, text, and high image slot. */
    ush_host_config vk_rt = ush_host_config_default();
    vk_rt.width = 160;
    vk_rt.height = 96;
    vk_rt.backend = USH_BACKEND_AUTO;
    vk_rt.offscreen = true;
    vk_rt.use_render_thread = true;
    vk_rt.enable_governor = true;
    vk_rt.frame_budget_ns = UINT64_C(1000000);
    vk_rt.faces = fonts->faces;
    vk_rt.face_count = fonts->count;

    ush_host *vh = NULL;
    assert(ush_host_open(&vk_rt, &vh) == USH_OK);
    assert(ush_host_set_image(vh, 400U, 8, 8, blue) == USH_OK);
    ush_host_set_text_optics(vh, (umber_text_optics){.gamma = 1.8f, .contrast = 0.25f});

    int32_t clip[4] = {0, 0, 160, 96};
    umber_material mat = umber_default_material();
    umber_material_placement plc = umber_default_placement(0U);
    umber_studio studio = umber_default_studio();
    umber_command vcmds[3] = {
        {
            .kind = UMBER_MATERIAL,
            .clip = 1U,
            .x = 8.0f,
            .y = 8.0f,
            .w = 64.0f,
            .h = 48.0f,
            .ref = 0U,
        },
        {
            .kind = UMBER_IMAGE,
            .clip = 1U,
            .x = 80.0f,
            .y = 12.0f,
            .w = 24.0f,
            .h = 24.0f,
            .colour = ush_rgba_pack(255U, 255U, 255U, 255U),
            .ref = 400U,
        },
        {
            .kind = UMBER_TEXT,
            .clip = 1U,
            .x = 8.0f,
            .y = 60.0f,
            .w = 140.0f,
            .h = 28.0f,
            .colour = ush_rgba_pack(240U, 240U, 240U, 255U),
            .p = {16.0f, 400.0f, 0.0f, 0.0f},
            .ref = USH_FONT_FAMILY_SANS,
            .length = 4U,
            .text = "Test",
        },
    };
    umber_frame vframe = {
        .commands = vcmds,
        .count = 3U,
        .clips = clip,
        .clip_count = 1U,
        .clear = ush_rgba_pack(16U, 20U, 24U, 255U),
        .materials = &mat,
        .material_count = 1U,
        .placements = &plc,
        .placement_count = 1U,
        .studio = &studio,
    };
    assert(ush_host_submit_frame(vh, &vframe) == USH_OK);
    assert(ush_host_wait_idle(vh) == USH_OK);

    ush_host_stats vst = {0};
    ush_host_stats_get(vh, &vst);
    assert(vst.vulkan_active && vst.submitted_frames == 1U && vst.presented_frames == 1U);
    assert(vst.active_glass_mode == (int)UMBER_GLASS_FULL);

    uint8_t *vrgba = NULL;
    int vrw = 0;
    int vrh = 0;
    assert(ush_host_capture_rgba(vh, &vframe, &vrgba, &vrw, &vrh) == USH_OK);
    assert(vrw == 160 && vrh == 96 && vrgba != NULL);
    const uint8_t *bpx = vrgba + ((size_t)20U * 160U + 90U) * 4U;
    assert(bpx[0] < 40U && bpx[1] > 70U && bpx[2] > 210U && bpx[3] == 255U);
    free(vrgba);
    ush_host_drop_image(vh, 400U);
    ush_host_close(vh);
}

static void test_desktop_prepare(void) {
    const ush_desktop_app app = {
        .name = "Desktop fixture",
        .id = "org.example.Fixture",
        .version = "1.2",
        .type = "mediaplayer",
    };
    assert(SDL_UnsetEnvironmentVariable(SDL_GetEnvironment(), SDL_HINT_VIDEO_ALLOW_SCREENSAVER));
    assert(SDL_UnsetEnvironmentVariable(SDL_GetEnvironment(), SDL_HINT_APP_NAME));
    assert(SDL_UnsetEnvironmentVariable(SDL_GetEnvironment(), SDL_HINT_APP_ID));
    assert(ush_desktop_prepare(&(ush_desktop_app){0}) == USH_ERR_INVALID_ARG);
    assert(SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "dummy", SDL_HINT_OVERRIDE));
    assert(ush_desktop_prepare(&app) == USH_OK);
    assert(SDL_WasInit(SDL_INIT_VIDEO) == 0U);
    assert(SDL_GetHintBoolean(SDL_HINT_VIDEO_ALLOW_SCREENSAVER, false));
    assert(strcmp(SDL_GetAppMetadataProperty(SDL_PROP_APP_METADATA_NAME_STRING), app.name) == 0);
    assert(strcmp(SDL_GetAppMetadataProperty(SDL_PROP_APP_METADATA_VERSION_STRING), app.version) == 0);
    assert(strcmp(SDL_GetAppMetadataProperty(SDL_PROP_APP_METADATA_TYPE_STRING), app.type) == 0);
    assert(SDL_Init(SDL_INIT_VIDEO));
    assert(SDL_ScreenSaverEnabled());
    assert(!ush_desktop_show_raise(NULL));
    assert(ush_desktop_prepare(&(ush_desktop_app){.name = "Late", .id = "org.example.Late"}) == USH_ERR_BUSY);
    assert(strcmp(SDL_GetAppMetadataProperty(SDL_PROP_APP_METADATA_IDENTIFIER_STRING), app.id) == 0);
    SDL_QuitSubSystem(SDL_INIT_VIDEO);

    assert(SDL_ResetHint(SDL_HINT_VIDEO_ALLOW_SCREENSAVER));
    ush_studio_window_config studio = ush_studio_window_config_default();
    studio.width = 80;
    studio.height = 60;
    ush_studio_window *pop = NULL;
    assert(ush_studio_window_open(&studio, &pop) == USH_OK);
    assert(SDL_ScreenSaverEnabled() && SDL_GetHintBoolean(SDL_HINT_VIDEO_ALLOW_SCREENSAVER, false));
    ush_studio_window_close(pop);
    assert(SDL_WasInit(SDL_INIT_VIDEO) == 0U);
    assert(SDL_ResetHint(SDL_HINT_VIDEO_ALLOW_SCREENSAVER));

    ush_host_config cfg = ush_host_config_default();
    cfg.backend = USH_BACKEND_CPU;
    cfg.width = 80;
    cfg.height = 60;
    ush_host *h = NULL;
    assert(ush_host_open(&cfg, &h) == USH_OK);
    assert(SDL_ScreenSaverEnabled() && SDL_GetHintBoolean(SDL_HINT_VIDEO_ALLOW_SCREENSAVER, false));
    assert(strcmp(SDL_GetAppMetadataProperty(SDL_PROP_APP_METADATA_IDENTIFIER_STRING), app.id) == 0);
    SDL_Window *window = ush_host_window(h);
    assert(SDL_HideWindow(window));
    assert(ush_desktop_show_raise(window));
    assert((SDL_GetWindowFlags(window) & SDL_WINDOW_HIDDEN) == 0U);
    ush_host_close(h);

    assert(SDL_ResetHint(SDL_HINT_VIDEO_ALLOW_SCREENSAVER));
    assert(SDL_SetEnvironmentVariable(SDL_GetEnvironment(), SDL_HINT_VIDEO_ALLOW_SCREENSAVER, "0", true));
    assert(ush_desktop_prepare(NULL) == USH_OK);
    assert(!SDL_GetHintBoolean(SDL_HINT_VIDEO_ALLOW_SCREENSAVER, true));
    assert(SDL_InitSubSystem(SDL_INIT_VIDEO));
    assert(!SDL_ScreenSaverEnabled());
    assert(SDL_UnsetEnvironmentVariable(SDL_GetEnvironment(), SDL_HINT_VIDEO_ALLOW_SCREENSAVER));
    assert(ush_host_open(&cfg, &h) == USH_OK);
    assert(!SDL_ScreenSaverEnabled() && SDL_GetHint(SDL_HINT_VIDEO_ALLOW_SCREENSAVER) == NULL);
    assert(strcmp(SDL_GetAppMetadataProperty(SDL_PROP_APP_METADATA_NAME_STRING), app.name) == 0);
    ush_host_close(h);
    assert(SDL_WasInit(SDL_INIT_VIDEO) != 0U);
    SDL_Quit();
}

static void test_file_drop(void) {
    ush_drop_batch batch = {.window_id = 5U};
    SDL_Event begin = {.drop = {.type = SDL_EVENT_DROP_BEGIN, .windowID = 5U}};
    SDL_Event end = {.drop = {.type = SDL_EVENT_DROP_COMPLETE, .windowID = 5U}};
    char path[] = "/first";
    SDL_Event file = {.drop = {.type = SDL_EVENT_DROP_FILE, .windowID = 5U, .data = path}};
    assert(ush_drop_batch_event(&batch, &file) == USH_DROP_IGNORED);
    assert(ush_drop_batch_event(&batch, &begin) == USH_DROP_PENDING);
    assert(ush_drop_batch_event(&batch, &file) == USH_DROP_PENDING);
    path[1] = 'x';
    file.drop.windowID = 6U;
    assert(ush_drop_batch_event(&batch, &file) == USH_DROP_IGNORED);
    end.drop.windowID = 6U;
    assert(ush_drop_batch_event(&batch, &end) == USH_DROP_IGNORED);
    file.drop.windowID = 5U;
    end.drop.windowID = 5U;
    file.drop.data = "/second";
    assert(ush_drop_batch_event(&batch, &file) == USH_DROP_PENDING);
    assert(ush_drop_batch_event(&batch, &end) == USH_DROP_COMPLETE);
    assert(batch.count == 2U && strcmp(batch.paths[0], "/first") == 0 && strcmp(batch.paths[1], "/second") == 0);
    assert(ush_drop_batch_event(&batch, &end) == USH_DROP_IGNORED);
    assert(ush_drop_batch_event(&batch, &begin) == USH_DROP_PENDING);
    assert(ush_drop_batch_event(&batch, &end) == USH_DROP_CANCELLED);
    assert(ush_drop_batch_event(&batch, &begin) == USH_DROP_PENDING);
    assert(ush_drop_batch_event(&batch, &file) == USH_DROP_PENDING);
    ush_drop_batch_cancel(&batch);
    assert(ush_drop_batch_event(&batch, &file) == USH_DROP_IGNORED);
    assert(ush_drop_batch_event(&batch, &end) == USH_DROP_IGNORED);

    assert(ush_drop_batch_event(&batch, &begin) == USH_DROP_PENDING);
    for (size_t i = 0U; i <= USH_DROP_MAX_FILES; i++) {
        assert(ush_drop_batch_event(&batch, &file) == USH_DROP_PENDING);
    }
    assert(ush_drop_batch_event(&batch, &end) == USH_DROP_REJECTED && batch.count == 0U);
    char large[USH_DROP_MAX_PATH_BYTES + 1U];
    memset(large, 'a', sizeof large - 1U);
    large[sizeof large - 1U] = '\0';
    file.drop.data = large;
    assert(ush_drop_batch_event(&batch, &begin) == USH_DROP_PENDING);
    assert(ush_drop_batch_event(&batch, &file) == USH_DROP_PENDING);
    file.drop.data = path;
    assert(ush_drop_batch_event(&batch, &file) == USH_DROP_PENDING);
    assert(ush_drop_batch_event(&batch, &end) == USH_DROP_REJECTED && batch.count == 0U);
    ush_drop_batch_cancel(&batch);
}

static void test_windowed_hidden_focus_guard(void) {
    assert(SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "dummy", SDL_HINT_OVERRIDE));
    ush_host_config cfg = ush_host_config_default();
    cfg.title = "ush-dummy-test";
    cfg.width = 240;
    cfg.height = 160;
    cfg.backend = USH_BACKEND_CPU;
    cfg.offscreen = false;
    cfg.resizable = true;

    ush_host *h = NULL;
    assert(ush_host_open(&cfg, &h) == USH_OK);
    SDL_Window *win = ush_host_window(h);
    assert(win != NULL);
    SDL_WindowFlags flags = SDL_GetWindowFlags(win);
    assert((flags & SDL_WINDOW_HIGH_PIXEL_DENSITY) != 0);
    assert((flags & SDL_WINDOW_RESIZABLE) != 0);

    /* Hiding window via SDL ensures FOCUS_GAINED cannot falsely mark drawable = true. */
    assert(SDL_HideWindow(win));
    SDL_Event focus_ev = {0};
    focus_ev.type = SDL_EVENT_WINDOW_FOCUS_GAINED;
    focus_ev.window.windowID = SDL_GetWindowID(win);
    bool redraw = true;
    assert(ush_host_observe_window_event(h, &focus_ev, &redraw));
    assert(!ush_host_is_drawable(h));
    assert(!redraw);

    assert(SDL_ShowWindow(win));
    assert(ush_host_observe_window_event(h, &focus_ev, &redraw));
    assert(ush_host_is_drawable(h));
    assert(redraw);

    ush_host_close(h);
}

static void test_studio_window_offscreen_cpu(const ush_font_set *fonts) {
    ush_studio_window *sw = NULL;
    assert(ush_studio_window_open(NULL, &sw) == USH_ERR_INVALID_ARG);
    ush_studio_window_config bad = ush_studio_window_config_default();
    assert(ush_studio_window_open(&bad, NULL) == USH_ERR_INVALID_ARG);
    bad.width = 0;
    assert(ush_studio_window_open(&bad, &sw) == USH_ERR_INVALID_ARG);
    assert(ush_studio_window_id(NULL) == 0U);
    assert(!ush_studio_window_is_drawable(NULL));
    assert(!ush_studio_window_is_vulkan(NULL));
    assert(ush_studio_window_presented_frames(NULL) == 0U);
    ush_studio_window_close(NULL);

    ush_window_metrics m = {.logical_w = 9, .pixel_w = 9, .scale_x = 3.0f};
    ush_studio_window_metrics(NULL, &m);
    assert(m.logical_w == 0 && m.pixel_w == 0 && m.scale_x == 0.0f);

    ush_studio_window_config cfg = ush_studio_window_config_default();
    cfg.title = "Studio Offscreen";
    cfg.width = 200;
    cfg.height = 120;
    cfg.faces = fonts->faces;
    cfg.face_count = fonts->count;
    cfg.offscreen = true;
    assert(ush_studio_window_open(&cfg, &sw) == USH_OK);
    assert(!ush_studio_window_is_vulkan(sw));
    assert(ush_studio_window_is_drawable(sw));
    assert(ush_studio_window_id(sw) == 0U);
    assert(ush_studio_window_sdl(sw) == NULL);

    ush_studio_window_metrics(sw, &m);
    assert(m.logical_w == 200 && m.logical_h == 120 && m.pixel_w == 200 && m.pixel_h == 120);
    assert(fabsf(m.scale_x - 1.0f) < 1e-4f && fabsf(m.scale_y - 1.0f) < 1e-4f);

    umber_command cmds[2] = {
        {
            .kind = UMBER_FILL,
            .x = 0.0f,
            .y = 0.0f,
            .w = 200.0f,
            .h = 120.0f,
            .colour = ush_rgba_pack(24U, 28U, 36U, 255U),
        },
        {
            .kind = UMBER_TEXT,
            .x = 12.0f,
            .y = 16.0f,
            .w = 160.0f,
            .h = 32.0f,
            .colour = ush_rgba_pack(235U, 238U, 244U, 255U),
            .p = {16.0f, 400.0f, 0.0f, 0.0f},
            .ref = USH_FONT_FAMILY_SANS,
            .length = 6U,
            .text = "Studio",
        },
    };
    umber_frame frame = {
        .commands = cmds,
        .count = 2U,
        .clear = ush_rgba_pack(20U, 23U, 29U, 255U),
    };
    assert(ush_studio_window_present(sw, NULL) == USH_ERR_INVALID_ARG);
    assert(ush_studio_window_present(sw, &frame) == USH_OK);
    assert(ush_studio_window_presented_frames(sw) == 1U);

    bool close_req = true;
    bool resized = true;
    SDL_Event other_win = {0};
    other_win.type = SDL_EVENT_WINDOW_CLOSE_REQUESTED;
    other_win.window.windowID = 77U;
    assert(!ush_studio_window_handle_event(sw, &other_win, &close_req, &resized));
    assert(!close_req && !resized);

    SDL_Event key_ev = {.key = {.type = SDL_EVENT_KEY_DOWN}};
    assert(!ush_studio_window_handle_event(sw, &key_ev, &close_req, &resized));
    SDL_Event leave_ev = {.window = {.type = SDL_EVENT_WINDOW_MOUSE_LEAVE}};
    assert(!ush_studio_window_handle_event(sw, &leave_ev, &close_req, &resized));

    SDL_Event ev = {.window = {.type = SDL_EVENT_WINDOW_RESIZED, .windowID = 0U, .data1 = 300, .data2 = 200}};
    assert(ush_studio_window_handle_event(sw, &ev, &close_req, &resized));
    assert(!close_req && resized);

    ev.type = SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED;
    ev.window.data1 = 450;
    ev.window.data2 = 400;
    assert(ush_studio_window_handle_event(sw, &ev, &close_req, &resized));
    assert(!close_req && resized);
    ush_studio_window_metrics(sw, &m);
    assert(m.logical_w == 300 && m.logical_h == 200 && m.pixel_w == 450 && m.pixel_h == 400);
    assert(fabsf(m.scale_x - 1.5f) < 1e-4f && fabsf(m.scale_y - 2.0f) < 1e-4f);

    ev.type = SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED;
    assert(ush_studio_window_handle_event(sw, &ev, &close_req, &resized));
    assert(!close_req && resized);
    assert(ush_studio_window_present(sw, &frame) == USH_OK);
    assert(ush_studio_window_presented_frames(sw) == 2U);

    /* Zero-sized and occluded windows skip present cleanly without failing. */
    ev.type = SDL_EVENT_WINDOW_RESIZED;
    ev.window.data1 = 0;
    ev.window.data2 = 0;
    assert(ush_studio_window_handle_event(sw, &ev, &close_req, &resized));
    assert(ush_studio_window_present(sw, &frame) == USH_OK);
    assert(ush_studio_window_presented_frames(sw) == 2U);

    ev.window.data1 = 200;
    ev.window.data2 = 120;
    assert(ush_studio_window_handle_event(sw, &ev, &close_req, &resized));
    ev.type = SDL_EVENT_WINDOW_OCCLUDED;
    assert(ush_studio_window_handle_event(sw, &ev, &close_req, &resized));
    assert(!ush_studio_window_is_drawable(sw));
    assert(ush_studio_window_present(sw, &frame) == USH_OK);
    assert(ush_studio_window_presented_frames(sw) == 2U);

    ev.type = SDL_EVENT_WINDOW_EXPOSED;
    assert(ush_studio_window_handle_event(sw, &ev, &close_req, &resized));
    assert(ush_studio_window_is_drawable(sw));
    assert(ush_studio_window_present(sw, &frame) == USH_OK);
    assert(ush_studio_window_presented_frames(sw) == 3U);

    ev.type = SDL_EVENT_WINDOW_CLOSE_REQUESTED;
    assert(ush_studio_window_handle_event(sw, &ev, &close_req, &resized));
    assert(close_req && !resized);
    ush_studio_window_close(sw);
}

static void test_studio_window_shared_vulkan_and_dummy_sdl(const ush_font_set *fonts) {
    /* Shared Vulkan backend + render-thread host offscreen pop-out target. */
    ush_host_config vk_cfg = ush_host_config_default();
    vk_cfg.width = 160;
    vk_cfg.height = 96;
    vk_cfg.backend = USH_BACKEND_VULKAN;
    vk_cfg.offscreen = true;
    vk_cfg.use_render_thread = true;
    vk_cfg.faces = fonts->faces;
    vk_cfg.face_count = fonts->count;

    ush_host *vk_host = NULL;
    assert(ush_host_open(&vk_cfg, &vk_host) == USH_OK);
    assert(ush_host_vk_backend(vk_host) != NULL);
    assert(ush_host_vk_core(vk_host) != NULL);

    ush_studio_window_config bad_vk = ush_studio_window_config_default();
    bad_vk.vk_core = ush_host_vk_core(vk_host);
    bad_vk.offscreen = true;
    ush_studio_window *sw = NULL;
    assert(ush_studio_window_open(&bad_vk, &sw) == USH_ERR_INVALID_ARG);

    ush_studio_window_config scfg = ush_studio_window_config_default();
    scfg.width = 180;
    scfg.height = 120;
    scfg.host = vk_host;
    scfg.offscreen = true;
    assert(ush_studio_window_open(&scfg, &sw) == USH_OK);
    assert(ush_studio_window_is_vulkan(sw));

    umber_frame frame = {.clear = ush_rgba_pack(28U, 34U, 46U, 255U)};
    assert(ush_host_submit_frame(vk_host, &frame) == USH_OK);
    assert(ush_studio_window_present(sw, &frame) == USH_OK);
    assert(ush_studio_window_presented_frames(sw) == 1U);

    SDL_Event rev = {.window = {.type = SDL_EVENT_WINDOW_RESIZED, .windowID = 0U, .data1 = 240, .data2 = 160}};
    bool resized = false;
    assert(ush_studio_window_handle_event(sw, &rev, NULL, &resized) && resized);
    assert(ush_studio_window_present(sw, &frame) == USH_OK);
    assert(ush_studio_window_presented_frames(sw) == 2U);
    ush_studio_window_close(sw);

    /* Explicit vk_backend + vk_core sharing without host pointer. */
    assert(ush_host_wait_idle(vk_host) == USH_OK);
    ush_studio_window_config direct_vk = ush_studio_window_config_default();
    direct_vk.width = 128;
    direct_vk.height = 96;
    direct_vk.vk_backend = ush_host_vk_backend(vk_host);
    direct_vk.vk_core = ush_host_vk_core(vk_host);
    direct_vk.offscreen = true;
    assert(ush_studio_window_open(&direct_vk, &sw) == USH_OK);
    assert(ush_studio_window_is_vulkan(sw));
    assert(ush_studio_window_present(sw, &frame) == USH_OK);
    assert(ush_studio_window_presented_frames(sw) == 1U);
    ush_studio_window_close(sw);

    assert(ush_host_submit_frame(vk_host, &frame) == USH_OK);
    assert(ush_host_wait_idle(vk_host) == USH_OK);
    ush_host_close(vk_host);

    /* Windowed pop-out under dummy SDL driver with main-window event isolation and CPU surface fallback. */
    assert(SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "dummy", SDL_HINT_OVERRIDE));
    ush_host_config main_cfg = ush_host_config_default();
    main_cfg.title = "ush-main-dummy";
    main_cfg.width = 320;
    main_cfg.height = 200;
    main_cfg.backend = USH_BACKEND_CPU;
    main_cfg.offscreen = false;
    main_cfg.faces = fonts->faces;
    main_cfg.face_count = fonts->count;

    ush_host *main_host = NULL;
    assert(ush_host_open(&main_cfg, &main_host) == USH_OK);
    SDL_Window *main_sdl = ush_host_window(main_host);
    assert(main_sdl != NULL);
    SDL_WindowID main_id = SDL_GetWindowID(main_sdl);
    assert(main_id != 0U);

    ush_studio_window_config pop_cfg = ush_studio_window_config_default();
    pop_cfg.title = "ush-studio-dummy";
    pop_cfg.width = 240;
    pop_cfg.height = 320;
    pop_cfg.host = main_host;
    pop_cfg.offscreen = false;
    assert(ush_studio_window_open(&pop_cfg, &sw) == USH_OK);
    assert(!ush_studio_window_is_vulkan(sw));

    SDL_Window *pop_sdl = ush_studio_window_sdl(sw);
    assert(pop_sdl != NULL);
    SDL_WindowID pop_id = ush_studio_window_id(sw);
    assert(pop_id != 0U && pop_id != main_id);
    SDL_WindowFlags flags = SDL_GetWindowFlags(pop_sdl);
    assert((flags & SDL_WINDOW_HIGH_PIXEL_DENSITY) != 0);
    assert((flags & SDL_WINDOW_RESIZABLE) != 0);

    ush_window_metrics pm = {0};
    ush_studio_window_metrics(sw, &pm);
    assert(pm.logical_w == 240 && pm.logical_h == 320 && pm.pixel_w > 0 && pm.pixel_h > 0);
    assert(pm.scale_x > 0.0f && pm.scale_y > 0.0f && pm.density > 0.0f);

    /* Main-window events never get consumed by Studio pop-out, and vice versa. */
    SDL_Event main_close = {0};
    main_close.type = SDL_EVENT_WINDOW_CLOSE_REQUESTED;
    main_close.window.windowID = main_id;
    bool close_req = true;
    bool pop_resized = true;
    assert(!ush_studio_window_handle_event(sw, &main_close, &close_req, &pop_resized));
    assert(!close_req && !pop_resized);

    SDL_Event pop_hide = {0};
    pop_hide.type = SDL_EVENT_WINDOW_MINIMIZED;
    pop_hide.window.windowID = pop_id;
    bool main_redraw = true;
    assert(!ush_host_observe_window_event(main_host, &pop_hide, &main_redraw));
    assert(ush_host_is_drawable(main_host));
    assert(ush_studio_window_handle_event(sw, &pop_hide, &close_req, &pop_resized));
    assert(!ush_studio_window_is_drawable(sw));

    SDL_Event pop_show = {0};
    pop_show.type = SDL_EVENT_WINDOW_RESTORED;
    pop_show.window.windowID = pop_id;
    assert(ush_studio_window_handle_event(sw, &pop_show, &close_req, &pop_resized));
    assert(ush_studio_window_is_drawable(sw));

    umber_frame pop_frame = {.clear = ush_rgba_pack(40U, 80U, 120U, 255U)};
    assert(ush_studio_window_present(sw, &pop_frame) == USH_OK);
    assert(ush_studio_window_presented_frames(sw) == 1U);

    assert(SDL_HideWindow(pop_sdl));
    SDL_Event pop_focus = {0};
    pop_focus.type = SDL_EVENT_WINDOW_FOCUS_GAINED;
    pop_focus.window.windowID = pop_id;
    assert(ush_studio_window_handle_event(sw, &pop_focus, &close_req, &pop_resized));
    assert(!ush_studio_window_is_drawable(sw));
    assert(ush_studio_window_present(sw, &pop_frame) == USH_OK);
    assert(ush_studio_window_presented_frames(sw) == 1U);

    assert(SDL_ShowWindow(pop_sdl));
    assert(ush_studio_window_handle_event(sw, &pop_focus, &close_req, &pop_resized));
    assert(ush_studio_window_is_drawable(sw));
    assert(ush_studio_window_present(sw, &pop_frame) == USH_OK);
    assert(ush_studio_window_presented_frames(sw) == 2U);

    SDL_Event pop_close = {0};
    pop_close.type = SDL_EVENT_WINDOW_CLOSE_REQUESTED;
    pop_close.window.windowID = pop_id;
    assert(ush_studio_window_handle_event(sw, &pop_close, &close_req, &pop_resized));
    assert(close_req && !pop_resized);

    ush_studio_window_close(sw);
    ush_host_close(main_host);
}

static void test_event_coalescing_and_see_through(void) {
    assert(SDL_InitSubSystem(SDL_INIT_EVENTS));
    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);

    /* Push motion burst -> key -> wheel burst -> button -> resize burst -> key up. */
    for (int i = 0; i < 4; i++) {
        SDL_Event m = {0};
        m.type = SDL_EVENT_MOUSE_MOTION;
        m.motion.windowID = 1U;
        m.motion.which = 1U;
        m.motion.state = 0U;
        m.motion.x = (float)(10 + i * 5);
        m.motion.y = (float)(20 + i * 3);
        m.motion.xrel = 5.0f;
        m.motion.yrel = 3.0f;
        m.motion.timestamp = (Uint64)(100 + i);
        assert(SDL_PushEvent(&m));
    }

    SDL_Event kd = {0};
    kd.type = SDL_EVENT_KEY_DOWN;
    kd.key.key = SDLK_A;
    assert(SDL_PushEvent(&kd));

    for (int i = 0; i < 3; i++) {
        SDL_Event w = {0};
        w.type = SDL_EVENT_MOUSE_WHEEL;
        w.wheel.windowID = 1U;
        w.wheel.which = 1U;
        w.wheel.direction = SDL_MOUSEWHEEL_NORMAL;
        w.wheel.x = 1.5f;
        w.wheel.y = -1.25f;
        w.wheel.integer_x = 1;
        w.wheel.integer_y = -2;
        w.wheel.mouse_x = (float)(100 + i);
        w.wheel.mouse_y = (float)(200 + i);
        w.wheel.timestamp = (Uint64)(200 + i);
        assert(SDL_PushEvent(&w));
    }

    SDL_Event mb = {0};
    mb.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    mb.button.button = SDL_BUTTON_LEFT;
    assert(SDL_PushEvent(&mb));

    SDL_Event r1 = {0};
    r1.type = SDL_EVENT_WINDOW_RESIZED;
    r1.window.windowID = 1U;
    r1.window.data1 = 800;
    r1.window.data2 = 600;
    assert(SDL_PushEvent(&r1));

    SDL_Event r2 = {0};
    r2.type = SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED;
    r2.window.windowID = 1U;
    r2.window.data1 = 1600;
    r2.window.data2 = 1200;
    assert(SDL_PushEvent(&r2));

    SDL_Event ku = {0};
    ku.type = SDL_EVENT_KEY_UP;
    ku.key.key = SDLK_A;
    assert(SDL_PushEvent(&ku));

    ush_event_queue q = {0};
    SDL_Event ev = {0};

    assert(ush_event_poll_coalesced(&q, &ev));
    assert(ev.type == SDL_EVENT_MOUSE_MOTION);
    assert(fabsf(ev.motion.x - 25.0f) < 1e-4f && fabsf(ev.motion.y - 29.0f) < 1e-4f);
    assert(fabsf(ev.motion.xrel - 20.0f) < 1e-4f && fabsf(ev.motion.yrel - 12.0f) < 1e-4f);
    assert(ev.motion.timestamp == 103U);

    assert(ush_event_poll_coalesced(&q, &ev));
    assert(ev.type == SDL_EVENT_KEY_DOWN && ev.key.key == SDLK_A);

    assert(ush_event_poll_coalesced(&q, &ev));
    assert(ev.type == SDL_EVENT_MOUSE_WHEEL);
    assert(fabsf(ev.wheel.x - 4.5f) < 1e-4f && fabsf(ev.wheel.y + 3.75f) < 1e-4f);
    assert(ev.wheel.integer_x == 3 && ev.wheel.integer_y == -6);
    assert(fabsf(ev.wheel.mouse_x - 102.0f) < 1e-4f && fabsf(ev.wheel.mouse_y - 202.0f) < 1e-4f);

    assert(ush_event_poll_coalesced(&q, &ev));
    assert(ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN && ev.button.button == SDL_BUTTON_LEFT);

    assert(ush_event_poll_coalesced(&q, &ev));
    assert(ev.type == SDL_EVENT_WINDOW_RESIZED);
    assert(ev.window.data1 == 800 && ev.window.data2 == 600);

    assert(ush_event_poll_coalesced(&q, &ev));
    assert(ev.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED);
    assert(ev.window.data1 == 1600 && ev.window.data2 == 1200);

    assert(ush_event_poll_coalesced(&q, &ev));
    assert(ev.type == SDL_EVENT_KEY_UP && ev.key.key == SDLK_A);

    assert(!ush_event_poll_coalesced(&q, &ev));

    /* See-through blur fallback when disabled or without Wayland video driver. */
    ush_see_through *st_off = NULL;
    assert(ush_see_through_open(false, &st_off) == USH_OK);
    assert(ush_see_through_state_get(st_off) == USH_SEE_THROUGH_OFF);
    assert(!ush_see_through_is_transparent(st_off));
    assert(!ush_see_through_is_opaque(st_off));
    ush_blur_rect rect = {.x = 0, .y = 0, .width = 100, .height = 50};
    assert(!ush_see_through_update(st_off, &rect, 1U, 100, 50));
    ush_see_through_close(st_off);

    ush_see_through *st_probe = NULL;
    assert(ush_see_through_open(true, &st_probe) == USH_OK);
    assert(ush_see_through_state_get(st_probe) == USH_SEE_THROUGH_NOT_WAYLAND);
    ush_see_through_close(st_probe);

    SDL_QuitSubSystem(SDL_INIT_EVENTS);
    SDL_Quit();
}

static void submit_overrun_lens_frames(ush_host *h, int count) {
    umber_lens lens = {
        .deviation = 0.08f,
        .reach = 10.0f,
        .band = 6.0f,
        .scatter = 2.0f,
        .vivid = 1.0f,
        .opacity = 1.0f,
        .tint = {0.9f, 0.92f, 0.98f, 0.25f},
        .backdrop = UMBER_BACKDROP_SCREEN,
        .fallbacks = 0U,
    };
    umber_command cmds[2] = {
        {
            .kind = UMBER_FILL,
            .x = 0.0f,
            .y = 0.0f,
            .w = 160.0f,
            .h = 96.0f,
            .colour = ush_rgba_pack(40U, 80U, 140U, 255U),
        },
        {
            .kind = UMBER_LENS,
            .x = 16.0f,
            .y = 16.0f,
            .w = 128.0f,
            .h = 64.0f,
            .ref = 0U,
        },
    };
    umber_frame frame = {
        .commands = cmds,
        .count = 2U,
        .lenses = &lens,
        .lens_count = 1U,
        .clear = ush_rgba_pack(20U, 24U, 32U, 255U),
    };
    for (int i = 0; i < count; i++) {
        assert(ush_host_submit_frame(h, &frame) == USH_OK);
    }
}

static void submit_overrun_lens_frames_synced(ush_host *h, int count) {
    for (int i = 0; i < count; i++) {
        submit_overrun_lens_frames(h, 1);
        assert(ush_host_wait_idle(h) == USH_OK);
    }
}

static void test_render_thread_policy_precedence(const ush_host_config *opt_cfg, bool vk_has_lenses) {
    ush_host_config rt_cfg = *opt_cfg;
    rt_cfg.use_render_thread = true;
    ush_host *h = NULL;
    assert(ush_host_open(&rt_cfg, &h) == USH_OK);

    /* Manual Reduced must apply on the worker even on LavaPipe (negative control for dropped policy ops). */
    ush_host_set_glass_mode(h, UMBER_GLASS_REDUCED);
    assert(ush_host_wait_idle(h) == USH_OK);
    ush_host_stats st = {0};
    ush_host_stats_get(h, &st);
    assert(st.active_glass_mode == (int)UMBER_GLASS_REDUCED);

    /* Clearing manual override restores Full; 3 individually observed overruns demote on lens-capable Vulkan. */
    ush_host_clear_glass_override(h);
    assert(ush_host_wait_idle(h) == USH_OK);
    ush_host_stats_get(h, &st);
    assert(st.active_glass_mode == (int)UMBER_GLASS_FULL);
    uint64_t presented_base = st.presented_frames;
    submit_overrun_lens_frames_synced(h, 3);
    ush_host_stats_get(h, &st);
    assert(st.presented_frames >= presented_base + 3U);
    if (vk_has_lenses) {
        assert(st.active_glass_mode == (int)UMBER_GLASS_REDUCED);
    }

    /* Manual Full overrides demoted state and holds across 4 individually observed overruns. */
    ush_host_set_glass_mode(h, UMBER_GLASS_FULL);
    assert(ush_host_wait_idle(h) == USH_OK);
    ush_host_stats_get(h, &st);
    assert(st.active_glass_mode == (int)UMBER_GLASS_FULL);
    presented_base = st.presented_frames;
    submit_overrun_lens_frames_synced(h, 4);
    ush_host_stats_get(h, &st);
    assert(st.presented_frames >= presented_base + 4U);
    assert(st.active_glass_mode == (int)UMBER_GLASS_FULL);

    /* Policy-epoch boundary: frames rendered with governor off never seed hysteresis after opt-in. */
    ush_host_clear_glass_override(h);
    ush_host_set_governor_enabled(h, false);
    assert(ush_host_wait_idle(h) == USH_OK);
    submit_overrun_lens_frames_synced(h, 2);
    ush_host_set_governor_enabled(h, true);
    assert(ush_host_wait_idle(h) == USH_OK);
    submit_overrun_lens_frames_synced(h, 2);
    ush_host_stats_get(h, &st);
    assert(st.active_glass_mode == (int)UMBER_GLASS_FULL);
    submit_overrun_lens_frames_synced(h, 1);
    ush_host_stats_get(h, &st);
    if (vk_has_lenses) {
        assert(st.active_glass_mode == (int)UMBER_GLASS_REDUCED);
    }

    /* Coalesced policy transitions that return to the prior setting still preserve the reset boundary. */
    ush_host_clear_glass_override(h);
    ush_host_set_governor_enabled(h, true);
    assert(ush_host_wait_idle(h) == USH_OK);
    submit_overrun_lens_frames_synced(h, 2);
    ush_host_set_governor_enabled(h, false);
    ush_host_set_governor_enabled(h, true);
    assert(ush_host_wait_idle(h) == USH_OK);
    submit_overrun_lens_frames_synced(h, 2);
    ush_host_stats_get(h, &st);
    assert(st.active_glass_mode == (int)UMBER_GLASS_FULL);
    submit_overrun_lens_frames_synced(h, 1);
    ush_host_stats_get(h, &st);
    if (vk_has_lenses) {
        assert(st.active_glass_mode == (int)UMBER_GLASS_REDUCED);
    }

    /* Pre-frame and post-frame manual policy updates preserve their order around a surviving queued frame. */
    umber_command fill_cmd = {
        .kind = UMBER_FILL,
        .x = 0.0f,
        .y = 0.0f,
        .w = 160.0f,
        .h = 96.0f,
        .colour = 0xFF334455U,
    };
    umber_frame plain = {.commands = &fill_cmd, .count = 1U, .clear = 0xFF000000U};
    ush_host_set_glass_mode(h, UMBER_GLASS_FULL);
    assert(ush_host_wait_idle(h) == USH_OK);
    assert(ush_host_submit_frame(h, &plain) == USH_OK);
    ush_host_set_glass_mode(h, UMBER_GLASS_REDUCED);
    assert(ush_host_submit_frame(h, &plain) == USH_OK);
    ush_host_set_glass_mode(h, UMBER_GLASS_FALLBACK);
    assert(ush_host_wait_idle(h) == USH_OK);
    ush_host_stats_get(h, &st);
    assert(st.active_glass_mode == (int)UMBER_GLASS_FALLBACK);
    ush_host_close(h);
}

static void test_governor_default_off_and_precedence(const ush_font_set *fonts) {
    ush_host_config def_cfg = ush_host_config_default();
    assert(!def_cfg.enable_governor);

    /* Default config keeps adaptive governor off under sustained GPU budget overruns. */
    def_cfg.width = 160;
    def_cfg.height = 96;
    def_cfg.backend = USH_BACKEND_VULKAN;
    def_cfg.offscreen = true;
    def_cfg.use_render_thread = false;
    def_cfg.frame_budget_ns = UINT64_C(10);
    def_cfg.faces = fonts->faces;
    def_cfg.face_count = fonts->count;

    ush_host *h = NULL;
    assert(ush_host_open(&def_cfg, &h) == USH_OK);
    assert(!ush_host_governor_enabled(h));
    submit_overrun_lens_frames(h, 8);
    ush_host_stats st = {0};
    ush_host_stats_get(h, &st);
    assert(st.vulkan_active && st.budget_overruns >= 6U);
    assert(st.active_glass_mode == (int)UMBER_GLASS_FULL);
    ush_host_close(h);

    /* Explicit opt-in demotes with hysteresis; runtime disable restores Full; manual tier dominates. */
    ush_host_config opt_cfg = def_cfg;
    opt_cfg.enable_governor = true;
    assert(ush_host_open(&opt_cfg, &h) == USH_OK);
    assert(ush_host_governor_enabled(h));

    umber_backend *vkb = ush_host_vk_backend(h);
    const char *vk_desc = vkb != NULL ? umber_vulkan_describe(vkb) : "";
    bool vk_has_lenses =
        vkb != NULL && umber_vulkan_retried(vkb) == NULL && (vk_desc == NULL || strstr(vk_desc, "llvmpipe") == NULL);
    printf("INFO: governor test vk_has_lenses=%d\n", vk_has_lenses ? 1 : 0);

    submit_overrun_lens_frames(h, 2);
    ush_host_stats_get(h, &st);
    assert(st.active_glass_mode == (int)UMBER_GLASS_FULL);

    submit_overrun_lens_frames(h, 1);
    ush_host_stats_get(h, &st);
    if (vk_has_lenses) {
        assert(st.active_glass_mode == (int)UMBER_GLASS_REDUCED);
    }

    submit_overrun_lens_frames(h, 2);
    ush_host_stats_get(h, &st);
    if (vk_has_lenses) {
        assert(st.active_glass_mode == (int)UMBER_GLASS_REDUCED);
    }

    submit_overrun_lens_frames(h, 1);
    ush_host_stats_get(h, &st);
    if (vk_has_lenses) {
        assert(st.active_glass_mode == (int)UMBER_GLASS_FALLBACK);
    }

    /* Disabling governor restores Full and ignores subsequent overruns. */
    ush_host_set_governor_enabled(h, false);
    assert(!ush_host_governor_enabled(h));
    ush_host_stats_get(h, &st);
    assert(st.active_glass_mode == (int)UMBER_GLASS_FULL);
    submit_overrun_lens_frames(h, 6);
    ush_host_stats_get(h, &st);
    assert(st.active_glass_mode == (int)UMBER_GLASS_FULL);

    /* Re-enabling governor resumes adaptation; manual override blocks governor overwrites. */
    ush_host_set_governor_enabled(h, true);
    assert(ush_host_governor_enabled(h));
    ush_host_set_glass_mode(h, UMBER_GLASS_FULL);
    submit_overrun_lens_frames(h, 8);
    ush_host_stats_get(h, &st);
    assert(st.active_glass_mode == (int)UMBER_GLASS_FULL);

    ush_host_set_glass_mode(h, UMBER_GLASS_REDUCED);
    submit_overrun_lens_frames(h, 8);
    ush_host_stats_get(h, &st);
    assert(st.active_glass_mode == (int)UMBER_GLASS_REDUCED);

    ush_host_set_governor_enabled(h, false);
    ush_host_set_governor_enabled(h, true);
    ush_host_stats_get(h, &st);
    assert(st.active_glass_mode == (int)UMBER_GLASS_REDUCED);

    /* Clearing manual override restores Full and re-enables adaptation. */
    ush_host_clear_glass_override(h);
    ush_host_stats_get(h, &st);
    assert(st.active_glass_mode == (int)UMBER_GLASS_FULL);
    submit_overrun_lens_frames(h, 3);
    ush_host_stats_get(h, &st);
    if (vk_has_lenses) {
        assert(st.active_glass_mode == (int)UMBER_GLASS_REDUCED);
    }

    /* Pending in-flight Vulkan record from an older policy epoch must not seed reset governor hysteresis. */
    ush_host_set_governor_enabled(h, false);
    ush_host_set_governor_enabled(h, true);
    umber_lens ep_lens = {
        .deviation = 0.08f,
        .reach = 10.0f,
        .band = 6.0f,
        .scatter = 2.0f,
        .vivid = 1.0f,
        .opacity = 1.0f,
        .tint = {0.9f, 0.92f, 0.98f, 0.25f},
        .backdrop = UMBER_BACKDROP_SCREEN,
    };
    umber_command ep_cmds[2] = {
        {
            .kind = UMBER_FILL,
            .x = 0.0f,
            .y = 0.0f,
            .w = 160.0f,
            .h = 96.0f,
            .colour = ush_rgba_pack(40U, 80U, 140U, 255U),
        },
        {
            .kind = UMBER_LENS,
            .x = 16.0f,
            .y = 16.0f,
            .w = 128.0f,
            .h = 64.0f,
            .ref = 0U,
        },
    };
    umber_frame ep_frame = {
        .commands = ep_cmds,
        .count = 2U,
        .lenses = &ep_lens,
        .lens_count = 1U,
        .clear = ush_rgba_pack(20U, 24U, 32U, 255U),
    };
    memset(&h->draw_records[0], 0, sizeof h->draw_records[0]);
    assert(umber_draw(h->vk_core, h->vk_target, &ep_frame, &h->draw_records[0]));
    assert(ush_host_enqueue_pending_record(h, &h->draw_records[0], 1U, h->policy_epoch, h->device_generation));
    uint64_t old_epoch = h->policy_epoch;
    ush_host_set_governor_enabled(h, false);
    ush_host_set_governor_enabled(h, true);
    assert(h->policy_epoch > old_epoch);
    ush_host_poll_pending_records(h, NULL, NULL);
    assert(h->pending_count == 0);
    submit_overrun_lens_frames(h, 2);
    ush_host_stats_get(h, &st);
    assert(st.active_glass_mode == (int)UMBER_GLASS_FULL);
    submit_overrun_lens_frames(h, 1);
    ush_host_stats_get(h, &st);
    if (vk_has_lenses) {
        assert(st.active_glass_mode == (int)UMBER_GLASS_REDUCED);
    }
    ush_host_close(h);

    /* Verify governor promotion hysteresis directly with deterministic timings. */
    umber_gate_governor gov = {0};
    umber_gate_governor_init(&gov, NULL);
    for (int i = 0; i < 3; i++) {
        assert(umber_gate_governor_observe(&gov, UINT64_C(950000), 1U) ==
               (i < 2 ? UMBER_GLASS_FULL : UMBER_GLASS_REDUCED));
    }
    for (int i = 0; i < 59; i++) {
        assert(umber_gate_governor_observe(&gov, UINT64_C(300000), 1U) == UMBER_GLASS_REDUCED);
    }
    assert(umber_gate_governor_observe(&gov, UINT64_C(300000), 1U) == UMBER_GLASS_FULL);

    test_render_thread_policy_precedence(&opt_cfg, vk_has_lenses);
}

typedef struct test_wake_state {
    _Atomic uint64_t calls;
    _Atomic uint64_t last_gen;
} test_wake_state;

static void on_test_wake(void *user_data, uint64_t geometry_gen) {
    test_wake_state *ws = user_data;
    atomic_fetch_add_explicit(&ws->calls, UINT64_C(1), memory_order_acq_rel);
    atomic_store_explicit(&ws->last_gen, geometry_gen, memory_order_release);
}

static void test_visibility_gen_and_geometry_sync(const ush_font_set *fonts) {
    ush_host_config cfg = ush_host_config_default();
    cfg.width = 160;
    cfg.height = 96;
    cfg.backend = USH_BACKEND_CPU;
    cfg.offscreen = true;
    cfg.use_render_thread = true;
    cfg.faces = fonts->faces;
    cfg.face_count = fonts->count;

    ush_host *h = NULL;
    assert(ush_host_open(&cfg, &h) == USH_OK);

    /* Repeated expose/show/focus while drawable must not bump present_gen or drop live frames. */
    ush_host_stats st = {0};
    ush_host_stats_get(h, &st);
    assert(st.present_gen == 1U && st.geometry_gen == 1U);

    umber_command fill_cmd = {
        .kind = UMBER_FILL,
        .x = 0.0f,
        .y = 0.0f,
        .w = 160.0f,
        .h = 96.0f,
        .colour = ush_rgba_pack(40U, 120U, 200U, 255U),
    };
    umber_frame live_frame = {
        .commands = &fill_cmd,
        .count = 1U,
        .clear = ush_rgba_pack(10U, 10U, 10U, 255U),
    };
    assert(ush_host_submit_frame(h, &live_frame) == USH_OK);

    const Uint32 expose_events[4] = {
        SDL_EVENT_WINDOW_EXPOSED,
        SDL_EVENT_WINDOW_EXPOSED,
        SDL_EVENT_WINDOW_SHOWN,
        SDL_EVENT_WINDOW_FOCUS_GAINED,
    };
    for (size_t i = 0U; i < 4U; i++) {
        SDL_Event ev = {.window = {.type = expose_events[i]}};
        bool redraw = false;
        assert(ush_host_observe_window_event(h, &ev, &redraw));
        assert(redraw);
    }
    assert(ush_host_wait_idle(h) == USH_OK);
    ush_host_stats_get(h, &st);
    assert(st.present_gen == 1U);
    assert(st.presented_frames == 1U);

    /* Real hide/show transitions bump present_gen once per transition; repeated hides do not. */
    SDL_Event hide_ev = {.window = {.type = SDL_EVENT_WINDOW_OCCLUDED}};
    bool redraw = true;
    assert(ush_host_observe_window_event(h, &hide_ev, &redraw) && !redraw);
    hide_ev.type = SDL_EVENT_WINDOW_MINIMIZED;
    assert(ush_host_observe_window_event(h, &hide_ev, &redraw) && !redraw);
    ush_host_stats_get(h, &st);
    assert(st.present_gen == 2U);

    SDL_Event show_ev = {.window = {.type = SDL_EVENT_WINDOW_EXPOSED}};
    assert(ush_host_observe_window_event(h, &show_ev, &redraw) && redraw);
    assert(ush_host_observe_window_event(h, &show_ev, &redraw) && redraw);
    ush_host_stats_get(h, &st);
    assert(st.present_gen == 3U);

    /* Immutable geometry snapshot, fractional HiDPI scale, and stale-frame drop with wake. */
    test_wake_state ws = {0};
    atomic_init(&ws.calls, UINT64_C(0));
    atomic_init(&ws.last_gen, UINT64_C(0));
    ush_host_set_wake_callback(h, on_test_wake, &ws);

    ush_geometry_snapshot snap1 = ush_host_geometry(h);
    assert(snap1.logical_w == 160 && snap1.logical_h == 96);
    assert(snap1.pixel_w == 160 && snap1.pixel_h == 96);
    assert(snap1.geometry_gen == 1U);
    assert(!ush_host_note_geometry_change(h, 160, 96, 160, 96));
    assert(ush_host_geometry_gen(h) == 1U);

    assert(ush_host_note_geometry_change(h, 200, 120, 250, 150));
    ush_geometry_snapshot snap2 = ush_host_geometry(h);
    assert(snap2.logical_w == 200 && snap2.logical_h == 120);
    assert(snap2.pixel_w == 250 && snap2.pixel_h == 150);
    assert(fabsf(snap2.scale_x - 1.25f) < 1e-4f && fabsf(snap2.scale_y - 1.25f) < 1e-4f);
    assert(snap2.geometry_gen == 2U);

    uint64_t presented_before = st.presented_frames;
    assert(ush_host_submit_frame_for_geometry(h, &live_frame, &snap1) == USH_OK);
    assert(ush_host_wait_idle(h) == USH_OK);
    ush_host_stats_get(h, &st);
    assert(st.presented_frames == presented_before);
    assert(st.stale_frame_drops == 1U);
    assert(atomic_load_explicit(&ws.calls, memory_order_acquire) == 1U);
    assert(atomic_load_explicit(&ws.last_gen, memory_order_acquire) == 2U);

    /* Queued pending frame is dropped and triggers wake when geometry advances under worker load. */
    uint64_t drops_before_queue_bump = st.stale_frame_drops;
    uint64_t wakes_before_queue_bump = atomic_load_explicit(&ws.calls, memory_order_acquire);
    for (int attempt = 0; attempt < 8; attempt++) {
        int aw = 260 + attempt * 8;
        int ah = 160 + attempt * 4;
        assert(ush_host_note_geometry_change(h, aw, ah, aw, ah));
        ush_geometry_snapshot busy_snap = ush_host_geometry(h);
        umber_command busy_cmd = {
            .kind = UMBER_FILL,
            .x = 0.0f,
            .y = 0.0f,
            .w = (float)aw,
            .h = (float)ah,
            .colour = ush_rgba_pack(30U, 60U, 90U, 255U),
        };
        umber_frame busy_frame = {
            .commands = &busy_cmd,
            .count = 1U,
            .clear = ush_rgba_pack(0U, 0U, 0U, 255U),
        };
        for (int k = 0; k < 8; k++) {
            assert(ush_host_submit_frame_for_geometry(h, &busy_frame, &busy_snap) == USH_OK);
        }
        assert(ush_host_note_geometry_change(h, aw + 4, ah + 4, aw + 4, ah + 4));
        assert(ush_host_wait_idle(h) == USH_OK);
        ush_host_stats_get(h, &st);
        if (st.stale_frame_drops > drops_before_queue_bump) {
            break;
        }
    }
    assert(st.stale_frame_drops > drops_before_queue_bump);
    assert(atomic_load_explicit(&ws.calls, memory_order_acquire) > wakes_before_queue_bump);
    assert(atomic_load_explicit(&ws.last_gen, memory_order_acquire) == ush_host_geometry_gen(h));

    /* Rapid geometry bumps coalesce frames, preserve image uploads, and deliver final geometry. */
    uint8_t red_tex[8U * 8U * 4U];
    uint8_t green_tex[8U * 8U * 4U];
    fill_solid_rgba(red_tex, 8, 8, 230U, 30U, 40U, 255U);
    fill_solid_rgba(green_tex, 8, 8, 30U, 220U, 60U, 255U);
    assert(ush_host_set_image(h, 600U, 8, 8, red_tex) == USH_OK);

    for (int i = 0; i < 24; i++) {
        int w = 180 + i * 6;
        int h_px = 100 + i * 4;
        assert(ush_host_note_geometry_change(h, w, h_px, w, h_px));
        if (i == 12) {
            assert(ush_host_set_image(h, 601U, 8, 8, green_tex) == USH_OK);
        }
        ush_geometry_snapshot cur = ush_host_geometry(h);
        umber_command burst_cmd = {
            .kind = UMBER_FILL,
            .x = 0.0f,
            .y = 0.0f,
            .w = (float)cur.pixel_w,
            .h = (float)cur.pixel_h,
            .colour = ush_rgba_pack((uint8_t)(20 + i * 4), 40U, 80U, 255U),
        };
        umber_frame burst_frame = {
            .commands = &burst_cmd,
            .count = 1U,
            .clear = ush_rgba_pack(0U, 0U, 0U, 255U),
        };
        assert(ush_host_submit_frame_for_geometry(h, &burst_frame, &cur) == USH_OK);
    }

    assert(ush_host_note_geometry_change(h, 320, 192, 320, 192));
    assert(ush_host_wait_idle(h) == USH_OK);
    ush_host_stats_get(h, &st);
    uint64_t presented_before_settled = st.presented_frames;
    ush_geometry_snapshot settled = ush_host_geometry(h);
    umber_command settled_cmds[3] = {
        {
            .kind = UMBER_FILL,
            .x = 0.0f,
            .y = 0.0f,
            .w = 320.0f,
            .h = 192.0f,
            .colour = ush_rgba_pack(16U, 24U, 36U, 255U),
        },
        {
            .kind = UMBER_IMAGE,
            .x = 16.0f,
            .y = 16.0f,
            .w = 24.0f,
            .h = 24.0f,
            .colour = ush_rgba_pack(255U, 255U, 255U, 255U),
            .ref = 600U,
        },
        {
            .kind = UMBER_IMAGE,
            .x = 64.0f,
            .y = 16.0f,
            .w = 24.0f,
            .h = 24.0f,
            .colour = ush_rgba_pack(255U, 255U, 255U, 255U),
            .ref = 601U,
        },
    };
    umber_frame settled_frame = {
        .commands = settled_cmds,
        .count = 3U,
        .clear = ush_rgba_pack(16U, 24U, 36U, 255U),
    };
    assert(ush_host_submit_frame_for_geometry(h, &settled_frame, &settled) == USH_OK);
    assert(ush_host_wait_idle(h) == USH_OK);
    ush_host_stats_get(h, &st);
    assert(st.presented_frames == presented_before_settled + 1U);

    /* Protected capture preserves exact settled geometry and uploaded images even right after a resize. */
    uint8_t *cap = NULL;
    int cw = 0;
    int ch = 0;
    assert(ush_host_capture_rgba(h, &settled_frame, &cap, &cw, &ch) == USH_OK);
    assert(cw == 320 && ch == 192 && cap != NULL);
    const uint8_t *p_red = cap + ((size_t)24U * 320U + 24U) * 4U;
    const uint8_t *p_green = cap + ((size_t)24U * 320U + 72U) * 4U;
    assert(p_red[0] > 200U && p_red[1] < 50U && p_red[2] < 60U && p_red[3] == 255U);
    assert(p_green[0] < 50U && p_green[1] > 190U && p_green[2] < 80U && p_green[3] == 255U);
    free(cap);

    /* Capture immediately after resize without an intervening submit_frame still matches the new size. */
    assert(ush_host_resize(h, 256, 144) == USH_OK);
    assert(ush_host_capture_rgba(h, &settled_frame, &cap, &cw, &ch) == USH_OK);
    assert(cw == 256 && ch == 144 && cap != NULL);
    p_red = cap + ((size_t)24U * 256U + 24U) * 4U;
    assert(p_red[0] > 200U && p_red[1] < 50U && p_red[2] < 60U && p_red[3] == 255U);
    free(cap);

    ush_host_close(h);

    /* Vulkan render-thread resize + capture also stays synchronized across rapid geometry bumps. */
    ush_host_config vk_cfg = cfg;
    vk_cfg.backend = USH_BACKEND_VULKAN;
    assert(ush_host_open(&vk_cfg, &h) == USH_OK);
    assert(ush_host_set_image(h, 602U, 8, 8, red_tex) == USH_OK);
    ush_host_set_wake_callback(h, on_test_wake, &ws);
    ush_geometry_snapshot vk_old = ush_host_geometry(h);
    assert(ush_host_resize(h, 240, 128) == USH_OK);
    assert(ush_host_submit_frame_for_geometry(h, &live_frame, &vk_old) == USH_OK);
    ush_host_stats_get(h, &st);
    assert(st.stale_frame_drops >= 1U);

    settled_cmds[1].ref = 602U;
    settled_cmds[2].ref = 602U;
    assert(ush_host_capture_rgba(h, &settled_frame, &cap, &cw, &ch) == USH_OK);
    assert(cw == 240 && ch == 128 && cap != NULL);
    p_red = cap + ((size_t)24U * 240U + 24U) * 4U;
    assert(p_red[0] > 200U && p_red[1] < 50U && p_red[2] < 60U && p_red[3] == 255U);
    free(cap);
    ush_host_close(h);
}

typedef struct worker_wake_probe {
    ush_host *host;
    pthread_t owner_tid;
    _Atomic bool entered_on_worker;
    _Atomic bool freed_by_owner;
    _Atomic bool saw_freed_in_cb;
    _Atomic int wait_status;
    _Atomic int cap_status;
} worker_wake_probe;

static void on_worker_wake_probe(void *user_data, uint64_t geometry_gen) {
    (void)geometry_gen;
    worker_wake_probe *p = user_data;
    if (pthread_equal(pthread_self(), p->owner_tid) != 0) {
        return;
    }
    if (atomic_exchange_explicit(&p->entered_on_worker, true, memory_order_acq_rel)) {
        return;
    }
    atomic_store_explicit(&p->wait_status, (int)ush_host_wait_idle(p->host), memory_order_release);
    umber_frame empty = {.clear = ush_rgba_pack(0U, 0U, 0U, 255U)};
    uint8_t *rgba = NULL;
    int cw = 0;
    int ch = 0;
    atomic_store_explicit(&p->cap_status, (int)ush_host_capture_rgba(p->host, &empty, &rgba, &cw, &ch),
                          memory_order_release);
    free(rgba);
    ush_host_close(p->host);
    struct timespec pause = {.tv_sec = 0, .tv_nsec = 15000000L};
    nanosleep(&pause, NULL);
    if (atomic_load_explicit(&p->freed_by_owner, memory_order_acquire)) {
        atomic_store_explicit(&p->saw_freed_in_cb, true, memory_order_release);
    }
}

static void test_worker_wake_retirement_and_reentry(const ush_font_set *fonts) {
    ush_host_config cfg = ush_host_config_default();
    cfg.width = 640;
    cfg.height = 480;
    cfg.backend = USH_BACKEND_VULKAN;
    cfg.offscreen = true;
    cfg.use_render_thread = true;
    cfg.faces = fonts->faces;
    cfg.face_count = fonts->count;

    ush_host *h = NULL;
    assert(ush_host_open(&cfg, &h) == USH_OK);

    worker_wake_probe probe = {
        .host = h,
        .owner_tid = pthread_self(),
    };
    atomic_init(&probe.entered_on_worker, false);
    atomic_init(&probe.freed_by_owner, false);
    atomic_init(&probe.saw_freed_in_cb, false);
    atomic_init(&probe.wait_status, -1);
    atomic_init(&probe.cap_status, -1);
    ush_host_set_wake_callback(h, on_worker_wake_probe, &probe);

    umber_command fill = {
        .kind = UMBER_FILL,
        .x = 0.0f,
        .y = 0.0f,
        .w = 1280.0f,
        .h = 960.0f,
        .colour = ush_rgba_pack(40U, 80U, 120U, 255U),
    };
    umber_frame heavy = {
        .commands = &fill,
        .count = 1U,
        .clear = ush_rgba_pack(10U, 10U, 10U, 255U),
    };

    for (int attempt = 0; attempt < 256 && !atomic_load_explicit(&probe.entered_on_worker, memory_order_acquire);
         attempt++) {
        int w = (attempt % 2 == 0) ? 1024 : 1280;
        int h_px = (attempt % 2 == 0) ? 768 : 960;
        (void)ush_host_note_geometry_change(h, w, h_px, w, h_px);
        ush_geometry_snapshot snap = ush_host_geometry(h);
        assert(ush_host_submit_frame_for_geometry(h, &heavy, &snap) == USH_OK);
        struct timespec step = {.tv_sec = 0, .tv_nsec = (long)((attempt % 16) * 25000L)};
        if (step.tv_nsec > 0) {
            nanosleep(&step, NULL);
        }
        (void)ush_host_note_geometry_change(h, w + 16, h_px + 16, w + 16, h_px + 16);
    }

    assert(atomic_load_explicit(&probe.entered_on_worker, memory_order_acquire));
    ush_host_set_wake_callback(h, NULL, NULL);
    atomic_store_explicit(&probe.freed_by_owner, true, memory_order_release);
    assert(atomic_load_explicit(&probe.wait_status, memory_order_acquire) == (int)USH_ERR_DENIED);
    assert(atomic_load_explicit(&probe.cap_status, memory_order_acquire) == (int)USH_ERR_DENIED);
    assert(!atomic_load_explicit(&probe.saw_freed_in_cb, memory_order_acquire));
    assert(ush_host_wait_idle(h) == USH_OK);
    ush_host_close(h);
}

static void test_text_scale_and_isotropic_viewport(void) {
    /* Pure 1/120 lattice recovery across 800..824 x 600 at 1.25x and 1.75x. */
    const float scales[2] = {1.25f, 1.75f};
    for (size_t s = 0U; s < 2U; s++) {
        float target = scales[s];
        float prev = 0.0f;
        int changes = 0;
        for (int w = 800; w <= 824; w++) {
            int pw = (int)lround((double)w * (double)target);
            float ts = ush_snap_text_scale((float)pw / (float)w, (float)w, prev);
            assert(ts == target);
            if (prev > 0.0f && ts != prev) {
                changes++;
            }
            prev = ts;
        }
        assert(changes == 0);
    }

    /* Sub-120 hold, off-lattice preservation, and zero/non-finite guards. */
    assert(ush_snap_text_scale(1.26f, 100.0f, 1.25f) == 1.25f);
    assert(fabsf(ush_snap_text_scale(1.26f, 100.0f, 0.0f) - 1.26f) < 1e-6f);
    assert(fabsf(ush_snap_text_scale(1.37f, 800.0f, 1.25f) - 1.37f) < 1e-6f);
    assert(ush_snap_text_scale(0.0f, 800.0f, 1.25f) == 1.25f);
    assert(ush_snap_text_scale(0.0f, 0.0f, 0.0f) == 1.0f);
    assert(ush_snap_text_scale(-2.0f, 800.0f, 1.5f) == 1.5f);
    assert(ush_snap_text_scale(NAN, 800.0f, 1.25f) == 1.25f);
    assert(ush_snap_text_scale(INFINITY, 800.0f, 1.75f) == 1.75f);
    assert(ush_snap_text_scale(1.25f, 0.0f, 1.5f) == 1.5f);

    ush_geometry_snapshot null_snap = ush_host_geometry(NULL);
    assert(null_snap.text_scale == 0.0f && null_snap.viewport_w == 0.0f && null_snap.viewport_h == 0.0f);

    /* Host geometry snapshots track unified text_scale and isotropic viewport under fractional-DPI drag. */
    ush_host_config cfg = ush_host_config_default();
    cfg.width = 800;
    cfg.height = 600;
    cfg.backend = USH_BACKEND_CPU;
    cfg.offscreen = true;
    ush_host *h = NULL;
    assert(ush_host_open(&cfg, &h) == USH_OK);

    ush_geometry_snapshot init = ush_host_geometry(h);
    assert(init.text_scale == 1.0f);
    assert(fabsf(init.viewport_w - 800.0f) < 1e-4f && fabsf(init.viewport_h - 600.0f) < 1e-4f);

    int flips_125 = 0;
    float last_ts = 0.0f;
    uint64_t prev_gen = init.geometry_gen;
    for (int w = 800; w <= 824; w++) {
        int pw = (int)lround((double)w * 1.25);
        int ph = 750;
        assert(ush_host_note_geometry_change(h, w, 600, pw, ph));
        ush_geometry_snapshot g = ush_host_geometry(h);
        assert(g.logical_w == w && g.logical_h == 600 && g.pixel_w == pw && g.pixel_h == ph);
        assert(g.geometry_gen == prev_gen + 1U);
        assert(g.text_scale == 1.25f);
        assert(fabsf(g.viewport_w - (float)pw / 1.25f) < 1e-4f);
        assert(fabsf(g.viewport_h - 600.0f) < 1e-4f);
        if (last_ts > 0.0f && g.text_scale != last_ts) {
            flips_125++;
        }
        last_ts = g.text_scale;
        prev_gen = g.geometry_gen;
    }
    assert(flips_125 == 0);

    /* Portrait fractional-DPI drag uses the longer logical axis so text_scale stays pinned. */
    for (int lh = 800; lh <= 824; lh++) {
        int ph = (int)lround((double)lh * 1.25);
        assert(ush_host_note_geometry_change(h, 600, lh, 750, ph));
        ush_geometry_snapshot g = ush_host_geometry(h);
        assert(g.text_scale == 1.25f);
        assert(fabsf(g.viewport_w - 600.0f) < 1e-4f);
        assert(fabsf(g.viewport_h - (float)ph / 1.25f) < 1e-4f);
    }

    int flips_175 = 0;
    last_ts = 0.0f;
    for (int w = 800; w <= 824; w++) {
        int pw = (int)lround((double)w * 1.75);
        int ph = 1050;
        assert(ush_host_note_geometry_change(h, w, 600, pw, ph));
        ush_geometry_snapshot g = ush_host_geometry(h);
        assert(g.text_scale == 1.75f);
        assert(fabsf(g.viewport_w - (float)pw / 1.75f) < 1e-4f);
        assert(fabsf(g.viewport_h - 600.0f) < 1e-4f);
        if (last_ts > 0.0f && g.text_scale != last_ts) {
            flips_175++;
        }
        last_ts = g.text_scale;
    }
    assert(flips_175 == 0);

    /* Sub-120 window extent holds previous text_scale; zero-dimension call is rejected cleanly. */
    assert(ush_host_note_geometry_change(h, 100, 80, 176, 140));
    ush_geometry_snapshot small_g = ush_host_geometry(h);
    assert(small_g.text_scale == 1.75f);
    assert(fabsf(small_g.viewport_w - 176.0f / 1.75f) < 1e-4f);
    assert(fabsf(small_g.viewport_h - 140.0f / 1.75f) < 1e-4f);

    assert(!ush_host_note_geometry_change(h, 0, 0, 0, 0));
    assert(!ush_host_note_geometry_change(h, 800, 0, 1000, 750));
    ush_geometry_snapshot after_zero = ush_host_geometry(h);
    assert(after_zero.geometry_gen == small_g.geometry_gen);
    assert(after_zero.text_scale == 1.75f);
    ush_host_close(h);

    /* Studio window metrics also expose snapped text_scale and isotropic viewport with zero-size guard. */
    ush_studio_window_config scfg = ush_studio_window_config_default();
    scfg.width = 801;
    scfg.height = 600;
    scfg.offscreen = true;
    ush_studio_window *sw = NULL;
    assert(ush_studio_window_open(&scfg, &sw) == USH_OK);
    SDL_Event px_ev = {.window = {.type = SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED, .data1 = 1001, .data2 = 750}};
    bool sresized = false;
    assert(ush_studio_window_handle_event(sw, &px_ev, NULL, &sresized) && sresized);
    ush_window_metrics sm = {0};
    ush_studio_window_metrics(sw, &sm);
    assert(sm.text_scale == 1.25f);
    assert(fabsf(sm.viewport_w - 1001.0f / 1.25f) < 1e-4f);
    assert(fabsf(sm.viewport_h - 600.0f) < 1e-4f);

    SDL_Event zero_ev = {.window = {.type = SDL_EVENT_WINDOW_RESIZED, .data1 = 0, .data2 = 0}};
    assert(ush_studio_window_handle_event(sw, &zero_ev, NULL, &sresized));
    ush_studio_window_metrics(sw, &sm);
    assert(sm.text_scale == 1.25f && sm.viewport_w == 0.0f && sm.viewport_h == 0.0f);

    /* DISPLAY_SCALE_CHANGED at zero extent must keep snapped scale until valid geometry arrives, then apply reset. */
    SDL_Event scale_ev = {.window = {.type = SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED}};
    assert(ush_studio_window_handle_event(sw, &scale_ev, NULL, &sresized));
    ush_studio_window_metrics(sw, &sm);
    assert(sm.text_scale == 1.25f && sm.viewport_w == 0.0f && sm.viewport_h == 0.0f);

    SDL_Event restore_log = {.window = {.type = SDL_EVENT_WINDOW_RESIZED, .data1 = 100, .data2 = 80}};
    assert(ush_studio_window_handle_event(sw, &restore_log, NULL, &sresized));
    ush_studio_window_metrics(sw, &sm);
    assert(fabsf(sm.text_scale - 1.0f) < 1e-4f);
    assert(fabsf(sm.viewport_w - 100.0f) < 1e-4f && fabsf(sm.viewport_h - 80.0f) < 1e-4f);

    SDL_Event restore_hi = {.window = {.type = SDL_EVENT_WINDOW_RESIZED, .data1 = 801, .data2 = 600}};
    assert(ush_studio_window_handle_event(sw, &restore_hi, NULL, &sresized));
    SDL_Event restore_px = {.window = {.type = SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED, .data1 = 1202, .data2 = 900}};
    assert(ush_studio_window_handle_event(sw, &restore_px, NULL, &sresized));
    ush_studio_window_metrics(sw, &sm);
    assert(fabsf(sm.text_scale - 1.5f) < 1e-4f);
    assert(fabsf(sm.viewport_w - 1202.0f / 1.5f) < 1e-4f && fabsf(sm.viewport_h - 600.0f) < 1e-4f);
    ush_studio_window_close(sw);
}

typedef struct test_wait_gate {
    pthread_mutex_t mu;
    pthread_cond_t cv;
    bool block;
    bool use_timeout;
    bool start_timeout;
    bool in_wait;
    bool release;
    int return_code;
    uint32_t last_max_in_flight;
    uint64_t last_timeout_ns;
    uint64_t calls;
} test_wait_gate;

static void test_wait_gate_init(test_wait_gate *g, int rc, bool block) {
    memset(g, 0, sizeof *g);
    assert(pthread_mutex_init(&g->mu, NULL) == 0);
    pthread_condattr_t attr;
    assert(pthread_condattr_init(&attr) == 0);
    (void)pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
    assert(pthread_cond_init(&g->cv, &attr) == 0);
    pthread_condattr_destroy(&attr);
    g->block = block;
    g->return_code = rc;
}

static void test_wait_gate_deinit(test_wait_gate *g) {
    pthread_cond_destroy(&g->cv);
    pthread_mutex_destroy(&g->mu);
}

static struct timespec monotonic_deadline_ns(uint64_t add_ns) {
    struct timespec dl = {0};
    clock_gettime(CLOCK_MONOTONIC, &dl);
    uint64_t total_ns = (uint64_t)dl.tv_nsec + add_ns;
    dl.tv_sec += (time_t)(total_ns / UINT64_C(1000000000));
    dl.tv_nsec = (long)(total_ns % UINT64_C(1000000000));
    return dl;
}

static int on_test_present_wait(void *user_data, umber_target *target, uint32_t max_in_flight, uint64_t timeout_ns) {
    (void)target;
    test_wait_gate *g = user_data;
    pthread_mutex_lock(&g->mu);
    g->calls++;
    g->last_max_in_flight = max_in_flight;
    g->last_timeout_ns = timeout_ns;
    g->in_wait = true;
    pthread_cond_broadcast(&g->cv);
    if (g->block) {
        if (g->use_timeout) {
            struct timespec ack_dl = monotonic_deadline_ns(UINT64_C(5000000000));
            while (!g->release && !g->start_timeout) {
                if (pthread_cond_timedwait(&g->cv, &g->mu, &ack_dl) != 0) {
                    break;
                }
            }
            if (!g->release) {
                uint64_t add = timeout_ns > 0U ? timeout_ns : UINT64_C(20000000);
                struct timespec dl = monotonic_deadline_ns(add);
                while (!g->release) {
                    if (pthread_cond_timedwait(&g->cv, &g->mu, &dl) != 0) {
                        break;
                    }
                }
            }
        } else {
            struct timespec dl = monotonic_deadline_ns(UINT64_C(5000000000));
            while (!g->release) {
                if (pthread_cond_timedwait(&g->cv, &g->mu, &dl) != 0) {
                    break;
                }
            }
        }
    }
    int rc = g->return_code;
    g->in_wait = false;
    g->release = false;
    g->start_timeout = false;
    pthread_cond_broadcast(&g->cv);
    pthread_mutex_unlock(&g->mu);
    return rc;
}

static void wait_until_present_wait_call(test_wait_gate *g, uint64_t expected_call, bool begin_timeout) {
    pthread_mutex_lock(&g->mu);
    struct timespec dl = monotonic_deadline_ns(UINT64_C(5000000000));
    while (g->calls < expected_call) {
        int wrc = pthread_cond_timedwait(&g->cv, &g->mu, &dl);
        assert(wrc == 0);
    }
    if (begin_timeout) {
        g->start_timeout = true;
        pthread_cond_broadcast(&g->cv);
    }
    pthread_mutex_unlock(&g->mu);
}

static void release_present_wait(test_wait_gate *g, int next_rc) {
    pthread_mutex_lock(&g->mu);
    g->return_code = next_rc;
    g->release = true;
    pthread_cond_broadcast(&g->cv);
    pthread_mutex_unlock(&g->mu);
}

static void test_render_thread_present_wait_pacing(const ush_font_set *fonts) {
    /* Offscreen Vulkan render-thread target never stalls or invokes present wait. */
    ush_host_config vk_cfg = ush_host_config_default();
    vk_cfg.width = 128;
    vk_cfg.height = 96;
    vk_cfg.backend = USH_BACKEND_VULKAN;
    vk_cfg.offscreen = true;
    vk_cfg.use_render_thread = true;
    vk_cfg.faces = fonts->faces;
    vk_cfg.face_count = fonts->count;

    ush_host *vh = NULL;
    assert(ush_host_open(&vk_cfg, &vh) == USH_OK);
    umber_frame plain = {.clear = ush_rgba_pack(12U, 24U, 36U, 255U)};
    assert(ush_host_submit_frame(vh, &plain) == USH_OK);
    assert(ush_host_wait_idle(vh) == USH_OK);
    ush_host_stats vst = {0};
    ush_host_stats_get(vh, &vst);
    assert(vst.vulkan_active && !vst.wsi_direct);
    assert(vst.present_wait_calls == 0U && vst.present_wait_timeouts == 0U);
    assert(umber_target_wait_presents(vh->vk_target, 1U, UINT64_C(20000000)) == 1);
    ush_host_close(vh);

    /* Render-thread pacing: ops/policy never wait, pop-latest-after-wait coalesces and preserves op order. */
    ush_host_config cfg = ush_host_config_default();
    cfg.width = 96;
    cfg.height = 64;
    cfg.backend = USH_BACKEND_CPU;
    cfg.offscreen = true;
    cfg.use_render_thread = true;
    cfg.faces = fonts->faces;
    cfg.face_count = fonts->count;

    ush_host *h = NULL;
    assert(ush_host_open(&cfg, &h) == USH_OK);

    test_wait_gate gate;
    test_wait_gate_init(&gate, 1, true);
    ush_host_set_present_wait_hook(h, on_test_present_wait, &gate, UINT64_C(500000000));

    uint8_t green_tex[8U * 8U * 4U];
    fill_solid_rgba(green_tex, 8, 8, 20U, 220U, 60U, 255U);

    /* Ops and glass policy updates without a queued frame must never call present wait. */
    assert(ush_host_set_image(h, 701U, 8, 8, green_tex) == USH_OK);
    ush_host_drop_image(h, 701U);
    ush_host_set_text_optics(h, (umber_text_optics){.gamma = 1.9f, .contrast = 0.3f});
    ush_host_set_glass_mode(h, UMBER_GLASS_REDUCED);
    ush_host_clear_glass_override(h);
    assert(ush_host_wait_idle(h) == USH_OK);
    ush_host_stats st = {0};
    ush_host_stats_get(h, &st);
    assert(st.present_wait_calls == 0U && st.present_wait_timeouts == 0U);

    /* Submit frame 1; while worker blocks unlocked in wait, upload image + set policy + submit frames 2 & 3. */
    umber_frame f1 = {.clear = ush_rgba_pack(220U, 20U, 20U, 255U)};
    umber_frame f2 = {.clear = ush_rgba_pack(220U, 220U, 20U, 255U)};
    umber_command f3_cmd = {
        .kind = UMBER_IMAGE,
        .x = 8.0f,
        .y = 8.0f,
        .w = 24.0f,
        .h = 24.0f,
        .colour = ush_rgba_pack(255U, 255U, 255U, 255U),
        .ref = 700U,
    };
    umber_frame f3 = {
        .commands = &f3_cmd,
        .count = 1U,
        .clear = ush_rgba_pack(20U, 40U, 210U, 255U),
    };
    assert(ush_host_submit_frame(h, &f1) == USH_OK);
    wait_until_present_wait_call(&gate, 1U, false);

    /* Mutex must not be held during present wait: stats, ops, policy, and frames all enqueue immediately. */
    assert(ush_host_set_image(h, 700U, 8, 8, green_tex) == USH_OK);
    ush_host_set_glass_mode(h, UMBER_GLASS_REDUCED);
    assert(ush_host_submit_frame(h, &f2) == USH_OK);
    assert(ush_host_submit_frame(h, &f3) == USH_OK);
    release_present_wait(&gate, 1);
    assert(ush_host_wait_idle(h) == USH_OK);

    ush_host_stats_get(h, &st);
    assert(gate.last_max_in_flight == 1U);
    assert(st.present_wait_calls == 1U && st.present_wait_timeouts == 0U);
    assert(st.submitted_frames == 3U && st.presented_frames == 1U);
    assert(st.active_glass_mode == (int)UMBER_GLASS_REDUCED);
    /* Verify frame 3 drew after slot 700 upload: pixel (16, 16) is green, pixel (4, 4) is blue clear. */
    const uint8_t *px_img = h->cpu_rgba + ((size_t)16U * 96U + 16U) * 4U;
    const uint8_t *px_bg = h->cpu_rgba + ((size_t)4U * 96U + 4U) * 4U;
    assert(px_img[0] < 40U && px_img[1] > 200U && px_img[2] < 80U && px_img[3] == 255U);
    assert(px_bg[0] < 40U && px_bg[1] < 60U && px_bg[2] > 190U && px_bg[3] == 255U);

    /* Timeout (0) and error (-1) return codes proceed cleanly into draw without deadlocking wait_idle. */
    gate.block = false;
    gate.return_code = 0;
    assert(ush_host_submit_frame(h, &f1) == USH_OK);
    assert(ush_host_wait_idle(h) == USH_OK);
    ush_host_stats_get(h, &st);
    assert(st.present_wait_calls == 2U && st.present_wait_timeouts == 1U && st.presented_frames == 2U);

    gate.return_code = -1;
    assert(ush_host_submit_frame(h, &f1) == USH_OK);
    assert(ush_host_wait_idle(h) == USH_OK);
    ush_host_stats_get(h, &st);
    assert(st.present_wait_calls == 3U && st.present_wait_timeouts == 1U && st.presented_frames == 3U);

    /* set_drawable(false) while blocked in wait drops pending frame and never hangs wait_idle. */
    pthread_mutex_lock(&gate.mu);
    gate.block = true;
    gate.use_timeout = false;
    uint64_t next_call = gate.calls + 1U;
    pthread_mutex_unlock(&gate.mu);
    assert(ush_host_submit_frame(h, &f1) == USH_OK);
    wait_until_present_wait_call(&gate, next_call, false);
    SDL_Event hide_ev = {.window = {.type = SDL_EVENT_WINDOW_OCCLUDED}};
    assert(ush_host_observe_window_event(h, &hide_ev, NULL));
    release_present_wait(&gate, 1);
    assert(ush_host_wait_idle(h) == USH_OK);
    ush_host_stats_get(h, &st);
    assert(st.presented_frames == 3U);

    SDL_Event show_ev = {.window = {.type = SDL_EVENT_WINDOW_EXPOSED}};
    assert(ush_host_observe_window_event(h, &show_ev, NULL));

    /* Geometry change while blocked in wait drops stale pending frame and invokes wake callback. */
    test_wake_state ws = {0};
    atomic_init(&ws.calls, UINT64_C(0));
    atomic_init(&ws.last_gen, UINT64_C(0));
    ush_host_set_wake_callback(h, on_test_wake, &ws);
    pthread_mutex_lock(&gate.mu);
    next_call = gate.calls + 1U;
    pthread_mutex_unlock(&gate.mu);
    assert(ush_host_submit_frame(h, &f1) == USH_OK);
    wait_until_present_wait_call(&gate, next_call, false);
    assert(ush_host_note_geometry_change(h, 128, 80, 128, 80));
    assert(atomic_load_explicit(&ws.calls, memory_order_acquire) == 1U);
    release_present_wait(&gate, 1);
    assert(ush_host_wait_idle(h) == USH_OK);
    ush_host_stats_get(h, &st);
    assert(st.presented_frames == 3U && st.stale_frame_drops == 1U);

    /* Closing host while blocked in bounded wait shuts down cleanly without drawing or hanging. */
    pthread_mutex_lock(&gate.mu);
    gate.block = true;
    gate.use_timeout = true;
    gate.start_timeout = false;
    next_call = gate.calls + 1U;
    pthread_mutex_unlock(&gate.mu);
    ush_host_set_present_wait_hook(h, on_test_present_wait, &gate, UINT64_C(15000000));
    assert(ush_host_submit_frame(h, &f1) == USH_OK);
    wait_until_present_wait_call(&gate, next_call, true);
    ush_host_close(h);
    test_wait_gate_deinit(&gate);
}

int main(void) {
    const char *pin_icd = getenv("USH_PIN_VK_ICD");
    if (pin_icd != NULL && pin_icd[0] != '\0') {
        void *icd = dlopen(pin_icd, RTLD_NOW | RTLD_LOCAL | RTLD_NODELETE);
        if (icd != NULL) {
            (void)dlclose(icd);
        }
    }

    test_desktop_prepare();
    test_file_drop();
    test_snap_font_px();
    test_text_scale_and_isotropic_viewport();

    ush_font_set fonts = {0};
    assert(ush_fonts_discover(NULL, &fonts) == USH_OK);
    assert(fonts.count > 0U);

    test_backend_capture_optics_and_images(&fonts);
    test_render_thread_and_occlusion(&fonts);
    test_render_thread_present_wait_pacing(&fonts);
    test_governor_default_off_and_precedence(&fonts);
    test_visibility_gen_and_geometry_sync(&fonts);
    test_worker_wake_retirement_and_reentry(&fonts);
    test_windowed_hidden_focus_guard();
    test_studio_window_offscreen_cpu(&fonts);
    test_studio_window_shared_vulkan_and_dummy_sdl(&fonts);
    test_event_coalescing_and_see_through();

    ush_font_set_deinit(&fonts);
    printf("OK: test_host passed\n");
    return 0;
}
