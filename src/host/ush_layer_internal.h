#ifndef USH_LAYER_INTERNAL_H
#define USH_LAYER_INTERNAL_H

#include "ush_glass_internal.h"

#include <umber-shell/layer.h>

#include <stdint.h>

enum {
    USH_WL_MARSHAL_FLAG_DESTROY = 1,

    USH_WL_DISPLAY_SYNC = 0,
    USH_WL_DISPLAY_GET_REGISTRY = 1,
    USH_WL_REGISTRY_BIND = 0,

    USH_WL_COMPOSITOR_CREATE_SURFACE = 0,
    USH_WL_COMPOSITOR_CREATE_REGION = 1,

    USH_WL_SURFACE_DESTROY = 0,
    USH_WL_SURFACE_ATTACH = 1,
    USH_WL_SURFACE_DAMAGE = 2,
    USH_WL_SURFACE_FRAME = 3,
    USH_WL_SURFACE_SET_INPUT_REGION = 5,
    USH_WL_SURFACE_COMMIT = 6,
    USH_WL_SURFACE_SET_BUFFER_SCALE = 8,
    USH_WL_SURFACE_DAMAGE_BUFFER = 9,

    USH_WL_REGION_DESTROY = 0,
    USH_WL_REGION_ADD = 1,

    USH_WL_OUTPUT_RELEASE = 0,
    USH_WL_OUTPUT_MODE_CURRENT = 1,

    USH_WL_SUBCOMPOSITOR_DESTROY = 0,
    USH_WL_SUBCOMPOSITOR_GET_SUBSURFACE = 1,

    USH_WL_SUBSURFACE_DESTROY = 0,
    USH_WL_SUBSURFACE_SET_POSITION = 1,
    USH_WL_SUBSURFACE_SET_SYNC = 4,

    USH_WL_SHM_CREATE_POOL = 0,
    USH_WL_SHM_POOL_CREATE_BUFFER = 0,
    USH_WL_SHM_POOL_DESTROY = 1,
    USH_WL_BUFFER_DESTROY = 0,
    USH_WL_SHM_FORMAT_ARGB8888 = 0,
    USH_WL_SHM_FORMAT_XRGB8888 = 1,
    USH_WL_SHM_FORMAT_XBGR8888 = 0x34324258,
    USH_WL_SHM_FORMAT_ABGR8888 = 0x34324241,
    USH_WL_SHM_FORMAT_RGBA8888 = 0x34324152,
    USH_WL_SHM_FORMAT_BGRA8888 = 0x34324142,
    USH_WL_SHM_FORMAT_RGBX8888 = 0x34325852,
    USH_WL_SHM_FORMAT_BGRX8888 = 0x34325842,

    USH_WL_SEAT_GET_POINTER = 0,
    USH_WL_SEAT_GET_KEYBOARD = 1,
    USH_WL_SEAT_RELEASE = 3,
    USH_WL_SEAT_CAP_POINTER = 1,
    USH_WL_SEAT_CAP_KEYBOARD = 2,
    USH_WL_POINTER_RELEASE = 1,
    USH_WL_KEYBOARD_RELEASE = 0,
    USH_WL_KEYBOARD_KEYMAP_XKB_V1 = 1,
    USH_WL_KEYBOARD_STATE_RELEASED = 0,
    USH_WL_KEYBOARD_STATE_PRESSED = 1,
    USH_WL_KEYBOARD_STATE_REPEATED = 2,

    USH_ZWLR_SHELL_GET_LAYER_SURFACE = 0,
    USH_ZWLR_SHELL_DESTROY = 1,

    USH_ZWLR_SURFACE_SET_SIZE = 0,
    USH_ZWLR_SURFACE_SET_ANCHOR = 1,
    USH_ZWLR_SURFACE_SET_EXCLUSIVE_ZONE = 2,
    USH_ZWLR_SURFACE_SET_MARGIN = 3,
    USH_ZWLR_SURFACE_SET_KEYBOARD = 4,
    USH_ZWLR_SURFACE_ACK_CONFIGURE = 6,
    USH_ZWLR_SURFACE_DESTROY = 7,

    USH_WP_VIEWPORTER_DESTROY = 0,
    USH_WP_VIEWPORTER_GET_VIEWPORT = 1,
    USH_WP_VIEWPORT_DESTROY = 0,
    USH_WP_VIEWPORT_SET_DESTINATION = 2,

