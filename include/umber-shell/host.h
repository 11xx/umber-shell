#ifndef UMBER_SHELL_HOST_H
#define UMBER_SHELL_HOST_H

/*
 * umber-shell windowing, render-thread, event, and Wayland blur host (`libush_host.a`).
 *
 * Standing defaults (in addition to `common.h`):
 * - Zero mutable globals: all host, render-thread, event-queue, Studio pop-out
 *   window, and Wayland blur state lives inside explicit opaque handles
 *   (`ush_host`, `ush_studio_window`, `ush_see_through`) or caller-owned structs
 *   (`ush_event_queue`).
 * - Ownership: `ush_host_open` / `ush_host_close` own the backend, targets,
 *   optional SDL3 window, and optional render thread. `ush_host_capture_rgba`
 *   allocates straight RGBA8 pixels that the caller frees with `free()`.
 * - Threading: callers drive `ush_host` from the window/event owner thread.
 *   When `use_render_thread` is true, `ush_host_submit_frame`, `ush_host_set_image`,
 *   `ush_host_drop_image`, `ush_host_set_text_optics`, and `ush_host_stats_get`
 *   synchronize internally with the worker thread; call `ush_host_wait_idle`
 *   before touching `ush_host_vk_core` directly.
 * - HiDPI & units: `ush_host_config.width/height` are logical pixels; rendered
 *   targets and captured RGBA buffers use physical device pixels.
 */

#include <umber-shell/common.h>
#include <umber-shell/glass.h>

#include <SDL3/SDL.h>
#include <math.h>
#include <umber.h>
#include <umber/cpu.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ush_host ush_host;
typedef struct ush_see_through ush_see_through;
typedef struct ush_studio_window ush_studio_window;

typedef struct ush_desktop_app {
    const char *name;
    const char *id;
    const char *version; /* Nullable. */
    const char *type; /* Nullable, SDL defaults to application. */
} ush_desktop_app;

/* Process owner calls once before video on the main thread. NULL applies only the display sleep default.
 * Existing idle hints take precedence. Returns USH_ERR_BUSY without changes when video is already active. */
ush_status ush_desktop_prepare(const ush_desktop_app *app);
/* Requests visibility, restoration from minimized and activation. The compositor decides focus. */
bool ush_desktop_show_raise(SDL_Window *window);

enum {
    USH_DROP_MAX_FILES = 256,
    USH_DROP_MAX_PATH_BYTES = 4096, /* Includes the terminator. */
};

typedef enum ush_drop_result {
    USH_DROP_IGNORED = 0,
    USH_DROP_PENDING,
    USH_DROP_COMPLETE,
    USH_DROP_CANCELLED,
    USH_DROP_REJECTED,
} ush_drop_result;

typedef struct ush_drop_batch {
    SDL_WindowID window_id;
    char *paths[USH_DROP_MAX_FILES];
    size_t count;
    bool collecting;
    bool rejected;
} ush_drop_batch;

/* Zero a batch and set its nonzero window_id. Pass BEGIN through COMPLETE before polling again.
 * Only COMPLETE exposes an ordered batch. Paths are owned until cancel or the next matching BEGIN.
 * Invalid, oversized and failed copies reject the entire batch at completion. Empty drops cancel. */
ush_drop_result ush_drop_batch_event(ush_drop_batch *batch, const SDL_Event *event);
/* Releases paths and ignores the remainder through the next BEGIN. Preserves window_id. */
void ush_drop_batch_cancel(ush_drop_batch *batch);

typedef enum ush_backend_kind {
    USH_BACKEND_AUTO = 0,
    USH_BACKEND_VULKAN,
    USH_BACKEND_CPU,
} ush_backend_kind;

enum {
    USH_BACKEND_KIND_COUNT = USH_BACKEND_CPU + 1,
};

typedef enum ush_present_mode {
    USH_PRESENT_FIFO = 0,
    USH_PRESENT_MAILBOX,
} ush_present_mode;

