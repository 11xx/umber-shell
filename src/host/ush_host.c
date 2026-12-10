#define _POSIX_C_SOURCE 200809L

#include "ush_host_internal.h"

#include <errno.h>
#include <limits.h>
#include <math.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <SDL3/SDL_vulkan.h>
#include <png.h>
#include <umber_vulkan.h>

uint64_t ush_host_now_ns(void) {
    struct timespec ts = {0};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * UINT64_C(1000000000) + (uint64_t)ts.tv_nsec;
}

umber_text_optics ush_host_resolve_text_optics(umber_text_optics optics) {
    if (!(optics.gamma > 0.0f) || !isfinite(optics.gamma)) {
        return umber_text_optics_default();
    }
    return optics;
}

bool ush_host_window_is_hidden(SDL_Window *window) {
    if (window == NULL) {
        return false;
    }
    SDL_WindowFlags mask = SDL_WINDOW_OCCLUDED | SDL_WINDOW_HIDDEN | SDL_WINDOW_MINIMIZED;
    return (SDL_GetWindowFlags(window) & mask) != 0;
}

float ush_snap_text_scale(float raw_density, float max_logical_extent, float previous_scale) {
    return umber_snap_text_scale(raw_density, max_logical_extent, previous_scale);
}

static void update_text_scale_and_viewport(ush_host *h, float fallback_density, bool reset_previous,
                                           bool has_measured_axis) {
    bool valid_axis = has_measured_axis && h->logical_w > 0 && h->logical_h > 0 && h->pixel_w > 0 && h->pixel_h > 0;
    if (!valid_axis) {
        if (reset_previous) {
            h->text_scale_reset_pending = true;
        }
        float ts = (h->text_scale > 0.0f && isfinite(h->text_scale))
                       ? h->text_scale
                       : ((fallback_density > 0.0f && isfinite(fallback_density)) ? fallback_density : 1.0f);
        h->text_scale = ts;
        h->viewport_w = h->pixel_w > 0 ? (float)h->pixel_w / ts : 0.0f;
        h->viewport_h = h->pixel_h > 0 ? (float)h->pixel_h / ts : 0.0f;
        return;
    }
    float max_logical = 0.0f;
    float raw_density = 1.0f;
    if (h->logical_w >= h->logical_h) {
        max_logical = (float)h->logical_w;
        raw_density = (float)h->pixel_w / (float)h->logical_w;
    } else {
        max_logical = (float)h->logical_h;
        raw_density = (float)h->pixel_h / (float)h->logical_h;
    }
    bool do_reset = reset_previous || h->text_scale_reset_pending;
    h->text_scale_reset_pending = false;
    float prev_scale = do_reset ? 0.0f : h->text_scale;
    float ts = umber_snap_text_scale(raw_density, max_logical, prev_scale);
    if (!(ts > 0.0f) || !isfinite(ts)) {
        ts = 1.0f;
    }
    h->text_scale = ts;
    h->viewport_w = (float)h->pixel_w / ts;
    h->viewport_h = (float)h->pixel_h / ts;
}

static void refresh_window_metrics_opts(ush_host *h, bool reset_text_scale) {
    if (h->window == NULL) {
        if (h->logical_w <= 0) {
            h->logical_w = USH_HOST_DEFAULT_WIDTH;
        }
        if (h->logical_h <= 0) {
            h->logical_h = USH_HOST_DEFAULT_HEIGHT;
        }
        if (h->pixel_w <= 0) {
            h->pixel_w = h->logical_w;
        }
        if (h->pixel_h <= 0) {
            h->pixel_h = h->logical_h;
        }
        h->scale_x = (float)h->pixel_w / (float)h->logical_w;
        h->scale_y = (float)h->pixel_h / (float)h->logical_h;
        update_text_scale_and_viewport(h, 1.0f, reset_text_scale, true);
        return;
    }

    int lw = 0;
    int lh = 0;
    int pw = 0;
    int ph = 0;
    bool have_logical = SDL_GetWindowSize(h->window, &lw, &lh) && lw > 0 && lh > 0;
    if (have_logical) {
        h->logical_w = lw;
        h->logical_h = lh;
    }
    bool have_pixel = SDL_GetWindowSizeInPixels(h->window, &pw, &ph) && pw > 0 && ph > 0;
    if (have_pixel) {
        h->pixel_w = pw;
        h->pixel_h = ph;
    } else if (have_logical) {
        h->pixel_w = h->logical_w;
        h->pixel_h = h->logical_h;
    }

    float density = SDL_GetWindowPixelDensity(h->window);
    if (!(density > 0.0f) || !isfinite(density)) {
        density = 1.0f;
    }
    if (have_logical && have_pixel) {
        h->scale_x = (float)h->pixel_w / (float)h->logical_w;
        h->scale_y = (float)h->pixel_h / (float)h->logical_h;
    } else {
        h->scale_x = density;
        h->scale_y = density;
    }
    update_text_scale_and_viewport(h, density, reset_text_scale, have_logical && have_pixel);
}

static void refresh_window_metrics(ush_host *h) {
    refresh_window_metrics_opts(h, false);
}

bool ush_host_ensure_cpu_buf(ush_host *h, int w, int h_px) {
    if (w <= 0 || h_px <= 0) {
        return false;
    }
    size_t sw = (size_t)w;
    size_t sh = (size_t)h_px;
    if (sw > SIZE_MAX / 4U / sh) {
        return false;
    }
    size_t need = sw * sh * 4U;
    if (need <= h->cpu_rgba_cap && h->cpu_rgba != NULL) {
        return true;
    }
    uint8_t *grown = realloc(h->cpu_rgba, need);
    if (grown == NULL) {
        return false;
    }
    h->cpu_rgba = grown;
    h->cpu_rgba_cap = need;
    return true;
}

static VkSurfaceKHR make_sdl_surface(void *context, VkInstance instance) {
    SDL_Window *window = context;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    if (!SDL_Vulkan_CreateSurface(window, instance, NULL, &surface)) {
        return VK_NULL_HANDLE;
    }
    return surface;
}

static void close_vulkan_objects(ush_host *h) {
    if (h->vk_core != NULL) {
        for (int i = 0; i < USH_HOST_FRAMES_IN_FLIGHT; i++) {
            umber_forget_record(h->vk_core, &h->records[i]);
            h->record_pending[i] = false;
        }
    }
    if (h->vk_target != NULL) {
        umber_target_close(h->vk_target);
        h->vk_target = NULL;
    }
    if (h->vk_core != NULL) {
        umber_close(h->vk_core);
        h->vk_core = NULL;
    }
    if (h->vk_backend != NULL) {
        umber_backend_close(h->vk_backend);
        h->vk_backend = NULL;
    }
    h->vulkan_active = false;
    h->wsi_direct = false;
}