    USH_WP_FRAC_MGR_DESTROY = 0,
    USH_WP_FRAC_MGR_GET_SCALE = 1,
    USH_WP_FRAC_SCALE_DESTROY = 0,

    USH_ZXDG_OUTPUT_MGR_DESTROY = 0,
    USH_ZXDG_OUTPUT_MGR_GET_XDG_OUTPUT = 1,
    USH_ZXDG_OUTPUT_DESTROY = 0,

    USH_WP_CURSOR_MGR_DESTROY = 0,
    USH_WP_CURSOR_MGR_GET_POINTER = 1,
    USH_WP_CURSOR_DEV_DESTROY = 0,
    USH_WP_CURSOR_DEV_SET_SHAPE = 1,

    USH_EXT_OUTPUT_SRC_MGR_CREATE_SOURCE = 0,
    USH_EXT_OUTPUT_SRC_MGR_DESTROY = 1,
    USH_EXT_CAPTURE_SRC_DESTROY = 0,

    USH_EXT_COPY_MGR_CREATE_SESSION = 0,
    USH_EXT_COPY_MGR_CREATE_CURSOR_SESSION = 1,
    USH_EXT_COPY_MGR_DESTROY = 2,

    USH_EXT_COPY_SESSION_CREATE_FRAME = 0,
    USH_EXT_COPY_SESSION_DESTROY = 1,

    USH_EXT_COPY_FRAME_DESTROY = 0,
    USH_EXT_COPY_FRAME_ATTACH_BUFFER = 1,
    USH_EXT_COPY_FRAME_DAMAGE_BUFFER = 2,
    USH_EXT_COPY_FRAME_CAPTURE = 3,

    USH_WLR_SCREENCOPY_MGR_CAPTURE_OUTPUT = 0,
    USH_WLR_SCREENCOPY_MGR_CAPTURE_OUTPUT_REGION = 1,
    USH_WLR_SCREENCOPY_MGR_DESTROY = 2,

    USH_WLR_SCREENCOPY_FRAME_COPY = 0,
    USH_WLR_SCREENCOPY_FRAME_DESTROY = 1,
    USH_WLR_SCREENCOPY_FRAME_COPY_WITH_DAMAGE = 2,
    USH_WLR_SCREENCOPY_FLAG_Y_INVERT = 1,

    USH_LAYER_OUTPUT_NAME_CAP = 128,
    USH_LAYER_CAPTURE_DEFAULT_TIMEOUT_MS = 250,
};

typedef struct ush_wl_iface ush_wl_iface;

typedef struct ush_wl_msg {
    const char *name;
    const char *signature;
    const ush_wl_iface **types;
} ush_wl_msg;

struct ush_wl_iface {
    const char *name;
    int version;
    int method_count;
    const ush_wl_msg *methods;
    int event_count;
    const ush_wl_msg *events;
};

typedef struct ush_wl_api {
    void *lib;
    void *(*display_connect)(const char *name);
    void (*display_disconnect)(void *display);
    int (*display_get_fd)(void *display);
    int (*display_roundtrip)(void *display);
    int (*display_flush)(void *display);
    int (*display_dispatch_pending)(void *display);
    int (*display_prepare_read)(void *display);
    void (*display_cancel_read)(void *display);
    int (*display_read_events)(void *display);
    int (*proxy_add_listener)(void *proxy, void (**impl)(void), void *data);
    uint32_t (*proxy_get_version)(void *proxy);
    void *(*proxy_marshal_flags)(void *proxy, uint32_t opcode, const ush_wl_iface *iface, uint32_t version,
                                 uint32_t flags, ...);
    void (*proxy_destroy)(void *proxy);
    const ush_wl_iface *registry_iface;
    const ush_wl_iface *compositor_iface;
    const ush_wl_iface *surface_iface;
    const ush_wl_iface *region_iface;
    const ush_wl_iface *callback_iface;
    const ush_wl_iface *output_iface;
    const ush_wl_iface *subcompositor_iface;
    const ush_wl_iface *subsurface_iface;
    const ush_wl_iface *shm_iface;
    const ush_wl_iface *shm_pool_iface;
    const ush_wl_iface *buffer_iface;
    const ush_wl_iface *seat_iface;
    const ush_wl_iface *pointer_iface;
    const ush_wl_iface *keyboard_iface;
} ush_wl_api;

