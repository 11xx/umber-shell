#ifndef UMBER_SHELL_LAYER_H
#define UMBER_SHELL_LAYER_H

/*
 * umber-shell Wayland layer-shell host (`zwlr_layer_shell_v1`) and synced
 * plain-fill sub-surfaces (`wl_subsurface` + `wl_shm`).
 *
 * Standing defaults (in addition to `common.h`):
 * - Zero mutable globals: all Wayland connection, protocol table, surface,
 *   output, pointer, and strip state lives inside explicit opaque handles
 *   (`ush_layer`, `ush_layer_surface`, `ush_layer_strip`).
 * - Runtime loading: `libwayland-client.so.0` is loaded via `dlopen()` on
 *   `ush_layer_open()`; non-Wayland environments return `USH_ERR_UNAVAILABLE`.
 * - Ownership: close all `ush_layer_strip` handles and any `umber_target`
 *   created from a surface before `ush_layer_surface_close()`, and close all
 *   surfaces before `ush_layer_close()`.
 * - Vulkan targets: `ush_layer_surface_open_umber_target()` requires a Vulkan
 *   `umber_backend` created with `VK_KHR_surface` and `VK_KHR_wayland_surface`.
 * - Threading: drive a `ush_layer` handle and its surfaces from one owner
 *   thread. `ush_layer_display_fd()` integrates cleanly with caller `poll()`.
 * - Units: surface sizes, margins, pointer positions, and strip geometry use
 *   logical surface pixels; `scale_num` is in 1/120ths (`USH_LAYER_SCALE_UNIT`).
 */

#include <umber-shell/common.h>
#include <umber-shell/controls.h>
#include <umber-shell/glass.h>

#include <umber.h>
#include <umber/cpu.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ush_layer ush_layer;
typedef struct ush_layer_surface ush_layer_surface;
typedef struct ush_layer_strip ush_layer_strip;
typedef struct ush_layer_cpu_target ush_layer_cpu_target;
typedef struct ush_layer_capture ush_layer_capture;

enum {
    USH_LAYER_SCALE_UNIT = 120,
    USH_LAYER_MAX_INPUT_RECTS = 16,
    USH_LAYER_MAX_BLUR_SHAPES = 8,
};

#define USH_LAYER_ANCHOR_TOP (UINT32_C(1) << 0)
#define USH_LAYER_ANCHOR_BOTTOM (UINT32_C(1) << 1)
#define USH_LAYER_ANCHOR_LEFT (UINT32_C(1) << 2)
#define USH_LAYER_ANCHOR_RIGHT (UINT32_C(1) << 3)

typedef enum ush_layer_plane {
    USH_LAYER_BACKGROUND = 0,
    USH_LAYER_BOTTOM = 1,
    USH_LAYER_TOP = 2,
    USH_LAYER_OVERLAY = 3,
} ush_layer_plane;

enum {
    USH_LAYER_PLANE_COUNT = USH_LAYER_OVERLAY + 1,
};

typedef enum ush_layer_keyboard {
    USH_LAYER_KEYBOARD_NONE = 0,
    USH_LAYER_KEYBOARD_EXCLUSIVE = 1,
    USH_LAYER_KEYBOARD_ON_DEMAND = 2,
} ush_layer_keyboard;

enum {
    USH_LAYER_KEYBOARD_COUNT = USH_LAYER_KEYBOARD_ON_DEMAND + 1,
};

typedef enum ush_layer_input_mode {
    USH_LAYER_INPUT_NONE = 0,
    USH_LAYER_INPUT_FULL = 1,
    USH_LAYER_INPUT_RECTS = 2,
} ush_layer_input_mode;

enum {
    USH_LAYER_INPUT_MODE_COUNT = USH_LAYER_INPUT_RECTS + 1,
};

typedef enum ush_layer_pointer_kind {
    USH_LAYER_POINTER_ENTER = 0,
    USH_LAYER_POINTER_LEAVE,
    USH_LAYER_POINTER_MOTION,
    USH_LAYER_POINTER_BUTTON,
    USH_LAYER_POINTER_AXIS,
} ush_layer_pointer_kind;

