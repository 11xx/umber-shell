#define _POSIX_C_SOURCE 200809L

#include "../src/host/ush_glass_internal.h"

#include <umber-shell/host_testing.h>
#include <umber_vulkan.h>

#include <assert.h>
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct ush_see_through {
    SDL_Window *window;
};

static struct {
    bool active;
    bool alpha;
    SDL_Window *minimized;
    SDL_Window *raised;
    SDL_WindowFlags flags[4];
    unsigned windows;
    unsigned closes;
    unsigned updates;
    uint32_t count;
    ush_blur_rect rect;
    uint32_t glass_shapes;
    float glass_x;
    const char *cache;
    unsigned prepares;
    atomic_bool stall;
    atomic_bool entered;
} probe;

SDL_WindowFlags __real_SDL_GetWindowFlags(SDL_Window *window);
SDL_WindowFlags __wrap_SDL_GetWindowFlags(SDL_Window *window);
bool __wrap_SDL_RestoreWindow(SDL_Window *window);
bool __wrap_SDL_RaiseWindow(SDL_Window *window);
SDL_Window *__real_SDL_CreateWindow(const char *title, int w, int h, SDL_WindowFlags flags);
SDL_Window *__wrap_SDL_CreateWindow(const char *title, int w, int h, SDL_WindowFlags flags);
ush_status __wrap_ush_see_through_open(bool enabled, ush_see_through **out);
void __wrap_ush_see_through_close(ush_see_through *st);
bool __wrap_ush_see_through_attach(ush_see_through *st, SDL_Window *window);
ush_see_through_state __wrap_ush_see_through_state_get(const ush_see_through *st);
bool __wrap_ush_see_through_update(ush_see_through *st, const ush_blur_rect *rects, uint32_t count, int w, int h);
bool __wrap_ush_see_through_has_glass(const ush_see_through *st);
void __wrap_ush_see_through_send_glass(ush_see_through *st, const ush_glass_state *state);
umber_target *__real_umber_window_target(umber_backend *backend, VkSurfaceKHR surface,
                                         const umber_window_options *options, char *why, size_t size);
umber_target *__wrap_umber_window_target(umber_backend *backend, VkSurfaceKHR surface,
                                         const umber_window_options *options, char *why, size_t size);
int __wrap_umber_vulkan_window_alpha(const umber_target *target);
umber_backend *__real_umber_vulkan_open(const umber_vulkan_options *opts, char *why, size_t size);
umber_backend *__wrap_umber_vulkan_open(const umber_vulkan_options *opts, char *why, size_t size);
int __real_umber_prepare(umber *core, const umber_frame *frame);
int __wrap_umber_prepare(umber *core, const umber_frame *frame);
int __real_umber_draw(umber *core, umber_target *target, const umber_frame *frame, umber_record *record);
int __wrap_umber_draw(umber *core, umber_target *target, const umber_frame *frame, umber_record *record);

SDL_WindowFlags __wrap_SDL_GetWindowFlags(SDL_Window *window) {
    return __real_SDL_GetWindowFlags(window) | (window == probe.minimized ? SDL_WINDOW_MINIMIZED : 0U);
}

bool __wrap_SDL_RestoreWindow(SDL_Window *window) {
    assert(window == probe.minimized && (SDL_GetWindowFlags(window) & SDL_WINDOW_HIDDEN) == 0U);
    probe.minimized = NULL;
    return true;
}

bool __wrap_SDL_RaiseWindow(SDL_Window *window) {
    assert(probe.minimized == NULL && (SDL_GetWindowFlags(window) & SDL_WINDOW_HIDDEN) == 0U);
    probe.raised = window;
    return true;
}

SDL_Window *__wrap_SDL_CreateWindow(const char *title, int w, int h, SDL_WindowFlags flags) {
    if (probe.active) {
        assert(probe.windows < SDL_arraysize(probe.flags));
        probe.flags[probe.windows++] = flags;
    }
    return __real_SDL_CreateWindow(title, w, h, flags);
}

ush_status __wrap_ush_see_through_open(bool enabled, ush_see_through **out) {
    assert(probe.active && enabled);
    *out = calloc(1U, sizeof **out);
    assert(*out != NULL);
    return USH_OK;
}

void __wrap_ush_see_through_close(ush_see_through *st) {
    if (st != NULL) {
        assert(st->window == NULL || SDL_GetWindowID(st->window) != 0U);
        probe.closes++;
        free(st);
    }
}

bool __wrap_ush_see_through_attach(ush_see_through *st, SDL_Window *window) {
    assert((SDL_GetWindowFlags(window) & SDL_WINDOW_TRANSPARENT) != 0U);
    st->window = window;
    return true;
}