bool ush_host_can_use_sdl_wsi(void) {
    const char *driver = SDL_GetCurrentVideoDriver();
    if (driver == NULL || driver[0] == '\0') {
        return false;
    }
    return strcmp(driver, "offscreen") != 0 && strcmp(driver, "dummy") != 0;
}

static SDL_Window *create_host_window(const ush_host_config *cfg, bool vulkan_flag) {
    const char *title = (cfg->title != NULL && cfg->title[0] != '\0') ? cfg->title : "umber-shell";
    SDL_WindowFlags flags = SDL_WINDOW_HIGH_PIXEL_DENSITY;
    if (vulkan_flag) {
        flags |= SDL_WINDOW_VULKAN;
    }
    if (cfg->resizable) {
        flags |= SDL_WINDOW_RESIZABLE;
    }
    return SDL_CreateWindow(title, cfg->width, cfg->height, flags);
}

static bool open_vulkan_wsi_window(ush_host *h, const ush_host_config *cfg, umber_vulkan_options *opts) {
    if (!SDL_Vulkan_LoadLibrary(NULL)) {
        return false;
    }
    h->sdl_vulkan_loaded = true;
    h->window = create_host_window(cfg, true);
    if (h->window == NULL) {
        SDL_Vulkan_UnloadLibrary();
        h->sdl_vulkan_loaded = false;
        return false;
    }
    Uint32 ext_count = 0U;
    const char *const *exts = SDL_Vulkan_GetInstanceExtensions(&ext_count);
    PFN_vkGetInstanceProcAddr loader = NULL;
    SDL_FunctionPointer fp = SDL_Vulkan_GetVkGetInstanceProcAddr();
    memcpy(&loader, &fp, sizeof loader);
    if (exts == NULL || ext_count == 0U || loader == NULL) {
        SDL_DestroyWindow(h->window);
        h->window = NULL;
        SDL_Vulkan_UnloadLibrary();
        h->sdl_vulkan_loaded = false;
        return false;
    }
    refresh_window_metrics(h);
    opts->instance_extensions = exts;
    opts->instance_extension_count = ext_count;
    opts->get_instance_proc_addr = loader;
    return true;
}

static bool open_vulkan_target(ush_host *h, const ush_host_config *cfg, bool try_wsi) {
    char why[256] = "";
    if (try_wsi && h->window != NULL) {
        VkSurfaceKHR surf = make_sdl_surface(h->window, umber_vulkan_instance(h->vk_backend));
        if (surf != VK_NULL_HANDLE) {
            refresh_window_metrics(h);
            umber_window_options wo = {
                .width = h->pixel_w,
                .height = h->pixel_h,
                .transparent = false,
                .vsync = (cfg->present_mode == USH_PRESENT_FIFO),
                .format = VK_FORMAT_UNDEFINED,
                .make_surface = make_sdl_surface,
                .surface_context = h->window,
                .acquire_timeout_ns = 0U,
            };
            h->vk_target = umber_window_target(h->vk_backend, surf, &wo, why, sizeof why);
            if (h->vk_target != NULL) {
                h->wsi_direct = true;
                return true;
            }
        }
        SDL_DestroyWindow(h->window);
        h->window = NULL;
    }
    h->vk_target = umber_offscreen_target(h->vk_backend, h->pixel_w, h->pixel_h, why, sizeof why);
    if (h->vk_target == NULL) {
        return false;
    }
    if (!cfg->offscreen && h->window == NULL) {
        h->window = create_host_window(cfg, false);
        if (h->window != NULL) {
            refresh_window_metrics(h);
            (void)umber_target_resize(h->vk_target, h->pixel_w, h->pixel_h);
        }
    }
    return true;
}

static bool open_vulkan_backend(ush_host *h, const ush_host_config *cfg, int face_count) {
    char why[256] = "";
    umber_vulkan_options opts = {
        .frames_in_flight = USH_HOST_FRAMES_IN_FLIGHT,
        .cpu_retry = true,
    };
    bool try_wsi = !cfg->offscreen && ush_host_can_use_sdl_wsi();
    if (try_wsi) {
        try_wsi = open_vulkan_wsi_window(h, cfg, &opts);
    }
    if (!try_wsi && !umber_vulkan_load(why, sizeof why)) {
        return false;
    }
    h->vk_backend = umber_vulkan_open(&opts, why, sizeof why);
    if (h->vk_backend == NULL) {
        return false;
    }
    h->vk_core = umber_open(h->vk_backend, cfg->faces, face_count, why, sizeof why);
    if (h->vk_core == NULL || !open_vulkan_target(h, cfg, try_wsi)) {
        close_vulkan_objects(h);
        return false;
    }
    umber_set_text_optics(h->vk_core, h->text_optics);
    umber_glass_mode(h->vk_core, h->active_glass_mode);
    h->vulkan_active = true;
    return true;
}

static bool open_cpu_backend(ush_host *h, const ush_host_config *cfg, int face_count) {
    char why[256] = "";
    if (!cfg->offscreen && h->window == NULL) {
        h->window = create_host_window(cfg, false);
        if (h->window == NULL) {
            return false;
        }
        refresh_window_metrics(h);
    }
    if (!ush_host_ensure_cpu_buf(h, h->pixel_w, h->pixel_h)) {
        return false;
    }
    h->cpu = umber_cpu_open(cfg->faces, face_count, why, sizeof why);
    if (h->cpu == NULL) {
        return false;
    }
    umber_cpu_set_text_optics(h->cpu, h->text_optics);
    return true;
}

ush_host_config ush_host_config_default(void) {
    return (ush_host_config){
        .title = "umber-shell",
        .width = USH_HOST_DEFAULT_WIDTH,
        .height = USH_HOST_DEFAULT_HEIGHT,
        .backend = USH_BACKEND_AUTO,
        .present_mode = USH_PRESENT_FIFO,
        .offscreen = false,
        .resizable = true,
        .use_render_thread = false,
        .enable_governor = false,
        .frame_budget_ns = USH_HOST_DEFAULT_BUDGET_NS,
        .faces = NULL,
        .face_count = 0U,
        .text_optics = umber_text_optics_default(),
    };
}

