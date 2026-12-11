#include "ush_host_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL_vulkan.h>
#include <umber_vulkan.h>

enum {
    USH_STUDIO_DEFAULT_WIDTH = 440,
    USH_STUDIO_DEFAULT_HEIGHT = 860,
};

#define USH_STUDIO_COLD_SYNC_NS UINT64_C(2000000000)
#define USH_STUDIO_OPEN_SYNC_NS UINT64_C(150000000)
#define USH_STUDIO_PRESENT_SYNC_NS UINT64_C(50000000)
#define USH_STUDIO_CLOSE_SYNC_NS UINT64_C(150000000)

struct ush_studio_window {
    bool offscreen;
    bool vsync;
    bool sdl_video_inited;
    bool sdl_vulkan_loaded;
    SDL_Window *window;
    SDL_WindowID window_id;

    ush_window_metrics metrics;
    bool text_scale_reset_pending;
    bool drawable;
    bool focused;
    bool retry_needed;
    bool test_skip_next_frame;
    bool resize_pending;
    int pending_resize_w;
    int pending_resize_h;

    ush_host *host;
    umber_backend *vk_backend;
    umber *vk_core;
    umber_target *vk_target;
    ush_rt_ext_vk_handle *ext_vk_close_prep;
    bool owns_vk_core;
    bool vulkan_active;
    bool wsi_direct;

    umber_cpu *cpu;
    bool owns_cpu;
    uint8_t *cpu_rgba;
    size_t cpu_rgba_cap;

    umber_record record;
    uint64_t presented_frames;
};

static bool sync_host_idle_bounded(ush_studio_window *win, uint64_t timeout_ns) {
    if (win->host == NULL || win->host->rt == NULL) {
        return true;
    }
    uint64_t bound = timeout_ns;
    if (bound < USH_STUDIO_COLD_SYNC_NS) {
        ush_host_stats st = {0};
        ush_host_stats_get(win->host, &st);
        if (st.vulkan_active && st.presented_frames == 0U && st.submitted_frames > 0U && st.present_wait_calls == 0U) {
            bound = USH_STUDIO_COLD_SYNC_NS;
        }
    }
    return ush_host_wait_idle_timeout(win->host, bound) == USH_OK;
}

static bool ensure_studio_cpu_buf(ush_studio_window *win, int w, int h_px) {
    if (w <= 0 || h_px <= 0) {
        return false;
    }
    size_t sw = (size_t)w;
    size_t sh = (size_t)h_px;
    if (sw > SIZE_MAX / 4U / sh) {
        return false;
    }
    size_t need = sw * sh * 4U;
    if (need <= win->cpu_rgba_cap && win->cpu_rgba != NULL) {
        return true;
    }
    uint8_t *grown = realloc(win->cpu_rgba, need);
    if (grown == NULL) {
        return false;
    }
    win->cpu_rgba = grown;
    win->cpu_rgba_cap = need;
    return true;
}

static void update_studio_text_scale_and_viewport(ush_studio_window *win, float fallback_density, bool reset_previous,
                                                  bool has_measured_axis) {
    ush_window_metrics *m = &win->metrics;
    bool valid_axis = has_measured_axis && m->logical_w > 0 && m->logical_h > 0 && m->pixel_w > 0 && m->pixel_h > 0;
    if (!valid_axis) {
        if (reset_previous) {
            win->text_scale_reset_pending = true;
        }
        float ts = (m->text_scale > 0.0f && isfinite(m->text_scale))
                       ? m->text_scale
                       : ((fallback_density > 0.0f && isfinite(fallback_density)) ? fallback_density : 1.0f);
        m->text_scale = ts;
        m->viewport_w = m->pixel_w > 0 ? (float)m->pixel_w / ts : 0.0f;
        m->viewport_h = m->pixel_h > 0 ? (float)m->pixel_h / ts : 0.0f;
        return;
    }
    float max_logical = 0.0f;
    float raw_density = 1.0f;
    if (m->logical_w >= m->logical_h) {
        max_logical = (float)m->logical_w;
        raw_density = (float)m->pixel_w / (float)m->logical_w;
    } else {
        max_logical = (float)m->logical_h;
        raw_density = (float)m->pixel_h / (float)m->logical_h;
    }
    bool do_reset = reset_previous || win->text_scale_reset_pending;
    win->text_scale_reset_pending = false;
    float prev_scale = do_reset ? 0.0f : m->text_scale;
    float ts = umber_snap_text_scale(raw_density, max_logical, prev_scale);
    if (!(ts > 0.0f) || !isfinite(ts)) {
        ts = 1.0f;
    }
    m->text_scale = ts;
    m->viewport_w = (float)m->pixel_w / ts;
    m->viewport_h = (float)m->pixel_h / ts;
}