ush_see_through_state __wrap_ush_see_through_state_get(const ush_see_through *st) {
    return st != NULL ? USH_SEE_THROUGH_ON : USH_SEE_THROUGH_OFF;
}

bool __wrap_ush_see_through_update(ush_see_through *st, const ush_blur_rect *rects, uint32_t count, int w, int h) {
    assert(st->window != NULL && w > 0 && h > 0);
    probe.updates++;
    probe.count = count;
    if (count != 0U) {
        probe.rect = rects[0];
    }
    return true;
}

bool __wrap_ush_see_through_has_glass(const ush_see_through *st) {
    return st != NULL && st->window != NULL;
}

void __wrap_ush_see_through_send_glass(ush_see_through *st, const ush_glass_state *state) {
    assert(st->window != NULL);
    probe.glass_shapes = state->shape_count;
    probe.glass_x = state->shapes[0].x;
}

umber_target *__wrap_umber_window_target(umber_backend *backend, VkSurfaceKHR surface,
                                         const umber_window_options *options, char *why, size_t size) {
    assert(probe.active && probe.windows > 0U);
    assert(options->transparent == ((probe.flags[probe.windows - 1U] & SDL_WINDOW_TRANSPARENT) != 0U));
    return __real_umber_window_target(backend, surface, options, why, size);
}

int __wrap_umber_vulkan_window_alpha(const umber_target *target) {
    assert(probe.active && target != NULL);
    return probe.alpha ? 1 : 0;
}

umber_backend *__wrap_umber_vulkan_open(const umber_vulkan_options *opts, char *why, size_t size) {
    if (probe.cache != NULL) {
        assert(opts->pipeline_cache_dir != NULL && strcmp(opts->pipeline_cache_dir, probe.cache) == 0);
    }
    return __real_umber_vulkan_open(opts, why, size);
}

int __wrap_umber_prepare(umber *core, const umber_frame *frame) {
    probe.prepares++;
    return __real_umber_prepare(core, frame);
}

int __wrap_umber_draw(umber *core, umber_target *target, const umber_frame *frame, umber_record *record) {
    if (atomic_load(&probe.stall)) {
        atomic_store(&probe.entered, true);
        while (atomic_load(&probe.stall)) {
            SDL_Delay(1U);
        }
    }
    return __real_umber_draw(core, target, frame, record);
}

static void test_parent_identifier(void) {
    char parent[64] = "parent";
    assert(!ush_host_format_portal_parent(NULL, parent, sizeof parent));
    assert(parent[0] == '\0');
    assert(SDL_InitSubSystem(SDL_INIT_VIDEO));
    SDL_Window *window = SDL_CreateWindow("parent", 32, 32, SDL_WINDOW_HIDDEN);
    assert(window != NULL);
    probe.minimized = window;
    assert(ush_desktop_show_raise(window) && probe.raised == window);
    probe.raised = NULL;
    SDL_PropertiesID props = SDL_GetWindowProperties(window);
    assert(!ush_host_format_portal_parent(window, parent, sizeof parent));
    assert(SDL_SetNumberProperty(props, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0xffab));
    assert(ush_host_format_portal_parent(window, parent, sizeof parent));
    assert(strcmp(parent, "x11:ffab") == 0);
    assert(SDL_SetStringProperty(props, SDL_PROP_WINDOW_WAYLAND_XDG_TOPLEVEL_EXPORT_HANDLE_STRING, "~opaque-123"));
    assert(ush_host_format_portal_parent(window, parent, sizeof parent));
    assert(strcmp(parent, "wayland:~opaque-123") == 0);
    assert(!ush_host_format_portal_parent(window, parent, 8U) && parent[0] == '\0');
    assert(!ush_host_format_portal_parent(window, parent, 0U));
    assert(SDL_ClearProperty(props, SDL_PROP_WINDOW_X11_WINDOW_NUMBER));
    assert(SDL_ClearProperty(props, SDL_PROP_WINDOW_WAYLAND_XDG_TOPLEVEL_EXPORT_HANDLE_STRING));
    SDL_DestroyWindow(window);
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
}