enum {
    USH_PRESENT_MODE_COUNT = USH_PRESENT_MAILBOX + 1,
};

enum {
    USH_RT_MAX_PENDING_UPLOADS = 32,
};

#define USH_RT_MAX_PENDING_UPLOAD_BYTES (UINT64_C(64) * UINT64_C(1024) * UINT64_C(1024))

typedef enum ush_wake_flags {
    USH_WAKE_NONE = 0U,
    USH_WAKE_PRESENT = 1U << 0U,
    USH_WAKE_REDRAW = 1U << 1U,
    USH_WAKE_FAILURE = 1U << 2U,
    USH_WAKE_RETIREMENT = 1U << 3U,
} ush_wake_flags;

typedef enum ush_wheel_kind {
    USH_WHEEL_DISCRETE = 0,
    USH_WHEEL_PRECISE,
} ush_wheel_kind;

typedef struct ush_host_config {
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
    bool transparent; /* request Wayland blur and premultiplied Vulkan window alpha */
    const char *pipeline_cache_dir; /* existing directory, borrowed during open */
    bool prepare_cold_frame; /* prewarm the first submitted Vulkan frame before drawing it */
} ush_host_config;

typedef struct ush_host_stats {
    uint64_t submitted_frames;
    uint64_t presented_frames;
    uint64_t busy_skips;
    uint64_t budget_overruns;
    uint64_t last_cpu_ns;
    uint64_t last_gpu_ns;
    uint64_t last_wall_ns;
    int active_glass_mode;
    bool vulkan_active;
    bool wsi_direct;
    bool last_presented;
    bool last_busy;
    uint64_t stale_frame_drops;
    uint64_t geometry_gen;
    uint64_t present_gen;
    uint64_t present_wait_calls;
    uint64_t present_wait_timeouts;
    uint64_t transient_skips;
    bool worker_failed;
    uint64_t image_upload_errors;
    uint64_t retired_image_ops;
} ush_host_stats;

/* Immutable window geometry snapshot paired with a monotonic generation. */
typedef struct ush_geometry_snapshot {
    int logical_w;
    int logical_h;
    int pixel_w;
    int pixel_h;
    float scale_x;
    float scale_y;
    uint64_t geometry_gen;
    float text_scale;
    float viewport_w;
    float viewport_h;
} ush_geometry_snapshot;

/* Stale-frame wake callback (runs synchronously on dropping thread; must stay non-blocking).
 * Worker-thread wait/capture calls return USH_ERR_DENIED; ush_host_set_wake_callback()
 * waits for any in-flight worker callback before returning so user_data can be retired. */
typedef void (*ush_host_wake_fn)(void *user_data, uint64_t geometry_gen);
/* Typed wake callback carrying USH_WAKE_* bits; same threading and retirement rules as wake_fn. */
typedef void (*ush_host_wake_typed_fn)(void *user_data, uint32_t wake_flags, uint64_t geometry_gen);

/* Snaps a logical font pixel size to whole device pixels (>= 1.0f). */
static inline float ush_snap_font_px(float logical_px, float density) {
    if (!(logical_px > 0.0f) || (logical_px - logical_px) != 0.0f) {
        return 1.0f;
    }
    float scale = (density > 0.0f && (density - density) == 0.0f) ? density : 1.0f;
    float scaled = logical_px * scale;
    if ((scaled - scaled) != 0.0f || scaled < 1.0f) {
        return 1.0f;
    }
    float rounded = roundf(scaled);
    return rounded < 1.0f ? 1.0f : rounded;
}

/* Snaps a pixel-density ratio to the nearest 1/120 fractional-scale lattice point when within
 * integer-buffer rounding error at MAX_LOGICAL_EXTENT > 120; preserves off-lattice scales. */
float ush_snap_text_scale(float raw_density, float max_logical_extent, float previous_scale);