static void compute_offscreen_scales(ush_studio_window *win, bool reset_previous) {
    ush_window_metrics *m = &win->metrics;
    bool valid_axis = m->logical_w > 0 && m->logical_h > 0 && m->pixel_w > 0 && m->pixel_h > 0;
    if (valid_axis) {
        m->scale_x = (float)m->pixel_w / (float)m->logical_w;
        m->scale_y = (float)m->pixel_h / (float)m->logical_h;
        m->density = 0.5f * (m->scale_x + m->scale_y);
    } else {
        float d = (m->density > 0.0f && isfinite(m->density)) ? m->density : 1.0f;
        m->scale_x = d;
        m->scale_y = d;
        m->density = d;
    }
    update_studio_text_scale_and_viewport(win, m->density, reset_previous, valid_axis);
}

static void refresh_studio_metrics_opts(ush_studio_window *win, bool reset_previous) {
    if (win->window == NULL) {
        compute_offscreen_scales(win, reset_previous);
        return;
    }
    int lw = 0;
    int lh = 0;
    int pw = 0;
    int ph = 0;
    bool have_logical = SDL_GetWindowSize(win->window, &lw, &lh) && lw > 0 && lh > 0;
    bool have_pixel = SDL_GetWindowSizeInPixels(win->window, &pw, &ph) && pw > 0 && ph > 0;
    if (!have_logical || !have_pixel) {
        if (reset_previous) {
            win->text_scale_reset_pending = true;
        }
        return;
    }
    win->metrics.logical_w = lw;
    win->metrics.logical_h = lh;
    win->metrics.pixel_w = pw;
    win->metrics.pixel_h = ph;
    float density = SDL_GetWindowPixelDensity(win->window);
    if (!(density > 0.0f) || !isfinite(density)) {
        density = (float)pw / (float)lw;
    }
    win->metrics.density = density;
    win->metrics.scale_x = (float)pw / (float)lw;
    win->metrics.scale_y = (float)ph / (float)lh;
    update_studio_text_scale_and_viewport(win, density, reset_previous, true);
}

static void refresh_studio_metrics(ush_studio_window *win) {
    refresh_studio_metrics_opts(win, false);
}

static void apply_studio_resize(ush_studio_window *win, int pixel_w, int pixel_h) {
    if (pixel_w <= 0 || pixel_h <= 0) {
        return;
    }
    if (win->vk_target != NULL) {
        if (!sync_host_idle_bounded(win, USH_STUDIO_PRESENT_SYNC_NS)) {
            win->resize_pending = true;
            win->pending_resize_w = pixel_w;
            win->pending_resize_h = pixel_h;
            return;
        }
        if (umber_target_resize(win->vk_target, pixel_w, pixel_h)) {
            win->resize_pending = false;
        } else {
            win->resize_pending = true;
            win->pending_resize_w = pixel_w;
            win->pending_resize_h = pixel_h;
        }
    }
    if (win->cpu != NULL) {
        (void)ensure_studio_cpu_buf(win, pixel_w, pixel_h);
    }
}

static VkSurfaceKHR make_studio_sdl_surface(void *context, VkInstance instance) {
    SDL_Window *window = context;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    if (!SDL_Vulkan_CreateSurface(window, instance, NULL, &surface)) {
        return VK_NULL_HANDLE;
    }
    return surface;
}