static ush_status init_host_governor_and_cores(ush_host *h, const ush_host_config *cfg, int face_count) {
    umber_gate_governor_config gcfg = umber_gate_governor_default_config();
    gcfg.budget_ns = h->frame_budget_ns;
    gcfg.demote_ns = 0U;
    gcfg.promote_ns = 0U;
    umber_gate_governor_init(&h->governor, &gcfg);
    h->active_glass_mode = UMBER_GLASS_FULL;

    char why[256] = "";
    h->measure_core = umber_open(NULL, cfg->faces, face_count, why, sizeof why);
    if (h->measure_core == NULL) {
        return USH_ERR_UNAVAILABLE;
    }
    umber_set_text_optics(h->measure_core, h->text_optics);

    bool ok = false;
    if (cfg->backend == USH_BACKEND_VULKAN) {
        ok = open_vulkan_backend(h, cfg, face_count);
    } else if (cfg->backend == USH_BACKEND_CPU) {
        ok = open_cpu_backend(h, cfg, face_count);
    } else {
        ok = open_vulkan_backend(h, cfg, face_count);
        if (!ok) {
            if (h->window != NULL) {
                SDL_DestroyWindow(h->window);
                h->window = NULL;
            }
            if (h->sdl_vulkan_loaded) {
                SDL_Vulkan_UnloadLibrary();
                h->sdl_vulkan_loaded = false;
            }
            ok = open_cpu_backend(h, cfg, face_count);
        }
    }
    return ok ? USH_OK : USH_ERR_UNAVAILABLE;
}

ush_status ush_host_open(const ush_host_config *cfg, ush_host **out) {
    if (cfg == NULL || out == NULL || cfg->width <= 0 || cfg->height <= 0) {
        return USH_ERR_INVALID_ARG;
    }
    if (cfg->face_count > (size_t)UMBER_MAX_FACES || (cfg->face_count > 0U && cfg->faces == NULL)) {
        return USH_ERR_INVALID_ARG;
    }

    ush_host *h = calloc(1U, sizeof *h);
    if (h == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    h->requested_backend = cfg->backend;
    h->present_mode = cfg->present_mode;
    h->offscreen = cfg->offscreen;
    h->resizable = cfg->resizable;
    h->use_render_thread = cfg->use_render_thread;
    h->enable_governor = cfg->enable_governor;
    h->policy_enable_governor = cfg->enable_governor;
    h->manual_glass_override = false;
    h->manual_glass_mode = UMBER_GLASS_FULL;
    h->policy_manual_override = false;
    h->policy_manual_mode = UMBER_GLASS_FULL;
    h->frame_budget_ns = cfg->frame_budget_ns > 0U ? cfg->frame_budget_ns : USH_HOST_DEFAULT_BUDGET_NS;
    h->logical_w = cfg->width;
    h->logical_h = cfg->height;
    h->pixel_w = cfg->width;
    h->pixel_h = cfg->height;
    h->scale_x = 1.0f;
    h->scale_y = 1.0f;
    atomic_init(&h->geometry_gen, UINT64_C(1));
    h->present_gen = UINT64_C(1);
    h->text_optics = ush_host_resolve_text_optics(cfg->text_optics);

    if (!cfg->offscreen) {
        if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
            ush_host_close(h);
            return USH_ERR_UNAVAILABLE;
        }
        h->sdl_video_inited = true;
    }

    ush_status status = init_host_governor_and_cores(h, cfg, (int)cfg->face_count);
    if (status != USH_OK) {
        ush_host_close(h);
        return status;
    }

    refresh_window_metrics(h);
    h->draw_pixel_w = h->pixel_w;
    h->draw_pixel_h = h->pixel_h;
    h->drawable = !ush_host_window_is_hidden(h->window);
    h->stats.active_glass_mode = (int)h->active_glass_mode;
    h->stats.vulkan_active = h->vulkan_active;
    h->stats.wsi_direct = h->wsi_direct;
    h->stats.geometry_gen = UINT64_C(1);
    h->stats.present_gen = UINT64_C(1);

    if (h->use_render_thread) {
        status = ush_rt_open(h, &h->rt);
        if (status != USH_OK) {
            ush_host_close(h);
            return status;
        }
    }
    *out = h;
    return USH_OK;
}

void ush_host_close(ush_host *h) {
    if (h == NULL) {
        return;
    }
    if (h->rt != NULL && ush_rt_is_worker_thread(h->rt)) {
        return;
    }
    if (h->rt != NULL) {
        ush_rt_close(h->rt);
        h->rt = NULL;
    }
    ush_host_finish_pending_records(h);
    close_vulkan_objects(h);
    if (h->measure_core != NULL) {
        umber_close(h->measure_core);
        h->measure_core = NULL;
    }
    if (h->cpu != NULL) {
        umber_cpu_close(h->cpu);
        h->cpu = NULL;
    }
    free(h->cpu_rgba);
    h->cpu_rgba = NULL;
    if (h->window != NULL) {
        SDL_DestroyWindow(h->window);
        h->window = NULL;
    }
    if (h->sdl_vulkan_loaded) {
        SDL_Vulkan_UnloadLibrary();
        h->sdl_vulkan_loaded = false;
    }
    if (h->sdl_video_inited) {
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
        h->sdl_video_inited = false;
    }
    free(h);
}

void ush_host_size(const ush_host *h, int *out_logical_w, int *out_logical_h, int *out_pixel_w, int *out_pixel_h) {
    int lw = h != NULL ? h->logical_w : 0;
    int lh = h != NULL ? h->logical_h : 0;
    int pw = h != NULL ? h->pixel_w : 0;
    int ph = h != NULL ? h->pixel_h : 0;
    if (out_logical_w != NULL) {
        *out_logical_w = lw;
    }
    if (out_logical_h != NULL) {
        *out_logical_h = lh;
    }
    if (out_pixel_w != NULL) {
        *out_pixel_w = pw;
    }
    if (out_pixel_h != NULL) {
        *out_pixel_h = ph;
    }
}

void ush_host_scale(const ush_host *h, float *out_scale_x, float *out_scale_y) {
    float sx = (h != NULL && h->scale_x > 0.0f) ? h->scale_x : 1.0f;
    float sy = (h != NULL && h->scale_y > 0.0f) ? h->scale_y : 1.0f;
    if (out_scale_x != NULL) {
        *out_scale_x = sx;
    }
    if (out_scale_y != NULL) {
        *out_scale_y = sy;
    }
}

uint64_t ush_host_geometry_gen(const ush_host *h) {
    if (h == NULL) {
        return 0U;
    }
    return atomic_load_explicit(&h->geometry_gen, memory_order_acquire);
}