static void test_clock_and_transient_skip(bool threaded) {
    ush_host_config cfg = ush_host_config_default();
    assert(!cfg.transparent && cfg.pipeline_cache_dir == NULL && !cfg.prepare_cold_frame);
    cfg.transparent = true;
    cfg.offscreen = true;
    cfg.backend = USH_BACKEND_CPU;
    cfg.width = 64;
    cfg.height = 48;
    cfg.use_render_thread = threaded;
    ush_host *host = NULL;
    assert(ush_host_open(&cfg, &host) == USH_OK);
    assert(!ush_host_is_transparent(host));
    assert(ush_host_see_through_state(host) == USH_SEE_THROUGH_OFF);
    assert(ush_host_set_blur_regions(host, NULL, 0U) == USH_ERR_UNAVAILABLE);
    assert(ush_host_set_glass(host, NULL) == USH_ERR_UNAVAILABLE && !ush_host_has_glass(host));
    assert(ush_host_set_blur_regions(host, NULL, 1U) == USH_ERR_INVALID_ARG);
    assert(ush_host_hidden_ns(host) == 0U);

    SDL_Event event = {.window = {.type = SDL_EVENT_WINDOW_OCCLUDED}};
    assert(ush_host_observe_window_event(host, &event, NULL));
    uint64_t frozen = ush_host_visible_clock_ns(host);
    uint64_t hidden = ush_host_hidden_ns(host);
    SDL_Delay(12U);
    assert(ush_host_observe_window_event(host, &event, NULL));
    assert(!ush_host_begin_frame(host, NULL));
    assert(ush_host_visible_clock_ns(host) == frozen);
    assert(ush_host_hidden_ns(host) > hidden);
    event.type = SDL_EVENT_WINDOW_EXPOSED;
    uint64_t resume_at = SDL_GetTicksNS();
    assert(ush_host_observe_window_event(host, &event, NULL));
    uint64_t visible = ush_host_visible_clock_ns(host);
    assert(visible >= frozen && visible - frozen <= SDL_GetTicksNS() - resume_at);
    hidden = ush_host_hidden_ns(host);
    SDL_Delay(12U);
    assert(ush_host_hidden_ns(host) == hidden && ush_host_visible_clock_ns(host) > visible);

    umber_frame frame = {.clear = 0xff221100U};
    ush_host_test_skip_next_frame(host);
    assert(ush_host_submit_frame(host, &frame) == USH_OK);
    assert(ush_host_wait_idle(host) == USH_OK);
    assert(ush_host_take_redraw_needed(host) && !ush_host_take_redraw_needed(host));
    assert((ush_host_take_wake_flags(host) & USH_WAKE_REDRAW) != 0U);
    assert(ush_host_submit_frame(host, &frame) == USH_OK);
    assert(ush_host_wait_idle(host) == USH_OK);
    ush_host_stats stats;
    ush_host_stats_get(host, &stats);
    assert(stats.presented_frames == 1U && !ush_host_take_redraw_needed(host));
    ush_host_close(host);
}

static void test_windowed_cpu_and_studio(void) {
    ush_host_config cfg = ush_host_config_default();
    cfg.backend = USH_BACKEND_CPU;
    cfg.transparent = true;
    cfg.width = 64;
    cfg.height = 48;
    ush_host *host = NULL;
    assert(ush_host_open(&cfg, &host) == USH_OK);
    assert(!ush_host_is_transparent(host));
    assert(ush_host_set_blur_regions(host, NULL, 0U) == USH_ERR_UNAVAILABLE);
    ush_host_close(host);

    ush_studio_window_config pop_cfg = ush_studio_window_config_default();
    pop_cfg.offscreen = true;
    ush_studio_window *pop = NULL;
    assert(ush_studio_window_open(&pop_cfg, &pop) == USH_OK);
    umber_frame frame = {.clear = 0xff221100U};
    ush_studio_window_test_skip_next_frame(pop);
    assert(ush_studio_window_present(pop, &frame) == USH_ERR_BUSY);
    assert(ush_studio_window_take_retry_needed(pop) && !ush_studio_window_take_retry_needed(pop));
    assert(ush_studio_window_present(pop, &frame) == USH_OK);
    assert(ush_studio_window_presented_frames(pop) == 1U);
    ush_studio_window_close(pop);
}

static void stall_draw(ush_host *host, const umber_frame *frame) {
    atomic_store(&probe.entered, false);
    atomic_store(&probe.stall, true);
    assert(ush_host_submit_frame(host, frame) == USH_OK);
    Uint64 deadline = SDL_GetTicks() + 5000U;
    while (!atomic_load(&probe.entered)) {
        assert(SDL_GetTicks() < deadline);
        SDL_Delay(1U);
    }
}

static void release_draw(ush_host *host) {
    atomic_store(&probe.stall, false);
    assert(ush_host_wait_idle(host) == USH_OK);
}