static SDL_Window *create_studio_sdl_window(const ush_studio_window_config *cfg, bool vulkan_flag) {
    const char *title = (cfg->title != NULL && cfg->title[0] != '\0') ? cfg->title : "Umber Studio";
    SDL_WindowFlags flags = SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_RESIZABLE;
    if (vulkan_flag) {
        flags |= SDL_WINDOW_VULKAN;
    }
    return SDL_CreateWindow(title, cfg->width, cfg->height, flags);
}

static void drop_partial_vulkan(ush_studio_window *win) {
    if (win->ext_vk_close_prep != NULL) {
        ush_rt_free_prepared_external_vk_close(win->ext_vk_close_prep);
        win->ext_vk_close_prep = NULL;
    }
    if (win->vk_target != NULL) {
        umber_target_close(win->vk_target);
        win->vk_target = NULL;
    }
    if (win->owns_vk_core && win->vk_core != NULL) {
        umber_close(win->vk_core);
    }
    win->vk_core = NULL;
    win->vk_backend = NULL;
    win->owns_vk_core = false;
    win->vulkan_active = false;
    win->wsi_direct = false;
    if (win->window != NULL) {
        SDL_DestroyWindow(win->window);
        win->window = NULL;
    }
    if (win->sdl_vulkan_loaded) {
        SDL_Vulkan_UnloadLibrary();
        win->sdl_vulkan_loaded = false;
    }
}

static bool acquire_vk_core(ush_studio_window *win, umber_backend *vk_backend, umber *shared_core,
                            const ush_studio_window_config *cfg) {
    if (shared_core != NULL) {
        win->vk_core = shared_core;
        win->owns_vk_core = false;
        return true;
    }
    char why[256] = "";
    win->vk_core = umber_open(vk_backend, cfg->faces, (int)cfg->face_count, why, sizeof why);
    if (win->vk_core == NULL) {
        return false;
    }
    win->owns_vk_core = true;
    umber_set_text_optics(win->vk_core, ush_host_resolve_text_optics(cfg->text_optics));
    return true;
}

static bool open_studio_vulkan(ush_studio_window *win, const ush_studio_window_config *cfg, umber_backend *vk_backend,
                               umber *shared_core) {
    if (vk_backend == NULL) {
        return false;
    }
    if (!sync_host_idle_bounded(win, USH_STUDIO_OPEN_SYNC_NS)) {
        return false;
    }
    char why[256] = "";

    if (cfg->offscreen) {
        if (!acquire_vk_core(win, vk_backend, shared_core, cfg)) {
            return false;
        }
        win->vk_target =
            umber_offscreen_target(vk_backend, win->metrics.pixel_w, win->metrics.pixel_h, why, sizeof why);
        if (win->vk_target == NULL) {
            drop_partial_vulkan(win);
            return false;
        }
        if (win->host != NULL && win->host->rt != NULL) {
            win->ext_vk_close_prep = ush_rt_prepare_external_vk_close();
            if (win->ext_vk_close_prep == NULL) {
                drop_partial_vulkan(win);
                return false;
            }
        }
        win->vk_backend = vk_backend;
        win->vulkan_active = true;
        win->wsi_direct = false;
        return true;
    }

    if (!ush_host_can_use_sdl_wsi() || !SDL_Vulkan_LoadLibrary(NULL)) {
        return false;
    }
    win->sdl_vulkan_loaded = true;
    win->window = create_studio_sdl_window(cfg, true);
    if (win->window == NULL) {
        drop_partial_vulkan(win);
        return false;
    }
    if (!acquire_vk_core(win, vk_backend, shared_core, cfg)) {
        drop_partial_vulkan(win);
        return false;
    }
    VkInstance inst = umber_vulkan_instance(vk_backend);
    VkSurfaceKHR surf = inst != VK_NULL_HANDLE ? make_studio_sdl_surface(win->window, inst) : VK_NULL_HANDLE;
    if (surf == VK_NULL_HANDLE) {
        drop_partial_vulkan(win);
        return false;
    }
    refresh_studio_metrics(win);
    bool use_vsync = cfg->vsync;
    if (use_vsync) {
        umber *qcore = win->vk_core != NULL ? win->vk_core : (win->host != NULL ? win->host->vk_core : NULL);
        umber_backend_info binfo = {0};
        if (qcore != NULL && umber_query_backend_info(qcore, &binfo)) {
            use_vsync = ush_host_resolve_wsi_present_mode(USH_PRESENT_FIFO, SDL_GetCurrentVideoDriver(),
                                                          umber_vulkan_describe(vk_backend),
                                                          binfo.cache_id) == USH_PRESENT_FIFO;
        }
    }
    win->vsync = use_vsync;
    umber_window_options wo = {
        .width = win->metrics.pixel_w,
        .height = win->metrics.pixel_h,
        .transparent = false,
        .vsync = use_vsync,
        .format = VK_FORMAT_UNDEFINED,
        .make_surface = make_studio_sdl_surface,
        .surface_context = win->window,
        .acquire_timeout_ns = 0U,
    };
    win->vk_target = umber_window_target(vk_backend, surf, &wo, why, sizeof why);
    if (win->vk_target == NULL) {
        drop_partial_vulkan(win);
        return false;
    }
    if (win->host != NULL && win->host->rt != NULL) {
        win->ext_vk_close_prep = ush_rt_prepare_external_vk_close();
        if (win->ext_vk_close_prep == NULL) {
            drop_partial_vulkan(win);
            return false;
        }
    }
    win->vk_backend = vk_backend;
    win->vulkan_active = true;
    win->wsi_direct = true;
    return true;
}