ush_geometry_snapshot ush_host_geometry(const ush_host *h) {
    if (h == NULL) {
        return (ush_geometry_snapshot){0};
    }
    float ts = (h->text_scale > 0.0f && isfinite(h->text_scale)) ? h->text_scale : 1.0f;
    return (ush_geometry_snapshot){
        .logical_w = h->logical_w,
        .logical_h = h->logical_h,
        .pixel_w = h->pixel_w,
        .pixel_h = h->pixel_h,
        .scale_x = h->scale_x > 0.0f ? h->scale_x : 1.0f,
        .scale_y = h->scale_y > 0.0f ? h->scale_y : 1.0f,
        .geometry_gen = atomic_load_explicit(&h->geometry_gen, memory_order_acquire),
        .text_scale = ts,
        .viewport_w = h->viewport_w > 0.0f ? h->viewport_w : (h->pixel_w > 0 ? (float)h->pixel_w / ts : 0.0f),
        .viewport_h = h->viewport_h > 0.0f ? h->viewport_h : (h->pixel_h > 0 ? (float)h->pixel_h / ts : 0.0f),
    };
}

static bool publish_geometry_if_changed(ush_host *h, const ush_geometry_snapshot *prev, bool force_bump) {
    bool changed = force_bump || h->logical_w != prev->logical_w || h->logical_h != prev->logical_h ||
                   h->pixel_w != prev->pixel_w || h->pixel_h != prev->pixel_h || h->scale_x != prev->scale_x ||
                   h->scale_y != prev->scale_y || h->text_scale != prev->text_scale ||
                   h->viewport_w != prev->viewport_w || h->viewport_h != prev->viewport_h;
    if (!changed) {
        return false;
    }
    uint64_t next_gen = atomic_fetch_add_explicit(&h->geometry_gen, UINT64_C(1), memory_order_acq_rel) + UINT64_C(1);
    h->stats.geometry_gen = next_gen;
    if (h->rt != NULL) {
        ush_rt_on_geometry_change(h->rt, next_gen);
    }
    return true;
}

bool ush_host_note_geometry_change(ush_host *h, int logical_w, int logical_h, int pixel_w, int pixel_h) {
    if (h == NULL) {
        return false;
    }
    ush_geometry_snapshot prev = ush_host_geometry(h);
    if (logical_w > 0 && logical_h > 0 && pixel_w > 0 && pixel_h > 0) {
        h->logical_w = logical_w;
        h->logical_h = logical_h;
        h->pixel_w = pixel_w;
        h->pixel_h = pixel_h;
        h->scale_x = (float)pixel_w / (float)logical_w;
        h->scale_y = (float)pixel_h / (float)logical_h;
        update_text_scale_and_viewport(h, h->scale_x, false, true);
    } else if (logical_w == 0 && logical_h == 0 && pixel_w == 0 && pixel_h == 0 && h->window != NULL) {
        refresh_window_metrics(h);
    } else {
        return false;
    }
    return publish_geometry_if_changed(h, &prev, false);
}

void ush_host_set_wake_callback(ush_host *h, ush_host_wake_fn fn, void *user_data) {
    if (h == NULL) {
        return;
    }
    h->wake_fn = fn;
    h->wake_user_data = user_data;
    if (h->rt != NULL) {
        ush_rt_set_wake_callback(h->rt, fn, user_data);
    }
}

void ush_host_set_present_wait_hook(ush_host *h, ush_present_wait_fn fn, void *user_data, uint64_t timeout_ns) {
    if (h == NULL) {
        return;
    }
    h->present_wait_fn = fn;
    h->present_wait_user_data = user_data;
    h->present_wait_timeout_ns = timeout_ns;
    if (h->rt != NULL) {
        ush_rt_set_present_wait_hook(h->rt, fn, user_data, timeout_ns);
    }
}

double ush_host_refresh_hz(const ush_host *h) {
    double hz = 60.0;
    if (h != NULL && h->window != NULL) {
        SDL_DisplayID disp = SDL_GetDisplayForWindow(h->window);
        if (disp != 0U) {
            const SDL_DisplayMode *mode = SDL_GetCurrentDisplayMode(disp);
            if (mode != NULL && isfinite((double)mode->refresh_rate) && mode->refresh_rate > 0.0f) {
                hz = (double)mode->refresh_rate;
            }
        }
    }
    if (hz < 60.0) {
        hz = 60.0;
    }
    if (hz > 360.0) {
        hz = 360.0;
    }
    return hz;
}

bool ush_host_apply_resize_exec(ush_host *h, int pixel_w, int pixel_h) {
    if (pixel_w <= 0 || pixel_h <= 0) {
        return false;
    }
    if (h->vk_target != NULL && !umber_target_resize(h->vk_target, pixel_w, pixel_h)) {
        return false;
    }
    if (h->cpu != NULL && !ush_host_ensure_cpu_buf(h, pixel_w, pixel_h)) {
        return false;
    }
    h->draw_pixel_w = pixel_w;
    h->draw_pixel_h = pixel_h;
    return true;
}

ush_status ush_host_resize(ush_host *h, int width, int height) {
    if (h == NULL || width <= 0 || height <= 0) {
        return USH_ERR_INVALID_ARG;
    }
    ush_geometry_snapshot prev = ush_host_geometry(h);
    h->logical_w = width;
    h->logical_h = height;
    if (h->window != NULL) {
        (void)SDL_SetWindowSize(h->window, width, height);
        refresh_window_metrics(h);
    } else {
        h->pixel_w = width;
        h->pixel_h = height;
        h->scale_x = 1.0f;
        h->scale_y = 1.0f;
        update_text_scale_and_viewport(h, 1.0f, false, true);
    }
    (void)publish_geometry_if_changed(h, &prev, false);
    return USH_OK;
}

static void set_host_drawable(ush_host *h, bool next_drawable) {
    if (h->drawable == next_drawable) {
        return;
    }
    h->drawable = next_drawable;
    h->present_gen++;
    if (!next_drawable) {
        h->sync_last_busy = false;
    }
    if (h->rt != NULL) {
        ush_rt_set_drawable(h->rt, next_drawable);
    }
}

