#ifndef UMBER_SHELL_CONTROLS_H
#define UMBER_SHELL_CONTROLS_H

/*
 * umber-shell desktop controls C11/C++26 interface (`libush_controls.a`).
 *
 * Standing defaults (in addition to `common.h`):
 * - UAX #29 grapheme and word segmentation delegate directly to `<umber.h>`.
 * - Owned collections allocate storage on demand. Caller-buffer table layout
 *   and the marquee, tooltip, and modality states require no heap storage.
 * - `ush_password` holds no plaintext in snapshots, refuses clipboard export
 *   with `USH_ERR_DENIED`, and wipes backing storage with `ush_secure_zero`.
 * - Pointer ops (`ush_text_measure_ops`, `ush_clipboard_ops`) may be NULL where
 *   noted; when `ush_text_measure_ops` is NULL, single-line fallback geometry
 *   uses fixed grapheme advance.
 */

#include <gishur.h>
#include <umber-shell/common.h>
#include <umber.h>

#ifdef __cplusplus
extern "C" {
#endif

#define USH_MOD_NONE UINT32_C(0)
#define USH_MOD_SHIFT (UINT32_C(1) << 0)
#define USH_MOD_CTRL (UINT32_C(1) << 1)
#define USH_MOD_ALT (UINT32_C(1) << 2)
#define USH_MOD_SUPER (UINT32_C(1) << 3)

#define USH_SCROLL_WHEEL_STEP_PX 192.0
#define USH_SCROLL_CALM_WHEEL_STEP_PX 144.0
#define USH_SCROLL_DEFAULT_MAX_STEPS 32U
#define USH_SCROLL_FRICTION_PER_SEC 10.0
#define USH_SCROLL_STOP_SEC 0.30
#define USH_SCROLL_INITIAL_NUDGE 0.008
#define USH_SCROLL_MIN_STEP_PX 0.25

#define USH_OVERLAY_SB_GHOST_ZONE 16.0f
#define USH_OVERLAY_SB_HANDLE_W 10.0f
#define USH_OVERLAY_SB_IDLE_W 2.0f
#define USH_OVERLAY_SB_HANDLE_RAD 4.0f
#define USH_OVERLAY_SB_MIN_LEN 28.0f

#define USH_WL_CONTENT_HINT_HIDDEN_TEXT UINT32_C(0x40)
#define USH_WL_CONTENT_HINT_SENSITIVE_DATA UINT32_C(0x80)
#define USH_WL_CONTENT_PURPOSE_PASSWORD UINT32_C(8)

enum {
    USH_NUMERIC_TEXT_CAP = 64,
    USH_NUMERIC_NOTE_CAP = 192,
};

typedef enum ush_key {
    USH_KEY_NONE = 0,
    USH_KEY_BACKSPACE,
    USH_KEY_DELETE,
    USH_KEY_LEFT,
    USH_KEY_RIGHT,
    USH_KEY_UP,
    USH_KEY_DOWN,
    USH_KEY_HOME,
    USH_KEY_END,
    USH_KEY_ENTER,
    USH_KEY_SPACE,
    USH_KEY_ESCAPE,
    USH_KEY_TAB,
    USH_KEY_A,
    USH_KEY_C,
    USH_KEY_V,
    USH_KEY_X,
    USH_KEY_Y,
    USH_KEY_Z,
    USH_KEY_PLUS,
    USH_KEY_MINUS,
    USH_KEY_PAGE_UP,
    USH_KEY_PAGE_DOWN,
} ush_key;

enum {
    USH_KEY_COUNT = USH_KEY_PAGE_DOWN + 1,
};

typedef struct ush_key_event {
    ush_key key;
    uint32_t mods;
} ush_key_event;

typedef struct ush_text_input ush_text_input;
typedef struct ush_text_area ush_text_area;
typedef struct ush_scroll ush_scroll;
typedef struct ush_selection ush_selection;
typedef struct ush_table_columns ush_table_columns;

typedef struct ush_text_measure_ops {
    bool (*hit)(void *userdata, const char *text, uint32_t length, float x, umber_text_hit_result *out);
    bool (*caret)(void *userdata, const char *text, uint32_t length, uint32_t byte_offset, umber_text_caret_rect *out);
    uint32_t (*selection_rects)(void *userdata, const char *text, uint32_t length, uint32_t start_byte,
                                uint32_t end_byte, umber_text_sel_rect *out_rects, uint32_t capacity);
    void *userdata;
} ush_text_measure_ops;

typedef struct ush_text_measure_umber_ctx {
    umber *core;
    float size;
    int weight;
    uint32_t family;
} ush_text_measure_umber_ctx;

typedef struct ush_clipboard_ops {
    ush_status (*get_text)(void *userdata, char **out_utf8, size_t *out_len);
    ush_status (*set_text)(void *userdata, const char *utf8, size_t len);
    void (*free_text)(void *userdata, char *utf8);
    void *userdata;
} ush_clipboard_ops;

/* Non-elidable memory wipe safe to call on NULL when len == 0. */
void ush_secure_zero(void *ptr, size_t len);

/* Builds measure ops forwarding directly to umber_text_hit/caret/selection_rects. */
ush_text_measure_ops ush_text_measure_ops_from_umber(ush_text_measure_umber_ctx *ctx);

/* Text input lifecycle and queries. */
ush_status ush_text_input_open(ush_text_input **out);
void ush_text_input_close(ush_text_input *ti);

ush_text_view ush_text_input_text(const ush_text_input *ti);
size_t ush_text_input_caret(const ush_text_input *ti);
size_t ush_text_input_anchor(const ush_text_input *ti);
float ush_text_input_scroll_x(const ush_text_input *ti);
bool ush_text_input_is_focused(const ush_text_input *ti);
bool ush_text_input_has_selection(const ush_text_input *ti);
void ush_text_input_selection_range(const ush_text_input *ti, size_t *out_start, size_t *out_end);
uint64_t ush_text_input_caret_reset_ms(const ush_text_input *ti);

/* Text input editing, scrolling, IME preedit, undo/redo, clipboard, and events. */
ush_status ush_text_input_set_text(ush_text_input *ti, const char *utf8, size_t len);
ush_status ush_text_input_clear(ush_text_input *ti, bool *out_changed);
void ush_text_input_select_all(ush_text_input *ti);
void ush_text_input_set_focused(ush_text_input *ti, bool focused, uint64_t now_ms);
void ush_text_input_ensure_caret_visible(ush_text_input *ti, float viewport_w, const ush_text_measure_ops *ops);

ush_status ush_text_input_insert_utf8(ush_text_input *ti, const char *utf8, size_t len, uint64_t now_ms,
                                      float viewport_w, const ush_text_measure_ops *ops, bool *out_changed);
ush_status ush_text_input_set_preedit(ush_text_input *ti, const char *preedit, size_t preedit_len, int32_t cursor_cp,
                                      int32_t sel_len_cp, float viewport_w, const ush_text_measure_ops *ops,
                                      bool *out_changed);
void ush_text_input_clear_preedit(ush_text_input *ti);
ush_text_view ush_text_input_preedit(const ush_text_input *ti);
size_t ush_text_input_preedit_cursor_byte(const ush_text_input *ti);

/* Allocates composed text (text with preedit spliced at caret); caller frees *out_utf8. */
ush_status ush_text_input_compose_alloc(const ush_text_input *ti, char **out_utf8, size_t *out_len,
                                        size_t *out_preedit_start, size_t *out_preedit_end, size_t *out_caret_byte);

/* Deletes up to before_bytes before and after_bytes after the caret (Wayland IME hook). */
ush_status ush_text_input_delete_around(ush_text_input *ti, size_t before_bytes, size_t after_bytes, uint64_t now_ms,
                                        float viewport_w, const ush_text_measure_ops *ops, bool *out_changed);

ush_status ush_text_input_undo(ush_text_input *ti, uint64_t now_ms, float viewport_w, const ush_text_measure_ops *ops,
                               bool *out_changed);
ush_status ush_text_input_redo(ush_text_input *ti, uint64_t now_ms, float viewport_w, const ush_text_measure_ops *ops,
                               bool *out_changed);
ush_status ush_text_input_copy(const ush_text_input *ti, const ush_clipboard_ops *clip);
ush_status ush_text_input_cut(ush_text_input *ti, const ush_clipboard_ops *clip, uint64_t now_ms, float viewport_w,
                              const ush_text_measure_ops *ops, bool *out_changed);
ush_status ush_text_input_paste(ush_text_input *ti, const ush_clipboard_ops *clip, uint64_t now_ms, float viewport_w,
                                const ush_text_measure_ops *ops, bool *out_changed);

bool ush_text_input_handle_key(ush_text_input *ti, ush_key_event event, const ush_clipboard_ops *clip, uint64_t now_ms,
                               float viewport_w, const ush_text_measure_ops *ops, bool *out_text_changed);
bool ush_text_input_mouse_down(ush_text_input *ti, float local_x, float viewport_w, bool shift, uint64_t now_ms,
                               const ush_text_measure_ops *ops);
bool ush_text_input_mouse_move(ush_text_input *ti, float local_x, float viewport_w, const ush_text_measure_ops *ops);
bool ush_text_input_mouse_up(ush_text_input *ti);

/* Wrapped multiline text area with per-line layout cache, undo/redo, and vertical scroll. */
typedef struct ush_text_area_ops {
    umber_extent (*measure)(void *userdata, const char *text, uint32_t length, float wrap, uint32_t *breaks,
                            uint32_t capacity);
    bool (*hit)(void *userdata, const char *text, uint32_t length, float x, umber_text_hit_result *out);
    bool (*caret)(void *userdata, const char *text, uint32_t length, uint32_t byte_offset, umber_text_caret_rect *out);
    uint32_t (*selection_rects)(void *userdata, const char *text, uint32_t length, uint32_t start_byte,
                                uint32_t end_byte, umber_text_sel_rect *out_rects, uint32_t capacity);
    void *userdata;
} ush_text_area_ops;

typedef struct ush_text_area_line {
    size_t byte_start;
    size_t byte_end; /* Exclusive; omits any trailing '\n'. */
    float y; /* Content-space top Y offset in px. */
    float height;
    float width;
    bool hard_break; /* True when followed by '\n' or end of document. */
} ush_text_area_line;

/* Builds multiline measure ops forwarding to umber_measure and umber_text_* helpers. */
ush_text_area_ops ush_text_area_ops_from_umber(ush_text_measure_umber_ctx *ctx);

ush_status ush_text_area_open(ush_text_area **out);
void ush_text_area_close(ush_text_area *ta);

ush_text_view ush_text_area_text(const ush_text_area *ta);
size_t ush_text_area_caret(const ush_text_area *ta);
size_t ush_text_area_anchor(const ush_text_area *ta);
bool ush_text_area_has_selection(const ush_text_area *ta);
void ush_text_area_selection_range(const ush_text_area *ta, size_t *out_start, size_t *out_end);
bool ush_text_area_is_focused(const ush_text_area *ta);
uint64_t ush_text_area_caret_reset_ms(const ush_text_area *ta);
float ush_text_area_scroll_y(const ush_text_area *ta);
void ush_text_area_set_scroll_y(ush_text_area *ta, float scroll_y, float viewport_h);
float ush_text_area_content_height(const ush_text_area *ta);

ush_status ush_text_area_set_text(ush_text_area *ta, const char *utf8, size_t len);
ush_status ush_text_area_clear(ush_text_area *ta, bool *out_changed);
void ush_text_area_select_all(ush_text_area *ta);
void ush_text_area_set_focused(ush_text_area *ta, bool focused, uint64_t now_ms);
void ush_text_area_ensure_layout(ush_text_area *ta, float viewport_w, const ush_text_area_ops *ops);
void ush_text_area_ensure_caret_visible(ush_text_area *ta, float viewport_w, float viewport_h,
                                        const ush_text_area_ops *ops);

ush_status ush_text_area_insert_utf8(ush_text_area *ta, const char *utf8, size_t len, uint64_t now_ms, float viewport_w,
                                     float viewport_h, const ush_text_area_ops *ops, bool *out_changed);
ush_status ush_text_area_undo(ush_text_area *ta, uint64_t now_ms, float viewport_w, float viewport_h,
                              const ush_text_area_ops *ops, bool *out_changed);
ush_status ush_text_area_redo(ush_text_area *ta, uint64_t now_ms, float viewport_w, float viewport_h,
                              const ush_text_area_ops *ops, bool *out_changed);
ush_status ush_text_area_copy(const ush_text_area *ta, const ush_clipboard_ops *clip);
ush_status ush_text_area_cut(ush_text_area *ta, const ush_clipboard_ops *clip, uint64_t now_ms, float viewport_w,
                             float viewport_h, const ush_text_area_ops *ops, bool *out_changed);
ush_status ush_text_area_paste(ush_text_area *ta, const ush_clipboard_ops *clip, uint64_t now_ms, float viewport_w,
                               float viewport_h, const ush_text_area_ops *ops, bool *out_changed);

/* Returns false for Ctrl+Enter so callers can bind submit separately. */
bool ush_text_area_handle_key(ush_text_area *ta, ush_key_event event, const ush_clipboard_ops *clip, uint64_t now_ms,
                              float viewport_w, float viewport_h, const ush_text_area_ops *ops, bool *out_text_changed);
bool ush_text_area_mouse_down(ush_text_area *ta, float local_x, float local_y, float viewport_w, float viewport_h,
                              bool shift, uint64_t now_ms, const ush_text_area_ops *ops);
bool ush_text_area_mouse_move(ush_text_area *ta, float local_x, float local_y, float viewport_w, float viewport_h,
                              const ush_text_area_ops *ops);
bool ush_text_area_mouse_up(ush_text_area *ta);
bool ush_text_area_scroll_wheel(ush_text_area *ta, float delta_y, float viewport_h);

/* Layout queries: line_at reports content-space Y; caret_rect and selection_rects report viewport-relative rects. */
size_t ush_text_area_line_count(const ush_text_area *ta);
bool ush_text_area_line_at(const ush_text_area *ta, size_t index, ush_text_area_line *out_line);
bool ush_text_area_caret_rect(ush_text_area *ta, float viewport_w, const ush_text_area_ops *ops, ush_rect *out_rect);
size_t ush_text_area_selection_rects(ush_text_area *ta, float viewport_w, float viewport_h,
                                     const ush_text_area_ops *ops, ush_rect *out_rects, size_t capacity);

/* Password control with caller-owned secret backing buffer and SDL3/Wayland metadata. */
typedef struct ush_password_input_hints {
    const char *sdl_type_prop;
    int64_t sdl_type_value;
    const char *sdl_autocorrect_prop;
    bool sdl_autocorrect_value;
    const char *sdl_capitalization_prop;
    int64_t sdl_capitalization_value;
    const char *sdl_multiline_prop;
    bool sdl_multiline_value;
    uint32_t wayland_content_hint;
    uint32_t wayland_content_purpose;
} ush_password_input_hints;

typedef struct ush_password {
    char *backing_buf;
    size_t backing_cap;
    size_t byte_len;
    size_t caret_byte;
    size_t anchor_byte;
    bool focused;
    bool reveal;
} ush_password;

typedef struct ush_password_snapshot {
    bool is_protected;
    bool focused;
    bool revealed;
    uint32_t masked_length;
    uint32_t caret_index;
    uint32_t sel_start;
    uint32_t sel_end;
} ush_password_snapshot;

ush_password_input_hints ush_password_input_hints_default(void);
ush_status ush_password_init(ush_password *pw, char *backing_buf, size_t backing_cap);
void ush_password_clear(ush_password *pw);
void ush_password_deinit(ush_password *pw);
void ush_password_set_focused(ush_password *pw, bool focused);
void ush_password_set_reveal(ush_password *pw, bool reveal);

ush_status ush_password_insert_utf8(ush_password *pw, const char *utf8, size_t len);
ush_status ush_password_backspace(ush_password *pw);
ush_status ush_password_delete(ush_password *pw);
ush_status ush_password_move_left(ush_password *pw, bool extend_selection);
ush_status ush_password_move_right(ush_password *pw, bool extend_selection);
ush_status ush_password_move_home(ush_password *pw, bool extend_selection);
ush_status ush_password_move_end(ush_password *pw, bool extend_selection);
ush_status ush_password_select_all(ush_password *pw);

/* Copy and cut refuse plaintext export (USH_ERR_DENIED); cut deletes selection first. */
ush_status ush_password_copy(const ush_password *pw);
ush_status ush_password_cut(ush_password *pw);
ush_status ush_password_handle_key(ush_password *pw, ush_key_event event);

uint32_t ush_password_grapheme_count(const ush_password *pw);
ush_status ush_password_format_masked(const ush_password *pw, char *out_buf, size_t cap, size_t *out_len);
ush_status ush_password_snapshot_read(const ush_password *pw, ush_password_snapshot *out_snap);

/* Smooth wheel glide physics and overlay scrollbar. */
typedef enum ush_scroll_axis {
    USH_SCROLL_AXIS_VERTICAL = 0,
    USH_SCROLL_AXIS_HORIZONTAL = 1,
} ush_scroll_axis;

typedef struct ush_overlay_scrollbar_metrics {
    float ghost_zone_px;
    float handle_thickness_px;
    float idle_thickness_px; /* Idle visual thickness for the renderer. */
    float min_length_px;
    double fade_delay_sec;
    double fade_duration_sec;
} ush_overlay_scrollbar_metrics;

typedef struct ush_overlay_scrollbar {
    bool hovered;
    bool dragging;
    float drag_start_y;
    double drag_start_val;
    float drag_track;
    ush_rect last_viewport;
    double last_max_scroll;
    double last_page_h;
} ush_overlay_scrollbar;

double ush_scroll_step_progress(double friction_per_sec, double stop_sec, double elapsed_sec);
ush_status ush_scroll_open(ush_scroll **out);
void ush_scroll_close(ush_scroll *sc);
void ush_scroll_set_physics(ush_scroll *sc, double friction_per_sec, double stop_sec);
/* Zero leaves wheel bursts uncapped. A new cap applies on the next accepted wheel step. */
void ush_scroll_set_max_steps(ush_scroll *sc, size_t max_steps);
void ush_scroll_cancel(ush_scroll *sc);
bool ush_scroll_is_active(const ush_scroll *sc);
double ush_scroll_position(const ush_scroll *sc);
double ush_scroll_pending_distance(const ush_scroll *sc);

bool ush_scroll_apply_wheel(ush_scroll *sc, double *io_pos, double delta_px, bool immediate, double max_scroll,
                            double now_ms);
bool ush_scroll_advance(ush_scroll *sc, double *io_pos, double dt_sec, double max_scroll);
bool ush_scroll_tick(ush_scroll *sc, double *io_pos, double max_scroll, double now_ms);

/* One zero-initialized control per scroll axis. Only explicit user pulses can start a paging sequence.
 * PASSIVE covers open, resize, reflow, restore and programmatic motion. It and REVERSE cancel pending followup.
 * TOWARD_END includes snapped steps and attempts at a clamped edge, even with zero scroll range. */
typedef enum ush_paging_event {
    USH_PAGING_PASSIVE = 0,
    USH_PAGING_TOWARD_END,
    USH_PAGING_REVERSE,
    USH_PAGING_MANUAL,
} ush_paging_event;

typedef struct ush_paging_input {
    uint64_t content_id; /* Stable across appends. Changes reset the control on update. */
    double remaining_px; /* Nonnegative distance from the current position to the end of the scroll range. */
    double viewport_px;
    double velocity_px_per_sec; /* Positive toward the end, zero if unavailable. */
    bool has_more; /* Continuation available, independent of flight status. */
    double lead_viewports; /* Base lookahead in viewports (<= 0 uses default 0.75). */
    double max_lead_viewports; /* Velocity-scaled lead cap in viewports (<= 0 uses default 2.0). */
} ush_paging_input;

typedef struct ush_paging {
    uint64_t content_id;
    uint64_t serial;
    bool in_flight;
    bool followup;
    bool blocked;
} ush_paging;

/* Invalidate outstanding tickets on close or replacement, even when reusing a content ID. */
void ush_paging_reset(ush_paging *paging, uint64_t content_id);

/* A nonzero return from update or settle reserves a single request. Busy pulses coalesce.
 * The lead is 0.75 viewport plus 250 ms of endward travel, capped at two viewports.
 * MANUAL bypasses geometry and failure suppression for one request. All requests require has_more. */
uint64_t ush_paging_update(ush_paging *paging, const ush_paging_input *input, ush_paging_event event);

/* Settle each ticket with its content ID and fresh post-append geometry. Stale completions are ignored.
 * Only successful progress still within the lead permits one automatic followup per sequence.
 * Pass false on dispatch failure, error or no progress to suppress automatic requests until MANUAL or reset. */
uint64_t ush_paging_settle(ush_paging *paging, const ush_paging_input *input, uint64_t ticket, bool progressed);

void ush_overlay_scrollbar_init(ush_overlay_scrollbar *sb);
void ush_overlay_scrollbar_set_layout(ush_overlay_scrollbar *sb, ush_rect viewport, double max_scroll, double page_h);
bool ush_overlay_scrollbar_handle_rect(ush_rect viewport, double scroll_y, double max_scroll, double page_h,
                                       ush_rect *out_handle);
bool ush_overlay_scrollbar_in_ghost_zone(ush_rect viewport, double max_scroll, float mx, float my);
bool ush_overlay_scrollbar_mouse_down(ush_overlay_scrollbar *sb, ush_scroll *sc, double *io_pos, float mx, float my);
bool ush_overlay_scrollbar_mouse_move(ush_overlay_scrollbar *sb, ush_scroll *sc, double *io_pos, float mx, float my,
                                      bool left_held, bool *out_redraw);
bool ush_overlay_scrollbar_mouse_up(ush_overlay_scrollbar *sb);

ush_overlay_scrollbar_metrics ush_overlay_scrollbar_metrics_default(void);
/* Supply the same axis for layout and events. Layout stores the viewport in scroll-axis coordinates.
 * Metrics may be NULL for defaults. Event handlers may receive NULL for sc and out_redraw.
 */
void ush_overlay_scrollbar_set_layout_axis(ush_overlay_scrollbar *sb, ush_rect viewport, double max_scroll,
                                           double page_extent, ush_scroll_axis axis);
bool ush_overlay_scrollbar_handle_rect_axis(ush_rect viewport, double position, double max_scroll, double page_extent,
                                            ush_scroll_axis axis, const ush_overlay_scrollbar_metrics *metrics,
                                            ush_rect *out_handle);
bool ush_overlay_scrollbar_in_ghost_zone_axis(ush_rect viewport, double max_scroll, float mx, float my,
                                              ush_scroll_axis axis, const ush_overlay_scrollbar_metrics *metrics);
bool ush_overlay_scrollbar_mouse_down_axis(ush_overlay_scrollbar *sb, ush_scroll *sc, double *io_pos, float mx,
                                           float my, ush_scroll_axis axis,
                                           const ush_overlay_scrollbar_metrics *metrics);
bool ush_overlay_scrollbar_mouse_move_axis(ush_overlay_scrollbar *sb, ush_scroll *sc, double *io_pos, float mx,
                                           float my, bool left_held, ush_scroll_axis axis,
                                           const ush_overlay_scrollbar_metrics *metrics, bool *out_redraw);
float ush_overlay_scrollbar_fade_alpha(bool hovered, bool dragging, double idle_sec,
                                       const ush_overlay_scrollbar_metrics *metrics);

/* Uncapped multi-selection set with Shift range, Ctrl toggle, and anchor tracking. */
ush_status ush_selection_open(ush_selection **out);
void ush_selection_close(ush_selection *sel);
ush_status ush_selection_click(ush_selection *sel, size_t index, size_t item_count, uint32_t mods);
ush_status ush_selection_select_all(ush_selection *sel, size_t item_count);
void ush_selection_clear(ush_selection *sel);
bool ush_selection_contains(const ush_selection *sel, size_t index);
size_t ush_selection_count(const ush_selection *sel);
const size_t *ush_selection_indices(const ush_selection *sel, size_t *out_count);
bool ush_selection_anchor(const ush_selection *sel, size_t *out_anchor);
bool ush_selection_focus(const ush_selection *sel, size_t *out_focus);

/* Owned table columns with integer layout provided by Gishur. */
typedef struct ush_table_col_spec {
    const char *key;
    const char *label;
    float preferred_width;
    float min_width;
    gishur_track_priority priority;
    uint32_t drop_rank;
    bool absorber;
    bool visible;
    bool right_align;
} ush_table_col_spec;

typedef struct ush_table_col_layout {
    size_t col_index;
    float x;
    float width;
} ush_table_col_layout;

ush_status ush_table_columns_open(ush_table_columns **out);
void ush_table_columns_close(ush_table_columns *tc);
ush_status ush_table_columns_add(ush_table_columns *tc, const ush_table_col_spec *spec);
size_t ush_table_columns_count(const ush_table_columns *tc);
bool ush_table_columns_get(const ush_table_columns *tc, size_t index, ush_table_col_spec *out_spec);
bool ush_table_columns_find_key(const ush_table_columns *tc, const char *key, size_t *out_index);
ush_status ush_table_columns_set_visible(ush_table_columns *tc, size_t index, bool visible);
ush_status ush_table_columns_swap(ush_table_columns *tc, size_t idx_a, size_t idx_b);
ush_status ush_table_columns_move(ush_table_columns *tc, size_t from_idx, size_t to_idx);
ush_status ush_table_columns_solve(ush_table_columns *tc, float available_width, float gap, bool *out_needs_hscroll);
const ush_table_col_layout *ush_table_columns_solved(const ush_table_columns *tc, size_t *out_count);
bool ush_table_columns_hit_grip(const ush_table_columns *tc, float grip_half_px, float mx, size_t *out_vis_pos);
ush_status ush_table_columns_resize_pair(ush_table_columns *tc, size_t vis_pos, float delta_px, bool *out_changed);

/* Responsive column layout in display order. Role bits are caller-defined. */
typedef struct ush_table_col_item {
    float preferred_width;
    float min_width;
    gishur_track_priority priority;
    uint32_t drop_rank;
    uint32_t role_mask;
    bool absorber;
    bool visible;
    bool mandatory;
} ush_table_col_item;

typedef struct ush_table_solve_policy {
    uint32_t suppress_roles;
    float min_avail_net_px; /* Floor for drop decisions. */
    float min_col_floor_px;
    bool fallback_to_preferred_when_zero_width;
    bool proportional_shrink; /* Reduce widths beyond the first absorber shrink. */
    bool snap_integer_widths;
} ush_table_solve_policy;

ush_table_solve_policy ush_table_solve_policy_default(void);
/* out_layouts has room for count items and holds the compact visible prefix. The last absorber grows and shrinks first.
 * For count zero, items and out_layouts may be NULL. Policy and out_needs_hscroll may be NULL.
 */
ush_status ush_table_columns_solve_values(const ush_table_col_item *items, size_t count, float available_width,
                                          float gap, const ush_table_solve_policy *policy,
                                          ush_table_col_layout *out_layouts, size_t layout_capacity, size_t *out_count,
                                          bool *out_needs_hscroll);
/* Trades with the next visible column and stores both preferred widths. Pass the solve policy
 * to reuse its minimum width floor. Policy and out_changed may be NULL.
 */
ush_status ush_table_columns_trade_pair_values(ush_table_col_item *items, size_t item_count,
                                               ush_table_col_layout *layouts, size_t layout_count, size_t vis_pos,
                                               float delta_px, const ush_table_solve_policy *policy, bool *out_changed);
bool ush_table_columns_hit_grip_layouts(const ush_table_col_layout *layouts, size_t count, float gap,
                                        float grip_half_px, float mx, size_t *out_vis_pos);

/* Form controls: toggle, collision-aware select dropdown, clamped numeric stepper. */
typedef struct ush_toggle {
    uint64_t id;
    ush_text_view label;
    bool checked;
    bool focused;
} ush_toggle;

typedef struct ush_select {
    uint64_t id;
    ush_text_view label;
    const ush_text_view *options;
    size_t option_count;
    size_t selected_index;
    size_t highlighted_index;
    bool expanded;
    bool focused;
    bool popover_flipped;
} ush_select;

typedef enum ush_step_mode {
    USH_STEP_NORMAL = 0,
    USH_STEP_FINE,
    USH_STEP_COARSE,
} ush_step_mode;

typedef struct ush_numeric_config {
    uint64_t id;
    ush_text_view label;
    double initial_value;
    double min_value;
    double max_value;
    double step;
    double fine_step;
    double coarse_step;
    uint32_t precision;
    bool is_integer;
} ush_numeric_config;

typedef struct ush_numeric {
    uint64_t id;
    ush_text_view label;
    double value;
    double min_value;
    double max_value;
    double step;
    double fine_step;
    double coarse_step;
    uint32_t precision;
    bool is_integer;
    bool focused;
    bool editing;
    bool clamped;
    bool parse_error;
    uint32_t text_len;
    char text[USH_NUMERIC_TEXT_CAP];
    uint32_t clamp_note_len;
    char clamp_note[USH_NUMERIC_NOTE_CAP];
} ush_numeric;

ush_status ush_toggle_init(ush_toggle *toggle, uint64_t id, ush_text_view label, bool initial_checked);
void ush_toggle_set_focused(ush_toggle *toggle, bool focused);
void ush_toggle_set_checked(ush_toggle *toggle, bool checked);
bool ush_toggle_activate(ush_toggle *toggle);
bool ush_toggle_handle_key(ush_toggle *toggle, ush_key_event event);
bool ush_toggle_handle_pointer(ush_toggle *toggle, ush_rect hit_rect, float px, float py, bool pressed);

ush_status ush_select_init(ush_select *select, uint64_t id, ush_text_view label, const ush_text_view *options,
                           size_t option_count, size_t initial_index);
void ush_select_set_focused(ush_select *select, bool focused);
void ush_select_set_expanded(ush_select *select, bool expanded);
ush_status ush_select_place_popover(ush_select *select, ush_rect trigger, ush_rect viewport, float item_height,
                                    float padding_y, float gap, ush_rect *out_popover);
bool ush_select_handle_key(ush_select *select, ush_key_event event);
bool ush_select_handle_pointer(ush_select *select, ush_rect trigger_rect, ush_rect popover_rect,
                               const ush_rect *option_rects, size_t option_rect_count, float px, float py,
                               bool pressed);

ush_status ush_numeric_init(ush_numeric *numeric, const ush_numeric_config *config);
void ush_numeric_set_focused(ush_numeric *numeric, bool focused);
ush_status ush_numeric_set_value(ush_numeric *numeric, double requested);
ush_status ush_numeric_step(ush_numeric *numeric, int delta_steps, ush_step_mode mode);
ush_status ush_numeric_set_text(ush_numeric *numeric, const char *utf8, size_t len);
ush_status ush_numeric_insert_utf8(ush_numeric *numeric, const char *utf8, size_t len);
ush_status ush_numeric_backspace(ush_numeric *numeric);
ush_status ush_numeric_commit(ush_numeric *numeric);
void ush_numeric_cancel_edit(ush_numeric *numeric);
ush_status ush_numeric_handle_key(ush_numeric *numeric, ush_key_event event);
bool ush_numeric_handle_pointer(ush_numeric *numeric, ush_rect field_rect, ush_rect dec_rect, ush_rect inc_rect,
                                float px, float py, bool pressed);

/* Overflow ticker. Draw a second copy content_w + gap_px after the first for continuous laps. */
typedef struct ush_marquee_config {
    double start_dwell_sec;
    double end_dwell_sec;
    float velocity_px_per_sec;
    float min_velocity_px_per_sec;
    float gap_px;
    uint32_t max_laps; /* Zero runs continuously while engaged. */
} ush_marquee_config;

typedef struct ush_marquee {
    ush_marquee_config config;
    double elapsed_sec;
    float content_w;
    float viewport_w;
    float offset_x;
    uint32_t laps;
    bool hovered;
    bool focused;
    bool tap_active;
    bool reduced_motion;
    bool active;
} ush_marquee;

typedef struct ush_marquee_frame {
    float offset_x;
    bool active;
    bool needs_redraw;
} ush_marquee_frame;

ush_marquee_config ush_marquee_config_default(void);
/* Config may be NULL for defaults. */
ush_status ush_marquee_init(ush_marquee *m, const ush_marquee_config *config);
/* Reset when content identity changes. Width changes reset the lap on their own. */
void ush_marquee_reset(ush_marquee *m);
/* tapped is a pulse. It starts a run that can continue without hover or focus. */
void ush_marquee_set_engagement(ush_marquee *m, bool hovered, bool focused, bool tapped);
void ush_marquee_set_reduced_motion(ush_marquee *m, bool reduced_motion);
/* Active includes dwells. Redraw reports a change in offset or active state since the last tick. */
ush_marquee_frame ush_marquee_tick(ush_marquee *m, double dt_sec, float content_w, float viewport_w);

typedef enum ush_marquee_wake {
    USH_MARQUEE_IDLE = 0,
    USH_MARQUEE_REST,
    USH_MARQUEE_FRAME,
} ush_marquee_wake;

typedef struct ush_marquee_input {
    ush_marquee_config config;
    bool automatic; /* Start on overflow. Otherwise hover/focus holds indefinitely and a tap runs max_laps. */
    bool reduced_motion;
    uint64_t content_id; /* Includes occurrence, text and style, even at identical widths. */
    uint64_t visible_ns; /* Monotonic time excluding hidden intervals. */
    float content_w;
    float viewport_w;
    bool hovered;
    bool focused;
    bool tapped; /* Pulse. Held runs ignore taps. */
} ush_marquee_input;

typedef struct ush_marquee_run {
    ush_marquee motion;
    uint64_t content_id;
    uint64_t visible_ns;
    bool automatic;
    bool initialized;
} ush_marquee_run;

typedef struct ush_marquee_sample {
    float offset_x;
    float wrap_x; /* Second copy, relative to the same origin as offset_x. */
    bool active;
    bool needs_redraw;
    ush_marquee_wake wake;
    uint64_t wait_ns; /* Remaining dwell for REST. FRAME requests the next display frame. */
} ush_marquee_sample;

/* Zero one run per label. Sample on layout, engagement, motion preference changes and requested wakes.
 * Automatic runs obey max_laps. A fresh hover/focus or tap can replay a finished headline.
 * Width, content, policy and clock resets consume no prior time. A nonpositive viewport stops the run. */
ush_marquee_sample ush_marquee_update(ush_marquee_run *run, const ush_marquee_input *input);

typedef struct ush_overlay_stack ush_overlay_stack;

typedef enum ush_overlay_kind {
    USH_OVERLAY_MODAL = 0,
    USH_OVERLAY_POPOVER,
    USH_OVERLAY_MENU,
    USH_OVERLAY_TOOLTIP,
} ush_overlay_kind;

typedef struct ush_overlay_layer {
    uint64_t id;
    ush_overlay_kind kind;
    uint64_t opener_id;
    ush_rect bounds;
    bool blocks_input;
    bool dismiss_on_outside_click;
    bool suppress_background_hover;
    bool trap_focus;
} ush_overlay_layer;

typedef struct ush_overlay_dismissal {
    uint64_t id;
    uint64_t opener_id;
} ush_overlay_dismissal;

typedef enum ush_overlay_click_action {
    USH_OVERLAY_CLICK_PASS = 0,
    USH_OVERLAY_CLICK_HIT,
    USH_OVERLAY_CLICK_BLOCK,
    USH_OVERLAY_CLICK_DISMISS,
} ush_overlay_click_action;

typedef struct ush_overlay_click_result {
    ush_overlay_click_action action;
    uint64_t id;
    uint64_t opener_id; /* Set for dismissal. */
} ush_overlay_click_result;

typedef enum ush_overlay_escape_action {
    USH_OVERLAY_ESC_PASS = 0,
    USH_OVERLAY_ESC_CANCEL_IME,
    USH_OVERLAY_ESC_DISMISS,
} ush_overlay_escape_action;

ush_status ush_overlay_stack_open(ush_overlay_stack **out);
void ush_overlay_stack_close(ush_overlay_stack *st);
/* IDs are unique and nonzero. Zero opener_id means no focus restoration target. */
ush_status ush_overlay_stack_push(ush_overlay_stack *st, const ush_overlay_layer *layer);
bool ush_overlay_stack_pop(ush_overlay_stack *st, ush_overlay_dismissal *out_dismissal);
size_t ush_overlay_stack_count(const ush_overlay_stack *st);
/* Index zero is the bottom layer. */
bool ush_overlay_stack_get(const ush_overlay_stack *st, size_t index, ush_overlay_layer *out_layer);
bool ush_overlay_stack_set_bounds(ush_overlay_stack *st, uint64_t id, ush_rect bounds);
/* Route from the top down. A passive tooltip is transparent. An outside dismissal consumes the
 * click and closes the matched layer and all layers above it.
 */
ush_overlay_click_result ush_overlay_stack_click(ush_overlay_stack *st, float x, float y);
bool ush_overlay_stack_suppresses_background_hover(const ush_overlay_stack *st);
/* Returns the topmost reachable focus trap ID, or zero. */
uint64_t ush_overlay_stack_focus_trap(const ush_overlay_stack *st);
/* IME cancellation leaves the stack intact. The optional output is set only on dismissal. */
ush_overlay_escape_action ush_overlay_stack_handle_escape(ush_overlay_stack *st, bool ime_composing,
                                                          ush_overlay_dismissal *out_dismissal);

typedef enum ush_overlay_side {
    USH_OVERLAY_BELOW = 0,
    USH_OVERLAY_ABOVE,
    USH_OVERLAY_RIGHT,
    USH_OVERLAY_LEFT,
} ush_overlay_side;

typedef struct ush_overlay_size {
    float width;
    float height;
} ush_overlay_size;

/* Align to the anchor's leading edge, flip if the other side has more room, and clip to the
 * chosen side and viewport. out_placed_side and out_flipped may be NULL.
 */
ush_status ush_overlay_place(ush_rect anchor, ush_overlay_size size, ush_rect viewport, ush_overlay_side preferred_side,
                             bool allow_flip, ush_rect *out_rect, ush_overlay_side *out_placed_side, bool *out_flipped);

/* Arrow navigation wraps. SIZE_MAX means no highlight. A NULL disabled array enables every item.
 * A handled key sets out_activate (if supplied) to true only for Enter or Space on an enabled highlight.
 */
bool ush_menu_nav_key(ush_key_event event, const bool *disabled, size_t count, size_t *io_highlight,
                      bool *out_activate);
/* Tab wraps through focusable IDs in caller order. An absent current ID starts at the first
 * entry for Tab or last for Shift+Tab. Call with the IDs belonging to the active trap.
 */
bool ush_focus_trap_step(ush_key_event event, const uint64_t *ids, size_t count, uint64_t current_id, uint64_t *out_id);

typedef struct ush_tooltip_config {
    uint64_t show_delay_ms;
    uint64_t warm_window_ms;
    uint64_t hide_delay_ms;
    bool reduced_motion; /* Omit the hide grace period. */
} ush_tooltip_config;

typedef struct ush_tooltip {
    ush_tooltip_config config;
    uint64_t key;
    uint64_t visible_key;
    uint64_t entered_ms;
    uint64_t left_ms;
    bool warm;
} ush_tooltip;

ush_tooltip_config ush_tooltip_config_default(void);
/* A zero key means no target. Config may be NULL for defaults. */
void ush_tooltip_init(ush_tooltip *tt, const ush_tooltip_config *config);
/* The caller supplies the hit-tested key. These events return true if visible_key changes. */
bool ush_tooltip_pointer_enter(ush_tooltip *tt, uint64_t key, uint64_t now_ms);
bool ush_tooltip_pointer_leave(ush_tooltip *tt, uint64_t now_ms);
bool ush_tooltip_pointer_move(ush_tooltip *tt, uint64_t key, uint64_t now_ms);
/* Each frame, check that the pending or displayed key still resolves to a valid anchor.
 * A stale key clears the dwell and hides immediately. Returns true if visible_key changes.
 */
bool ush_tooltip_revalidate(ush_tooltip *tt, bool key_still_present, uint64_t now_ms);

typedef struct ush_toast_stack ush_toast_stack;

typedef enum ush_toast_level {
    USH_TOAST_INFO = 0,
    USH_TOAST_SUCCESS,
    USH_TOAST_WARNING,
    USH_TOAST_ERROR,
} ush_toast_level;

typedef struct ush_toast_spec {
    ush_toast_level level;
    ush_text_view message;
    ush_text_view action_label;
    uint64_t action_tag;
    uint64_t ttl_ms; /* Zero persists until dismissal or action. */
} ush_toast_spec;

typedef struct ush_toast_view {
    uint64_t id;
    ush_toast_level level;
    ush_text_view message;
    ush_text_view action_label;
    uint64_t action_tag;
} ush_toast_view;

typedef struct ush_toast_action {
    uint64_t id;
    uint64_t action_tag;
} ush_toast_action;

/* The oldest toasts are visible first. Queued toast timers start when exposed. Zero max_visible
 * means unlimited. Pass monotonic timestamps to timed operations.
 */
ush_status ush_toast_stack_open(size_t max_visible, ush_toast_stack **out);
void ush_toast_stack_close(ush_toast_stack *st);
/* Copies text. A nonempty action label enables the action. out_id may be NULL. */
ush_status ush_toast_stack_push(ush_toast_stack *st, const ush_toast_spec *spec, uint64_t now_ms, uint64_t *out_id);
size_t ush_toast_stack_visible_count(const ush_toast_stack *st);
/* Returned text borrows stack storage until the toast is removed. */
bool ush_toast_stack_get_visible(const ush_toast_stack *st, size_t index, ush_toast_view *out_toast);
/* Expire visible, unhovered toasts and return the number removed. */
size_t ush_toast_stack_tick(ush_toast_stack *st, uint64_t now_ms);
bool ush_toast_stack_set_hovered(ush_toast_stack *st, uint64_t id, bool hovered, uint64_t now_ms);
bool ush_toast_stack_dismiss(ush_toast_stack *st, uint64_t id, uint64_t now_ms);
/* An action removes its visible toast. out_action may be NULL. */
bool ush_toast_stack_trigger_action(ush_toast_stack *st, uint64_t id, uint64_t now_ms, ush_toast_action *out_action);

typedef struct ush_focus_modality {
    bool keyboard;
} ush_focus_modality;

/* A zero-initialized modality shows rings only for focused text inputs. */
void ush_focus_modality_on_key(ush_focus_modality *fm);
void ush_focus_modality_on_pointer(ush_focus_modality *fm);
bool ush_focus_modality_show_ring(const ush_focus_modality *fm, bool is_text_input);

#ifdef __cplusplus
}
#endif

#endif