static bool open_studio_cpu(ush_studio_window *win, const ush_studio_window_config *cfg, umber_cpu *shared_cpu) {
    if (!cfg->offscreen && win->window == NULL) {
        win->window = create_studio_sdl_window(cfg, false);
        if (win->window == NULL) {
            return false;
        }
    }
    refresh_studio_metrics(win);
    if (win->metrics.pixel_w > 0 && win->metrics.pixel_h > 0 &&
        !ensure_studio_cpu_buf(win, win->metrics.pixel_w, win->metrics.pixel_h)) {
        return false;
    }
    if (shared_cpu != NULL) {
        win->cpu = shared_cpu;
        win->owns_cpu = false;
        return true;
    }
    char why[256] = "";
    win->cpu = umber_cpu_open(cfg->faces, (int)cfg->face_count, why, sizeof why);
    if (win->cpu == NULL) {
        return false;
    }
    win->owns_cpu = true;
    umber_cpu_set_text_optics(win->cpu, ush_host_resolve_text_optics(cfg->text_optics));
    return true;
}

ush_studio_window_config ush_studio_window_config_default(void) {
    return (ush_studio_window_config){
        .title = "Umber Studio",
        .width = USH_STUDIO_DEFAULT_WIDTH,
        .height = USH_STUDIO_DEFAULT_HEIGHT,
        .host = NULL,
        .vk_backend = NULL,
        .vk_core = NULL,
        .cpu = NULL,
        .faces = NULL,
        .face_count = 0U,
        .text_optics = umber_text_optics_default(),
        .vsync = false,
        .offscreen = false,
    };
}