typedef struct ush_xkb_api {
    void *lib;
    void *(*context_new)(uint32_t flags);
    void (*context_unref)(void *ctx);
    void *(*keymap_new_from_buffer)(void *ctx, const char *buf, size_t len, uint32_t format, uint32_t flags);
    void (*keymap_unref)(void *keymap);
    int (*keymap_key_repeats)(void *keymap, uint32_t key);
    void *(*state_new)(void *keymap);
    void (*state_unref)(void *state);
    uint32_t (*state_update_mask)(void *state, uint32_t dep_mods, uint32_t lat_mods, uint32_t loc_mods,
                                  uint32_t dep_layout, uint32_t lat_layout, uint32_t loc_layout);
    uint32_t (*state_key_get_one_sym)(void *state, uint32_t key);
    int (*state_key_get_utf8)(void *state, uint32_t key, char *buf, size_t size);
    int (*state_mod_name_is_active)(void *state, const char *name, uint32_t type);
} ush_xkb_api;

typedef struct ush_wl_registry_cb {
    void (*global)(void *data, void *registry, uint32_t name, const char *interface, uint32_t version);
    void (*global_remove)(void *data, void *registry, uint32_t name);
} ush_wl_registry_cb;

typedef struct ush_wl_callback_cb {
    void (*done)(void *data, void *callback, uint32_t callback_data);
} ush_wl_callback_cb;

typedef struct ush_wl_output_cb {
    void (*geometry)(void *data, void *output, int32_t x, int32_t y, int32_t phys_w, int32_t phys_h, int32_t subpixel,
                     const char *make, const char *model, int32_t transform);
    void (*mode)(void *data, void *output, uint32_t flags, int32_t w, int32_t h, int32_t refresh);
    void (*done)(void *data, void *output);
    void (*scale)(void *data, void *output, int32_t factor);
    void (*name)(void *data, void *output, const char *name);
    void (*description)(void *data, void *output, const char *desc);
} ush_wl_output_cb;

typedef struct ush_wl_surface_cb {
    void (*enter)(void *data, void *surface, void *output);
    void (*leave)(void *data, void *surface, void *output);
    void (*preferred_scale)(void *data, void *surface, int32_t factor);
    void (*preferred_transform)(void *data, void *surface, uint32_t transform);
} ush_wl_surface_cb;

typedef struct ush_wl_layer_surface_cb {
    void (*configure)(void *data, void *layer_surface, uint32_t serial, uint32_t width, uint32_t height);
    void (*closed)(void *data, void *layer_surface);
} ush_wl_layer_surface_cb;

typedef struct ush_wl_frac_scale_cb {
    void (*preferred_scale)(void *data, void *frac, uint32_t scale);
} ush_wl_frac_scale_cb;

typedef struct ush_wl_seat_cb {
    void (*capabilities)(void *data, void *seat, uint32_t capabilities);
    void (*name)(void *data, void *seat, const char *name);
} ush_wl_seat_cb;

typedef struct ush_wl_pointer_cb {
    void (*enter)(void *data, void *pointer, uint32_t serial, void *surface, int32_t sx, int32_t sy);
    void (*leave)(void *data, void *pointer, uint32_t serial, void *surface);
    void (*motion)(void *data, void *pointer, uint32_t time_ms, int32_t sx, int32_t sy);
    void (*button)(void *data, void *pointer, uint32_t serial, uint32_t time_ms, uint32_t button, uint32_t state);
    void (*axis)(void *data, void *pointer, uint32_t time_ms, uint32_t axis, int32_t value);
    void (*frame)(void *data, void *pointer);
    void (*axis_source)(void *data, void *pointer, uint32_t source);
    void (*axis_stop)(void *data, void *pointer, uint32_t time_ms, uint32_t axis);
    void (*axis_discrete)(void *data, void *pointer, uint32_t axis, int32_t discrete);
} ush_wl_pointer_cb;

typedef struct ush_wl_buffer_cb {
    void (*release)(void *data, void *buffer);
} ush_wl_buffer_cb;