bool ush_host_observe_window_event(ush_host *h, const SDL_Event *ev, bool *out_needs_redraw) {
    if (out_needs_redraw != NULL) {
        *out_needs_redraw = false;
    }
    if (h == NULL || ev == NULL) {
        return false;
    }
    if (h->window != NULL && ev->window.windowID != 0U && ev->window.windowID != SDL_GetWindowID(h->window)) {
        return false;
    }

    switch (ev->type) {
    case SDL_EVENT_WINDOW_OCCLUDED:
    case SDL_EVENT_WINDOW_HIDDEN:
    case SDL_EVENT_WINDOW_MINIMIZED:
        set_host_drawable(h, false);
        return true;

    case SDL_EVENT_WINDOW_SHOWN:
    case SDL_EVENT_WINDOW_RESTORED:
    case SDL_EVENT_WINDOW_EXPOSED:
    case SDL_EVENT_WINDOW_FOCUS_GAINED:
    case SDL_EVENT_WINDOW_RESIZED:
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
    case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED: {
        ush_geometry_snapshot prev = ush_host_geometry(h);
        bool scale_event = ev->type == SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED;
        if (h->window != NULL) {
            refresh_window_metrics_opts(h, scale_event);
        } else if ((ev->type == SDL_EVENT_WINDOW_RESIZED || ev->type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) &&
                   ev->window.data1 > 0 && ev->window.data2 > 0) {
            if (ev->type == SDL_EVENT_WINDOW_RESIZED) {
                h->logical_w = ev->window.data1;
                h->logical_h = ev->window.data2;
                h->pixel_w = ev->window.data1;
                h->pixel_h = ev->window.data2;
            } else {
                h->pixel_w = ev->window.data1;
                h->pixel_h = ev->window.data2;
            }
            refresh_window_metrics_opts(h, false);
        } else if (scale_event) {
            refresh_window_metrics_opts(h, true);
        }

        (void)publish_geometry_if_changed(h, &prev, scale_event);

        bool hidden = ush_host_window_is_hidden(h->window);
        set_host_drawable(h, !hidden);
        if (h->drawable && out_needs_redraw != NULL) {
            *out_needs_redraw = true;
        }
        return true;
    }

    default:
        return false;
    }
}

bool ush_host_is_drawable(const ush_host *h) {
    return h != NULL && h->drawable;
}

bool ush_host_has_pending_retry(const ush_host *h) {
    if (h == NULL) {
        return false;
    }
    if (h->rt != NULL) {
        return ush_rt_has_pending_retry(h->rt);
    }
    return h->sync_last_busy;
}

static bool glass_mode_is_valid(umber_glass mode) {
    return mode == UMBER_GLASS_FULL || mode == UMBER_GLASS_REDUCED || mode == UMBER_GLASS_FALLBACK;
}

static void reset_host_governor(ush_host *h) {
    umber_gate_governor_config gcfg = umber_gate_governor_default_config();
    gcfg.budget_ns = h->frame_budget_ns;
    gcfg.demote_ns = 0U;
    gcfg.promote_ns = 0U;
    umber_gate_governor_init(&h->governor, &gcfg);
}

void ush_host_apply_glass_policy_exec(ush_host *h, bool enable_governor, bool manual_override, umber_glass manual_mode,
                                      bool force_reset) {
    bool prev_enable = h->enable_governor;
    bool prev_manual = h->manual_glass_override;
    umber_glass prev_manual_mode = h->manual_glass_mode;
    umber_glass next_manual_mode =
        manual_override ? (glass_mode_is_valid(manual_mode) ? manual_mode : UMBER_GLASS_FULL) : UMBER_GLASS_FULL;
    if (force_reset || prev_enable != enable_governor || prev_manual != manual_override ||
        (manual_override && prev_manual_mode != next_manual_mode)) {
        h->policy_epoch++;
    }
    h->enable_governor = enable_governor;
    h->manual_glass_override = manual_override;
    if (manual_override) {
        h->manual_glass_mode = next_manual_mode;
        h->active_glass_mode = h->manual_glass_mode;
    } else if (force_reset || prev_manual || !enable_governor || !prev_enable) {
        reset_host_governor(h);
        h->active_glass_mode = UMBER_GLASS_FULL;
    }
    if (h->vk_core != NULL) {
        umber_glass_mode(h->vk_core, h->active_glass_mode);
    }
    h->stats.active_glass_mode = (int)h->active_glass_mode;
}

static void observe_gpu_governor(ush_host *h, uint64_t gpu_ns, uint32_t lens_count) {
    if (!h->enable_governor || h->manual_glass_override || gpu_ns == 0U || h->vk_core == NULL) {
        return;
    }
    umber_glass next = umber_gate_governor_observe(&h->governor, gpu_ns, lens_count);
    if (next != h->active_glass_mode) {
        h->active_glass_mode = next;
        umber_glass_mode(h->vk_core, next);
    }
    h->stats.active_glass_mode = (int)h->active_glass_mode;
}

void ush_host_finish_pending_records(ush_host *h) {
    if (h == NULL || h->vk_core == NULL) {
        return;
    }
    for (int i = 0; i < USH_HOST_FRAMES_IN_FLIGHT; i++) {
        if (h->record_pending[i]) {
            if (umber_finish(h->vk_core, &h->records[i]) && h->record_policy_epoch[i] == h->policy_epoch) {
                observe_gpu_governor(h, h->records[i].gpu_ns, h->record_lenses[i]);
            }
            h->record_pending[i] = false;
        }
    }
}

void ush_host_blit_rgba_to_window(SDL_Window *window, const uint8_t *rgba, int w, int h_px) {
    if (window == NULL || rgba == NULL || w <= 0 || h_px <= 0) {
        return;
    }
    SDL_Surface *surf = SDL_GetWindowSurface(window);
    if (surf == NULL) {
        return;
    }
    int cw = w < surf->w ? w : surf->w;
    int ch = h_px < surf->h ? h_px : surf->h;
    if (cw <= 0 || ch <= 0) {
        return;
    }
    if (SDL_ConvertPixels(cw, ch, SDL_PIXELFORMAT_RGBA32, rgba, w * 4, surf->format, surf->pixels, surf->pitch)) {
        (void)SDL_UpdateWindowSurface(window);
    }
}

static uint64_t record_cpu_ns(const umber_record *rec) {
    uint64_t total = 0U;
    for (int i = 0; i < UMBER_SPAN_WAIT; i++) {
        total += rec->cpu_ns[i];
    }
    return total;
}

typedef struct draw_stale_ctx {
    const _Atomic uint64_t *geometry_gen;
    uint64_t expected;
} draw_stale_ctx;

static bool draw_geometry_is_stale(void *ctx) {
    const draw_stale_ctx *st = ctx;
    return atomic_load_explicit(st->geometry_gen, memory_order_acquire) != st->expected;
}