enum {
    USH_LAYER_POINTER_KIND_COUNT = USH_LAYER_POINTER_AXIS + 1,
};

typedef enum ush_layer_key_kind {
    USH_LAYER_KEY_ENTER = 0,
    USH_LAYER_KEY_LEAVE,
    USH_LAYER_KEY_KEY,
} ush_layer_key_kind;

enum {
    USH_LAYER_KEY_KIND_COUNT = USH_LAYER_KEY_KEY + 1,
};

typedef enum ush_layer_cursor {
    USH_LAYER_CURSOR_DEFAULT = 0,
    USH_LAYER_CURSOR_POINTER,
    USH_LAYER_CURSOR_TEXT,
    USH_LAYER_CURSOR_GRAB,
    USH_LAYER_CURSOR_GRABBING,
    USH_LAYER_CURSOR_EW_RESIZE,
    USH_LAYER_CURSOR_NS_RESIZE,
    USH_LAYER_CURSOR_NWSE_RESIZE,
    USH_LAYER_CURSOR_NESW_RESIZE,
} ush_layer_cursor;

enum {
    USH_LAYER_CURSOR_COUNT = USH_LAYER_CURSOR_NESW_RESIZE + 1,
};

typedef struct ush_layer_rect {
    int32_t x;
    int32_t y;
    int32_t width;
    int32_t height;
} ush_layer_rect;

typedef struct ush_layer_margins {
    int32_t top;
    int32_t right;
    int32_t bottom;
    int32_t left;
} ush_layer_margins;

typedef struct ush_layer_geometry {
    ush_layer_margins margins;
    uint32_t width;
    uint32_t height;
} ush_layer_geometry;

typedef struct ush_layer_surface_config {
    const char *namespace_name; /* Nullable; defaults to "umber-shell". */
    const char *output_name; /* Nullable; selects wl_output by name when available. */
    ush_layer_plane plane;
    uint32_t anchor;
    ush_layer_margins margins;
    uint32_t width;
    uint32_t height;
    int32_t exclusive_zone;
    ush_layer_keyboard keyboard;
    ush_layer_input_mode input_mode;
    const ush_layer_rect *input_rects; /* Borrowed during open; used for INPUT_RECTS. */
    uint32_t input_rect_count;
} ush_layer_surface_config;

typedef struct ush_layer_pointer_event {
    ush_layer_pointer_kind kind;
    ush_layer_surface *surface;
    double x;
    double y;
    uint32_t serial;
    uint32_t time_ms;
    uint32_t button;
    bool pressed;
    uint32_t axis;
    double axis_value; /* Wayland sign: positive moves down / toward content end. */
    int32_t axis_discrete;
} ush_layer_pointer_event;

typedef void (*ush_layer_pointer_fn)(void *user_data, const ush_layer_pointer_event *event);

typedef struct ush_layer_key_event {
    ush_layer_key_kind kind;
    ush_layer_surface *surface;
    ush_key key;
    uint32_t mods;
    bool pressed;
    bool repeat;
    char utf8[32];
    uint32_t utf8_len;
    uint32_t serial;
    uint32_t time_ms;
} ush_layer_key_event;

typedef void (*ush_layer_key_fn)(void *user_data, const ush_layer_key_event *event);

typedef struct ush_layer_strip_spec {
    int32_t x;
    int32_t y;
    int32_t width;
    int32_t height;
    uint32_t rgba;
    bool visible;
} ush_layer_strip_spec;

typedef struct ush_layer_cpu_config {
    const umber_face *faces; /* Borrowed during open; copied internally for shed/restore. */
    int face_count;
    bool transparent; /* True: premultiplied ARGB8888; false: opaque XRGB8888. */
    bool text_quarter; /* Enables quarter-pixel placement on CPU rasterizer and measure core. */
    uint32_t scale_num; /* Optional initial scale in 1/120ths; 0 follows surface scale. */
} ush_layer_cpu_config;

