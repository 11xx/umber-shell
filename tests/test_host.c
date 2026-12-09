#define _GNU_SOURCE

#include <umber-shell/host.h>
#include <umber-shell/media.h>
#include <umber-shell/plat.h>

#include <assert.h>
#include <dlfcn.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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
        w.wheel.x = 0.5f;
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
    assert(fabsf(ev.wheel.x - 1.5f) < 1e-4f && fabsf(ev.wheel.y + 3.75f) < 1e-4f);
    assert(ev.wheel.integer_x == 3 && ev.wheel.integer_y == -6);
    assert(fabsf(ev.wheel.mouse_x - 102.0f) < 1e-4f && fabsf(ev.wheel.mouse_y - 202.0f) < 1e-4f);

    assert(ush_event_poll_coalesced(&q, &ev));
    assert(ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN && ev.button.button == SDL_BUTTON_LEFT);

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

int main(void) {
    const char *pin_icd = getenv("USH_PIN_VK_ICD");
    if (pin_icd != NULL && pin_icd[0] != '\0') {
        void *icd = dlopen(pin_icd, RTLD_NOW | RTLD_LOCAL | RTLD_NODELETE);
        if (icd != NULL) {
            (void)dlclose(icd);
        }
    }

    test_snap_font_px();

    ush_font_set fonts = {0};
    assert(ush_fonts_discover(NULL, &fonts) == USH_OK);
    assert(fonts.count > 0U);

    test_backend_capture_optics_and_images(&fonts);
    test_render_thread_and_occlusion(&fonts);
    test_windowed_hidden_focus_guard();
    test_event_coalescing_and_see_through();

    ush_font_set_deinit(&fonts);
    printf("OK: test_host passed\n");
    return 0;
}