ush_status ush_studio_window_open(const ush_studio_window_config *cfg, ush_studio_window **out_win) {
    ush_host_drain_pending_sdl_teardowns();
    if (cfg == NULL || out_win == NULL || cfg->width <= 0 || cfg->height <= 0) {
        return USH_ERR_INVALID_ARG;
    }
    if (cfg->face_count > (size_t)UMBER_MAX_FACES || (cfg->face_count > 0U && cfg->faces == NULL)) {
        return USH_ERR_INVALID_ARG;
    }
    if (cfg->vk_backend == NULL && cfg->vk_core != NULL) {
        return USH_ERR_INVALID_ARG;
    }

    ush_studio_window *win = calloc(1U, sizeof *win);
    if (win == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    win->offscreen = cfg->offscreen;
    win->vsync = cfg->vsync;
    win->host = cfg->host;
    win->metrics.logical_w = cfg->width;
    win->metrics.logical_h = cfg->height;
    win->metrics.pixel_w = cfg->width;
    win->metrics.pixel_h = cfg->height;
    win->metrics.scale_x = 1.0f;
    win->metrics.scale_y = 1.0f;
    win->metrics.density = 1.0f;

    if (!cfg->offscreen) {
        if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
            ush_studio_window_close(win);
            return USH_ERR_UNAVAILABLE;
        }
        win->sdl_video_inited = true;
    }

    umber_backend *vk_backend = cfg->vk_backend;
    umber *vk_core = cfg->vk_core;
    umber_cpu *shared_cpu = cfg->cpu;
    if (cfg->host != NULL) {
        if (vk_backend == NULL && vk_core == NULL && cfg->host->vulkan_active) {
            vk_backend = cfg->host->vk_backend;
            vk_core = cfg->host->vk_core;
        }
        /* Do not borrow host->cpu when a render worker owns it; open an independent CPU core. */
        if (shared_cpu == NULL && cfg->host->cpu != NULL && cfg->host->rt == NULL) {
            shared_cpu = cfg->host->cpu;
        }
    }

    bool ok = open_studio_vulkan(win, cfg, vk_backend, vk_core);
    if (!ok) {
        ok = open_studio_cpu(win, cfg, shared_cpu);
    }
    if (!ok) {
        ush_studio_window_close(win);
        return USH_ERR_UNAVAILABLE;
    }

    refresh_studio_metrics(win);
    win->window_id = win->window != NULL ? SDL_GetWindowID(win->window) : 0U;
    win->drawable = !ush_host_window_is_hidden(win->window);
    *out_win = win;
    return USH_OK;
}

void ush_studio_window_close(ush_studio_window *win) {
    ush_host_drain_pending_sdl_teardowns();
    if (win == NULL) {
        return;
    }
    bool closed_on_worker = false;
    bool sdl_handed_off = false;
    bool has_vk_owned = win->vk_target != NULL || (win->owns_vk_core && win->vk_core != NULL);
    if (has_vk_owned && win->host != NULL && win->host->rt != NULL) {
        if (win->window != NULL) {
            SDL_HideWindow(win->window);
        }
        uint64_t close_ns = USH_STUDIO_CLOSE_SYNC_NS;
        if (win->host->close_timeout_ns > 0U && win->host->close_timeout_ns < close_ns) {
            close_ns = win->host->close_timeout_ns;
        }
        if (win->ext_vk_close_prep == NULL) {
            win->ext_vk_close_prep = ush_rt_prepare_external_vk_close();
        }
        if (ush_rt_close_external_vk_bounded(
                win->host->rt, win->ext_vk_close_prep, win->vk_target, win->owns_vk_core ? win->vk_core : NULL,
                win->window, win->sdl_vulkan_loaded, win->sdl_video_inited, close_ns, &sdl_handed_off)) {
            closed_on_worker = true;
            win->ext_vk_close_prep = NULL;
            win->vk_target = NULL;
            win->vk_core = NULL;
            win->owns_vk_core = false;
            if (sdl_handed_off) {
                win->window = NULL;
                win->sdl_vulkan_loaded = false;
                win->sdl_video_inited = false;
            }
        }
    }
    if (win->ext_vk_close_prep != NULL) {
        ush_rt_free_prepared_external_vk_close(win->ext_vk_close_prep);
        win->ext_vk_close_prep = NULL;
    }
    if (!closed_on_worker) {
        if (win->vk_core != NULL) {
            umber_forget_record(win->vk_core, &win->record);
        }
        if (win->vk_target != NULL) {
            umber_target_close(win->vk_target);
            win->vk_target = NULL;
        }
        if (win->owns_vk_core && win->vk_core != NULL) {
            umber_close(win->vk_core);
        }
        win->vk_core = NULL;
    }
    win->vk_backend = NULL;
    if (win->owns_cpu && win->cpu != NULL) {
        umber_cpu_close(win->cpu);
    }
    win->cpu = NULL;
    free(win->cpu_rgba);
    win->cpu_rgba = NULL;
    if (win->window != NULL) {
        SDL_DestroyWindow(win->window);
        win->window = NULL;
    }
    if (win->sdl_vulkan_loaded) {
        SDL_Vulkan_UnloadLibrary();
        win->sdl_vulkan_loaded = false;
    }
    if (win->sdl_video_inited) {
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
        win->sdl_video_inited = false;
    }
    free(win);
}

