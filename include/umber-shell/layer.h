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

#include <umber.h>
#include <umber/cpu.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ush_layer ush_layer;
typedef struct ush_layer_surface ush_layer_surface;
typedef struct ush_layer_strip ush_layer_strip;
typedef struct ush_layer_cpu_target ush_layer_cpu_target;

enum {
    USH_LAYER_SCALE_UNIT = 120,
    USH_LAYER_MAX_INPUT_RECTS = 16,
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
    double axis_value;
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
    uint32_t pixel_width;
    uint32_t pixel_height;
    uint32_t scale_num;
    bool shed;
} ush_layer_cpu_stats;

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

ush_status ush_layer_surface_set_margin(ush_layer_surface *surface, ush_layer_margins margins);
ush_status ush_layer_surface_set_size(ush_layer_surface *surface, uint32_t width, uint32_t height);
ush_status ush_layer_surface_set_anchor(ush_layer_surface *surface, uint32_t anchor);
ush_status ush_layer_surface_set_keyboard_interactivity(ush_layer_surface *surface, ush_layer_keyboard mode);
ush_status ush_layer_surface_set_input_region(ush_layer_surface *surface, ush_layer_input_mode mode,
                                              const ush_layer_rect *rects, uint32_t count);
ush_status ush_layer_surface_commit(ush_layer_surface *surface);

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
void ush_layer_cpu_target_close(ush_layer_cpu_target *target);

ush_status ush_layer_strip_open(ush_layer_surface *parent, const ush_layer_strip_spec *spec, ush_layer_strip **out);
ush_status ush_layer_strip_update(ush_layer_strip *strip, const ush_layer_strip_spec *spec);
void ush_layer_strip_close(ush_layer_strip *strip);

uint32_t ush_layer_scale_pixels(uint32_t logical, uint32_t scale_num);
uint32_t ush_layer_rgba_to_premul_argb(uint32_t rgba);

#ifdef __cplusplus
}
#endif

#endif