/* Host lifecycle, HiDPI metrics, visibility state, submission, and readback. */
/* Config-bearing entry points select the ABI for this header's struct layout. */
ush_host_config ush_host_config_default_v2(void);
ush_status ush_host_open_v2(const ush_host_config *cfg, ush_host **out);
#define ush_host_config_default ush_host_config_default_v2
#define ush_host_open ush_host_open_v2
void ush_host_close(ush_host *h);

void ush_host_size(const ush_host *h, int *out_logical_w, int *out_logical_h, int *out_pixel_w, int *out_pixel_h);
void ush_host_scale(const ush_host *h, float *out_scale_x, float *out_scale_y);
ush_geometry_snapshot ush_host_geometry(const ush_host *h);
uint64_t ush_host_geometry_gen(const ush_host *h);
bool ush_host_note_geometry_change(ush_host *h, int logical_w, int logical_h, int pixel_w, int pixel_h);
void ush_host_set_wake_callback(ush_host *h, ush_host_wake_fn fn, void *user_data);
void ush_host_set_typed_wake_callback(ush_host *h, ush_host_wake_typed_fn fn, void *user_data);
uint32_t ush_host_take_wake_flags(ush_host *h);
uint32_t ush_host_peek_wake_flags(const ush_host *h);
double ush_host_refresh_hz(const ush_host *h);
ush_present_mode ush_host_present_mode(const ush_host *h);
ush_status ush_host_resize(ush_host *h, int width, int height);

bool ush_host_observe_window_event(ush_host *h, const SDL_Event *ev, bool *out_needs_redraw);
/* Reconciles live visibility and complete-only SDL geometry on the owner thread, draining any
 * staged UI-thread present and retired SDL teardowns. Returns true when drawable. */
bool ush_host_begin_frame(ush_host *h, ush_geometry_snapshot *out_geom);
bool ush_host_is_drawable(const ush_host *h);
/* Owner-thread clocks since open, updated by visibility events and begin_frame.
 * Only the clock for the current visibility advances. */
uint64_t ush_host_visible_clock_ns(const ush_host *h);
uint64_t ush_host_hidden_ns(const ush_host *h);
/* Uses SDL's current native identifier. Clears OUT on failure when CAP is nonzero. */
bool ush_host_format_portal_parent(SDL_Window *window, char *out, size_t cap);
bool ush_host_is_focused(const ush_host *h);
bool ush_host_take_cancel_interaction(ush_host *h);
bool ush_host_has_pending_retry(const ush_host *h);
bool ush_host_take_redraw_needed(ush_host *h);
bool ush_host_present_pending(ush_host *h);
bool ush_host_has_worker_failure(const ush_host *h);
bool ush_host_take_worker_failure(ush_host *h, char *out_error, size_t error_cap, bool *out_backend_lost,
                                  bool *out_surface_lost);
bool ush_host_has_image_error(const ush_host *h);
bool ush_host_take_image_error(ush_host *h, uint32_t *out_slot, char *out_error, size_t error_cap);

ush_status ush_host_submit_frame(ush_host *h, const umber_frame *frame);
ush_status ush_host_submit_frame_for_geometry(ush_host *h, const umber_frame *frame, const ush_geometry_snapshot *geom);
/* Waits for worker idle up to TIMEOUT_NS without running UI presentation
 * (returns USH_ERR_TIMEOUT on expiry, USH_ERR_DENIED on worker). */
ush_status ush_host_wait_idle_timeout(ush_host *h, uint64_t timeout_ns);
/* Bounded convenience wait (5 s default); prefer ush_host_wait_idle_timeout for explicit deadlines. */
ush_status ush_host_wait_idle(ush_host *h);
/* Uploads RGBA8 pixels into host-managed slot (1..UMBER_MAX_IMAGES), marking SLOT registered
 * (even across direct umber_image() overwrites) until dropped/purged; USH_ERR_BUSY if caps full. */