SDL_WindowID ush_studio_window_id(const ush_studio_window *win) {
    return win != NULL ? win->window_id : 0U;
}

void ush_studio_window_metrics(const ush_studio_window *win, ush_window_metrics *out) {
    if (out == NULL) {
        return;
    }
    if (win == NULL) {
        *out = (ush_window_metrics){0};
        return;
    }
    *out = win->metrics;
}

bool ush_studio_window_begin_frame(ush_studio_window *win, ush_window_metrics *out_metrics) {
    ush_host_drain_pending_sdl_teardowns();
    if (win == NULL) {
        if (out_metrics != NULL) {
            *out_metrics = (ush_window_metrics){0};
        }
        return false;
    }
    if (win->window != NULL) {
        win->drawable = !ush_host_window_is_hidden(win->window);
        int prev_pw = win->metrics.pixel_w;
        int prev_ph = win->metrics.pixel_h;
        refresh_studio_metrics(win);
        if (win->metrics.pixel_w != prev_pw || win->metrics.pixel_h != prev_ph) {
            apply_studio_resize(win, win->metrics.pixel_w, win->metrics.pixel_h);
        }
    }
    if (out_metrics != NULL) {
        *out_metrics = win->metrics;
    }
    return win->drawable && win->metrics.pixel_w > 0 && win->metrics.pixel_h > 0;
}

static void apply_offscreen_geometry_event(ush_studio_window *win, const SDL_Event *ev) {
    if (ev->type == SDL_EVENT_WINDOW_RESIZED) {
        int w = ev->window.data1 > 0 ? ev->window.data1 : 0;
        int h = ev->window.data2 > 0 ? ev->window.data2 : 0;
        win->metrics.logical_w = w;
        win->metrics.logical_h = h;
        win->metrics.pixel_w = w;
        win->metrics.pixel_h = h;
    } else if (ev->type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) {
        win->metrics.pixel_w = ev->window.data1 > 0 ? ev->window.data1 : 0;
        win->metrics.pixel_h = ev->window.data2 > 0 ? ev->window.data2 : 0;
    }
    bool reset = ev->type == SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED || ev->type == SDL_EVENT_WINDOW_DISPLAY_CHANGED;
    compute_offscreen_scales(win, reset);
}