typedef struct ush_layer_cpu_stats {
    uint64_t frames_drawn;
    uint64_t frames_skipped_unchanged;
    uint64_t full_redraws;
    uint64_t partial_redraws;
    uint64_t buffers_created;
    uint64_t buffers_reused;
    uint64_t buffers_released;
    uint32_t active_slots;
    uint32_t retired_slots;
    uint32_t last_damage_count;
    uint64_t last_damage_pixels;
    uint64_t last_raster_damage_pixels;
    uint64_t last_diff_ns;
    uint64_t last_draw_ns;
    uint64_t total_draw_ns;
    uint32_t pixel_width;
    uint32_t pixel_height;
    uint32_t scale_num;
    bool shed;
} ush_layer_cpu_stats;

typedef enum ush_layer_capture_protocol {
    USH_LAYER_CAPTURE_NONE = 0,
    USH_LAYER_CAPTURE_EXT_IMAGE_COPY = 1,
    USH_LAYER_CAPTURE_WLR_SCREENCOPY = 2,
} ush_layer_capture_protocol;

enum {
    USH_LAYER_CAPTURE_PROTOCOL_COUNT = USH_LAYER_CAPTURE_WLR_SCREENCOPY + 1,
};

typedef enum ush_layer_capture_state {
    USH_LAYER_CAPTURE_IDLE = 0,
    USH_LAYER_CAPTURE_PENDING = 1,
    USH_LAYER_CAPTURE_READY = 2,
    USH_LAYER_CAPTURE_FAILED = 3,
    USH_LAYER_CAPTURE_TIMED_OUT = 4,
} ush_layer_capture_state;

enum {
    USH_LAYER_CAPTURE_STATE_COUNT = USH_LAYER_CAPTURE_TIMED_OUT + 1,
};

typedef struct ush_layer_capture_config {
    const char *output_name; /* Nullable; defaults to single/first bound output. */
    ush_layer_rect region; /* Output-local logical rect; width/height 0 captures full output. */
    uint32_t target_width; /* Desired pixel width; 0 keeps native captured width. */
    uint32_t target_height; /* Desired pixel height; 0 keeps native captured height. */
    uint32_t timeout_ms; /* Bounded timeout in ms; 0 defaults to 250 ms. */
    bool prefer_wlr_screencopy; /* False prefers ext-image-copy-capture-v1 when available. */
} ush_layer_capture_config;

typedef struct ush_layer_output_info {
    char name[64];
    int32_t logical_x;
    int32_t logical_y;
    uint32_t logical_w;
    uint32_t logical_h;
    int32_t scale;
    int32_t refresh_mhz;
} ush_layer_output_info;

typedef struct ush_layer_capture_result {
    ush_layer_capture_state state;
    ush_layer_capture_protocol protocol;
    const uint8_t *pixels; /* Valid while capture handle lives; XRGB8888 native endian. */
    uint32_t width;
    uint32_t height;
    size_t stride;
    umber_cpu_format format;
    uint64_t elapsed_us;
} ush_layer_capture_result;

typedef void (*ush_layer_capture_fn)(void *user_data, const ush_layer_capture_result *result);

/* Connects to Wayland and binds registry without blocking; call roundtrip or sync before opening surfaces. */
ush_status ush_layer_open(const char *display_name, ush_layer **out);
void ush_layer_close(ush_layer *layer);

int ush_layer_display_fd(const ush_layer *layer);
void *ush_layer_wl_display(const ush_layer *layer);
bool ush_layer_has_shell(const ush_layer *layer);
bool ush_layer_has_subcompositor(const ush_layer *layer);
bool ush_layer_has_shm(const ush_layer *layer);
bool ush_layer_has_fractional_scale(const ush_layer *layer);
bool ush_layer_has_keyboard(const ush_layer *layer);
bool ush_layer_has_cursor_shape(const ush_layer *layer);
bool ush_layer_has_capture(const ush_layer *layer);
ush_layer_capture_protocol ush_layer_capture_protocol_best(const ush_layer *layer);