ush_status ush_host_set_image(ush_host *h, uint32_t slot, int width, int height, const uint8_t *rgba);
/* Drops SLOT without heap allocation and clears its host-managed registration; synchronous Vulkan
 * settles pending frames before dropping. */
void ush_host_drop_image(ush_host *h, uint32_t slot);
/* Drops all registered host-managed slots and clears registrations; unregistered direct uploads
 * made via ush_host_vk_core() are caller-owned and untouched. */
void ush_host_purge_images(ush_host *h);
uint64_t ush_host_image_retire_seq(const ush_host *h);
void ush_host_set_text_optics(ush_host *h, umber_text_optics optics);
void ush_host_set_governor_enabled(ush_host *h, bool enabled);
bool ush_host_governor_enabled(const ush_host *h);
void ush_host_set_gpu_timing_enabled(ush_host *h, bool enabled);
bool ush_host_gpu_timing_enabled(const ush_host *h);
void ush_host_set_glass_mode(ush_host *h, umber_glass mode);
void ush_host_clear_glass_override(ush_host *h);

/* Captures RGBA8 pixels (threaded hosts use default timeout; nonthreaded hosts run on owner thread). */
ush_status ush_host_capture_rgba(ush_host *h, const umber_frame *frame, uint8_t **out_rgba, int *out_w, int *out_h);
/* Bounded capture up to TIMEOUT_NS (including preparation); requires use_render_thread.
 * Callers must keep H open until call entry; concurrent ush_host_close() cancels safely. */
ush_status ush_host_capture_rgba_timeout(ush_host *h, const umber_frame *frame, uint64_t timeout_ns, uint8_t **out_rgba,
                                         int *out_w, int *out_h);
ush_status ush_host_save_png(ush_host *h, const uint8_t *rgba, int width, int height, const char *path);

umber *ush_host_measure_core(ush_host *h);
umber_backend *ush_host_vk_backend(ush_host *h);
umber *ush_host_vk_core(ush_host *h);
umber_cpu *ush_host_cpu(ush_host *h);
SDL_Window *ush_host_window(ush_host *h);
void ush_host_stats_get(const ush_host *h, ush_host_stats *out);

/* Coalesced SDL3 event poller preserving relative order of non-burst events. */
typedef struct ush_event_queue {
    SDL_Event pending;
    bool has_pending;
} ush_event_queue;

bool ush_event_poll_coalesced(ush_event_queue *q, SDL_Event *out);
/* Waits up to TIMEOUT_MS ms (<0 indefinite, 0 poll), drains pending teardowns, and coalesces. */
bool ush_event_wait_coalesced(SDL_Event *out, int timeout_ms);
ush_wheel_kind ush_event_classify_wheel(const SDL_MouseWheelEvent *wheel);
bool ush_event_cancels_interaction(const SDL_Event *ev, SDL_WindowID window_id);

/* Optional Wayland ext_background_effect_v1 background blur handle. */
typedef enum ush_see_through_state {
    USH_SEE_THROUGH_OFF = 0,
    USH_SEE_THROUGH_NOT_WAYLAND,
    USH_SEE_THROUGH_NO_PROTOCOL,
    USH_SEE_THROUGH_NO_BLUR,
    USH_SEE_THROUGH_ON,
    USH_SEE_THROUGH_NO_ALPHA,
} ush_see_through_state;

enum {
    USH_SEE_THROUGH_STATE_COUNT = USH_SEE_THROUGH_NO_ALPHA + 1,
    USH_BLUR_MAX_REGIONS = 32,
};

typedef struct ush_blur_rect {
    int32_t x;
    int32_t y;
    int32_t width;
    int32_t height;
} ush_blur_rect;

ush_see_through_state ush_host_see_through_state(const ush_host *h);
bool ush_host_is_transparent(const ush_host *h);
/* Owner-thread staging for subsequent frames of the current geometry generation.
 * Copies logical surface rectangles. A zero count clears blur. Returns
 * USH_ERR_UNAVAILABLE on opaque hosts. Restage after a geometry change. */