typedef struct ush_wl_keyboard_cb {
    void (*keymap)(void *data, void *keyboard, uint32_t format, int32_t fd, uint32_t size);
    void (*enter)(void *data, void *keyboard, uint32_t serial, void *surface, void *keys);
    void (*leave)(void *data, void *keyboard, uint32_t serial, void *surface);
    void (*key)(void *data, void *keyboard, uint32_t serial, uint32_t time_ms, uint32_t key, uint32_t state);
    void (*modifiers)(void *data, void *keyboard, uint32_t serial, uint32_t depressed, uint32_t latched,
                      uint32_t locked, uint32_t group);
    void (*repeat_info)(void *data, void *keyboard, int32_t rate, int32_t delay);
} ush_wl_keyboard_cb;

typedef struct ush_wl_xdg_output_cb {
    void (*logical_position)(void *data, void *xdg_output, int32_t x, int32_t y);
    void (*logical_size)(void *data, void *xdg_output, int32_t width, int32_t height);
    void (*done)(void *data, void *xdg_output);
    void (*name)(void *data, void *xdg_output, const char *name);
    void (*description)(void *data, void *xdg_output, const char *desc);
} ush_wl_xdg_output_cb;

typedef struct ush_wl_ext_session_cb {
    void (*buffer_size)(void *data, void *session, uint32_t width, uint32_t height);
    void (*shm_format)(void *data, void *session, uint32_t format);
    void (*dmabuf_device)(void *data, void *session, void *device);
    void (*dmabuf_format)(void *data, void *session, uint32_t format, void *modifiers);
    void (*done)(void *data, void *session);
    void (*stopped)(void *data, void *session);
} ush_wl_ext_session_cb;

typedef struct ush_wl_ext_frame_cb {
    void (*transform)(void *data, void *frame, uint32_t transform);
    void (*damage)(void *data, void *frame, int32_t x, int32_t y, int32_t width, int32_t height);
    void (*presentation_time)(void *data, void *frame, uint32_t tv_sec_hi, uint32_t tv_sec_lo, uint32_t tv_nsec);
    void (*ready)(void *data, void *frame);
    void (*failed)(void *data, void *frame, uint32_t reason);
} ush_wl_ext_frame_cb;

typedef struct ush_wl_wlr_frame_cb {
    void (*buffer)(void *data, void *frame, uint32_t format, uint32_t width, uint32_t height, uint32_t stride);
    void (*flags)(void *data, void *frame, uint32_t flags);
    void (*ready)(void *data, void *frame, uint32_t tv_sec_hi, uint32_t tv_sec_lo, uint32_t tv_nsec);
    void (*failed)(void *data, void *frame);
    void (*damage)(void *data, void *frame, uint32_t x, uint32_t y, uint32_t width, uint32_t height);
    void (*linux_dmabuf)(void *data, void *frame, uint32_t format, uint32_t width, uint32_t height);
    void (*buffer_done)(void *data, void *frame);
} ush_wl_wlr_frame_cb;

typedef struct ush_layer_proto {
    const ush_wl_iface *types[38];
    ush_wl_msg shell_reqs[2];
    ush_wl_iface shell_iface;
    ush_wl_msg lsurf_reqs[9];
    ush_wl_msg lsurf_evts[2];
    ush_wl_iface lsurf_iface;
    ush_wl_msg vp_mgr_reqs[2];
    ush_wl_iface vp_mgr_iface;
    ush_wl_msg vp_reqs[3];
    ush_wl_iface vp_iface;
    ush_wl_msg frac_mgr_reqs[2];
    ush_wl_iface frac_mgr_iface;
    ush_wl_msg frac_reqs[1];
    ush_wl_msg frac_evts[1];
    ush_wl_iface frac_iface;
    ush_wl_msg xdg_out_mgr_reqs[2];
    ush_wl_iface xdg_out_mgr_iface;
    ush_wl_msg xdg_out_reqs[1];
    ush_wl_msg xdg_out_evts[5];
    ush_wl_iface xdg_out_iface;
    ush_wl_msg cursor_mgr_reqs[3];
    ush_wl_iface cursor_mgr_iface;
    ush_wl_msg cursor_dev_reqs[2];
    ush_wl_iface cursor_dev_iface;
    ush_wl_msg ext_out_src_mgr_reqs[2];
    ush_wl_iface ext_out_src_mgr_iface;
    ush_wl_msg ext_src_reqs[1];
    ush_wl_iface ext_src_iface;
    ush_wl_msg ext_copy_mgr_reqs[3];
    ush_wl_iface ext_copy_mgr_iface;
    ush_wl_msg ext_cursor_sess_reqs[2];
    ush_wl_msg ext_cursor_sess_evts[4];
    ush_wl_iface ext_cursor_sess_iface;
    ush_wl_msg ext_sess_reqs[2];
    ush_wl_msg ext_sess_evts[6];
    ush_wl_iface ext_sess_iface;
    ush_wl_msg ext_frame_reqs[4];
    ush_wl_msg ext_frame_evts[5];
    ush_wl_iface ext_frame_iface;
    ush_wl_msg wlr_sc_mgr_reqs[3];
    ush_wl_iface wlr_sc_mgr_iface;
    ush_wl_msg wlr_sc_frame_reqs[3];
    ush_wl_msg wlr_sc_frame_evts[7];
    ush_wl_iface wlr_sc_frame_iface;
} ush_layer_proto;