/* Async output-region capture via ext-image-copy-capture-v1 (preferred) or zwlr_screencopy_manager_v1. */
ush_layer_capture_config ush_layer_capture_config_default(void);
ush_status ush_layer_capture_start(ush_layer *layer, const ush_layer_capture_config *cfg, ush_layer_capture_fn cb,
                                   void *user_data, ush_layer_capture **out);
int ush_layer_capture_timeout_ms(const ush_layer_capture *capture, uint64_t now_ms);
void ush_layer_capture_check_timeout(ush_layer_capture *capture, uint64_t now_ms);
ush_layer_capture_state ush_layer_capture_state_get(const ush_layer_capture *capture);
bool ush_layer_capture_result_get(const ush_layer_capture *capture, ush_layer_capture_result *out);
void ush_layer_capture_close(ush_layer_capture *capture);

ush_status ush_layer_roundtrip(ush_layer *layer);
ush_status ush_layer_request_sync(ush_layer *layer);
bool ush_layer_sync_done(const ush_layer *layer);
void ush_layer_cancel_sync(ush_layer *layer);

/* Returns USH_OK when ready to poll fd, or USH_ERR_BUSY when pending events need dispatch first. */
ush_status ush_layer_prepare_read(ush_layer *layer);
void ush_layer_cancel_read(ush_layer *layer);
/* Returns USH_OK on success, USH_ERR_BUSY when POLLOUT is needed (EAGAIN), or USH_ERR_IO on error. */
ush_status ush_layer_flush(ush_layer *layer);
ush_status ush_layer_read_events(ush_layer *layer);
ush_status ush_layer_dispatch(ush_layer *layer);

void ush_layer_set_pointer_callback(ush_layer *layer, ush_layer_pointer_fn fn, void *user_data);
void ush_layer_set_keyboard_callback(ush_layer *layer, ush_layer_key_fn fn, void *user_data);

/* Non-blocking key repeat helpers for caller poll() loops; timeout returns -1 when idle. */
int ush_layer_repeat_timeout_ms(const ush_layer *layer, uint64_t now_ms);
void ush_layer_dispatch_repeat(ush_layer *layer, uint64_t now_ms);

/* Applies cursor shape via wp_cursor_shape_manager_v1; returns USH_ERR_UNAVAILABLE if unsupported. */
ush_status ush_layer_set_cursor_shape(ush_layer *layer, uint32_t pointer_enter_serial, ush_layer_cursor shape);

/* Returns Wayland clipboard ops backed by wl-paste/wl-copy with bounded timeouts. */
ush_clipboard_ops ush_layer_clipboard_ops(void);

ush_layer_surface_config ush_layer_surface_config_default(void);
ush_status ush_layer_surface_open(ush_layer *layer, const ush_layer_surface_config *cfg, ush_layer_surface **out);
void ush_layer_surface_close(ush_layer_surface *surface);

void *ush_layer_surface_wl_surface(const ush_layer_surface *surface);
bool ush_layer_surface_is_configured(const ush_layer_surface *surface);
bool ush_layer_surface_is_closed(const ush_layer_surface *surface);
bool ush_layer_surface_is_dirty(const ush_layer_surface *surface);
void ush_layer_surface_mark_dirty(ush_layer_surface *surface);
void ush_layer_surface_clear_dirty(ush_layer_surface *surface);

uint32_t ush_layer_surface_scale_num(const ush_layer_surface *surface);
float ush_layer_surface_scale(const ush_layer_surface *surface);
void ush_layer_surface_logical_size(const ush_layer_surface *surface, uint32_t *out_w, uint32_t *out_h);
void ush_layer_surface_pixel_size(const ush_layer_surface *surface, uint32_t *out_w, uint32_t *out_h);
bool ush_layer_surface_output_size(const ush_layer_surface *surface, uint32_t *out_w, uint32_t *out_h);
const char *ush_layer_surface_output_name(const ush_layer_surface *surface);
bool ush_layer_surface_logical_rect(const ush_layer_surface *surface, ush_layer_rect *out_rect);