static void test_blur_wsi(void) {
    assert(SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "x11", SDL_HINT_OVERRIDE));
    probe.active = true;
    probe.cache = getenv("USH_TEST_P2_CACHE");
    ush_host_config cfg = ush_host_config_default();
    cfg.width = 64;
    cfg.height = 48;
    cfg.backend = USH_BACKEND_VULKAN;
    cfg.transparent = true;
    cfg.prepare_cold_frame = true;
    cfg.pipeline_cache_dir = probe.cache;
    cfg.use_render_thread = true;

    ush_host *host = NULL;
    probe.alpha = true;
    assert(ush_host_open(&cfg, &host) == USH_OK);
    assert(ush_host_is_transparent(host) && ush_host_see_through_state(host) == USH_SEE_THROUGH_ON);
    assert(probe.windows == 1U && (probe.flags[0] & SDL_WINDOW_TRANSPARENT) != 0U);
    ush_blur_rect rect = {.x = 4, .y = 2, .width = 16, .height = 17};
    assert(ush_host_set_blur_regions(host, &rect, 1U) == USH_OK);
    ush_glass_material material = ush_glass_material_default();
    ush_glass_shape shape = {.x = 5.0f, .y = 2.0f, .width = 16.0f, .height = 17.0f};
    ush_glass glass = {.materials = &material, .material_count = 1U, .shapes = &shape, .shape_count = 1U};
    assert(ush_host_has_glass(host) && ush_host_set_glass(host, &glass) == USH_OK);
    shape.material = 1U;
    assert(ush_host_set_glass(host, &glass) == USH_ERR_INVALID_ARG);
    rect.x = 18;
    umber_frame frame = {.clear = 0xff221100U};

    stall_draw(host, &frame);
    assert(ush_host_set_blur_regions(host, &rect, 1U) == USH_OK);
    release_draw(host);
    assert(probe.updates == 1U && probe.count == 1U && probe.rect.x == 4 && probe.prepares == 1U);
    assert(probe.glass_shapes == 1U && fabsf(probe.glass_x - 5.0f) < 1e-6f);
    assert(ush_host_submit_frame(host, &frame) == USH_OK);
    assert(ush_host_wait_idle(host) == USH_OK);
    assert(probe.updates == 2U && probe.rect.x == 18 && probe.prepares == 1U);

    stall_draw(host, &frame);
    assert(ush_host_note_geometry_change(host, 80, 60, 80, 60));
    release_draw(host);
    assert(probe.updates == 2U);
    assert(ush_host_submit_frame(host, &frame) == USH_OK);
    assert(ush_host_wait_idle(host) == USH_OK);
    assert(probe.updates == 3U && probe.count == 0U && probe.glass_shapes == 0U);
    assert(ush_host_set_blur_regions(host, &rect, 1U) == USH_OK);
    uint8_t *pixels = NULL;
    int width = 0;
    int height = 0;
    assert(ush_host_capture_rgba(host, &frame, &pixels, &width, &height) == USH_OK);
    assert(pixels != NULL && width > 0 && height > 0);
    assert(probe.updates == 4U && probe.count == 1U && probe.rect.x == 18);
    free(pixels);
    ush_host_close(host);
    assert(probe.closes == 1U);

    probe.alpha = false;
    probe.windows = 0U;
    assert(ush_host_open(&cfg, &host) == USH_OK);
    assert(!ush_host_is_transparent(host) && ush_host_see_through_state(host) == USH_SEE_THROUGH_NO_ALPHA);
    assert(probe.windows == 2U && (probe.flags[0] & SDL_WINDOW_TRANSPARENT) != 0U &&
           (probe.flags[1] & SDL_WINDOW_TRANSPARENT) == 0U);
    assert(ush_host_set_blur_regions(host, NULL, 0U) == USH_ERR_UNAVAILABLE);
    ush_host_close(host);
    assert(probe.closes == 2U);
}

int main(void) {
    assert(SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "dummy", SDL_HINT_OVERRIDE));
    test_parent_identifier();
    test_clock_and_transient_skip(false);
    test_clock_and_transient_skip(true);
    test_windowed_cpu_and_studio();
    puts("OK: P2 portal parents, opaque fallbacks, visibility clocks, and public skip/resume hooks passed");
    if (getenv("USH_TEST_P2_X11") != NULL) {
        test_blur_wsi();
        puts("OK: P2 Vulkan WSI blur staging, stale drop, alpha fallback, cache, and cold-frame warmup passed");
    } else {
        puts("SKIP: P2 WSI staging (requires USH_TEST_P2_X11 under an X11 test display)");
    }
    SDL_Quit();
    return 0;
}