typedef struct ush_wl_blur_mgr_cb {
    void (*capabilities)(void *data, void *manager, uint32_t flags);
} ush_wl_blur_mgr_cb;

typedef struct ush_layer_blur_proto {
    const ush_wl_iface *types[4];
    ush_wl_msg mgr_reqs[2];
    ush_wl_msg mgr_evts[1];
    ush_wl_iface mgr_iface;
    ush_wl_msg effect_reqs[2];
    ush_wl_iface effect_iface;
    ush_wl_blur_mgr_cb mgr_cb;
} ush_layer_blur_proto;

typedef struct ush_layer_output {
    struct ush_layer_output *next;
    ush_layer *layer;
    void *proxy;
    void *xdg_output;
    uint32_t global_name;
    int32_t scale;
    int32_t transform;
    int32_t mode_w;
    int32_t mode_h;
    int32_t refresh_mhz;
    int32_t logical_x;
    int32_t logical_y;
    uint32_t logical_w;
    uint32_t logical_h;
    bool has_logical_pos;
    bool has_logical_size;
    char name[USH_LAYER_OUTPUT_NAME_CAP];
} ush_layer_output;

typedef struct ush_layer_entered {
    struct ush_layer_entered *next;
    ush_layer_output *output;
} ush_layer_entered;

struct ush_layer {
    ush_wl_api wl;
    ush_xkb_api xkb;
    ush_layer_proto proto;
    ush_layer_blur_proto blur;
    ush_glass_client glass;
    ush_wl_registry_cb reg_cb;
    ush_wl_callback_cb sync_cb;
    ush_wl_callback_cb frame_cb;
    ush_wl_output_cb output_cb;
    ush_wl_xdg_output_cb xdg_output_cb;
    ush_wl_surface_cb surface_cb;
    ush_wl_layer_surface_cb layer_surface_cb;
    ush_wl_frac_scale_cb frac_cb;
    ush_wl_seat_cb seat_cb;
    ush_wl_pointer_cb pointer_cb;
    ush_wl_keyboard_cb keyboard_cb;
    ush_wl_buffer_cb buffer_cb;

    void *display;
    void *registry;
    void *compositor;
    void *shell;
    void *viewporter;
    void *frac_mgr;
    void *xdg_output_mgr;
    void *cursor_shape_mgr;
    void *cursor_shape_dev;
    void *ext_output_src_mgr;
    void *ext_copy_mgr;
    void *wlr_screencopy_mgr;
    void *blur_mgr;
    uint32_t blur_capabilities;
    void *subcompositor;
    void *shm;
    void *seat;
    void *pointer;
    void *keyboard;
    void *sync_callback;
    bool sync_complete;
    bool outputs_bound_since_roundtrip;

    void *xkb_ctx;
    void *xkb_keymap;
    void *xkb_state;
    uint32_t kbd_mods;

    ush_layer_output *outputs;
    ush_layer_output *removed_outputs;
    ush_layer_surface *surfaces;
    ush_layer_capture *captures;

    ush_layer_surface *pointer_focus;
    double pointer_x;
    double pointer_y;
    bool axis_pending[2];
    uint32_t axis_time[2];
    double axis_value[2];
    int32_t axis_discrete[2];
    ush_layer_pointer_fn pointer_fn;
    void *pointer_user_data;

    ush_layer_surface *keyboard_focus;
    ush_layer_key_fn keyboard_fn;
    void *keyboard_user_data;