/* Enumerates active bound wl_outputs with their logical desktop coordinates and dimensions. */
size_t ush_layer_output_count(const ush_layer *layer);
bool ush_layer_output_info_at(const ush_layer *layer, size_t index, ush_layer_output_info *out);

ush_status ush_layer_surface_set_margin(ush_layer_surface *surface, ush_layer_margins margins);
ush_status ush_layer_surface_set_size(ush_layer_surface *surface, uint32_t width, uint32_t height);
/* TOP|LEFT client-sized geometry: a same-size move commits at once; other changes wait for the
 * next CPU target draw, which commits size, margin, viewport and new buffer together. Applied is
 * the last presented geometry, pending the next one; geometry_pending reports a draw is owed. */
ush_status ush_layer_surface_request_geometry(ush_layer_surface *surface, int32_t left, int32_t top, uint32_t width,
                                              uint32_t height);
bool ush_layer_surface_applied_geometry(const ush_layer_surface *surface, ush_layer_geometry *out);
bool ush_layer_surface_pending_geometry(const ush_layer_surface *surface, ush_layer_geometry *out);
bool ush_layer_surface_geometry_pending(const ush_layer_surface *surface);
/* Child surface: a synchronized wl_subsurface of a layer surface, placed at X,Y in the parent's
 * coordinates; its commits show with the parent's next commit. request_geometry moves (margins
 * left/top) and resizes it. Pointer events over it arrive as events on the parent, translated. */
ush_status ush_layer_child_open(ush_layer_surface *parent, int32_t x, int32_t y, uint32_t width, uint32_t height,
                                ush_layer_surface **out);
ush_layer_surface *ush_layer_surface_parent(const ush_layer_surface *surface);
ush_status ush_layer_surface_set_anchor(ush_layer_surface *surface, uint32_t anchor);
ush_status ush_layer_surface_set_keyboard_interactivity(ush_layer_surface *surface, ush_layer_keyboard mode);
ush_status ush_layer_surface_set_input_region(ush_layer_surface *surface, ush_layer_input_mode mode,
                                              const ush_layer_rect *rects, uint32_t count);
ush_status ush_layer_surface_commit(ush_layer_surface *surface);

/* A rounded box to blur behind, in logical surface coordinates. */
typedef struct ush_layer_blur_shape {
    ush_layer_rect rect;
    int32_t radius;
} ush_layer_blur_shape;

/* True when the compositor offers ext_background_effect_v1 with blur (known after a second roundtrip). */
bool ush_layer_has_blur(const ush_layer *layer);
/* Asks the compositor to blur what lies behind SHAPES; its strength stays the user's choice. COUNT 0
 * withdraws the request, which returns the surface to the compositor's own rules. Unchanged shapes cost
 * nothing. Shows with the surface's next draw or commit. USH_ERR_UNAVAILABLE without compositor support. */
ush_status ush_layer_surface_set_blur(ush_layer_surface *surface, const ush_layer_blur_shape *shapes, uint32_t count);
bool ush_layer_surface_is_blurred(const ush_layer_surface *surface);

/* True while the compositor draws umber_glass_v1 (known after a second roundtrip). May change after any
 * dispatch: an application then redraws, with its own background when glass is gone. */
bool ush_layer_has_glass(const ush_layer *layer);
/* Asks the compositor to draw GLASS beneath SURFACE in place of its own blur. NULL or no shapes withdraws
 * it. Unchanged glass costs nothing. Shows with the surface's next draw or commit. USH_ERR_UNAVAILABLE
 * without compositor support. */
ush_status ush_layer_surface_set_glass(ush_layer_surface *surface, const ush_glass *glass);
bool ush_layer_surface_is_glass(const ush_layer_surface *surface);

ush_status ush_layer_surface_request_frame(ush_layer_surface *surface);
void ush_layer_surface_cancel_frame(ush_layer_surface *surface);
bool ush_layer_surface_frame_pending(const ush_layer_surface *surface);