ush_status ush_host_set_blur_regions(ush_host *h, const ush_blur_rect *rects, uint32_t count);
/* True while the compositor draws umber_glass_v1; refreshed by every drawn frame. A window without it
 * paints its own background and relies on blur. */
bool ush_host_has_glass(const ush_host *h);
/* Stages GLASS beneath the window like ush_host_set_blur_regions, and takes the place of blur where it is
 * drawn. Keep the blur regions staged: they also mark the window as see-through. NULL clears it. */
ush_status ush_host_set_glass(ush_host *h, const ush_glass *glass);

ush_status ush_see_through_open(bool enabled, ush_see_through **out);
void ush_see_through_close(ush_see_through *st);
ush_see_through_state ush_see_through_state_get(const ush_see_through *st);
bool ush_see_through_is_transparent(const ush_see_through *st);
bool ush_see_through_is_opaque(const ush_see_through *st);
bool ush_see_through_attach(ush_see_through *st, SDL_Window *window);
bool ush_see_through_update(ush_see_through *st, const ush_blur_rect *regions, uint32_t count, int width, int height);
bool ush_see_through_has_glass(const ush_see_through *st);
/* Shows with the window's next surface commit, as ush_see_through_update does. */
ush_status ush_see_through_set_glass(ush_see_through *st, const ush_glass *glass);
uint32_t ush_see_through_shown(const ush_see_through *st, ush_blur_rect *out_regions, uint32_t capacity);

/* Dedicated HiDPI Studio pop-out OS window (Vulkan swapchain target or CPU surface fallback). */
typedef struct ush_window_metrics {
    int logical_w;
    int logical_h;
    int pixel_w;
    int pixel_h;
    float scale_x;
    float scale_y;
    float density;
    float text_scale;
    float viewport_w;
    float viewport_h;
} ush_window_metrics;

typedef struct ush_studio_window_config {
    const char *title;
    int width;
    int height;
    ush_host *host;
    umber_backend *vk_backend;
    umber *vk_core;
    umber_cpu *cpu;
    const umber_face *faces;
    size_t face_count;
    umber_text_optics text_optics;
    bool vsync;
    bool offscreen;
} ush_studio_window_config;

ush_studio_window_config ush_studio_window_config_default(void);
/* Opens a Studio pop-out window; borrowed HOST/VK_BACKEND/VK_CORE/CPU must outlive WIN. */
ush_status ush_studio_window_open(const ush_studio_window_config *cfg, ush_studio_window **out_win);
void ush_studio_window_close(ush_studio_window *win);
SDL_WindowID ush_studio_window_id(const ush_studio_window *win);
void ush_studio_window_metrics(const ush_studio_window *win, ush_window_metrics *out);
/* Reconciles live visibility and complete-only SDL metrics on the owner thread. */
bool ush_studio_window_begin_frame(ush_studio_window *win, ush_window_metrics *out_metrics);
/* Handles window events for WIN without consuming other windows' events.
 * OUT_CLOSE_REQUESTED and OUT_NEEDS_REDRAW are nullable; returns true if handled. */
bool ush_studio_window_handle_event(ush_studio_window *win, const SDL_Event *ev, bool *out_close_requested,
                                    bool *out_needs_redraw);
ush_status ush_studio_window_present(ush_studio_window *win, const umber_frame *frame);
bool ush_studio_window_is_drawable(const ush_studio_window *win);
bool ush_studio_window_needs_retry(const ush_studio_window *win);
bool ush_studio_window_take_retry_needed(ush_studio_window *win);
bool ush_studio_window_is_vulkan(const ush_studio_window *win);
uint64_t ush_studio_window_presented_frames(const ush_studio_window *win);
SDL_Window *ush_studio_window_sdl(ush_studio_window *win);

#ifdef __cplusplus
}
#endif

#endif