static void draw_vulkan_exec(ush_host *h, const umber_frame *frame, uint64_t expected_geometry_gen, uint64_t t0,
                             ush_draw_outcome *out) {
    int idx = h->record_next;
    uint64_t prev_gpu_ns = 0U;
    if (h->wsi_direct && h->record_pending[idx]) {
        if (umber_finish(h->vk_core, &h->records[idx])) {
            prev_gpu_ns = h->records[idx].gpu_ns;
            if (h->record_policy_epoch[idx] == h->policy_epoch) {
                observe_gpu_governor(h, prev_gpu_ns, h->record_lenses[idx]);
            }
        }
        h->record_pending[idx] = false;
    }

    if (expected_geometry_gen != UINT64_C(0)) {
        uint64_t cur_gen = atomic_load_explicit(&h->geometry_gen, memory_order_acquire);
        if (cur_gen != expected_geometry_gen) {
            out->stale_dropped = true;
            out->stale_latest_gen = cur_gen;
            out->glass_mode = (int)h->active_glass_mode;
            out->wall_ns = ush_host_now_ns() - t0;
            return;
        }
    }

    umber_record *rec = &h->records[idx];
    memset(rec, 0, sizeof *rec);
    draw_stale_ctx stale_ctx = {
        .geometry_gen = &h->geometry_gen,
        .expected = expected_geometry_gen,
    };
    if (expected_geometry_gen != UINT64_C(0)) {
        umber_target_set_stale_check(h->vk_target, draw_geometry_is_stale, &stale_ctx);
    }
    int draw_ok = umber_draw(h->vk_core, h->vk_target, frame, rec);
    if (expected_geometry_gen != UINT64_C(0)) {
        umber_target_set_stale_check(h->vk_target, NULL, NULL);
    }
    if (!draw_ok) {
        out->wall_ns = ush_host_now_ns() - t0;
        return;
    }
    if ((rec->flags & UMBER_RECORD_STALE) != 0U) {
        umber_forget_record(h->vk_core, rec);
        out->stale_dropped = true;
        out->stale_latest_gen = atomic_load_explicit(&h->geometry_gen, memory_order_acquire);
        out->glass_mode = (int)h->active_glass_mode;
        out->wall_ns = ush_host_now_ns() - t0;
        return;
    }

    out->cpu_ns = record_cpu_ns(rec);
    if (h->wsi_direct) {
        bool presented = umber_vulkan_window_presented(h->vk_target) != 0;
        bool busy = !presented && umber_vulkan_window_busy(h->vk_target) != 0;
        if (busy) {
            umber_forget_record(h->vk_core, rec);
            out->ok = true;
            out->busy = true;
            out->wall_ns = ush_host_now_ns() - t0;
            out->glass_mode = (int)h->active_glass_mode;
            return;
        }
        if (presented) {
            h->record_pending[idx] = true;
            h->record_lenses[idx] = rec->lenses;
            h->record_policy_epoch[idx] = h->policy_epoch;
            h->record_next = (idx + 1) % USH_HOST_FRAMES_IN_FLIGHT;
        }
        out->presented = presented;
        out->gpu_ns = prev_gpu_ns;
    } else {
        if (!umber_finish(h->vk_core, rec)) {
            out->wall_ns = ush_host_now_ns() - t0;
            return;
        }
        out->presented = true;
        out->gpu_ns = rec->gpu_ns;
        observe_gpu_governor(h, out->gpu_ns, rec->lenses);
    }

    out->ok = true;
    out->wall_ns = ush_host_now_ns() - t0;
    out->budget_overrun = out->gpu_ns > 0U && out->gpu_ns > h->frame_budget_ns;
    out->glass_mode = (int)h->active_glass_mode;
}

void ush_host_draw_frame_exec(ush_host *h, const umber_frame *frame, uint64_t expected_geometry_gen,
                              ush_draw_outcome *out) {
    *out = (ush_draw_outcome){
        .glass_mode = (int)h->active_glass_mode,
    };
    uint64_t t0 = ush_host_now_ns();
    if (h->vulkan_active && h->vk_core != NULL && h->vk_target != NULL) {
        draw_vulkan_exec(h, frame, expected_geometry_gen, t0, out);
        return;
    }
    if (expected_geometry_gen != UINT64_C(0)) {
        uint64_t cur_gen = atomic_load_explicit(&h->geometry_gen, memory_order_acquire);
        if (cur_gen != expected_geometry_gen) {
            out->stale_dropped = true;
            out->stale_latest_gen = cur_gen;
            out->wall_ns = ush_host_now_ns() - t0;
            return;
        }
    }
    if (h->cpu != NULL && ush_host_ensure_cpu_buf(h, h->draw_pixel_w, h->draw_pixel_h)) {
        bool ok = umber_cpu_draw(h->cpu, frame, h->cpu_rgba, h->draw_pixel_w, h->draw_pixel_h);
        uint64_t wall = ush_host_now_ns() - t0;
        if (ok && h->window != NULL && !h->use_render_thread) {
            ush_host_blit_rgba_to_window(h->window, h->cpu_rgba, h->draw_pixel_w, h->draw_pixel_h);
        }
        out->ok = ok;
        out->presented = ok;
        out->cpu_ns = wall;
        out->wall_ns = wall;
        out->budget_overrun = wall > h->frame_budget_ns;
        out->glass_mode = (int)h->active_glass_mode;
    }
}

void ush_host_record_stats_outcome(ush_host_stats *stats, const ush_draw_outcome *out) {
    stats->active_glass_mode = out->glass_mode;
    stats->last_wall_ns = out->wall_ns;
    stats->last_presented = out->presented;
    stats->last_busy = out->busy;
    if (out->busy) {
        stats->busy_skips++;
        return;
    }
    stats->last_cpu_ns = out->cpu_ns;
    if (out->gpu_ns > 0U) {
        stats->last_gpu_ns = out->gpu_ns;
    }
    if (out->presented) {
        stats->presented_frames++;
    }
    if (out->budget_overrun) {
        stats->budget_overruns++;
    }
}

ush_status ush_host_submit_frame_for_geometry(ush_host *h, const umber_frame *frame,
                                              const ush_geometry_snapshot *geom) {
    if (h == NULL || frame == NULL || geom == NULL || geom->pixel_w <= 0 || geom->pixel_h <= 0 ||
        geom->geometry_gen == 0U) {
        return USH_ERR_INVALID_ARG;
    }
    if (!h->drawable) {
        return USH_OK;
    }
    uint64_t latest_gen = ush_host_geometry_gen(h);
    if (geom->geometry_gen != latest_gen) {
        if (h->rt != NULL) {
            ush_rt_note_stale_drop(h->rt, latest_gen);
        } else {
            h->stats.stale_frame_drops++;
            if (h->wake_fn != NULL) {
                h->wake_fn(h->wake_user_data, latest_gen);
            }
        }
        return USH_OK;
    }
    if (h->rt != NULL) {
        return ush_rt_submit_frame(h->rt, frame, geom->pixel_w, geom->pixel_h, geom->geometry_gen);
    }

    if (h->draw_pixel_w != geom->pixel_w || h->draw_pixel_h != geom->pixel_h) {
        if (!ush_host_apply_resize_exec(h, geom->pixel_w, geom->pixel_h)) {
            return USH_ERR_UNAVAILABLE;
        }
    }
    h->stats.submitted_frames++;
    ush_draw_outcome out = {0};
    ush_host_draw_frame_exec(h, frame, geom->geometry_gen, &out);
    if (out.stale_dropped) {
        h->stats.stale_frame_drops++;
        if (h->wake_fn != NULL) {
            h->wake_fn(h->wake_user_data, out.stale_latest_gen);
        }
        return USH_OK;
    }
    ush_host_record_stats_outcome(&h->stats, &out);
    h->sync_last_busy = out.busy;
    return out.ok ? USH_OK : USH_ERR_UNAVAILABLE;
}