bool ush_studio_window_handle_event(ush_studio_window *win, const SDL_Event *ev, bool *out_close_requested,
                                    bool *out_needs_redraw) {
    ush_host_drain_pending_sdl_teardowns();
    if (out_close_requested != NULL) {
        *out_close_requested = false;
    }
    if (out_needs_redraw != NULL) {
        *out_needs_redraw = false;
    }
    if (win == NULL || ev == NULL) {
        return false;
    }
    if (ev->type < SDL_EVENT_WINDOW_FIRST || ev->type > SDL_EVENT_WINDOW_LAST) {
        return false;
    }
    if (ev->window.windowID != win->window_id) {
        return false;
    }

    switch (ev->type) {
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
        if (out_close_requested != NULL) {
            *out_close_requested = true;
        }
        return true;

    case SDL_EVENT_WINDOW_OCCLUDED:
    case SDL_EVENT_WINDOW_HIDDEN:
    case SDL_EVENT_WINDOW_MINIMIZED:
        win->drawable = false;
        return true;

    case SDL_EVENT_WINDOW_FOCUS_LOST:
        win->focused = false;
        return true;

    case SDL_EVENT_WINDOW_FOCUS_GAINED:
        win->focused = true;
        if (win->window != NULL) {
            int prev_pw = win->metrics.pixel_w;
            int prev_ph = win->metrics.pixel_h;
            refresh_studio_metrics(win);
            if (win->metrics.pixel_w != prev_pw || win->metrics.pixel_h != prev_ph) {
                apply_studio_resize(win, win->metrics.pixel_w, win->metrics.pixel_h);
            }
            win->drawable = !ush_host_window_is_hidden(win->window);
        }
        if (win->drawable && out_needs_redraw != NULL) {
            *out_needs_redraw = true;
        }
        return true;

    case SDL_EVENT_WINDOW_SHOWN:
    case SDL_EVENT_WINDOW_RESTORED:
    case SDL_EVENT_WINDOW_EXPOSED:
    case SDL_EVENT_WINDOW_RESIZED:
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
    case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
    case SDL_EVENT_WINDOW_DISPLAY_CHANGED: {
        int prev_pw = win->metrics.pixel_w;
        int prev_ph = win->metrics.pixel_h;
        bool reset_scale =
            ev->type == SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED || ev->type == SDL_EVENT_WINDOW_DISPLAY_CHANGED;
        if (win->window != NULL) {
            refresh_studio_metrics_opts(win, reset_scale);
        } else {
            apply_offscreen_geometry_event(win, ev);
        }
        if (win->metrics.pixel_w != prev_pw || win->metrics.pixel_h != prev_ph) {
            apply_studio_resize(win, win->metrics.pixel_w, win->metrics.pixel_h);
        }
        if (win->window != NULL) {
            win->drawable = !ush_host_window_is_hidden(win->window);
        } else if (ev->type == SDL_EVENT_WINDOW_SHOWN || ev->type == SDL_EVENT_WINDOW_RESTORED ||
                   ev->type == SDL_EVENT_WINDOW_EXPOSED) {
            win->drawable = true;
        }
        if (win->drawable && out_needs_redraw != NULL) {
            *out_needs_redraw = true;
        }
        return true;
    }

    default:
        return false;
    }
}

static ush_status present_studio_vulkan(ush_studio_window *win, const umber_frame *frame) {
    memset(&win->record, 0, sizeof win->record);
    if (!umber_draw(win->vk_core, win->vk_target, frame, &win->record)) {
        umber_forget_record(win->vk_core, &win->record);
        return USH_ERR_UNAVAILABLE;
    }
    if (win->host != NULL && win->host->rt == NULL) {
        ush_host_note_sync_vulkan_submit(win->host, win->record.frame, win->record.core_id);
    }
    bool flag_busy = (win->record.flags & UMBER_RECORD_BUSY) != 0U;
    bool flag_skip = (win->record.flags & UMBER_RECORD_SKIPPED) != 0U;
    bool flag_ood = (win->record.flags & UMBER_RECORD_OUT_OF_DATE) != 0U;
    if (win->wsi_direct) {
        bool win_pres = umber_vulkan_window_presented(win->vk_target) != 0;
        bool busy = flag_busy || (!win_pres && umber_vulkan_window_busy(win->vk_target) != 0);
        bool presented = !busy && !flag_skip && !flag_ood && win_pres;
        umber_forget_record(win->vk_core, &win->record);
        if (!presented) {
            win->retry_needed = true;
            return USH_ERR_BUSY;
        }
        win->retry_needed = false;
        win->presented_frames++;
        return USH_OK;
    }
    if (flag_busy || flag_skip || flag_ood) {
        umber_forget_record(win->vk_core, &win->record);
        win->retry_needed = true;
        return USH_ERR_BUSY;
    }
    if (!umber_finish(win->vk_core, &win->record)) {
        umber_forget_record(win->vk_core, &win->record);
        return USH_ERR_UNAVAILABLE;
    }
    umber_forget_record(win->vk_core, &win->record);
    win->retry_needed = false;
    win->presented_frames++;
    return USH_OK;
}