    int32_t repeat_rate;
    uint32_t repeat_delay_ms;
    bool repeat_active;
    bool repeat_scheduled;
    uint32_t repeat_keycode;
    uint64_t repeat_press_mono_ms;
    uint64_t repeat_next_ms;
    ush_layer_key_event repeat_event;
    bool has_last_now_ms;
    uint64_t last_now_ms;
    uint64_t last_mono_ms;
};

struct ush_layer_surface {
    struct ush_layer_surface *next;
    ush_layer *layer;
    void *wl_surface;
    void *zwlr_surface;
    void *viewport;
    void *frac_scale;
    void *frame_callback;
    void *blur_effect;
    ush_layer_blur_shape blur_shapes[USH_LAYER_MAX_BLUR_SHAPES];
    uint32_t blur_count;
    bool blur_staged; /* a blur change awaits the next commit */
    ush_glass_slot glass;

    uint32_t requested_w;
    uint32_t requested_h;
    uint32_t configured_w;
    uint32_t configured_h;
    uint32_t anchor;
    ush_layer_margins margins;
    ush_layer_geometry applied_geom;
    ush_layer_geometry pending_geom;
    bool has_pending_geom; /* pending_geom awaits the draw that presents it */
    bool client_sized; /* size comes from request_geometry, not from configure */
    uint32_t fractional_scale;
    int32_t preferred_scale;
    bool configured;
    bool closed;
    bool dirty;
    ush_layer_output *configured_output;
    ush_layer_entered *entered;
    ush_layer_cpu_target *cpu_targets;
    ush_layer_surface *parent; /* set for a child surface (synchronized wl_subsurface) */
    void *child_subsurface;
    bool has_umber_target;
    size_t strip_count;
    void *strip_parent_buf;
    bool strip_parent_attached;
    uint32_t strip_parent_dst_w;
    uint32_t strip_parent_dst_h;
};

struct ush_layer_strip {
    ush_layer_surface *parent;
    void *wl_surface;
    void *wl_subsurface;
    void *viewport;
    void *wl_buffer;
    uint32_t buf_w;
    uint32_t buf_h;
    uint32_t argb;
    ush_layer_strip_spec spec;
    bool counted;
};

bool ush_layer_internal_load_wl(ush_wl_api *wl);
void ush_layer_internal_unload_wl(ush_wl_api *wl);
void ush_layer_internal_init_proto(ush_layer *layer);
int ush_layer_internal_add_listener(const ush_wl_api *wl, void *proxy, const void *cb_struct, void *data);
void ush_layer_internal_free_outputs(ush_layer *layer, ush_layer_output **list);
void *ush_layer_internal_find_output_proxy(const ush_layer *layer, const char *name);
ush_layer_output *ush_layer_internal_find_output_by_name(const ush_layer *layer, const char *name);
void ush_layer_internal_drop_output_refs(ush_layer *layer, const ush_layer_output *output);
ush_status ush_layer_internal_make_shm_buffer(ush_layer *layer, uint32_t width, uint32_t height, uint32_t argb,
                                              void **out_buffer);
void ush_layer_internal_init_blur(ush_layer *layer);
bool ush_layer_internal_bind_blur(ush_layer *layer, void *registry, uint32_t name, const char *interface);
void ush_layer_internal_unbind_blur(ush_layer *layer);
void ush_layer_internal_drop_blur(ush_layer_surface *surface);
void ush_layer_internal_init_keyboard(ush_layer *layer);
void ush_layer_internal_destroy_keyboard(ush_layer *layer);
void ush_layer_internal_cancel_repeat(ush_layer *layer);
void ush_layer_internal_destroy_cursor_dev(ush_layer *layer);
ush_layer_surface *ush_layer_internal_find_surface_by_wl(const ush_layer *layer, const void *wl_surface);
void ush_layer_internal_detach_cpu_targets(ush_layer_surface *surface);
bool ush_layer_internal_surface_needs_commit(const ush_layer_surface *surface);
void ush_layer_internal_surface_stage_present(ush_layer_surface *surface, uint32_t logical_w, uint32_t logical_h,
                                              uint32_t scale_num);
bool ush_layer_internal_output_logical_size(const ush_layer_output *out, uint32_t *out_w, uint32_t *out_h);
void ush_layer_internal_close_all_captures(ush_layer *layer);
void ush_layer_internal_drop_capture_output(ush_layer *layer, const ush_layer_output *output);

#endif
