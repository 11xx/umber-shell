#define _POSIX_C_SOURCE 200809L

#include "ush_host_internal.h"

#include <errno.h>
#include <inttypes.h>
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

#define USH_HOST_MAX_TIMEOUT_ADD_NS UINT64_C(31536000000000000)

uint64_t ush_host_now_ns(void) {
    struct timespec ts = {0};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * UINT64_C(1000000000) + (uint64_t)ts.tv_nsec;
}

void ush_host_add_ns_to_timespec(struct timespec *ts, uint64_t delta_ns) {
    uint64_t capped = delta_ns > USH_HOST_MAX_TIMEOUT_ADD_NS ? USH_HOST_MAX_TIMEOUT_ADD_NS : delta_ns;
    uint64_t total_ns = (uint64_t)ts->tv_nsec + capped;
    ts->tv_sec += (time_t)(total_ns / UINT64_C(1000000000));
    ts->tv_nsec = (long)(total_ns % UINT64_C(1000000000));
}

static void copy_error_str(char *dst, size_t dst_cap, const char *src, const char *fallback) {
    if (dst == NULL || dst_cap == 0U) {
        return;
    }
    const char *msg = (src != NULL && src[0] != '\0') ? src : (fallback != NULL ? fallback : "");
    (void)snprintf(dst, dst_cap, "%s", msg);
}

umber_text_optics ush_host_resolve_text_optics(umber_text_optics optics) {
    if (!(optics.gamma > 0.0f) || !isfinite(optics.gamma)) {
        return umber_text_optics_default();
    }
    return optics;
}

static bool is_owner_thread(const ush_host *h) {
    return h != NULL && pthread_equal(pthread_self(), h->owner_thread) != 0;
}

static void clear_staged_pixels(ush_host *h) {
    if (h != NULL && h->staging.mu_ready) {
        pthread_mutex_lock(&h->staging.mu);
        h->staging.ready = false;
        pthread_mutex_unlock(&h->staging.mu);
    }
}

bool ush_host_window_is_hidden(SDL_Window *window) {
    if (window == NULL) {
        return false;
    }
    SDL_WindowFlags mask = SDL_WINDOW_OCCLUDED | SDL_WINDOW_HIDDEN | SDL_WINDOW_MINIMIZED;
    return (SDL_GetWindowFlags(window) & mask) != 0;
}

bool ush_host_format_portal_parent(SDL_Window *window, char *out, size_t cap) {
    if (out == NULL || cap == 0U) {
        return false;
    }
    out[0] = '\0';
    if (window == NULL) {
        return false;
    }
    SDL_PropertiesID props = SDL_GetWindowProperties(window);
    const char *handle = SDL_GetStringProperty(props, SDL_PROP_WINDOW_WAYLAND_XDG_TOPLEVEL_EXPORT_HANDLE_STRING, NULL);
    Sint64 xid = SDL_GetNumberProperty(props, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0);
    int len = -1;
    if (handle != NULL && handle[0] != '\0') {
        len = snprintf(out, cap, "wayland:%s", handle);
    } else if (xid > 0) {
        len = snprintf(out, cap, "x11:%" PRIx64, (uint64_t)xid);
    }
    if (len < 0 || (size_t)len >= cap) {
        out[0] = '\0';
        return false;
    }
    return true;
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

/* Reads SDL window metrics transactionally; rejects partial/zero reads without mutating state. */
static bool refresh_window_metrics_opts(ush_host *h, bool reset_text_scale) {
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
        return true;
    }

    int lw = 0;
    int lh = 0;
    int pw = 0;
    int ph = 0;
    bool have_logical = SDL_GetWindowSize(h->window, &lw, &lh) && lw > 0 && lh > 0;
    bool have_pixel = SDL_GetWindowSizeInPixels(h->window, &pw, &ph) && pw > 0 && ph > 0;
    if (!have_logical || !have_pixel) {
        if (reset_text_scale) {
            h->text_scale_reset_pending = true;
        }
        return false;
    }

    float density = SDL_GetWindowPixelDensity(h->window);
    if (!(density > 0.0f) || !isfinite(density)) {
        density = (float)pw / (float)lw;
    }
    h->logical_w = lw;
    h->logical_h = lh;
    h->pixel_w = pw;
    h->pixel_h = ph;
    h->scale_x = (float)pw / (float)lw;
    h->scale_y = (float)ph / (float)lh;
    update_text_scale_and_viewport(h, density, reset_text_scale, true);
    return true;
}