ush_status ush_studio_window_present(ush_studio_window *win, const umber_frame *frame) {
    if (win == NULL || frame == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    if (win->window != NULL) {
        win->drawable = !ush_host_window_is_hidden(win->window);
    }
    if (!win->drawable || ush_host_window_is_hidden(win->window)) {
        return USH_OK;
    }
    if (win->window != NULL) {
        int prev_pw = win->metrics.pixel_w;
        int prev_ph = win->metrics.pixel_h;
        refresh_studio_metrics(win);
        if (win->metrics.pixel_w != prev_pw || win->metrics.pixel_h != prev_ph) {
            apply_studio_resize(win, win->metrics.pixel_w, win->metrics.pixel_h);
        }
    }
    if (win->metrics.pixel_w <= 0 || win->metrics.pixel_h <= 0) {
        return USH_OK;
    }

    if (win->test_skip_next_frame) {
        win->test_skip_next_frame = false;
        win->retry_needed = true;
        return USH_ERR_BUSY;
    }
    if (win->vulkan_active && win->vk_core != NULL && win->vk_target != NULL) {
        if (!sync_host_idle_bounded(win, USH_STUDIO_PRESENT_SYNC_NS)) {
            return USH_ERR_TIMEOUT;
        }
        if (win->resize_pending && win->pending_resize_w > 0 && win->pending_resize_h > 0) {
            if (umber_target_resize(win->vk_target, win->pending_resize_w, win->pending_resize_h)) {
                win->resize_pending = false;
            } else {
                return USH_ERR_UNAVAILABLE;
            }
        }
        return present_studio_vulkan(win, frame);
    }
    if (win->cpu != NULL) {
        if (!win->owns_cpu && !sync_host_idle_bounded(win, USH_STUDIO_PRESENT_SYNC_NS)) {
            return USH_ERR_TIMEOUT;
        }
        if (!ensure_studio_cpu_buf(win, win->metrics.pixel_w, win->metrics.pixel_h)) {
            return USH_ERR_NO_MEMORY;
        }
        if (!umber_cpu_draw(win->cpu, frame, win->cpu_rgba, win->metrics.pixel_w, win->metrics.pixel_h)) {
            return USH_ERR_UNAVAILABLE;
        }
        if (win->window != NULL &&
            !ush_host_blit_rgba_to_window(win->window, win->cpu_rgba, win->metrics.pixel_w, win->metrics.pixel_h)) {
            return USH_ERR_UNAVAILABLE;
        }
        win->retry_needed = false;
        win->presented_frames++;
        return USH_OK;
    }
    return USH_ERR_UNAVAILABLE;
}

bool ush_studio_window_is_drawable(const ush_studio_window *win) {
    return win != NULL && win->drawable && !ush_host_window_is_hidden(win->window);
}

bool ush_studio_window_needs_retry(const ush_studio_window *win) {
    return win != NULL && win->retry_needed;
}

bool ush_studio_window_take_retry_needed(ush_studio_window *win) {
    if (win == NULL) {
        return false;
    }
    bool needed = win->retry_needed;
    win->retry_needed = false;
    return needed;
}

bool ush_studio_window_is_vulkan(const ush_studio_window *win) {
    return win != NULL && win->vulkan_active;
}

uint64_t ush_studio_window_presented_frames(const ush_studio_window *win) {
    return win != NULL ? win->presented_frames : 0U;
}

SDL_Window *ush_studio_window_sdl(ush_studio_window *win) {
    return win != NULL ? win->window : NULL;
}

void ush_studio_window_set_wsi_direct_for_test(ush_studio_window *win, bool wsi_direct) {
    if (win != NULL) {
        win->wsi_direct = wsi_direct;
    }
}

void ush_studio_window_test_skip_next_frame(ush_studio_window *win) {
    if (win != NULL) {
        win->test_skip_next_frame = true;
    }
}