ush_status ush_host_submit_frame(ush_host *h, const umber_frame *frame) {
    if (h == NULL || frame == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    ush_geometry_snapshot geom = ush_host_geometry(h);
    return ush_host_submit_frame_for_geometry(h, frame, &geom);
}

ush_status ush_host_wait_idle(ush_host *h) {
    if (h == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    if (h->rt != NULL) {
        return ush_rt_wait_idle(h->rt);
    }
    ush_host_finish_pending_records(h);
    return USH_OK;
}

bool ush_host_set_image_exec(ush_host *h, uint32_t slot, int w, int h_px, const uint8_t *rgba) {
    if (h->vulkan_active && h->vk_core != NULL) {
        return umber_image(h->vk_core, slot, w, h_px, rgba) != 0;
    }
    if (h->cpu != NULL) {
        return umber_cpu_set_image(h->cpu, slot, w, h_px, rgba);
    }
    return false;
}

void ush_host_drop_image_exec(ush_host *h, uint32_t slot) {
    if (h->vulkan_active && h->vk_core != NULL) {
        umber_image_drop(h->vk_core, slot);
    }
    if (h->cpu != NULL) {
        umber_cpu_drop_image(h->cpu, slot);
    }
}

void ush_host_apply_optics_exec(ush_host *h, umber_text_optics optics) {
    h->text_optics = optics;
    if (h->vk_core != NULL) {
        umber_set_text_optics(h->vk_core, optics);
    }
    if (h->cpu != NULL) {
        umber_cpu_set_text_optics(h->cpu, optics);
    }
}

ush_status ush_host_set_image(ush_host *h, uint32_t slot, int w, int h_px, const uint8_t *rgba) {
    if (h == NULL || rgba == NULL || slot < 1U || slot > (uint32_t)UMBER_MAX_IMAGES || w <= 0 || h_px <= 0) {
        return USH_ERR_INVALID_ARG;
    }
    if ((size_t)w > SIZE_MAX / 4U / (size_t)h_px) {
        return USH_ERR_OVERFLOW;
    }
    if (h->rt != NULL) {
        return ush_rt_set_image(h->rt, slot, w, h_px, rgba);
    }
    return ush_host_set_image_exec(h, slot, w, h_px, rgba) ? USH_OK : USH_ERR_UNAVAILABLE;
}

void ush_host_drop_image(ush_host *h, uint32_t slot) {
    if (h == NULL || slot < 1U || slot > (uint32_t)UMBER_MAX_IMAGES) {
        return;
    }
    if (h->rt != NULL) {
        ush_rt_drop_image(h->rt, slot);
        return;
    }
    ush_host_drop_image_exec(h, slot);
}

void ush_host_set_text_optics(ush_host *h, umber_text_optics optics) {
    if (h == NULL) {
        return;
    }
    umber_text_optics resolved = ush_host_resolve_text_optics(optics);
    if (h->measure_core != NULL) {
        umber_set_text_optics(h->measure_core, resolved);
    }
    if (h->rt != NULL) {
        ush_rt_set_text_optics(h->rt, resolved);
        return;
    }
    ush_host_apply_optics_exec(h, resolved);
}

static void dispatch_glass_policy(ush_host *h, bool force_reset) {
    if (h->rt != NULL) {
        ush_rt_set_glass_policy(h->rt, h->policy_enable_governor, h->policy_manual_override, h->policy_manual_mode,
                                force_reset);
        return;
    }
    ush_host_apply_glass_policy_exec(h, h->policy_enable_governor, h->policy_manual_override, h->policy_manual_mode,
                                     force_reset);
}

void ush_host_set_governor_enabled(ush_host *h, bool enabled) {
    if (h == NULL) {
        return;
    }
    bool changed = h->policy_enable_governor != enabled;
    h->policy_enable_governor = enabled;
    dispatch_glass_policy(h, changed);
}

bool ush_host_governor_enabled(const ush_host *h) {
    return h != NULL && h->policy_enable_governor;
}

void ush_host_set_glass_mode(ush_host *h, umber_glass mode) {
    if (h == NULL || !glass_mode_is_valid(mode)) {
        return;
    }
    bool changed = !h->policy_manual_override || h->policy_manual_mode != mode;
    h->policy_manual_override = true;
    h->policy_manual_mode = mode;
    dispatch_glass_policy(h, changed);
}

void ush_host_clear_glass_override(ush_host *h) {
    if (h == NULL) {
        return;
    }
    bool changed = h->policy_manual_override;
    h->policy_manual_override = false;
    h->policy_manual_mode = UMBER_GLASS_FULL;
    dispatch_glass_policy(h, changed);
}

static void swizzle_bgra_to_rgba(uint8_t *buf, int w, int h_px) {
    size_t count = (size_t)w * (size_t)h_px;
    for (size_t i = 0U; i < count; i++) {
        uint8_t *p = buf + i * 4U;
        uint8_t tmp = p[0];
        p[0] = p[2];
        p[2] = tmp;
    }
}

static void unpremultiply_rgba(uint8_t *rgba, int w, int h_px) {
    size_t count = (size_t)w * (size_t)h_px;
    for (size_t i = 0U; i < count; i++) {
        uint8_t *p = rgba + i * 4U;
        uint8_t a = p[3];
        if (a > 0U && a < 255U) {
            uint32_t r = ((uint32_t)p[0] * 255U + (uint32_t)a / 2U) / (uint32_t)a;
            uint32_t g = ((uint32_t)p[1] * 255U + (uint32_t)a / 2U) / (uint32_t)a;
            uint32_t b = ((uint32_t)p[2] * 255U + (uint32_t)a / 2U) / (uint32_t)a;
            p[0] = (uint8_t)(r > 255U ? 255U : r);
            p[1] = (uint8_t)(g > 255U ? 255U : g);
            p[2] = (uint8_t)(b > 255U ? 255U : b);
        }
    }
}

static ush_status capture_vulkan_rgba(ush_host *h, const umber_frame *frame, uint8_t **out_rgba, int *out_w,
                                      int *out_h) {
    ush_host_finish_pending_records(h);
    int cap_fmt = 0;
    if (h->wsi_direct) {
        cap_fmt = umber_vulkan_capture_presented(h->vk_target);
        if (cap_fmt == 0) {
            umber_target_capture(h->vk_target);
        }
    } else {
        umber_target_capture(h->vk_target);
    }

    umber_record *rec = &h->records[0];
    memset(rec, 0, sizeof *rec);
    if (!umber_draw(h->vk_core, h->vk_target, frame, rec) || !umber_finish(h->vk_core, rec)) {
        umber_forget_record(h->vk_core, rec);
        return USH_ERR_UNAVAILABLE;
    }

    int cw = 0;
    int ch = 0;
    if (h->wsi_direct) {
        if (!umber_target_captured(h->vk_target, &cw, &ch)) {
            return USH_ERR_UNAVAILABLE;
        }
    } else {
        umber_target_size(h->vk_target, &cw, &ch);
    }
    if (cw <= 0 || ch <= 0 || (size_t)cw > SIZE_MAX / 4U / (size_t)ch) {
        return USH_ERR_OVERFLOW;
    }

    size_t bytes = (size_t)cw * (size_t)ch * 4U;
    uint8_t *rgba = malloc(bytes);
    if (rgba == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    if (!umber_target_read(h->vk_target, rgba, bytes)) {
        free(rgba);
        return USH_ERR_UNAVAILABLE;
    }
    if (cap_fmt == (int)VK_FORMAT_B8G8R8A8_UNORM || cap_fmt == (int)VK_FORMAT_B8G8R8A8_SRGB) {
        swizzle_bgra_to_rgba(rgba, cw, ch);
    }
    unpremultiply_rgba(rgba, cw, ch);

    *out_rgba = rgba;
    *out_w = cw;
    *out_h = ch;
    return USH_OK;
}

ush_status ush_host_capture_rgba(ush_host *h, const umber_frame *frame, uint8_t **out_rgba, int *out_w, int *out_h) {
    if (h == NULL || frame == NULL || out_rgba == NULL || out_w == NULL || out_h == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    if (h->rt != NULL) {
        ush_status wait_st = ush_rt_wait_idle(h->rt);
        if (wait_st != USH_OK) {
            return wait_st;
        }
    }
    if (h->draw_pixel_w != h->pixel_w || h->draw_pixel_h != h->pixel_h) {
        if (!ush_host_apply_resize_exec(h, h->pixel_w, h->pixel_h)) {
            return USH_ERR_UNAVAILABLE;
        }
    }

    if (h->vulkan_active && h->vk_core != NULL && h->vk_target != NULL) {
        return capture_vulkan_rgba(h, frame, out_rgba, out_w, out_h);
    }
    if (h->cpu != NULL) {
        int cw = h->pixel_w;
        int ch = h->pixel_h;
        if (cw <= 0 || ch <= 0 || (size_t)cw > SIZE_MAX / 4U / (size_t)ch) {
            return USH_ERR_OVERFLOW;
        }
        uint8_t *rgba = malloc((size_t)cw * (size_t)ch * 4U);
        if (rgba == NULL) {
            return USH_ERR_NO_MEMORY;
        }
        if (!umber_cpu_draw(h->cpu, frame, rgba, cw, ch)) {
            free(rgba);
            return USH_ERR_UNAVAILABLE;
        }
        *out_rgba = rgba;
        *out_w = cw;
        *out_h = ch;
        return USH_OK;
    }
    return USH_ERR_UNAVAILABLE;
}

static ush_status write_png_stream(FILE *fp, const uint8_t *rgba, int w, int h_px) {
    png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    if (png == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    png_infop info = png_create_info_struct(png);
    if (info == NULL) {
        png_destroy_write_struct(&png, NULL);
        return USH_ERR_NO_MEMORY;
    }
    if (setjmp(png_jmpbuf(png)) != 0) {
        png_destroy_write_struct(&png, &info);
        return USH_ERR_IO;
    }

    png_init_io(png, fp);
    png_set_IHDR(png, info, (png_uint_32)w, (png_uint_32)h_px, 8, PNG_COLOR_TYPE_RGBA, PNG_INTERLACE_NONE,
                 PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
    png_write_info(png, info);

    size_t row_bytes = (size_t)w * 4U;
    for (int y = 0; y < h_px; y++) {
        png_write_row(png, rgba + (size_t)y * row_bytes);
    }
    png_write_end(png, NULL);
    png_destroy_write_struct(&png, &info);
    return USH_OK;
}

ush_status ush_host_save_png(ush_host *h, const uint8_t *rgba, int w, int h_px, const char *path) {
    (void)h;
    if (rgba == NULL || w <= 0 || h_px <= 0 || path == NULL || path[0] == '\0') {
        return USH_ERR_INVALID_ARG;
    }
    if ((size_t)w > SIZE_MAX / 4U / (size_t)h_px) {
        return USH_ERR_OVERFLOW;
    }
    FILE *fp = fopen(path, "wb");
    if (fp == NULL) {
        return USH_ERR_IO;
    }
    ush_status status = write_png_stream(fp, rgba, w, h_px);
    if (fclose(fp) != 0 && status == USH_OK) {
        return USH_ERR_IO;
    }
    return status;
}

umber *ush_host_measure_core(ush_host *h) {
    return h != NULL ? h->measure_core : NULL;
}

umber_backend *ush_host_vk_backend(ush_host *h) {
    return h != NULL ? h->vk_backend : NULL;
}

umber *ush_host_vk_core(ush_host *h) {
    return h != NULL ? h->vk_core : NULL;
}

umber_cpu *ush_host_cpu(ush_host *h) {
    return h != NULL ? h->cpu : NULL;
}

SDL_Window *ush_host_window(ush_host *h) {
    return h != NULL ? h->window : NULL;
}

void ush_host_stats_get(const ush_host *h, ush_host_stats *out) {
    if (out == NULL) {
        return;
    }
    if (h == NULL) {
        *out = (ush_host_stats){0};
        return;
    }
    if (h->rt != NULL) {
        ush_rt_stats_get(h->rt, out);
        return;
    }
    *out = h->stats;
    out->geometry_gen = ush_host_geometry_gen(h);
    out->present_gen = h->present_gen;
}