static void refresh_window_metrics(ush_host *h) {
    (void)refresh_window_metrics_opts(h, false);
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

static void destroy_sdl_presenter(ush_host *h) {
    if (h->sdl_texture != NULL) {
        SDL_DestroyTexture(h->sdl_texture);
        h->sdl_texture = NULL;
    }
    if (h->sdl_renderer != NULL) {
        SDL_DestroyRenderer(h->sdl_renderer);
        h->sdl_renderer = NULL;
    }
    h->sdl_tex_w = 0;
    h->sdl_tex_h = 0;
    h->sdl_renderer_failed = false;
}

void ush_host_discard_pending_records(ush_host *h) {
    if (h == NULL) {
        return;
    }
    for (int i = 0; i < h->pending_count; i++) {
        int idx = (h->pending_head + i) % USH_HOST_PENDING_RECORDS;
        if (h->pending_records[idx].valid && h->vk_core != NULL) {
            umber_forget_record(h->vk_core, &h->pending_records[idx].record);
        }
        h->pending_records[idx].valid = false;
    }
    h->pending_head = 0;
    h->pending_count = 0;
}

static void close_vulkan_objects(ush_host *h) {
    ush_host_discard_pending_records(h);
    if (h->vk_core != NULL) {
        umber_forget_record(h->vk_core, &h->draw_records[0]);
        umber_forget_record(h->vk_core, &h->draw_records[1]);
        umber_forget_record(h->vk_core, &h->capture_record);
    }
    memset(h->sync_vk_submits, 0, sizeof h->sync_vk_submits);
    h->sync_vk_submit_head = 0U;
    h->draw_record_idx = -1;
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
    h->device_generation = 0U;
}

bool ush_host_can_use_sdl_wsi(void) {
    const char *driver = SDL_GetCurrentVideoDriver();
    if (driver == NULL || driver[0] == '\0') {
        return false;
    }
    return strcmp(driver, "offscreen") != 0 && strcmp(driver, "dummy") != 0;
}

static SDL_Window *create_host_window(const ush_host_config *cfg, bool vulkan_flag, bool transparent) {
    const char *title = (cfg->title != NULL && cfg->title[0] != '\0') ? cfg->title : "umber-shell";
    SDL_WindowFlags flags = SDL_WINDOW_HIGH_PIXEL_DENSITY;
    if (vulkan_flag) {
        flags |= SDL_WINDOW_VULKAN;
    }
    if (transparent) {
        flags |= SDL_WINDOW_TRANSPARENT;
    }
    if (cfg->resizable) {
        flags |= SDL_WINDOW_RESIZABLE;
    }
    return SDL_CreateWindow(title, cfg->width, cfg->height, flags);
}

static void drop_see_through(ush_host *h, ush_see_through_state state) {
    ush_see_through_close(h->see_through);
    h->see_through = NULL;
    atomic_store(&h->see_through_state, state);
    atomic_store(&h->has_glass, false);
}

static void destroy_host_window(ush_host *h) {
    if (h->see_through != NULL) {
        drop_see_through(h, USH_SEE_THROUGH_OFF);
    }
    if (h->window != NULL) {
        SDL_DestroyWindow(h->window);
        h->window = NULL;
    }
}

static bool open_vulkan_wsi_window(ush_host *h, const ush_host_config *cfg, umber_vulkan_options *opts) {
    if (!SDL_Vulkan_LoadLibrary(NULL)) {
        return false;
    }
    h->sdl_vulkan_loaded = true;
    if (cfg->transparent) {
        ush_see_through_state state = USH_SEE_THROUGH_NO_PROTOCOL;
        if (ush_see_through_open(true, &h->see_through) == USH_OK) {
            state = ush_see_through_state_get(h->see_through);
        }
        if (state != USH_SEE_THROUGH_ON) {
            drop_see_through(h, state);
        }
    }
    h->window = create_host_window(cfg, true, h->see_through != NULL);
    if (h->see_through != NULL && (h->window == NULL || !ush_see_through_attach(h->see_through, h->window))) {
        drop_see_through(h, USH_SEE_THROUGH_NO_PROTOCOL);
        destroy_host_window(h);
        h->window = create_host_window(cfg, true, false);
    }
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
        destroy_host_window(h);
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

static bool parse_hex_u32_field(const char **cursor, uint32_t *out) {
    const char *p = *cursor;
    if (p == NULL || *p == '\0' || *p == ':') {
        return false;
    }
    uint32_t val = 0U;
    size_t digits = 0U;
    while (*p != '\0' && *p != ':') {
        unsigned digit = 0U;
        if (*p >= '0' && *p <= '9') {
            digit = (unsigned)(*p - '0');
        } else if (*p >= 'a' && *p <= 'f') {
            digit = (unsigned)(*p - 'a' + 10);
        } else if (*p >= 'A' && *p <= 'F') {
            digit = (unsigned)(*p - 'A' + 10);
        } else {
            return false;
        }
        if (digits >= 8U) {
            return false;
        }
        val = (val << 4) | digit;
        digits++;
        p++;
    }
    if (digits == 0U || *p != ':') {
        return false;
    }
    *out = val;
    *cursor = p + 1;
    return true;
}

/* NVIDIA Linux drivers 595.x through < 620.85.02 extrapolate Wayland commit-timing
 * timestamps across idle gaps in FIFO mode, freezing WSI presentation until remap. */
static bool is_nvidia_wayland_commit_timing_bug(const char *backend_desc, const char *cache_id) {
    if (backend_desc == NULL || cache_id == NULL || strstr(backend_desc, "driver=NVIDIA ") == NULL) {
        return false;
    }
    if (strncmp(cache_id, "vk1:", 4U) != 0) {
        return false;
    }
    const char *p = cache_id + 4;
    uint32_t vendor = 0U;
    uint32_t device = 0U;
    uint32_t drv_ver = 0U;
    if (!parse_hex_u32_field(&p, &vendor) || !parse_hex_u32_field(&p, &device) || !parse_hex_u32_field(&p, &drv_ver)) {
        return false;
    }
    (void)device;
    if (vendor != 0x10deU) {
        return false;
    }
    uint32_t major = (drv_ver >> 22) & 0x3ffU;
    uint32_t minor = (drv_ver >> 14) & 0xffU;
    uint32_t subminor = (drv_ver >> 6) & 0xffU;
    if (major < 595U) {
        return false;
    }
    if (major > 620U) {
        return false;
    }
    if (major == 620U && (minor > 85U || (minor == 85U && subminor >= 2U))) {
        return false;
    }
    return true;
}

ush_present_mode ush_host_resolve_wsi_present_mode(ush_present_mode requested, const char *video_driver,
                                                   const char *backend_desc, const char *cache_id) {
    if (requested != USH_PRESENT_FIFO) {
        return requested;
    }
    if (video_driver == NULL || strcmp(video_driver, "wayland") != 0) {
        return requested;
    }
    const char *allow_fifo = getenv("USH_ALLOW_NVIDIA_WAYLAND_FIFO");
    if (allow_fifo != NULL && strcmp(allow_fifo, "1") == 0) {
        return requested;
    }
    if (is_nvidia_wayland_commit_timing_bug(backend_desc, cache_id)) {
        return USH_PRESENT_MAILBOX;
    }
    return requested;
}

static bool open_wsi_target(ush_host *h, const ush_host_config *cfg, bool transparent) {
    (void)cfg;
    VkSurfaceKHR surf = make_sdl_surface(h->window, umber_vulkan_instance(h->vk_backend));
    if (surf == VK_NULL_HANDLE) {
        return false;
    }
    refresh_window_metrics(h);
    umber_window_options options = {
        .width = h->pixel_w,
        .height = h->pixel_h,
        .transparent = transparent,
        .vsync = (h->present_mode == USH_PRESENT_FIFO),
        .format = VK_FORMAT_UNDEFINED,
        .make_surface = make_sdl_surface,
        .surface_context = h->window,
    };
    char why[256] = "";
    h->vk_target = umber_window_target(h->vk_backend, surf, &options, why, sizeof why);
    return h->vk_target != NULL;
}

static bool open_vulkan_target(ush_host *h, const ush_host_config *cfg, bool try_wsi) {
    char why[256] = "";
    if (try_wsi && h->window != NULL) {
        if (h->see_through != NULL) {
            if (open_wsi_target(h, cfg, true) && umber_vulkan_window_alpha(h->vk_target)) {
                atomic_store(&h->see_through_state, USH_SEE_THROUGH_ON);
                atomic_store(&h->has_glass, ush_see_through_has_glass(h->see_through));
                h->wsi_direct = true;
                return true;
            }
            umber_target_close(h->vk_target);
            h->vk_target = NULL;
            drop_see_through(h, USH_SEE_THROUGH_NO_ALPHA);
            destroy_host_window(h);
            h->window = create_host_window(cfg, true, false);
        }
        if (h->window != NULL && open_wsi_target(h, cfg, false)) {
            h->wsi_direct = true;
            return true;
        }
        destroy_host_window(h);
    }
    h->vk_target = umber_offscreen_target(h->vk_backend, h->pixel_w, h->pixel_h, why, sizeof why);
    if (h->vk_target == NULL) {
        return false;
    }
    if (!cfg->offscreen && h->window == NULL) {
        h->window = create_host_window(cfg, false, false);
        if (h->window == NULL) {
            umber_target_close(h->vk_target);
            h->vk_target = NULL;
            return false;
        }
        refresh_window_metrics(h);
        if (!umber_target_resize(h->vk_target, h->pixel_w, h->pixel_h)) {
            umber_target_close(h->vk_target);
            h->vk_target = NULL;
            SDL_DestroyWindow(h->window);
            h->window = NULL;
            return false;
        }
    }
    return true;
}

static bool open_vulkan_backend(ush_host *h, const ush_host_config *cfg, int face_count) {
    char why[256] = "";
    umber_vulkan_options opts = {
        .frames_in_flight = USH_HOST_FRAMES_IN_FLIGHT,
        .pipeline_cache_dir = cfg->pipeline_cache_dir,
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
    if (h->vk_core == NULL) {
        close_vulkan_objects(h);
        return false;
    }
    umber_backend_info binfo = {0};
    if (umber_query_backend_info(h->vk_core, &binfo)) {
        h->device_generation = binfo.device_generation;
        if (try_wsi) {
            h->present_mode = ush_host_resolve_wsi_present_mode(h->present_mode, SDL_GetCurrentVideoDriver(),
                                                                umber_vulkan_describe(h->vk_backend), binfo.cache_id);
        }
    }
    if (!open_vulkan_target(h, cfg, try_wsi)) {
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
        h->window = create_host_window(cfg, false, false);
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

ush_host_config ush_host_config_default_v2(void) {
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
        .max_pending_uploads = (uint32_t)USH_RT_MAX_PENDING_UPLOADS,
        .max_pending_upload_bytes = (size_t)USH_RT_MAX_PENDING_UPLOAD_BYTES,
        .transparent = false,
        .pipeline_cache_dir = NULL,
        .prepare_cold_frame = false,
    };
}

static double query_window_refresh_hz(SDL_Window *window) {
    if (window != NULL) {
        SDL_DisplayID disp = SDL_GetDisplayForWindow(window);
        if (disp != 0U) {
            const SDL_DisplayMode *mode = SDL_GetCurrentDisplayMode(disp);
            if (mode != NULL) {
                double rate = (double)mode->refresh_rate;
                if (isfinite(rate) && rate > 0.0) {
                    return rate;
                }
            }
        }
    }
    return 60.0;
}

static void init_host_fields(ush_host *h, const ush_host_config *cfg) {
    h->requested_backend = cfg->backend;
    h->present_mode = cfg->present_mode;
    h->offscreen = cfg->offscreen;
    h->resizable = cfg->resizable;
    h->use_render_thread = cfg->use_render_thread;
    h->prepare_cold_frame = cfg->prepare_cold_frame;
    h->enable_governor = cfg->enable_governor;
    h->policy_enable_governor = cfg->enable_governor;
    h->manual_glass_mode = UMBER_GLASS_FULL;
    h->policy_manual_mode = UMBER_GLASS_FULL;
    h->frame_budget_ns = cfg->frame_budget_ns > 0U ? cfg->frame_budget_ns : USH_HOST_DEFAULT_BUDGET_NS;
    h->max_pending_uploads =
        cfg->max_pending_uploads > 0U ? cfg->max_pending_uploads : (uint32_t)USH_RT_MAX_PENDING_UPLOADS;
    h->max_pending_upload_bytes =
        cfg->max_pending_upload_bytes > 0U ? cfg->max_pending_upload_bytes : (size_t)USH_RT_MAX_PENDING_UPLOAD_BYTES;
    h->close_timeout_ns = USH_HOST_DEFAULT_CLOSE_TIMEOUT_NS;
    h->owner_thread = pthread_self();
    h->logical_w = cfg->width;
    h->logical_h = cfg->height;
    h->pixel_w = cfg->width;
    h->pixel_h = cfg->height;
    h->draw_record_idx = -1;
    h->scale_x = 1.0f;
    h->scale_y = 1.0f;
    h->text_scale = 1.0f;
    h->viewport_w = (float)cfg->width;
    h->viewport_h = (float)cfg->height;
    h->refresh_hz = 60.0;
    atomic_init(&h->see_through_state, USH_SEE_THROUGH_OFF);
    atomic_init(&h->has_glass, false);
    atomic_init(&h->geometry_gen, UINT64_C(1));
    atomic_init(&h->present_gen, UINT64_C(1));
    atomic_init(&h->drawable_snapshot, true);
    atomic_init(&h->wake_flags, (uint32_t)USH_WAKE_NONE);
    atomic_init(&h->image_retire_seq, UINT64_C(0));
    h->draw_present_gen = UINT64_C(1);
    h->text_optics = ush_host_resolve_text_optics(cfg->text_optics);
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
            destroy_host_window(h);
            if (h->sdl_vulkan_loaded) {
                SDL_Vulkan_UnloadLibrary();
                h->sdl_vulkan_loaded = false;
            }
            ok = open_cpu_backend(h, cfg, face_count);
        }
    }
    return ok ? USH_OK : USH_ERR_UNAVAILABLE;
}

ush_status ush_host_open_v2(const ush_host_config *cfg, ush_host **out) {
    ush_host_drain_pending_sdl_teardowns();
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
    if (pthread_mutex_init(&h->staging.mu, NULL) != 0) {
        free(h);
        return USH_ERR_UNAVAILABLE;
    }
    h->staging.mu_ready = true;
    init_host_fields(h, cfg);

    if (!cfg->offscreen) {
        if (!ush_host_acquire_video()) {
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
    h->clock_open_ns = ush_host_now_ns();
    h->hidden_since_ns = h->drawable ? 0U : h->clock_open_ns;
    h->blur = (ush_blur_stage){.geometry_gen = 1U, .logical_w = h->logical_w, .logical_h = h->logical_h};
    h->focused = h->window != NULL ? (SDL_GetWindowFlags(h->window) & SDL_WINDOW_INPUT_FOCUS) != 0U : true;
    h->refresh_hz = query_window_refresh_hz(h->window);
    atomic_store_explicit(&h->drawable_snapshot, h->drawable, memory_order_release);
    h->stats.active_glass_mode = (int)h->active_glass_mode;
    h->stats.vulkan_active = h->vulkan_active;
    h->stats.wsi_direct = h->wsi_direct;
    h->stats.geometry_gen = UINT64_C(1);
    h->stats.present_gen = UINT64_C(1);

    if (h->use_render_thread) {
        if (h->wsi_direct) {
            h->wsi_teardown = calloc(1U, sizeof *h->wsi_teardown);
            if (h->wsi_teardown == NULL) {
                ush_host_close(h);
                return USH_ERR_NO_MEMORY;
            }
        }
        status = ush_rt_open(h, &h->rt);
        if (status != USH_OK) {
            ush_host_close(h);
            return status;
        }
    }
    *out = h;
    return USH_OK;
}

static void exec_sdl_teardown_fields(ush_sdl_teardown *td) {
    if (td->texture != NULL) {
        SDL_DestroyTexture(td->texture);
        td->texture = NULL;
    }
    if (td->renderer != NULL) {
        SDL_DestroyRenderer(td->renderer);
        td->renderer = NULL;
    }
    if (td->window != NULL) {
        SDL_DestroyWindow(td->window);
        td->window = NULL;
    }
    if (td->sdl_vulkan_loaded) {
        SDL_Vulkan_UnloadLibrary();
        td->sdl_vulkan_loaded = false;
    }
    if (td->sdl_video_inited) {
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
        td->sdl_video_inited = false;
    }
}

void ush_host_exec_sdl_teardown(ush_sdl_teardown *td) {
    if (td == NULL) {
        return;
    }
    exec_sdl_teardown_fields(td);
    free(td);
}

#define USH_SDL_TEARDOWN_PROP "ush.host.sdl_teardown_queue"

typedef struct ush_sdl_teardown_queue {
    ush_sdl_teardown *head;
    ush_sdl_teardown *tail;
} ush_sdl_teardown_queue;

static void SDLCALL sdl_teardown_queue_cleanup(void *userdata, void *value) {
    (void)userdata;
    ush_sdl_teardown_queue *q = value;
    if (q == NULL) {
        return;
    }
    ush_sdl_teardown *cur = q->head;
    q->head = NULL;
    q->tail = NULL;
    while (cur != NULL) {
        ush_sdl_teardown *next = cur->next;
        free(cur);
        cur = next;
    }
    free(q);
}

static void SDLCALL sdl_teardown_drain_cb(void *userdata) {
    (void)userdata;
    ush_host_drain_pending_sdl_teardowns();
}

static void SDLCALL sdl_teardown_main_cb(void *userdata) {
    ush_host_exec_sdl_teardown(userdata);
    ush_host_drain_pending_sdl_teardowns();
}

void ush_host_drain_pending_sdl_teardowns(void) {
    if (SDL_WasInit(SDL_INIT_VIDEO) == 0U || !SDL_IsMainThread()) {
        return;
    }
    SDL_PropertiesID props = SDL_GetGlobalProperties();
    if (props == 0U || !SDL_LockProperties(props)) {
        return;
    }
    ush_sdl_teardown_queue *q = SDL_GetPointerProperty(props, USH_SDL_TEARDOWN_PROP, NULL);
    if (q == NULL) {
        SDL_UnlockProperties(props);
        return;
    }
    ush_sdl_teardown *list = q->head;
    q->head = NULL;
    q->tail = NULL;
    (void)SDL_ClearProperty(props, USH_SDL_TEARDOWN_PROP);
    SDL_UnlockProperties(props);

    while (list != NULL) {
        ush_sdl_teardown *next = list->next;
        list->next = NULL;
        ush_host_exec_sdl_teardown(list);
        list = next;
    }
}

static bool retain_pending_sdl_teardown(ush_sdl_teardown *td) {
    SDL_PropertiesID props = SDL_GetGlobalProperties();
    if (props == 0U || !SDL_LockProperties(props)) {
        return false;
    }
    ush_sdl_teardown_queue *q = SDL_GetPointerProperty(props, USH_SDL_TEARDOWN_PROP, NULL);
    if (q == NULL) {
        q = calloc(1U, sizeof *q);
        if (q == NULL) {
            SDL_UnlockProperties(props);
            return false;
        }
        if (!SDL_SetPointerPropertyWithCleanup(props, USH_SDL_TEARDOWN_PROP, q, sdl_teardown_queue_cleanup, NULL)) {
            SDL_UnlockProperties(props);
            return false;
        }
    }
    td->next = NULL;
    if (q->tail != NULL) {
        q->tail->next = td;
    } else {
        q->head = td;
    }
    q->tail = td;
    SDL_UnlockProperties(props);
    return true;
}

bool ush_host_schedule_sdl_teardown(ush_sdl_teardown *td) {
    if (td == NULL) {
        return true;
    }
    if (SDL_IsMainThread()) {
        ush_host_exec_sdl_teardown(td);
        ush_host_drain_pending_sdl_teardowns();
        return true;
    }
    if (!retain_pending_sdl_teardown(td)) {
        return SDL_RunOnMainThread(sdl_teardown_main_cb, td, false);
    }
    (void)SDL_RunOnMainThread(sdl_teardown_drain_cb, NULL, false);
    return true;
}

void ush_host_close_backend_on_worker(ush_host *h) {
    if (h == NULL) {
        return;
    }
    ush_host_poll_pending_records(h, NULL, NULL);
    close_vulkan_objects(h);
    if (h->cpu != NULL) {
        umber_cpu_close(h->cpu);
        h->cpu = NULL;
    }
    free(h->cpu_rgba);
    h->cpu_rgba = NULL;
    h->cpu_rgba_cap = 0U;
}

static void destroy_host_resources(ush_host *h, bool touch_sdl, ush_host_destroyed_fn *out_fn, void **out_ud) {
    ush_host_destroyed_fn dfn = h->destroyed_fn;
    void *dud = h->destroyed_user_data;
    ush_host_close_backend_on_worker(h);
    if (h->see_through != NULL) {
        drop_see_through(h, USH_SEE_THROUGH_OFF);
    }
    if (h->measure_core != NULL) {
        umber_close(h->measure_core);
        h->measure_core = NULL;
    }
    free(h->staging.rgba);
    h->staging.rgba = NULL;
    if (h->staging.mu_ready) {
        pthread_mutex_destroy(&h->staging.mu);
        h->staging.mu_ready = false;
    }
    free(h->wsi_teardown);
    h->wsi_teardown = NULL;
    if (touch_sdl) {
        destroy_sdl_presenter(h);
        destroy_host_window(h);
        if (h->sdl_vulkan_loaded) {
            SDL_Vulkan_UnloadLibrary();
            h->sdl_vulkan_loaded = false;
        }
        if (h->sdl_video_inited) {
            SDL_QuitSubSystem(SDL_INIT_VIDEO);
            h->sdl_video_inited = false;
        }
    }
    free(h);
    if (out_fn != NULL) {
        *out_fn = dfn;
    }
    if (out_ud != NULL) {
        *out_ud = dud;
    }
}

void ush_host_destroy_abandoned(ush_host *h, ush_host_destroyed_fn *out_fn, void **out_ud) {
    if (h == NULL) {
        if (out_fn != NULL) {
            *out_fn = NULL;
        }
        if (out_ud != NULL) {
            *out_ud = NULL;
        }
        return;
    }
    destroy_host_resources(h, false, out_fn, out_ud);
}

static void drain_retired_sdl_owner(ush_host *h);

void ush_host_close(ush_host *h) {
    if (h == NULL) {
        return;
    }
    if (h->rt != NULL && ush_rt_is_worker_thread(h->rt)) {
        return;
    }
    drain_retired_sdl_owner(h);
    ush_sdl_teardown local_sdl = {0};
    bool detached_non_wsi_sdl = false;
    if (h->rt != NULL) {
        if (h->see_through != NULL) {
            (void)atomic_fetch_add_explicit(&h->present_gen, 1U, memory_order_acq_rel);
        }
        ush_render_thread *rt = h->rt;
        bool was_wsi_direct = h->wsi_direct;
        uint64_t close_ns = h->close_timeout_ns > 0U ? h->close_timeout_ns : USH_HOST_DEFAULT_CLOSE_TIMEOUT_NS;
        ush_sdl_teardown *host_wsi_td = NULL;
        if (was_wsi_direct) {
            if (h->window != NULL && h->see_through == NULL) {
                SDL_HideWindow(h->window);
            }
            host_wsi_td = h->wsi_teardown;
            h->wsi_teardown = NULL;
            if (host_wsi_td != NULL) {
                host_wsi_td->window = h->window;
                host_wsi_td->renderer = h->sdl_renderer;
                host_wsi_td->texture = h->sdl_texture;
                host_wsi_td->sdl_vulkan_loaded = h->sdl_vulkan_loaded;
                host_wsi_td->sdl_video_inited = h->sdl_video_inited;
            }
        } else {
            /* Non-WSI workers never touch SDL objects; detach before close so abandonment cleans them now. */
            local_sdl.texture = h->sdl_texture;
            local_sdl.renderer = h->sdl_renderer;
            local_sdl.window = h->window;
            local_sdl.sdl_vulkan_loaded = h->sdl_vulkan_loaded;
            local_sdl.sdl_video_inited = h->sdl_video_inited;
            h->sdl_texture = NULL;
            h->sdl_renderer = NULL;
            h->window = NULL;
            h->sdl_tex_w = 0;
            h->sdl_tex_h = 0;
            h->sdl_renderer_failed = false;
            h->sdl_vulkan_loaded = false;
            h->sdl_video_inited = false;
            detached_non_wsi_sdl = true;
        }
        if (!ush_rt_close(rt, close_ns, host_wsi_td)) {
            if (detached_non_wsi_sdl) {
                exec_sdl_teardown_fields(&local_sdl);
            }
            return;
        }
        free(host_wsi_td);
        h->rt = NULL;
    }
    if (detached_non_wsi_sdl) {
        exec_sdl_teardown_fields(&local_sdl);
    }
    ush_host_destroyed_fn dfn = NULL;
    void *dud = NULL;
    destroy_host_resources(h, !detached_non_wsi_sdl, &dfn, &dud);
    if (dfn != NULL) {
        dfn(dud);
    }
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
    clear_staged_pixels(h);
    uint64_t next_gen = atomic_fetch_add_explicit(&h->geometry_gen, UINT64_C(1), memory_order_acq_rel) + UINT64_C(1);
    h->stats.geometry_gen = next_gen;
    if (h->see_through != NULL) {
        pthread_mutex_lock(&h->staging.mu);
        h->blur = (ush_blur_stage){.geometry_gen = next_gen, .logical_w = h->logical_w, .logical_h = h->logical_h};
        pthread_mutex_unlock(&h->staging.mu);
    }
    if (h->rt != NULL) {
        ush_rt_on_geometry_change(h->rt, h->pixel_w, h->pixel_h, next_gen);
    }
    return true;
}

bool ush_host_note_geometry_change(ush_host *h, int logical_w, int logical_h, int pixel_w, int pixel_h) {
    if (h == NULL) {
        return false;
    }
    ush_geometry_snapshot prev = ush_host_geometry(h);
    bool reset_was_pending = h->text_scale_reset_pending;
    if (logical_w > 0 && logical_h > 0 && pixel_w > 0 && pixel_h > 0) {
        h->logical_w = logical_w;
        h->logical_h = logical_h;
        h->pixel_w = pixel_w;
        h->pixel_h = pixel_h;
        h->scale_x = (float)pixel_w / (float)logical_w;
        h->scale_y = (float)pixel_h / (float)logical_h;
        update_text_scale_and_viewport(h, h->scale_x, false, true);
    } else if (logical_w == 0 && logical_h == 0 && pixel_w == 0 && pixel_h == 0 && h->window != NULL) {
        if (!refresh_window_metrics_opts(h, false)) {
            return false;
        }
    } else {
        return false;
    }
    return publish_geometry_if_changed(h, &prev, reset_was_pending);
}

uint32_t ush_host_raise_wake_flags(ush_host *h, uint32_t flags) {
    if (h == NULL || flags == (uint32_t)USH_WAKE_NONE) {
        return (uint32_t)USH_WAKE_NONE;
    }
    uint32_t prev = atomic_fetch_or_explicit(&h->wake_flags, flags, memory_order_acq_rel);
    return flags & ~prev;
}

static void notify_sync_wake(ush_host *h, uint32_t flags, uint64_t geometry_gen) {
    if (h == NULL || flags == (uint32_t)USH_WAKE_NONE) {
        return;
    }
    uint32_t typed_flags = ush_host_raise_wake_flags(h, flags);
    if (typed_flags != 0U && h->wake_typed_fn != NULL) {
        h->wake_typed_fn(h->wake_typed_user_data, typed_flags, geometry_gen);
    }
    uint32_t legacy_mask = (uint32_t)(USH_WAKE_PRESENT | USH_WAKE_REDRAW | USH_WAKE_FAILURE);
    if (h->wake_fn != NULL && (flags & legacy_mask) != 0U) {
        h->wake_fn(h->wake_user_data, geometry_gen);
    }
}

void ush_host_set_wake_callback(ush_host *h, ush_host_wake_fn fn, void *user_data) {
    if (h == NULL) {
        return;
    }
    if (h->rt != NULL) {
        ush_rt_set_wake_callback(h->rt, fn, user_data);
        return;
    }
    h->wake_fn = fn;
    h->wake_user_data = user_data;
}

void ush_host_set_typed_wake_callback(ush_host *h, ush_host_wake_typed_fn fn, void *user_data) {
    if (h == NULL) {
        return;
    }
    if (h->rt != NULL) {
        ush_rt_set_typed_wake_callback(h->rt, fn, user_data);
        return;
    }
    h->wake_typed_fn = fn;
    h->wake_typed_user_data = user_data;
}

uint32_t ush_host_take_wake_flags(ush_host *h) {
    if (h == NULL) {
        return (uint32_t)USH_WAKE_NONE;
    }
    return atomic_exchange_explicit(&h->wake_flags, (uint32_t)USH_WAKE_NONE, memory_order_acq_rel);
}

uint32_t ush_host_peek_wake_flags(const ush_host *h) {
    if (h == NULL) {
        return (uint32_t)USH_WAKE_NONE;
    }
    return atomic_load_explicit(&h->wake_flags, memory_order_acquire);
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

void ush_host_set_poll_record_hook(ush_host *h, ush_poll_record_fn fn, void *user_data) {
    if (h == NULL) {
        return;
    }
    h->poll_record_fn = fn;
    h->poll_record_user_data = user_data;
}

void ush_host_set_draw_exec_hook(ush_host *h, ush_draw_exec_fn fn, void *user_data) {
    if (h == NULL) {
        return;
    }
    h->draw_exec_fn = fn;
    h->draw_exec_user_data = user_data;
}

void ush_host_test_skip_next_frame(ush_host *h) {
    if (is_owner_thread(h)) {
        h->test_skip_next_frame = true;
    }
}

void ush_host_set_present_blit_hook(ush_host *h, ush_present_blit_fn fn, void *user_data) {
    if (h == NULL) {
        return;
    }
    h->present_blit_fn = fn;
    h->present_blit_user_data = user_data;
}

void ush_host_set_destroyed_hook(ush_host *h, ush_host_destroyed_fn fn, void *user_data) {
    if (h == NULL) {
        return;
    }
    h->destroyed_fn = fn;
    h->destroyed_user_data = user_data;
}

void ush_host_set_close_timeout(ush_host *h, uint64_t timeout_ns) {
    if (h == NULL) {
        return;
    }
    h->close_timeout_ns = timeout_ns;
}

double ush_host_refresh_hz(const ush_host *h) {
    if (h == NULL) {
        return 60.0;
    }
    return query_window_refresh_hz(h->window);
}

ush_present_mode ush_host_present_mode(const ush_host *h) {
    return h != NULL ? h->present_mode : USH_PRESENT_FIFO;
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
    bool reset_was_pending = h->text_scale_reset_pending;
    if (h->window != NULL) {
        (void)SDL_SetWindowSize(h->window, width, height);
        if (!refresh_window_metrics_opts(h, false)) {
            return USH_OK;
        }
    } else {
        h->logical_w = width;
        h->logical_h = height;
        h->pixel_w = width;
        h->pixel_h = height;
        h->scale_x = 1.0f;
        h->scale_y = 1.0f;
        update_text_scale_and_viewport(h, 1.0f, false, true);
    }
    (void)publish_geometry_if_changed(h, &prev, reset_was_pending);
    return USH_OK;
}

static void sync_hidden_clock(ush_host *h, bool drawable) {
    uint64_t now = ush_host_now_ns();
    if (!drawable) {
        h->hidden_since_ns = now;
    } else {
        h->hidden_total_ns += now - h->hidden_since_ns;
        h->hidden_since_ns = 0U;
    }
}

static void set_host_drawable(ush_host *h, bool next_drawable) {
    if (h->drawable == next_drawable) {
        return;
    }
    sync_hidden_clock(h, next_drawable);
    h->drawable = next_drawable;
    atomic_store_explicit(&h->drawable_snapshot, next_drawable, memory_order_release);
    uint64_t next_pgen = atomic_fetch_add_explicit(&h->present_gen, UINT64_C(1), memory_order_acq_rel) + UINT64_C(1);
    if (!next_drawable) {
        h->sync_last_busy = false;
        clear_staged_pixels(h);
    }
    if (h->rt != NULL) {
        ush_rt_set_drawable(h->rt, next_drawable, next_pgen);
    }
}

static void reconcile_live_visibility(ush_host *h) {
    if (h == NULL || h->window == NULL || !is_owner_thread(h)) {
        return;
    }
    set_host_drawable(h, !ush_host_window_is_hidden(h->window));
}

static void drain_retired_sdl_owner(ush_host *h) {
    if (h != NULL && is_owner_thread(h)) {
        ush_host_drain_pending_sdl_teardowns();
        if (h->rt != NULL) {
            ush_sdl_teardown *list = ush_rt_take_retired_sdl(h->rt);
            while (list != NULL) {
                ush_sdl_teardown *next = list->next;
                list->next = NULL;
                ush_host_exec_sdl_teardown(list);
                list = next;
            }
        }
    }
}

static bool observe_render_event(ush_host *h, const SDL_Event *ev, bool *out_needs_redraw) {
    if (h->window == NULL) {
        return false;
    }
    if (ev->render.windowID != 0U && ev->render.windowID != SDL_GetWindowID(h->window)) {
        return false;
    }
    if (ev->type == SDL_EVENT_RENDER_DEVICE_LOST) {
        destroy_sdl_presenter(h);
    } else if (h->sdl_texture != NULL) {
        SDL_DestroyTexture(h->sdl_texture);
        h->sdl_texture = NULL;
        h->sdl_tex_w = 0;
        h->sdl_tex_h = 0;
    }
    if (h->drawable && out_needs_redraw != NULL) {
        *out_needs_redraw = true;
    }
    return true;
}

static void observe_redraw_window_event(ush_host *h, const SDL_Event *ev, bool *out_needs_redraw) {
    ush_geometry_snapshot prev = ush_host_geometry(h);
    bool scale_event =
        ev->type == SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED || ev->type == SDL_EVENT_WINDOW_DISPLAY_CHANGED;
    bool reset_was_pending = h->text_scale_reset_pending;
    bool committed = false;
    if (ev->type == SDL_EVENT_WINDOW_DISPLAY_CHANGED) {
        h->refresh_hz = query_window_refresh_hz(h->window);
    }
    if (h->window != NULL) {
        committed = refresh_window_metrics_opts(h, scale_event);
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
        committed = refresh_window_metrics_opts(h, false);
    } else if (scale_event) {
        committed = refresh_window_metrics_opts(h, true);
    }
    if (committed) {
        (void)publish_geometry_if_changed(h, &prev, scale_event || reset_was_pending);
    }
    if (h->window != NULL) {
        set_host_drawable(h, !ush_host_window_is_hidden(h->window));
    } else if (ev->type == SDL_EVENT_WINDOW_SHOWN || ev->type == SDL_EVENT_WINDOW_RESTORED ||
               ev->type == SDL_EVENT_WINDOW_EXPOSED) {
        h->offscreen_hidden = false;
        set_host_drawable(h, true);
    } else if (ev->type == SDL_EVENT_WINDOW_FOCUS_GAINED && !h->offscreen_hidden) {
        set_host_drawable(h, true);
    }
    if (h->drawable && out_needs_redraw != NULL) {
        *out_needs_redraw = true;
    }
}

bool ush_host_observe_window_event(ush_host *h, const SDL_Event *ev, bool *out_needs_redraw) {
    if (out_needs_redraw != NULL) {
        *out_needs_redraw = false;
    }
    if (h == NULL || ev == NULL) {
        return false;
    }
    drain_retired_sdl_owner(h);

    if (ev->type == SDL_EVENT_RENDER_TARGETS_RESET || ev->type == SDL_EVENT_RENDER_DEVICE_RESET ||
        ev->type == SDL_EVENT_RENDER_DEVICE_LOST) {
        return observe_render_event(h, ev, out_needs_redraw);
    }
    if (ev->type < SDL_EVENT_WINDOW_FIRST || ev->type > SDL_EVENT_WINDOW_LAST) {
        return false;
    }
    if (h->window != NULL && ev->window.windowID != 0U && ev->window.windowID != SDL_GetWindowID(h->window)) {
        return false;
    }

    switch (ev->type) {
    case SDL_EVENT_WINDOW_OCCLUDED:
        set_host_drawable(h, false);
        h->cancel_interaction_pending = true;
        return true;

    case SDL_EVENT_WINDOW_HIDDEN:
    case SDL_EVENT_WINDOW_MINIMIZED:
        h->offscreen_hidden = true;
        set_host_drawable(h, false);
        h->cancel_interaction_pending = true;
        return true;

    case SDL_EVENT_WINDOW_FOCUS_LOST:
        h->focused = false;
        h->cancel_interaction_pending = true;
        return true;

    case SDL_EVENT_WINDOW_FOCUS_GAINED:
        h->focused = true;
        observe_redraw_window_event(h, ev, out_needs_redraw);
        return true;

    case SDL_EVENT_WINDOW_SHOWN:
    case SDL_EVENT_WINDOW_RESTORED:
    case SDL_EVENT_WINDOW_EXPOSED:
    case SDL_EVENT_WINDOW_RESIZED:
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
    case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
    case SDL_EVENT_WINDOW_DISPLAY_CHANGED:
        observe_redraw_window_event(h, ev, out_needs_redraw);
        return true;

    default:
        return false;
    }
}

bool ush_host_begin_frame(ush_host *h, ush_geometry_snapshot *out_geom) {
    if (h == NULL) {
        if (out_geom != NULL) {
            *out_geom = (ush_geometry_snapshot){0};
        }
        return false;
    }
    drain_retired_sdl_owner(h);
    reconcile_live_visibility(h);
    if (h->window != NULL) {
        ush_geometry_snapshot prev = ush_host_geometry(h);
        bool reset_was_pending = h->text_scale_reset_pending;
        if (refresh_window_metrics_opts(h, false)) {
            (void)publish_geometry_if_changed(h, &prev, reset_was_pending);
        }
    }
    (void)ush_host_present_pending(h);
    if (out_geom != NULL) {
        *out_geom = ush_host_geometry(h);
    }
    return h->drawable;
}

bool ush_host_is_drawable(const ush_host *h) {
    if (h == NULL) {
        return false;
    }
    if (h->window != NULL && is_owner_thread(h)) {
        return !ush_host_window_is_hidden(h->window);
    }
    return atomic_load_explicit(&h->drawable_snapshot, memory_order_acquire);
}

uint64_t ush_host_visible_clock_ns(const ush_host *h) {
    if (h == NULL) {
        return 0U;
    }
    uint64_t visible_until = h->hidden_since_ns != 0U ? h->hidden_since_ns : ush_host_now_ns();
    return visible_until - h->clock_open_ns - h->hidden_total_ns;
}

uint64_t ush_host_hidden_ns(const ush_host *h) {
    if (h == NULL) {
        return 0U;
    }
    uint64_t hidden_now = h->hidden_since_ns != 0U ? ush_host_now_ns() - h->hidden_since_ns : 0U;
    return h->hidden_total_ns + hidden_now;
}

ush_see_through_state ush_host_see_through_state(const ush_host *h) {
    return h != NULL ? atomic_load(&h->see_through_state) : USH_SEE_THROUGH_OFF;
}

bool ush_host_is_transparent(const ush_host *h) {
    return h != NULL && h->see_through != NULL;
}

ush_status ush_host_set_blur_regions(ush_host *h, const ush_blur_rect *rects, uint32_t count) {
    if (h == NULL || count > USH_BLUR_MAX_REGIONS || (count > 0U && rects == NULL)) {
        return USH_ERR_INVALID_ARG;
    }
    for (uint32_t i = 0U; i < count; i++) {
        if (rects[i].width <= 0 || rects[i].height <= 0) {
            return USH_ERR_INVALID_ARG;
        }
    }
    if (!is_owner_thread(h)) {
        return USH_ERR_DENIED;
    }
    if (!ush_host_is_transparent(h)) {
        return USH_ERR_UNAVAILABLE;
    }
    pthread_mutex_lock(&h->staging.mu);
    h->blur.count = count;
    if (count > 0U) {
        memcpy(h->blur.rects, rects, (size_t)count * sizeof *rects);
    }
    pthread_mutex_unlock(&h->staging.mu);
    return USH_OK;
}

bool ush_host_has_glass(const ush_host *h) {
    return h != NULL && atomic_load(&h->has_glass);
}

ush_status ush_host_set_glass(ush_host *h, const ush_glass *glass) {
    if (h == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    ush_glass_state state;
    ush_status st = ush_glass_pack(glass, &state);
    if (st != USH_OK) {
        return st;
    }
    if (!is_owner_thread(h)) {
        return USH_ERR_DENIED;
    }
    if (!ush_host_is_transparent(h)) {
        return USH_ERR_UNAVAILABLE;
    }
    pthread_mutex_lock(&h->staging.mu);
    h->blur.glass = state;
    pthread_mutex_unlock(&h->staging.mu);
    return USH_OK;
}

static const ush_blur_stage *copy_blur_stage(ush_host *h, ush_blur_stage *copy) {
    if (h->see_through == NULL) {
        return NULL;
    }
    pthread_mutex_lock(&h->staging.mu);
    *copy = h->blur;
    copy->present_gen = atomic_load_explicit(&h->present_gen, memory_order_acquire);
    pthread_mutex_unlock(&h->staging.mu);
    return copy;
}

bool ush_host_is_focused(const ush_host *h) {
    return h != NULL && h->focused;
}

bool ush_host_take_cancel_interaction(ush_host *h) {
    if (h == NULL) {
        return false;
    }
    bool pending = h->cancel_interaction_pending;
    h->cancel_interaction_pending = false;
    return pending;
}

bool ush_host_has_pending_retry(const ush_host *h) {
    if (h == NULL) {
        return false;
    }
    if (h->rt != NULL) {
        return ush_rt_has_pending_retry(h->rt);
    }
    return h->sync_last_busy || h->sync_redraw_needed;
}

bool ush_host_take_redraw_needed(ush_host *h) {
    if (h == NULL) {
        return false;
    }
    if (h->rt != NULL) {
        return ush_rt_take_redraw_needed(h->rt);
    }
    bool needed = h->sync_redraw_needed;
    h->sync_redraw_needed = false;
    return needed;
}

bool ush_host_has_worker_failure(const ush_host *h) {
    if (h == NULL) {
        return false;
    }
    if (h->rt != NULL) {
        return ush_rt_has_worker_failure(h->rt);
    }
    return h->sync_failure_pending;
}

bool ush_host_take_worker_failure(ush_host *h, char *out_error, size_t error_cap, bool *out_backend_lost,
                                  bool *out_surface_lost) {
    if (out_error != NULL && error_cap > 0U) {
        out_error[0] = '\0';
    }
    if (out_backend_lost != NULL) {
        *out_backend_lost = false;
    }
    if (out_surface_lost != NULL) {
        *out_surface_lost = false;
    }
    if (h == NULL) {
        return false;
    }
    if (h->rt != NULL) {
        return ush_rt_take_worker_failure(h->rt, out_error, error_cap, out_backend_lost, out_surface_lost);
    }
    if (!h->sync_failure_pending) {
        return false;
    }
    copy_error_str(out_error, error_cap, h->sync_error, "host draw failed");
    if (out_backend_lost != NULL) {
        *out_backend_lost = h->sync_backend_lost;
    }
    if (out_surface_lost != NULL) {
        *out_surface_lost = h->sync_surface_lost;
    }
    h->sync_failure_pending = false;
    return true;
}

bool ush_host_has_image_error(const ush_host *h) {
    if (h == NULL) {
        return false;
    }
    if (h->rt != NULL) {
        return ush_rt_has_image_error(h->rt);
    }
    return h->sync_image_error_pending;
}

bool ush_host_take_image_error(ush_host *h, uint32_t *out_slot, char *out_error, size_t error_cap) {
    if (out_slot != NULL) {
        *out_slot = 0U;
    }
    if (out_error != NULL && error_cap > 0U) {
        out_error[0] = '\0';
    }
    if (h == NULL) {
        return false;
    }
    if (h->rt != NULL) {
        return ush_rt_take_image_error(h->rt, out_slot, out_error, error_cap);
    }
    if (!h->sync_image_error_pending) {
        return false;
    }
    if (out_slot != NULL) {
        *out_slot = h->sync_image_error_slot;
    }
    copy_error_str(out_error, error_cap, h->sync_image_error, "image upload failed");
    h->sync_image_error_pending = false;
    return true;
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

void ush_host_apply_glass_policy_exec(ush_host *h, bool enable_governor, bool gpu_timing, bool manual_override,
                                      umber_glass manual_mode, bool force_reset) {
    bool prev_enable = h->enable_governor;
    bool prev_manual = h->manual_glass_override;
    umber_glass prev_manual_mode = h->manual_glass_mode;
    umber_glass next_manual_mode =
        manual_override ? (glass_mode_is_valid(manual_mode) ? manual_mode : UMBER_GLASS_FULL) : UMBER_GLASS_FULL;
    bool epoch_changed = force_reset || prev_enable != enable_governor || prev_manual != manual_override ||
                         (manual_override && prev_manual_mode != next_manual_mode);
    if (epoch_changed) {
        h->policy_epoch++;
        ush_host_discard_pending_records(h);
    }
    h->enable_governor = enable_governor;
    h->gpu_timing_enabled = gpu_timing;
    h->manual_glass_override = manual_override;
    if (manual_override) {
        h->manual_glass_mode = next_manual_mode;
        h->active_glass_mode = h->manual_glass_mode;
    } else if (force_reset || prev_manual || !enable_governor || !prev_enable) {
        reset_host_governor(h);
        h->active_glass_mode = UMBER_GLASS_FULL;
    }
    if (!h->enable_governor && !h->gpu_timing_enabled) {
        ush_host_discard_pending_records(h);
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

static uint64_t refresh_device_generation(ush_host *h) {
    umber_backend_info binfo = {0};
    if (h->vk_core != NULL && umber_query_backend_info(h->vk_core, &binfo) && binfo.device_generation != 0U) {
        if (h->device_generation != 0U && h->device_generation != binfo.device_generation) {
            ush_host_discard_pending_records(h);
        }
        h->device_generation = binfo.device_generation;
    }
    return h->device_generation;
}

static void pop_pending_record(ush_host *h, bool forget) {
    if (h->pending_count <= 0) {
        return;
    }
    ush_pending_record *slot = &h->pending_records[h->pending_head];
    if (forget && slot->valid && h->vk_core != NULL) {
        umber_forget_record(h->vk_core, &slot->record);
    }
    slot->valid = false;
    h->pending_head = (h->pending_head + 1) % USH_HOST_PENDING_RECORDS;
    h->pending_count--;
}

bool ush_host_enqueue_pending_record(ush_host *h, const umber_record *rec, uint32_t lenses, uint64_t policy_epoch,
                                     uint64_t device_generation) {
    if (h == NULL || rec == NULL) {
        return false;
    }
    if (h->pending_count >= USH_HOST_PENDING_RECORDS) {
        pop_pending_record(h, true);
    }
    int tail = (h->pending_head + h->pending_count) % USH_HOST_PENDING_RECORDS;
    ush_pending_record *slot = &h->pending_records[tail];
    slot->record = *rec;
    slot->lenses = lenses;
    slot->policy_epoch = policy_epoch;
    slot->device_generation = device_generation;
    slot->valid = true;
    h->pending_count++;
    return true;
}

void ush_host_poll_pending_records(ush_host *h, uint64_t *out_gpu_ns, bool *out_overrun) {
    if (out_gpu_ns != NULL) {
        *out_gpu_ns = 0U;
    }
    if (out_overrun != NULL) {
        *out_overrun = false;
    }
    if (h == NULL || h->vk_core == NULL || h->pending_count <= 0) {
        return;
    }
    uint64_t cur_gen = refresh_device_generation(h);
    while (h->pending_count > 0) {
        ush_pending_record *slot = &h->pending_records[h->pending_head];
        if (!slot->valid || slot->policy_epoch != h->policy_epoch ||
            (cur_gen != 0U && slot->device_generation != cur_gen)) {
            pop_pending_record(h, true);
            continue;
        }
        umber_poll_status ps = h->poll_record_fn != NULL
                                   ? h->poll_record_fn(h->poll_record_user_data, h->vk_core, &slot->record)
                                   : umber_poll_record(h->vk_core, &slot->record);
        if (ps == UMBER_POLL_PENDING) {
            break;
        }
        if (ps == UMBER_POLL_COMPLETE) {
            if ((slot->record.flags & UMBER_RECORD_GPU_TIMED) != 0U && slot->record.gpu_ns > 0U) {
                if (out_gpu_ns != NULL) {
                    *out_gpu_ns = slot->record.gpu_ns;
                }
                if (out_overrun != NULL && slot->record.gpu_ns > h->frame_budget_ns) {
                    *out_overrun = true;
                }
                if (slot->policy_epoch == h->policy_epoch && (cur_gen == 0U || slot->device_generation == cur_gen)) {
                    observe_gpu_governor(h, slot->record.gpu_ns, slot->lenses);
                }
            }
            pop_pending_record(h, false);
            continue;
        }
        pop_pending_record(h, true);
    }
}

bool ush_host_blit_rgba_to_window(SDL_Window *window, const uint8_t *rgba, int w, int h_px) {
    if (window == NULL || rgba == NULL || w <= 0 || h_px <= 0) {
        return false;
    }
    SDL_Surface *surf = SDL_GetWindowSurface(window);
    if (surf == NULL) {
        return false;
    }
    int cw = w < surf->w ? w : surf->w;
    int ch = h_px < surf->h ? h_px : surf->h;
    if (cw <= 0 || ch <= 0) {
        return false;
    }
    if (!SDL_ConvertPixels(cw, ch, SDL_PIXELFORMAT_RGBA32, rgba, w * 4, surf->format, surf->pixels, surf->pitch)) {
        return false;
    }
    return SDL_UpdateWindowSurface(window);
}

static void invalidate_sdl_texture(ush_host *h) {
    if (h->sdl_texture != NULL) {
        SDL_DestroyTexture(h->sdl_texture);
        h->sdl_texture = NULL;
    }
    h->sdl_tex_w = 0;
    h->sdl_tex_h = 0;
}

static bool present_via_sdl_renderer_once(ush_host *h, const uint8_t *rgba, int w, int h_px) {
    if (h->sdl_texture == NULL || h->sdl_tex_w != w || h->sdl_tex_h != h_px) {
        invalidate_sdl_texture(h);
        h->sdl_texture =
            SDL_CreateTexture(h->sdl_renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STREAMING, w, h_px);
        h->sdl_tex_w = w;
        h->sdl_tex_h = h_px;
        if (h->sdl_texture != NULL) {
            (void)SDL_SetTextureBlendMode(h->sdl_texture, SDL_BLENDMODE_NONE);
        }
    }
    return h->sdl_texture != NULL && SDL_UpdateTexture(h->sdl_texture, NULL, rgba, w * 4) &&
           SDL_SetRenderDrawColor(h->sdl_renderer, 0U, 0U, 0U, 0U) && SDL_RenderClear(h->sdl_renderer) &&
           SDL_RenderTexture(h->sdl_renderer, h->sdl_texture, NULL, NULL) && SDL_RenderPresent(h->sdl_renderer);
}

static bool present_rgba_to_window_ui(ush_host *h, const uint8_t *rgba, int w, int h_px) {
    if (h->window == NULL || rgba == NULL || w <= 0 || h_px <= 0) {
        return false;
    }
    if (h->present_blit_fn != NULL) {
        return h->present_blit_fn(h->present_blit_user_data, h->window, rgba, w, h_px);
    }
    if (h->sdl_renderer == NULL && !h->sdl_renderer_failed) {
        h->sdl_renderer = SDL_CreateRenderer(h->window, NULL);
        if (h->sdl_renderer == NULL) {
            h->sdl_renderer_failed = true;
        }
    }
    if (h->sdl_renderer != NULL) {
        if (present_via_sdl_renderer_once(h, rgba, w, h_px)) {
            return true;
        }
        /* Recreate invalidated streaming texture once before retiring the renderer. */
        invalidate_sdl_texture(h);
        if (present_via_sdl_renderer_once(h, rgba, w, h_px)) {
            return true;
        }
        destroy_sdl_presenter(h);
        h->sdl_renderer_failed = true;
    }
    return ush_host_blit_rgba_to_window(h->window, rgba, w, h_px);
}

static bool stage_present_pixels(ush_host *h, const uint8_t *rgba, int w, int h_px, uint64_t geometry_gen,
                                 uint64_t present_gen) {
    if (rgba == NULL || w <= 0 || h_px <= 0 || !h->staging.mu_ready) {
        return false;
    }
    if ((size_t)w > SIZE_MAX / 4U / (size_t)h_px) {
        return false;
    }
    size_t bytes = (size_t)w * (size_t)h_px * 4U;
    pthread_mutex_lock(&h->staging.mu);
    if (bytes > h->staging.cap || h->staging.rgba == NULL) {
        uint8_t *grown = realloc(h->staging.rgba, bytes);
        if (grown == NULL) {
            pthread_mutex_unlock(&h->staging.mu);
            return false;
        }
        h->staging.rgba = grown;
        h->staging.cap = bytes;
    }
    memcpy(h->staging.rgba, rgba, bytes);
    h->staging.width = w;
    h->staging.height = h_px;
    h->staging.geometry_gen = geometry_gen;
    h->staging.present_gen = present_gen;
    h->staging.ready = true;
    pthread_mutex_unlock(&h->staging.mu);
    return true;
}

bool ush_host_present_pending(ush_host *h) {
    if (h == NULL || h->window == NULL || h->wsi_direct || !h->staging.mu_ready) {
        return false;
    }
    if (h->rt != NULL && ush_rt_is_worker_thread(h->rt)) {
        return false;
    }
    drain_retired_sdl_owner(h);
    reconcile_live_visibility(h);

    pthread_mutex_lock(&h->staging.mu);
    if (!h->staging.ready) {
        pthread_mutex_unlock(&h->staging.mu);
        return false;
    }
    uint64_t cur_pgen = atomic_load_explicit(&h->present_gen, memory_order_acquire);
    uint64_t cur_ggen = atomic_load_explicit(&h->geometry_gen, memory_order_acquire);
    bool geom_mismatch = (h->staging.geometry_gen != UINT64_C(0) && h->staging.geometry_gen != cur_ggen) ||
                         h->staging.width != h->pixel_w || h->staging.height != h->pixel_h;
    if (!h->drawable || h->staging.present_gen != cur_pgen || geom_mismatch) {
        h->staging.ready = false;
        pthread_mutex_unlock(&h->staging.mu);
        return false;
    }
    uint8_t *buf = h->staging.rgba;
    size_t cap = h->staging.cap;
    int w = h->staging.width;
    int h_px = h->staging.height;
    h->staging.rgba = NULL;
    h->staging.cap = 0U;
    h->staging.ready = false;
    pthread_mutex_unlock(&h->staging.mu);

    bool ok = present_rgba_to_window_ui(h, buf, w, h_px);

    pthread_mutex_lock(&h->staging.mu);
    if (h->staging.rgba == NULL) {
        h->staging.rgba = buf;
        h->staging.cap = cap;
        buf = NULL;
    }
    pthread_mutex_unlock(&h->staging.mu);
    free(buf);

    if (h->rt != NULL) {
        ush_rt_note_ui_present(h->rt, ok);
    } else {
        h->stats.last_presented = ok;
        if (ok) {
            h->stats.presented_frames++;
        }
    }
    return ok;
}

static uint64_t record_cpu_ns(const umber_record *rec) {
    uint64_t total = 0U;
    for (int i = 0; i < UMBER_SPAN_WAIT; i++) {
        total += rec->cpu_ns[i];
    }
    return total;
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

static void swizzle_bgra_to_rgba(uint8_t *buf, int w, int h_px) {
    size_t count = (size_t)w * (size_t)h_px;
    for (size_t i = 0U; i < count; i++) {
        uint8_t *p = buf + i * 4U;
        uint8_t tmp = p[0];
        p[0] = p[2];
        p[2] = tmp;
    }
}

typedef struct draw_stale_ctx {
    const _Atomic uint64_t *geometry_gen;
    uint64_t expected;
} draw_stale_ctx;

static bool draw_geometry_is_stale(void *ctx) {
    const draw_stale_ctx *st = ctx;
    return atomic_load_explicit(st->geometry_gen, memory_order_acquire) != st->expected;
}

static void populate_vk_loss_flags(ush_host *h, ush_draw_outcome *out) {
    umber_backend_info binfo = {0};
    if (h->vk_core != NULL && umber_query_backend_info(h->vk_core, &binfo)) {
        out->backend_lost = binfo.lost;
    } else if (h->vk_backend != NULL) {
        out->backend_lost = umber_backend_lost(h->vk_backend) != 0;
    }
    if (h->wsi_direct && h->vk_target != NULL) {
        out->surface_lost = umber_vulkan_surface_lost(h->vk_target) != 0;
    }
}

static void populate_vk_error(ush_host *h, ush_draw_outcome *out, const char *fallback) {
    populate_vk_loss_flags(h, out);
    copy_error_str(out->error, sizeof out->error, h->vk_core != NULL ? umber_error(h->vk_core) : NULL, fallback);
    out->ok = false;
    out->fatal_error = true;
}

static void populate_vk_target_error(ush_host *h, ush_draw_outcome *out, const char *msg) {
    populate_vk_loss_flags(h, out);
    copy_error_str(out->error, sizeof out->error, msg, NULL);
    out->ok = false;
    out->fatal_error = true;
}

void ush_host_populate_resize_error(ush_host *h, ush_draw_outcome *out) {
    if (h != NULL && h->vulkan_active) {
        populate_vk_loss_flags(h, out);
    }
    const char *msg = "target resize failed";
    if (out->backend_lost) {
        msg = "target resize failed: Vulkan backend lost";
    } else if (out->surface_lost) {
        msg = "target resize failed: Vulkan surface lost";
    }
    copy_error_str(out->error, sizeof out->error, msg, NULL);
    out->ok = false;
    out->fatal_error = true;
}

static void handle_wsi_draw_result(ush_host *h, umber_record *rec, int rec_idx, bool tracking, uint64_t prev_gpu_ns,
                                   bool prev_overrun, uint64_t t0, ush_draw_outcome *out) {
    bool flag_busy = (rec->flags & UMBER_RECORD_BUSY) != 0U;
    bool flag_skip = (rec->flags & UMBER_RECORD_SKIPPED) != 0U;
    bool flag_ood = (rec->flags & UMBER_RECORD_OUT_OF_DATE) != 0U;
    bool win_pres = umber_vulkan_window_presented(h->vk_target) != 0;
    bool busy = flag_busy || (!win_pres && umber_vulkan_window_busy(h->vk_target) != 0);
    bool presented = !busy && !flag_skip && !flag_ood && win_pres;

    if (busy) {
        umber_forget_record(h->vk_core, rec);
        out->ok = true;
        out->busy = true;
        out->retry_needed = true;
        out->wall_ns = ush_host_now_ns() - t0;
        out->glass_mode = (int)h->active_glass_mode;
        return;
    }
    if (!presented) {
        umber_forget_record(h->vk_core, rec);
        out->ok = true;
        out->presented = false;
        out->skipped = flag_skip || !flag_ood;
        out->out_of_date = flag_ood;
        out->retry_needed = true;
        out->wall_ns = ush_host_now_ns() - t0;
        out->glass_mode = (int)h->active_glass_mode;
        return;
    }

    uint64_t cur_gen = refresh_device_generation(h);
    uint64_t gpu_ns = prev_gpu_ns;
    bool overrun = prev_overrun;
    if ((rec->flags & UMBER_RECORD_GPU_TIMED) != 0U && rec->gpu_ns > 0U) {
        gpu_ns = rec->gpu_ns;
        overrun = gpu_ns > h->frame_budget_ns;
        observe_gpu_governor(h, gpu_ns, rec->lenses);
        umber_forget_record(h->vk_core, rec);
    } else if (tracking) {
        (void)ush_host_enqueue_pending_record(h, rec, rec->lenses, h->policy_epoch, cur_gen);
        h->draw_record_idx = rec_idx;
    } else {
        umber_forget_record(h->vk_core, rec);
    }
    out->ok = true;
    out->presented = true;
    out->gpu_ns = gpu_ns;
    out->budget_overrun = overrun;
    out->wall_ns = ush_host_now_ns() - t0;
    out->glass_mode = (int)h->active_glass_mode;
}

static void handle_offscreen_vk_present(ush_host *h, umber_record *rec, uint64_t expected_geometry_gen, uint64_t t0,
                                        ush_draw_outcome *out) {
    if ((rec->flags & UMBER_RECORD_SKIPPED) != 0U) {
        umber_forget_record(h->vk_core, rec);
        out->ok = true;
        out->skipped = true;
        out->retry_needed = true;
        out->wall_ns = ush_host_now_ns() - t0;
        out->glass_mode = (int)h->active_glass_mode;
        return;
    }
    if (!umber_finish(h->vk_core, rec)) {
        populate_vk_error(h, out, "umber_finish failed");
        umber_forget_record(h->vk_core, rec);
        out->wall_ns = ush_host_now_ns() - t0;
        return;
    }
    out->gpu_ns = rec->gpu_ns;
    observe_gpu_governor(h, out->gpu_ns, rec->lenses);
    umber_forget_record(h->vk_core, rec);

    bool presented = h->offscreen;
    if (!h->offscreen) {
        int cw = 0;
        int ch = 0;
        umber_target_size(h->vk_target, &cw, &ch);
        if (!ush_host_ensure_cpu_buf(h, cw, ch) ||
            !umber_target_read(h->vk_target, h->cpu_rgba, (size_t)cw * (size_t)ch * 4U)) {
            populate_vk_target_error(h, out, "reading offscreen Vulkan window pixels failed");
            out->wall_ns = ush_host_now_ns() - t0;
            return;
        }
        unpremultiply_rgba(h->cpu_rgba, cw, ch);
        if (h->use_render_thread) {
            if (!stage_present_pixels(h, h->cpu_rgba, cw, ch, expected_geometry_gen, h->draw_present_gen)) {
                copy_error_str(out->error, sizeof out->error, "staging Vulkan fallback pixels failed", NULL);
                out->ok = false;
                out->fatal_error = true;
                out->wall_ns = ush_host_now_ns() - t0;
                return;
            }
            out->staged_present = true;
            presented = false;
        } else {
            presented = present_rgba_to_window_ui(h, h->cpu_rgba, cw, ch);
        }
    }
    out->ok = true;
    out->presented = presented;
    out->wall_ns = ush_host_now_ns() - t0;
    out->budget_overrun = out->gpu_ns > 0U && out->gpu_ns > h->frame_budget_ns;
    out->glass_mode = (int)h->active_glass_mode;
}

typedef struct blur_draw_ctx {
    ush_host *host;
    const ush_blur_stage *blur;
    uint64_t expected_gen;
    bool staged;
} blur_draw_ctx;

static bool draw_blur_pre_acquire(void *data) {
    blur_draw_ctx *ctx = data;
    ush_host *h = ctx->host;
    const ush_blur_stage *blur = ctx->blur;
    if (ush_host_geometry_gen(h) != ctx->expected_gen ||
        atomic_load_explicit(&h->present_gen, memory_order_acquire) != blur->present_gen) {
        return true;
    }
    if (!ctx->staged) {
        /* Effect and opaque-region requests take effect on the WSI surface commit. */
        bool current = blur->geometry_gen == ctx->expected_gen;
        uint32_t count = current ? blur->count : 0U;
        (void)ush_see_through_update(h->see_through, blur->rects, count, blur->logical_w, blur->logical_h);
        static const ush_glass_state none = {0};
        ush_see_through_send_glass(h->see_through, current ? &blur->glass : &none);
        atomic_store(&h->see_through_state, ush_see_through_state_get(h->see_through));
        atomic_store(&h->has_glass, ush_see_through_has_glass(h->see_through));
        ctx->staged = true;
    }
    return false;
}

static int draw_vk_with_stage(ush_host *h, const umber_frame *frame, umber_record *rec, uint64_t expected_gen,
                              const ush_blur_stage *blur) {
    draw_stale_ctx stale_ctx = {.geometry_gen = &h->geometry_gen, .expected = expected_gen};
    blur_draw_ctx blur_ctx = {.host = h, .blur = blur, .expected_gen = expected_gen};
    if (blur != NULL) {
        umber_target_set_stale_check(h->vk_target, draw_blur_pre_acquire, &blur_ctx);
    } else if (expected_gen != 0U) {
        umber_target_set_stale_check(h->vk_target, draw_geometry_is_stale, &stale_ctx);
    }
    int ok = umber_draw(h->vk_core, h->vk_target, frame, rec);
    if (blur != NULL || expected_gen != 0U) {
        umber_target_set_stale_check(h->vk_target, NULL, NULL);
    }
    return ok;
}

static void draw_vulkan_exec(ush_host *h, const umber_frame *frame, uint64_t expected_geometry_gen, uint64_t t0,
                             const ush_blur_stage *blur, ush_draw_outcome *out) {
    uint64_t prev_gpu_ns = 0U;
    bool prev_overrun = false;
    bool tracking = h->wsi_direct && (h->enable_governor || h->gpu_timing_enabled);
    if (h->wsi_direct && (tracking || h->pending_count > 0)) {
        ush_host_poll_pending_records(h, &prev_gpu_ns, &prev_overrun);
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

    int rec_idx = h->draw_record_idx == 0 ? 1 : 0;
    umber_record *rec = &h->draw_records[rec_idx];
    memset(rec, 0, sizeof *rec);
    if (!h->wsi_direct && !h->offscreen) {
        umber_target_capture(h->vk_target);
    }

    if (h->prepare_cold_frame) {
        h->prepare_cold_frame = false;
        (void)umber_prepare(h->vk_core, frame);
    }
    int draw_ok = draw_vk_with_stage(h, frame, rec, expected_geometry_gen, blur);
    if (!draw_ok) {
        populate_vk_error(h, out, "umber_draw failed");
        umber_forget_record(h->vk_core, rec);
        out->wall_ns = ush_host_now_ns() - t0;
        return;
    }
    if (h->rt == NULL) {
        ush_host_note_sync_vulkan_submit(h, rec->frame, rec->core_id);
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
        handle_wsi_draw_result(h, rec, rec_idx, tracking, prev_gpu_ns, prev_overrun, t0, out);
    } else {
        handle_offscreen_vk_present(h, rec, expected_geometry_gen, t0, out);
    }
}

void ush_host_draw_frame_exec(ush_host *h, const umber_frame *frame, uint64_t expected_geometry_gen,
                              const ush_blur_stage *blur, ush_draw_outcome *out) {
    *out = (ush_draw_outcome){
        .glass_mode = (int)h->active_glass_mode,
    };
    if (h->draw_exec_fn != NULL) {
        h->draw_exec_fn(h->draw_exec_user_data, h, frame, expected_geometry_gen, out);
        return;
    }
    uint64_t t0 = ush_host_now_ns();
    if (h->vulkan_active && h->vk_core != NULL && h->vk_target != NULL) {
        draw_vulkan_exec(h, frame, expected_geometry_gen, t0, blur, out);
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
        bool presented = ok && h->offscreen;
        if (ok && !h->offscreen) {
            if (h->use_render_thread) {
                if (!stage_present_pixels(h, h->cpu_rgba, h->draw_pixel_w, h->draw_pixel_h, expected_geometry_gen,
                                          h->draw_present_gen)) {
                    ok = false;
                    presented = false;
                } else {
                    out->staged_present = true;
                    presented = false;
                }
            } else {
                presented = present_rgba_to_window_ui(h, h->cpu_rgba, h->draw_pixel_w, h->draw_pixel_h);
            }
        }
        out->ok = ok;
        out->fatal_error = !ok;
        if (!ok) {
            copy_error_str(out->error, sizeof out->error, "CPU frame draw failed", NULL);
        }
        out->presented = presented;
        out->cpu_ns = wall;
        out->wall_ns = wall;
        out->budget_overrun = wall > h->frame_budget_ns;
        out->glass_mode = (int)h->active_glass_mode;
    } else {
        copy_error_str(out->error, sizeof out->error, "CPU backend unavailable", NULL);
        out->fatal_error = true;
        out->wall_ns = ush_host_now_ns() - t0;
    }
}

void ush_host_record_stats_outcome(ush_host_stats *stats, const ush_draw_outcome *out) {
    stats->active_glass_mode = out->glass_mode;
    stats->last_wall_ns = out->wall_ns;
    stats->last_presented = out->presented;
    stats->last_busy = out->busy;
    if (out->fatal_error) {
        stats->worker_failed = true;
    }
    if (out->busy) {
        stats->busy_skips++;
        return;
    }
    if (out->skipped || out->out_of_date) {
        stats->transient_skips++;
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

static void record_sync_failure(ush_host *h, const char *err, bool backend_lost, bool surface_lost,
                                uint32_t extra_wake_flags) {
    h->stats.worker_failed = true;
    h->sync_failure_pending = true;
    h->sync_backend_lost = backend_lost;
    h->sync_surface_lost = surface_lost;
    copy_error_str(h->sync_error, sizeof h->sync_error, err, "host draw failed");
    notify_sync_wake(h, (uint32_t)USH_WAKE_FAILURE | extra_wake_flags, ush_host_geometry_gen(h));
}

ush_status ush_host_submit_frame_for_geometry(ush_host *h, const umber_frame *frame,
                                              const ush_geometry_snapshot *geom) {
    if (h == NULL || frame == NULL || geom == NULL || geom->pixel_w <= 0 || geom->pixel_h <= 0 ||
        geom->geometry_gen == 0U) {
        return USH_ERR_INVALID_ARG;
    }
    reconcile_live_visibility(h);
    if (!h->drawable) {
        return USH_OK;
    }
    uint64_t latest_gen = ush_host_geometry_gen(h);
    if (geom->geometry_gen != latest_gen) {
        if (h->rt != NULL) {
            ush_rt_note_stale_drop(h->rt, latest_gen);
        } else {
            h->stats.stale_frame_drops++;
            notify_sync_wake(h, (uint32_t)USH_WAKE_REDRAW, latest_gen);
        }
        return USH_OK;
    }
    ush_blur_stage blur_copy;
    const ush_blur_stage *blur = copy_blur_stage(h, &blur_copy);
    bool test_skip = h->test_skip_next_frame;
    if (h->rt != NULL) {
        ush_status status =
            ush_rt_submit_frame(h->rt, frame, geom->pixel_w, geom->pixel_h, geom->geometry_gen, blur, test_skip);
        if (test_skip && status == USH_OK) {
            h->test_skip_next_frame = false;
        }
        return status;
    }

    if (h->draw_pixel_w != geom->pixel_w || h->draw_pixel_h != geom->pixel_h) {
        if (!ush_host_apply_resize_exec(h, geom->pixel_w, geom->pixel_h)) {
            ush_draw_outcome rerr = {0};
            ush_host_populate_resize_error(h, &rerr);
            record_sync_failure(h, rerr.error, rerr.backend_lost, rerr.surface_lost, (uint32_t)USH_WAKE_NONE);
            return USH_ERR_UNAVAILABLE;
        }
    }
    h->draw_present_gen = atomic_load_explicit(&h->present_gen, memory_order_acquire);
    h->stats.submitted_frames++;
    ush_draw_outcome out = {.ok = test_skip, .skipped = test_skip, .glass_mode = (int)h->active_glass_mode};
    if (test_skip) {
        h->test_skip_next_frame = false;
    } else {
        ush_host_draw_frame_exec(h, frame, geom->geometry_gen, blur, &out);
    }
    if (out.stale_dropped) {
        h->stats.stale_frame_drops++;
        notify_sync_wake(h, (uint32_t)USH_WAKE_REDRAW, out.stale_latest_gen);
        return USH_OK;
    }
    ush_host_record_stats_outcome(&h->stats, &out);
    h->sync_last_busy = out.busy;
    if (out.ok && !out.presented && !out.busy && (out.retry_needed || out.skipped || out.out_of_date)) {
        h->sync_redraw_needed = true;
        notify_sync_wake(h, (uint32_t)USH_WAKE_REDRAW, ush_host_geometry_gen(h));
    } else if (out.presented) {
        h->sync_redraw_needed = false;
    }
    if (!out.ok) {
        record_sync_failure(h, out.error, out.backend_lost, out.surface_lost, (uint32_t)USH_WAKE_NONE);
        return USH_ERR_UNAVAILABLE;
    }
    return USH_OK;
}

ush_status ush_host_submit_frame(ush_host *h, const umber_frame *frame) {
    if (h == NULL || frame == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    ush_geometry_snapshot geom = ush_host_geometry(h);
    return ush_host_submit_frame_for_geometry(h, frame, &geom);
}

ush_status ush_host_wait_idle_timeout(ush_host *h, uint64_t timeout_ns) {
    if (h == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    if (h->rt != NULL) {
        return ush_rt_wait_idle_timeout(h->rt, timeout_ns);
    }
    ush_host_poll_pending_records(h, NULL, NULL);
    return USH_OK;
}

ush_status ush_host_wait_idle(ush_host *h) {
    ush_status st = ush_host_wait_idle_timeout(h, USH_HOST_DEFAULT_WAIT_IDLE_NS);
    if (st == USH_OK) {
        drain_retired_sdl_owner(h);
    }
    return st;
}

bool ush_host_set_image_exec(ush_host *h, uint32_t slot, int w, int h_px, const uint8_t *rgba, char *out_err,
                             size_t err_cap, bool *out_backend_lost, bool *out_surface_lost) {
    if (out_err != NULL && err_cap > 0U) {
        out_err[0] = '\0';
    }
    if (out_backend_lost != NULL) {
        *out_backend_lost = false;
    }
    if (out_surface_lost != NULL) {
        *out_surface_lost = false;
    }
    if (h->vulkan_active && h->vk_core != NULL) {
        if (umber_image(h->vk_core, slot, w, h_px, rgba) != 0) {
            return true;
        }
        umber_image_drop(h->vk_core, slot);
        ush_draw_outcome loss = {0};
        populate_vk_loss_flags(h, &loss);
        if (out_backend_lost != NULL) {
            *out_backend_lost = loss.backend_lost;
        }
        if (out_surface_lost != NULL) {
            *out_surface_lost = loss.surface_lost;
        }
        copy_error_str(out_err, err_cap, umber_error(h->vk_core), "Vulkan image upload failed");
        return false;
    }
    if (h->cpu != NULL) {
        if (umber_cpu_set_image(h->cpu, slot, w, h_px, rgba)) {
            return true;
        }
        umber_cpu_drop_image(h->cpu, slot);
        copy_error_str(out_err, err_cap, "CPU image upload failed", NULL);
        return false;
    }
    copy_error_str(out_err, err_cap, "image backend unavailable", NULL);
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

void ush_host_note_sync_vulkan_submit(ush_host *h, uint64_t frame, uint64_t core_id) {
    if (h == NULL || h->rt != NULL || !h->vulkan_active || h->vk_core == NULL || frame == 0U || core_id == 0U) {
        return;
    }
    h->sync_vk_submits[h->sync_vk_submit_head].frame = frame;
    h->sync_vk_submits[h->sync_vk_submit_head].core_id = core_id;
    h->sync_vk_submit_head = (h->sync_vk_submit_head + 1U) % (uint32_t)USH_SYNC_SETTLE_RING;
}

static void settle_sync_vulkan_for_image_retire(ush_host *h) {
    if (h == NULL || h->rt != NULL || !h->vulkan_active || h->vk_core == NULL) {
        return;
    }
    uint64_t cur_gen = refresh_device_generation(h);
    while (h->pending_count > 0) {
        ush_pending_record *slot = &h->pending_records[h->pending_head];
        if (slot->valid && umber_finish(h->vk_core, &slot->record) != 0 &&
            (slot->record.flags & UMBER_RECORD_GPU_TIMED) != 0U && slot->record.gpu_ns > 0U &&
            slot->policy_epoch == h->policy_epoch && (cur_gen == 0U || slot->device_generation == cur_gen)) {
            observe_gpu_governor(h, slot->record.gpu_ns, slot->lenses);
        }
        pop_pending_record(h, true);
    }
    umber_forget_record(h->vk_core, &h->draw_records[0]);
    umber_forget_record(h->vk_core, &h->draw_records[1]);
    (void)umber_finish(h->vk_core, NULL);
    for (uint32_t i = 0U; i < (uint32_t)USH_SYNC_SETTLE_RING; i++) {
        uint64_t frame = h->sync_vk_submits[i].frame;
        uint64_t core_id = h->sync_vk_submits[i].core_id;
        h->sync_vk_submits[i].frame = 0U;
        h->sync_vk_submits[i].core_id = 0U;
        if (frame != 0U && core_id != 0U) {
            memset(&h->draw_records[0], 0, sizeof h->draw_records[0]);
            h->draw_records[0].frame = frame;
            h->draw_records[0].core_id = core_id;
            (void)umber_finish(h->vk_core, &h->draw_records[0]);
            umber_forget_record(h->vk_core, &h->draw_records[0]);
        }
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
    char err[USH_HOST_ERROR_SIZE] = "";
    bool backend_lost = false;
    bool surface_lost = false;
    bool ok = ush_host_set_image_exec(h, slot, w, h_px, rgba, err, sizeof err, &backend_lost, &surface_lost);
    atomic_fetch_add_explicit(&h->image_retire_seq, UINT64_C(1), memory_order_acq_rel);
    h->stats.retired_image_ops++;
    if (ok) {
        h->sync_slot_live[slot] = true;
        notify_sync_wake(h, (uint32_t)USH_WAKE_RETIREMENT, ush_host_geometry_gen(h));
        return USH_OK;
    }
    h->sync_slot_live[slot] = false;
    h->stats.image_upload_errors++;
    h->sync_image_error_pending = true;
    h->sync_image_error_slot = slot;
    copy_error_str(h->sync_image_error, sizeof h->sync_image_error, err, "image upload failed");
    if (backend_lost || surface_lost) {
        record_sync_failure(h, err, backend_lost, surface_lost, (uint32_t)USH_WAKE_RETIREMENT);
    } else {
        notify_sync_wake(h, (uint32_t)(USH_WAKE_FAILURE | USH_WAKE_RETIREMENT), ush_host_geometry_gen(h));
    }
    return USH_ERR_UNAVAILABLE;
}

void ush_host_drop_image(ush_host *h, uint32_t slot) {
    if (h == NULL || slot < 1U || slot > (uint32_t)UMBER_MAX_IMAGES) {
        return;
    }
    if (h->rt != NULL) {
        ush_rt_drop_image(h->rt, slot);
        return;
    }
    settle_sync_vulkan_for_image_retire(h);
    ush_host_drop_image_exec(h, slot);
    h->sync_slot_live[slot] = false;
    atomic_fetch_add_explicit(&h->image_retire_seq, UINT64_C(1), memory_order_acq_rel);
    h->stats.retired_image_ops++;
    notify_sync_wake(h, (uint32_t)USH_WAKE_RETIREMENT, ush_host_geometry_gen(h));
}

void ush_host_purge_images(ush_host *h) {
    if (h == NULL) {
        return;
    }
    if (h->rt != NULL) {
        ush_rt_purge_images(h->rt);
        return;
    }
    bool any_live = false;
    for (uint32_t s = 1U; s <= (uint32_t)UMBER_MAX_IMAGES; s++) {
        if (h->sync_slot_live[s]) {
            any_live = true;
            break;
        }
    }
    if (any_live) {
        settle_sync_vulkan_for_image_retire(h);
        for (uint32_t s = 1U; s <= (uint32_t)UMBER_MAX_IMAGES; s++) {
            if (h->sync_slot_live[s]) {
                ush_host_drop_image_exec(h, s);
                h->sync_slot_live[s] = false;
            }
        }
    }
    atomic_fetch_add_explicit(&h->image_retire_seq, UINT64_C(1), memory_order_acq_rel);
    h->stats.retired_image_ops++;
    notify_sync_wake(h, (uint32_t)USH_WAKE_RETIREMENT, ush_host_geometry_gen(h));
}

uint64_t ush_host_image_retire_seq(const ush_host *h) {
    if (h == NULL) {
        return UINT64_C(0);
    }
    return atomic_load_explicit(&h->image_retire_seq, memory_order_acquire);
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
        ush_rt_set_glass_policy(h->rt, h->policy_enable_governor, h->policy_gpu_timing, h->policy_manual_override,
                                h->policy_manual_mode, force_reset);
        return;
    }
    ush_host_apply_glass_policy_exec(h, h->policy_enable_governor, h->policy_gpu_timing, h->policy_manual_override,
                                     h->policy_manual_mode, force_reset);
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

void ush_host_set_gpu_timing_enabled(ush_host *h, bool enabled) {
    if (h == NULL) {
        return;
    }
    h->policy_gpu_timing = enabled;
    dispatch_glass_policy(h, false);
}

bool ush_host_gpu_timing_enabled(const ush_host *h) {
    return h != NULL && h->policy_gpu_timing;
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

static ush_status capture_vulkan_rgba_exec(ush_host *h, const umber_frame *frame, uint8_t **out_rgba, int *out_w,
                                           int *out_h, const ush_blur_stage *blur, ush_draw_outcome *out_err) {
    ush_host_poll_pending_records(h, NULL, NULL);
    int cap_fmt = 0;
    if (h->wsi_direct) {
        cap_fmt = umber_vulkan_capture_presented(h->vk_target);
        if (cap_fmt == 0) {
            umber_target_capture(h->vk_target);
        }
    } else {
        umber_target_capture(h->vk_target);
    }

    umber_record *rec = &h->capture_record;
    memset(rec, 0, sizeof *rec);
    if (!draw_vk_with_stage(h, frame, rec, blur != NULL ? blur->geometry_gen : 0U, blur)) {
        if (out_err != NULL) {
            populate_vk_error(h, out_err, "umber_draw failed");
        }
        umber_forget_record(h->vk_core, rec);
        return USH_ERR_UNAVAILABLE;
    }
    /* Never read stale retained pixels when the capture draw skipped before submit. */
    if ((rec->flags & (UMBER_RECORD_SKIPPED | UMBER_RECORD_BUSY | UMBER_RECORD_STALE)) != 0U) {
        umber_forget_record(h->vk_core, rec);
        return USH_ERR_UNAVAILABLE;
    }
    if (!umber_finish(h->vk_core, rec)) {
        if (out_err != NULL) {
            populate_vk_error(h, out_err, "umber_finish failed");
        }
        umber_forget_record(h->vk_core, rec);
        return USH_ERR_UNAVAILABLE;
    }
    umber_forget_record(h->vk_core, rec);

    int cw = 0;
    int ch = 0;
    if (h->wsi_direct) {
        if (!umber_target_captured(h->vk_target, &cw, &ch)) {
            if (out_err != NULL) {
                populate_vk_target_error(h, out_err, "capturing Vulkan window pixels failed");
            }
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
        if (out_err != NULL) {
            populate_vk_target_error(h, out_err, "reading Vulkan capture pixels failed");
        }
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

ush_status ush_host_capture_exec(ush_host *h, const umber_frame *frame, int pixel_w, int pixel_h, uint8_t **out_rgba,
                                 int *out_w, int *out_h, const ush_blur_stage *blur, ush_draw_outcome *out_err) {
    if (out_err != NULL) {
        *out_err = (ush_draw_outcome){0};
    }
    if (h == NULL || frame == NULL || pixel_w <= 0 || pixel_h <= 0) {
        return USH_ERR_INVALID_ARG;
    }
    if (h->draw_pixel_w != pixel_w || h->draw_pixel_h != pixel_h) {
        if (!ush_host_apply_resize_exec(h, pixel_w, pixel_h)) {
            if (out_err != NULL) {
                ush_host_populate_resize_error(h, out_err);
            }
            return USH_ERR_UNAVAILABLE;
        }
    }
    if (h->vulkan_active && h->vk_core != NULL && h->vk_target != NULL) {
        return capture_vulkan_rgba_exec(h, frame, out_rgba, out_w, out_h, blur, out_err);
    }
    if (h->cpu != NULL) {
        if ((size_t)pixel_w > SIZE_MAX / 4U / (size_t)pixel_h) {
            return USH_ERR_OVERFLOW;
        }
        uint8_t *rgba = malloc((size_t)pixel_w * (size_t)pixel_h * 4U);
        if (rgba == NULL) {
            return USH_ERR_NO_MEMORY;
        }
        if (!umber_cpu_draw(h->cpu, frame, rgba, pixel_w, pixel_h)) {
            free(rgba);
            return USH_ERR_UNAVAILABLE;
        }
        *out_rgba = rgba;
        *out_w = pixel_w;
        *out_h = pixel_h;
        return USH_OK;
    }
    return USH_ERR_UNAVAILABLE;
}

ush_status ush_host_capture_rgba_timeout(ush_host *h, const umber_frame *frame, uint64_t timeout_ns, uint8_t **out_rgba,
                                         int *out_w, int *out_h) {
    struct timespec deadline = {0};
    clock_gettime(CLOCK_MONOTONIC, &deadline);
    ush_host_add_ns_to_timespec(&deadline, timeout_ns);
    if (h == NULL || frame == NULL || out_rgba == NULL || out_w == NULL || out_h == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    if (h->rt == NULL) {
        return USH_ERR_UNAVAILABLE;
    }
    if (ush_rt_is_worker_thread(h->rt)) {
        return USH_ERR_DENIED;
    }
    if (is_owner_thread(h)) {
        reconcile_live_visibility(h);
    }
    ush_blur_stage blur_copy;
    const ush_blur_stage *blur = copy_blur_stage(h, &blur_copy);
    return ush_rt_capture_rgba(h->rt, frame, timeout_ns, &deadline, blur, out_rgba, out_w, out_h);
}

ush_status ush_host_capture_rgba(ush_host *h, const umber_frame *frame, uint8_t **out_rgba, int *out_w, int *out_h) {
    if (h == NULL || frame == NULL || out_rgba == NULL || out_w == NULL || out_h == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    if (h->rt != NULL) {
        return ush_host_capture_rgba_timeout(h, frame, USH_HOST_DEFAULT_CAPTURE_TIMEOUT_NS, out_rgba, out_w, out_h);
    }
    if (!is_owner_thread(h)) {
        return USH_ERR_DENIED;
    }
    reconcile_live_visibility(h);
    if (!h->drawable) {
        return USH_ERR_UNAVAILABLE;
    }
    ush_draw_outcome cap_err = {0};
    ush_blur_stage blur_copy;
    const ush_blur_stage *blur = copy_blur_stage(h, &blur_copy);
    ush_status st = ush_host_capture_exec(h, frame, h->pixel_w, h->pixel_h, out_rgba, out_w, out_h, blur, &cap_err);
    if (st != USH_OK && (cap_err.backend_lost || cap_err.surface_lost)) {
        record_sync_failure(h, cap_err.error, cap_err.backend_lost, cap_err.surface_lost, (uint32_t)USH_WAKE_NONE);
    }
    return st;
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
    out->present_gen = atomic_load_explicit(&h->present_gen, memory_order_acquire);
}

#undef ush_host_config_default
#undef ush_host_open

typedef struct host_config_v1 {
    const char *title;
    int width;
    int height;
    ush_backend_kind backend;
    ush_present_mode present_mode;
    bool offscreen;
    bool resizable;
    bool use_render_thread;
    bool enable_governor;
    uint64_t frame_budget_ns;
    const umber_face *faces;
    size_t face_count;
    umber_text_optics text_optics;
    uint32_t max_pending_uploads;
    size_t max_pending_upload_bytes;
} host_config_v1;

static_assert(offsetof(host_config_v1, max_pending_upload_bytes) == offsetof(ush_host_config, max_pending_upload_bytes),
              "host config ABI prefix");

host_config_v1 ush_host_config_default(void);
ush_status ush_host_open(const host_config_v1 *cfg, ush_host **out);

host_config_v1 ush_host_config_default(void) {
    ush_host_config cfg = ush_host_config_default_v2();
    host_config_v1 old = {0};
    memcpy(&old, &cfg, offsetof(ush_host_config, transparent));
    return old;
}

ush_status ush_host_open(const host_config_v1 *cfg, ush_host **out) {
    if (cfg == NULL) {
        return ush_host_open_v2(NULL, out);
    }
    ush_host_config expanded = {0};
    memcpy(&expanded, cfg, offsetof(ush_host_config, transparent));
    return ush_host_open_v2(&expanded, out);
}