/* Applies integer buffer scale when viewporter is unavailable; no-op when viewporter is active. */
ush_status ush_layer_surface_apply_buffer_scale(ush_layer_surface *surface, uint32_t scale_num);
ush_status ush_layer_surface_open_umber_target(ush_layer_surface *surface, umber_backend *backend, bool transparent,
                                               bool vsync, uint32_t scale_num, umber_target **out_target);
ush_status ush_layer_surface_resize_umber_target(ush_layer_surface *surface, umber_target *target, uint32_t scale_num);

ush_layer_cpu_config ush_layer_cpu_config_default(void);
/* Opens a wl_shm CPU target on SURFACE with native ARGB8888/XRGB8888 output and GPU-free text metrics. */
ush_status ush_layer_surface_open_cpu_target(ush_layer_surface *surface, const ush_layer_cpu_config *cfg,
                                             ush_layer_cpu_target **out_target);
ush_status ush_layer_cpu_target_resize(ush_layer_cpu_target *target, uint32_t scale_num);
ush_status ush_layer_cpu_target_draw(ush_layer_cpu_target *target, const umber_frame *frame);
ush_status ush_layer_cpu_target_draw_damaged(ush_layer_cpu_target *target, const umber_frame *frame,
                                             const umber_cpu_rect *damage, uint32_t damage_count);
void ush_layer_cpu_target_invalidate(ush_layer_cpu_target *target);
void ush_layer_cpu_target_shed(ush_layer_cpu_target *target);
/* Rebuilds rasterizer and measure core after shed; optional SURFACE rebinds a reopened layer surface. */
ush_status ush_layer_cpu_target_restore(ush_layer_cpu_target *target, ush_layer_surface *surface);
bool ush_layer_cpu_target_is_shed(const ush_layer_cpu_target *target);
umber *ush_layer_cpu_target_measure_core(ush_layer_cpu_target *target);
umber_cpu *ush_layer_cpu_target_cpu(ush_layer_cpu_target *target);
void ush_layer_cpu_target_stats(const ush_layer_cpu_target *target, ush_layer_cpu_stats *out_stats);
/* Starts async backdrop capture before first buffer attach; never blocks drawing the fallback frame. */
ush_status ush_layer_cpu_target_capture_backdrop(ush_layer_cpu_target *target, uint32_t timeout_ms,
                                                 ush_layer_capture_fn cb, void *user_data);
ush_status ush_layer_cpu_target_capture_backdrop_region(ush_layer_cpu_target *target,
                                                        const ush_layer_capture_config *cfg, ush_layer_capture_fn cb,
                                                        void *user_data);
int ush_layer_cpu_target_backdrop_timeout_ms(const ush_layer_cpu_target *target, uint64_t now_ms);
void ush_layer_cpu_target_check_backdrop_timeout(ush_layer_cpu_target *target, uint64_t now_ms);
/* Optionally waits up to MAX_WAIT_MS before first map so compositors that copy on repaint skip self-capture. */
ush_status ush_layer_cpu_target_wait_backdrop(ush_layer_cpu_target *target, uint32_t max_wait_ms);
ush_layer_capture_state ush_layer_cpu_target_backdrop_state(const ush_layer_cpu_target *target);
ush_layer_capture_protocol ush_layer_cpu_target_backdrop_protocol(const ush_layer_cpu_target *target);
bool ush_layer_cpu_target_has_backdrop(const ush_layer_cpu_target *target);
void ush_layer_cpu_target_clear_backdrop(ush_layer_cpu_target *target);
void ush_layer_cpu_target_close(ush_layer_cpu_target *target);

/* Committing a configured parent with strips and no render target attaches a 1x1 transparent buffer. */
ush_status ush_layer_strip_open(ush_layer_surface *parent, const ush_layer_strip_spec *spec, ush_layer_strip **out);
ush_status ush_layer_strip_update(ush_layer_strip *strip, const ush_layer_strip_spec *spec);
void ush_layer_strip_close(ush_layer_strip *strip);

uint32_t ush_layer_scale_pixels(uint32_t logical, uint32_t scale_num);
uint32_t ush_layer_rgba_to_premul_argb(uint32_t rgba);

#ifdef __cplusplus
}
#endif

#endif
