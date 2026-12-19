#define _GNU_SOURCE

#include <umber-shell/layer.h>

#include <assert.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <wayland-server-core.h>
#include <wayland-server-protocol.h>

#define RGBA(r, g, b, a) ((uint32_t)(r) | ((uint32_t)(g) << 8U) | ((uint32_t)(b) << 16U) | ((uint32_t)(a) << 24U))

typedef struct mock_cap_server {
    struct wl_display *dpy;
    struct wl_event_loop *loop;
    char runtime_dir[64];
    char socket_name[64];
    int wake_pipe[2];
    pthread_t thread;
    pthread_mutex_t mu;
    bool running;

    bool offer_ext;
    bool offer_wlr;
    bool hold_ready;
    bool fail_next;
    uint32_t pending_release_ready;

    uint32_t out_mode_w;
    uint32_t out_mode_h;
    uint32_t out_logical_w;
    uint32_t out_logical_h;
    uint32_t frac_scale;
    uint32_t cap_format;
    uint32_t cap_transform;
    uint32_t wlr_flags;
    uint32_t wlr_reply_w;
    uint32_t wlr_reply_h;

    int surface_commits_with_buf;
    int ext_captures_started;
    int wlr_captures_started;
    bool capture_started_before_map;
    int32_t last_wlr_rx;
    int32_t last_wlr_ry;
    int32_t last_wlr_rw;
    int32_t last_wlr_rh;

    struct wl_resource *attached_buf;
    struct wl_resource *pending_ext_frame;
    struct wl_resource *pending_ext_buf;
    struct wl_resource *pending_wlr_frame;
    struct wl_resource *pending_wlr_buf;

    int last_buf_w;
    int last_buf_h;
    int last_buf_stride;
    uint8_t *last_pixels;
    size_t last_pixels_cap;
    size_t last_pixels_size;
} mock_cap_server;

static const struct wl_interface mock_lsurf_iface;
static const struct wl_interface mock_vp_iface;
static const struct wl_interface mock_frac_iface;
static const struct wl_interface mock_xdg_out_iface;
static const struct wl_interface mock_ext_src_iface;
static const struct wl_interface mock_ext_sess_iface;
static const struct wl_interface mock_ext_frame_iface;
static const struct wl_interface mock_wlr_frame_iface;

static const struct wl_interface *mock_null_types[] = {NULL, NULL, NULL, NULL, NULL, NULL};

static const struct wl_interface *mock_shell_types[] = {
    &mock_lsurf_iface, &wl_surface_interface, &wl_output_interface, NULL, NULL,
};
static const struct wl_message mock_shell_reqs[] = {
    {"get_layer_surface", "no?ous", mock_shell_types},
    {"destroy", "3", NULL},
};
static const struct wl_interface mock_shell_iface = {
    "zwlr_layer_shell_v1", 4, 2, mock_shell_reqs, 0, NULL,
};

static const struct wl_message mock_lsurf_reqs[] = {
    {"set_size", "uu", mock_null_types},
    {"set_anchor", "u", mock_null_types},
    {"set_exclusive_zone", "i", mock_null_types},
    {"set_margin", "iiii", mock_null_types},
    {"set_keyboard_interactivity", "u", mock_null_types},
    {"get_popup", "o", mock_null_types},
    {"ack_configure", "u", mock_null_types},
    {"destroy", "", NULL},
    {"set_layer", "2u", mock_null_types},
};
static const struct wl_message mock_lsurf_evts[] = {
    {"configure", "uuu", mock_null_types},
    {"closed", "", NULL},
};
static const struct wl_interface mock_lsurf_iface = {
    "zwlr_layer_surface_v1", 4, 9, mock_lsurf_reqs, 2, mock_lsurf_evts,
};

static const struct wl_interface *mock_vp_mgr_types[] = {&mock_vp_iface, &wl_surface_interface};
static const struct wl_message mock_vp_mgr_reqs[] = {
    {"destroy", "", NULL},
    {"get_viewport", "no", mock_vp_mgr_types},
};
static const struct wl_interface mock_vp_mgr_iface = {"wp_viewporter", 1, 2, mock_vp_mgr_reqs, 0, NULL};

static const struct wl_message mock_vp_reqs[] = {
    {"destroy", "", NULL},
    {"set_source", "ffff", mock_null_types},
    {"set_destination", "ii", mock_null_types},
};
static const struct wl_interface mock_vp_iface = {"wp_viewport", 1, 3, mock_vp_reqs, 0, NULL};

static const struct wl_interface *mock_frac_mgr_types[] = {&mock_frac_iface, &wl_surface_interface};
static const struct wl_message mock_frac_mgr_reqs[] = {
    {"destroy", "", NULL},
    {"get_fractional_scale", "no", mock_frac_mgr_types},
};
static const struct wl_interface mock_frac_mgr_iface = {
    "wp_fractional_scale_manager_v1", 1, 2, mock_frac_mgr_reqs, 0, NULL,
};

static const struct wl_message mock_frac_reqs[] = {{"destroy", "", NULL}};
static const struct wl_message mock_frac_evts[] = {{"preferred_scale", "u", mock_null_types}};
static const struct wl_interface mock_frac_iface = {
    "wp_fractional_scale_v1", 1, 1, mock_frac_reqs, 1, mock_frac_evts,
};

static const struct wl_interface *mock_xdg_mgr_types[] = {&mock_xdg_out_iface, &wl_output_interface};
static const struct wl_message mock_xdg_mgr_reqs[] = {
    {"destroy", "", NULL},
    {"get_xdg_output", "no", mock_xdg_mgr_types},
};
static const struct wl_interface mock_xdg_mgr_iface = {
    "zxdg_output_manager_v1", 3, 2, mock_xdg_mgr_reqs, 0, NULL,
};

static const struct wl_message mock_xdg_out_reqs[] = {{"destroy", "", NULL}};
static const struct wl_message mock_xdg_out_evts[] = {
    {"logical_position", "ii", mock_null_types},
    {"logical_size", "ii", mock_null_types},
    {"done", "", NULL},
    {"name", "2s", mock_null_types},
    {"description", "2s", mock_null_types},
};
static const struct wl_interface mock_xdg_out_iface = {
    "zxdg_output_v1", 3, 1, mock_xdg_out_reqs, 5, mock_xdg_out_evts,
};

static const struct wl_interface *mock_ext_src_mgr_types[] = {&mock_ext_src_iface, &wl_output_interface};
static const struct wl_message mock_ext_src_mgr_reqs[] = {
    {"create_source", "no", mock_ext_src_mgr_types},
    {"destroy", "", NULL},
};
static const struct wl_interface mock_ext_src_mgr_iface = {
    "ext_output_image_capture_source_manager_v1", 1, 2, mock_ext_src_mgr_reqs, 0, NULL,
};

static const struct wl_message mock_ext_src_reqs[] = {{"destroy", "", NULL}};
static const struct wl_interface mock_ext_src_iface = {
    "ext_image_capture_source_v1", 1, 1, mock_ext_src_reqs, 0, NULL,
};

static const struct wl_interface *mock_ext_mgr_types[] = {&mock_ext_sess_iface, &mock_ext_src_iface, NULL};
static const struct wl_message mock_ext_mgr_reqs[] = {
    {"create_session", "nou", mock_ext_mgr_types},
    {"create_pointer_cursor_session", "noo", mock_null_types},
    {"destroy", "", NULL},
};
static const struct wl_interface mock_ext_mgr_iface = {
    "ext_image_copy_capture_manager_v1", 1, 3, mock_ext_mgr_reqs, 0, NULL,
};

static const struct wl_interface *mock_ext_sess_types[] = {&mock_ext_frame_iface};
static const struct wl_message mock_ext_sess_reqs[] = {
    {"create_frame", "n", mock_ext_sess_types},
    {"destroy", "", NULL},
};
static const struct wl_message mock_ext_sess_evts[] = {
    {"buffer_size", "uu", mock_null_types},
    {"shm_format", "u", mock_null_types},
    {"dmabuf_device", "a", mock_null_types},
    {"dmabuf_format", "ua", mock_null_types},
    {"done", "", NULL},
    {"stopped", "", NULL},
};
static const struct wl_interface mock_ext_sess_iface = {
    "ext_image_copy_capture_session_v1", 1, 2, mock_ext_sess_reqs, 6, mock_ext_sess_evts,
};

static const struct wl_interface *mock_ext_frame_types[] = {&wl_buffer_interface};
static const struct wl_message mock_ext_frame_reqs[] = {
    {"destroy", "", NULL},
    {"attach_buffer", "o", mock_ext_frame_types},
    {"damage_buffer", "iiii", mock_null_types},
    {"capture", "", NULL},
};
static const struct wl_message mock_ext_frame_evts[] = {
    {"transform", "u", mock_null_types},
    {"damage", "iiii", mock_null_types},
    {"presentation_time", "uuu", mock_null_types},
    {"ready", "", NULL},
    {"failed", "u", mock_null_types},
};
static const struct wl_interface mock_ext_frame_iface = {
    "ext_image_copy_capture_frame_v1", 1, 4, mock_ext_frame_reqs, 5, mock_ext_frame_evts,
};

static const struct wl_interface *mock_wlr_mgr_types[] = {
    &mock_wlr_frame_iface, NULL, &wl_output_interface, NULL, NULL, NULL, NULL,
};
static const struct wl_message mock_wlr_mgr_reqs[] = {
    {"capture_output", "nio", mock_wlr_mgr_types},
    {"capture_output_region", "nioiiii", mock_wlr_mgr_types},
    {"destroy", "", NULL},
};
static const struct wl_interface mock_wlr_mgr_iface = {
    "zwlr_screencopy_manager_v1", 3, 3, mock_wlr_mgr_reqs, 0, NULL,
};

static const struct wl_interface *mock_wlr_frame_types[] = {&wl_buffer_interface};
static const struct wl_message mock_wlr_frame_reqs[] = {
    {"copy", "o", mock_wlr_frame_types},
    {"destroy", "", NULL},
    {"copy_with_damage", "2o", mock_wlr_frame_types},
};
static const struct wl_message mock_wlr_frame_evts[] = {
    {"buffer", "uuuu", mock_null_types},  {"flags", "u", mock_null_types},
    {"ready", "uuu", mock_null_types},    {"failed", "", NULL},
    {"damage", "2uuuu", mock_null_types}, {"linux_dmabuf", "3uuu", mock_null_types},
    {"buffer_done", "3", NULL},
};
static const struct wl_interface mock_wlr_frame_iface = {
    "zwlr_screencopy_frame_v1", 3, 3, mock_wlr_frame_reqs, 7, mock_wlr_frame_evts,
};

static uint32_t pattern_xrgb(uint32_t x, uint32_t y) {
    uint32_t r = (x * 3U + 17U) & 0xFFU;
    uint32_t g = (y * 5U + 41U) & 0xFFU;
    uint32_t b = ((x + y) * 2U + 73U) & 0xFFU;
    return UINT32_C(0xFF000000) | (r << 16U) | (g << 8U) | b;
}

static uint32_t encode_format(uint32_t xrgb, uint32_t fmt) {
    uint32_t r = (xrgb >> 16U) & 0xFFU;
    uint32_t g = (xrgb >> 8U) & 0xFFU;
    uint32_t b = xrgb & 0xFFU;
    if (fmt == WL_SHM_FORMAT_XBGR8888 || fmt == WL_SHM_FORMAT_ABGR8888) {
        return UINT32_C(0xFF000000) | (b << 16U) | (g << 8U) | r;
    }
    return xrgb;
}

static void fill_capture_buffer(struct wl_resource *buf_res, uint32_t fmt, uint32_t transform, uint32_t wlr_flags) {
    struct wl_shm_buffer *sb = wl_shm_buffer_get(buf_res);
    assert(sb != NULL);
    wl_shm_buffer_begin_access(sb);
    uint32_t w = (uint32_t)wl_shm_buffer_get_width(sb);
    uint32_t h = (uint32_t)wl_shm_buffer_get_height(sb);
    uint32_t stride = (uint32_t)wl_shm_buffer_get_stride(sb);
    uint8_t *data = wl_shm_buffer_get_data(sb);
    for (uint32_t y = 0U; y < h; y++) {
        for (uint32_t x = 0U; x < w; x++) {
            uint32_t ox = x;
            uint32_t oy = y;
            if (transform == 2U) {
                ox = w - 1U - x;
                oy = h - 1U - y;
            }
            if ((wlr_flags & 1U) != 0U) {
                oy = h - 1U - oy;
            }
            uint32_t px = encode_format(pattern_xrgb(ox, oy), fmt);
            memcpy(data + (size_t)y * (size_t)stride + (size_t)x * 4U, &px, 4U);
        }
    }
    wl_shm_buffer_end_access(sb);
}

static void complete_ext_frame(mock_cap_server *mc) {
    struct wl_resource *fr = mc->pending_ext_frame;
    struct wl_resource *buf = mc->pending_ext_buf;
    mc->pending_ext_frame = NULL;
    mc->pending_ext_buf = NULL;
    if (fr == NULL) {
        return;
    }
    if (mc->fail_next) {
        mc->fail_next = false;
        wl_resource_post_event(fr, 4U, 0U);
        return;
    }
    if (buf != NULL) {
        fill_capture_buffer(buf, mc->cap_format, mc->cap_transform, 0U);
    }
    wl_resource_post_event(fr, 0U, mc->cap_transform);
    wl_resource_post_event(fr, 3U);
}

static void complete_wlr_frame(mock_cap_server *mc) {
    struct wl_resource *fr = mc->pending_wlr_frame;
    struct wl_resource *buf = mc->pending_wlr_buf;
    mc->pending_wlr_frame = NULL;
    mc->pending_wlr_buf = NULL;
    if (fr == NULL) {
        return;
    }
    if (mc->fail_next) {
        mc->fail_next = false;
        wl_resource_post_event(fr, 3U);
        return;
    }
    if (buf != NULL) {
        fill_capture_buffer(buf, mc->cap_format, 0U, mc->wlr_flags);
    }
    wl_resource_post_event(fr, 1U, mc->wlr_flags);
    wl_resource_post_event(fr, 2U, 0U, 1U, 0U);
}

static void surf_destroy(struct wl_client *c, struct wl_resource *r) {
    (void)c;
    wl_resource_destroy(r);
}

static void surf_attach(struct wl_client *c, struct wl_resource *r, struct wl_resource *b, int32_t x, int32_t y) {
    (void)c;
    (void)x;
    (void)y;
    mock_cap_server *mc = wl_resource_get_user_data(r);
    pthread_mutex_lock(&mc->mu);
    mc->attached_buf = b;
    pthread_mutex_unlock(&mc->mu);
}

static void surf_damage(struct wl_client *c, struct wl_resource *r, int32_t x, int32_t y, int32_t w, int32_t h) {
    (void)c;
    (void)r;
    (void)x;
    (void)y;
    (void)w;
    (void)h;
}

static void surf_frame(struct wl_client *c, struct wl_resource *r, uint32_t cb) {
    (void)r;
    struct wl_resource *cr = wl_resource_create(c, &wl_callback_interface, 1, cb);
    wl_callback_send_done(cr, 1U);
    wl_resource_destroy(cr);
}

static void surf_noop_reg(struct wl_client *c, struct wl_resource *r, struct wl_resource *reg) {
    (void)c;
    (void)r;
    (void)reg;
}

static void surf_noop_i32(struct wl_client *c, struct wl_resource *r, int32_t v) {
    (void)c;
    (void)r;
    (void)v;
}

static void surf_commit(struct wl_client *c, struct wl_resource *r) {
    (void)c;
    mock_cap_server *mc = wl_resource_get_user_data(r);
    pthread_mutex_lock(&mc->mu);
    if (mc->attached_buf != NULL) {
        struct wl_shm_buffer *sb = wl_shm_buffer_get(mc->attached_buf);
        if (sb != NULL) {
            wl_shm_buffer_begin_access(sb);
            int w = wl_shm_buffer_get_width(sb);
            int h = wl_shm_buffer_get_height(sb);
            int stride = wl_shm_buffer_get_stride(sb);
            size_t total = (size_t)h * (size_t)stride;
            if (total > mc->last_pixels_cap) {
                uint8_t *grown = realloc(mc->last_pixels, total);
                assert(grown != NULL);
                mc->last_pixels = grown;
                mc->last_pixels_cap = total;
            }
            memcpy(mc->last_pixels, wl_shm_buffer_get_data(sb), total);
            mc->last_pixels_size = total;
            mc->last_buf_w = w;
            mc->last_buf_h = h;
            mc->last_buf_stride = stride;
            wl_shm_buffer_end_access(sb);
        }
        mc->surface_commits_with_buf++;
        wl_buffer_send_release(mc->attached_buf);
        mc->attached_buf = NULL;
    }
    pthread_mutex_unlock(&mc->mu);
}

static const struct wl_surface_interface mock_surface_impl = {
    .destroy = surf_destroy,
    .attach = surf_attach,
    .damage = surf_damage,
    .frame = surf_frame,
    .set_opaque_region = surf_noop_reg,
    .set_input_region = surf_noop_reg,
    .commit = surf_commit,
    .set_buffer_transform = surf_noop_i32,
    .set_buffer_scale = surf_noop_i32,
    .damage_buffer = surf_damage,
};

static void reg_destroy(struct wl_client *c, struct wl_resource *r) {
    (void)c;
    wl_resource_destroy(r);
}

static void reg_rect(struct wl_client *c, struct wl_resource *r, int32_t x, int32_t y, int32_t w, int32_t h) {
    (void)c;
    (void)r;
    (void)x;
    (void)y;
    (void)w;
    (void)h;
}

static const struct wl_region_interface mock_region_impl = {
    .destroy = reg_destroy,
    .add = reg_rect,
    .subtract = reg_rect,
};

static void comp_create_surface(struct wl_client *c, struct wl_resource *r, uint32_t id) {
    mock_cap_server *mc = wl_resource_get_user_data(r);
    struct wl_resource *sr = wl_resource_create(c, &wl_surface_interface, wl_resource_get_version(r), id);
    wl_resource_set_implementation(sr, &mock_surface_impl, mc, NULL);
}

static void comp_create_region(struct wl_client *c, struct wl_resource *r, uint32_t id) {
    (void)r;
    struct wl_resource *rr = wl_resource_create(c, &wl_region_interface, 1, id);
    wl_resource_set_implementation(rr, &mock_region_impl, NULL, NULL);
}

static const struct wl_compositor_interface mock_comp_impl = {
    .create_surface = comp_create_surface,
    .create_region = comp_create_region,
};

static void bind_compositor(struct wl_client *c, void *data, uint32_t ver, uint32_t id) {
    struct wl_resource *r = wl_resource_create(c, &wl_compositor_interface, (int)(ver < 4U ? ver : 4U), id);
    wl_resource_set_implementation(r, &mock_comp_impl, data, NULL);
}

static void output_release(struct wl_client *c, struct wl_resource *r) {
    (void)c;
    wl_resource_destroy(r);
}

static const struct wl_output_interface mock_output_impl = {.release = output_release};

static void bind_output(struct wl_client *c, void *data, uint32_t ver, uint32_t id) {
    mock_cap_server *mc = data;
    uint32_t v = ver < 4U ? ver : 4U;
    struct wl_resource *r = wl_resource_create(c, &wl_output_interface, (int)v, id);
    wl_resource_set_implementation(r, &mock_output_impl, mc, NULL);
    wl_output_send_geometry(r, 0, 0, 530, 300, 0, "Mock", "DP-2", 0);
    wl_output_send_mode(r, WL_OUTPUT_MODE_CURRENT, (int32_t)mc->out_mode_w, (int32_t)mc->out_mode_h, 60000);
    wl_output_send_scale(r, 1);
    if (v >= 4U) {
        wl_output_send_name(r, "DP-2");
    }
    wl_output_send_done(r);
}

typedef struct mock_xdg_out_impl_s {
    void (*destroy)(struct wl_client *c, struct wl_resource *r);
} mock_xdg_out_impl_s;

static void generic_destroy(struct wl_client *c, struct wl_resource *r) {
    (void)c;
    wl_resource_destroy(r);
}

static const mock_xdg_out_impl_s mock_xdg_out_impl = {.destroy = generic_destroy};

typedef struct mock_xdg_mgr_impl_s {
    void (*destroy)(struct wl_client *c, struct wl_resource *r);
    void (*get_xdg_output)(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *out);
} mock_xdg_mgr_impl_s;

static void xdg_mgr_get(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *out) {
    (void)out;
    mock_cap_server *mc = wl_resource_get_user_data(r);
    struct wl_resource *xr = wl_resource_create(c, &mock_xdg_out_iface, 3, id);
    wl_resource_set_implementation(xr, &mock_xdg_out_impl, mc, NULL);
    wl_resource_post_event(xr, 0U, 0, 0);
    wl_resource_post_event(xr, 1U, (int32_t)mc->out_logical_w, (int32_t)mc->out_logical_h);
    wl_resource_post_event(xr, 3U, "DP-2");
    wl_resource_post_event(xr, 2U);
}

static const mock_xdg_mgr_impl_s mock_xdg_mgr_impl = {.destroy = generic_destroy, .get_xdg_output = xdg_mgr_get};

static void bind_xdg_mgr(struct wl_client *c, void *data, uint32_t ver, uint32_t id) {
    (void)ver;
    struct wl_resource *r = wl_resource_create(c, &mock_xdg_mgr_iface, 3, id);
    wl_resource_set_implementation(r, &mock_xdg_mgr_impl, data, NULL);
}

typedef struct mock_lsurf_impl_s {
    void (*set_size)(struct wl_client *c, struct wl_resource *r, uint32_t w, uint32_t h);
    void (*set_anchor)(struct wl_client *c, struct wl_resource *r, uint32_t a);
    void (*set_ez)(struct wl_client *c, struct wl_resource *r, int32_t z);
    void (*set_margin)(struct wl_client *c, struct wl_resource *r, int32_t t, int32_t ri, int32_t b, int32_t l);
    void (*set_kb)(struct wl_client *c, struct wl_resource *r, uint32_t kb);
    void (*get_popup)(struct wl_client *c, struct wl_resource *r, struct wl_resource *p);
    void (*ack)(struct wl_client *c, struct wl_resource *r, uint32_t s);
    void (*destroy)(struct wl_client *c, struct wl_resource *r);
    void (*set_layer)(struct wl_client *c, struct wl_resource *r, uint32_t l);
} mock_lsurf_impl_s;

static void ls_set_size(struct wl_client *c, struct wl_resource *r, uint32_t w, uint32_t h) {
    (void)c;
    wl_resource_post_event(r, 0U, 2U, w, h);
}

static void ls_u32(struct wl_client *c, struct wl_resource *r, uint32_t v) {
    (void)c;
    (void)r;
    (void)v;
}

static void ls_i32(struct wl_client *c, struct wl_resource *r, int32_t v) {
    (void)c;
    (void)r;
    (void)v;
}

static void ls_margin(struct wl_client *c, struct wl_resource *r, int32_t t, int32_t ri, int32_t b, int32_t l) {
    (void)c;
    (void)r;
    (void)t;
    (void)ri;
    (void)b;
    (void)l;
}

static void ls_popup(struct wl_client *c, struct wl_resource *r, struct wl_resource *p) {
    (void)c;
    (void)r;
    (void)p;
}

static const mock_lsurf_impl_s mock_lsurf_impl = {
    .set_size = ls_set_size,
    .set_anchor = ls_u32,
    .set_ez = ls_i32,
    .set_margin = ls_margin,
    .set_kb = ls_u32,
    .get_popup = ls_popup,
    .ack = ls_u32,
    .destroy = generic_destroy,
    .set_layer = ls_u32,
};

typedef struct mock_shell_impl_s {
    void (*get_ls)(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *s,
                   struct wl_resource *o, uint32_t layer, const char *ns);
    void (*destroy)(struct wl_client *c, struct wl_resource *r);
} mock_shell_impl_s;

static void shell_get_ls(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *s,
                         struct wl_resource *o, uint32_t layer, const char *ns) {
    (void)s;
    (void)o;
    (void)layer;
    (void)ns;
    struct wl_resource *lr = wl_resource_create(c, &mock_lsurf_iface, wl_resource_get_version(r), id);
    wl_resource_set_implementation(lr, &mock_lsurf_impl, NULL, NULL);
    wl_resource_post_event(lr, 0U, 1U, 0U, 0U);
}

static const mock_shell_impl_s mock_shell_impl = {.get_ls = shell_get_ls, .destroy = generic_destroy};

static void bind_shell(struct wl_client *c, void *data, uint32_t ver, uint32_t id) {
    struct wl_resource *r = wl_resource_create(c, &mock_shell_iface, (int)ver, id);
    wl_resource_set_implementation(r, &mock_shell_impl, data, NULL);
}

typedef struct mock_vp_impl_s {
    void (*destroy)(struct wl_client *c, struct wl_resource *r);
    void (*set_src)(struct wl_client *c, struct wl_resource *r, wl_fixed_t x, wl_fixed_t y, wl_fixed_t w, wl_fixed_t h);
    void (*set_dst)(struct wl_client *c, struct wl_resource *r, int32_t w, int32_t h);
} mock_vp_impl_s;

static void vp_src(struct wl_client *c, struct wl_resource *r, wl_fixed_t x, wl_fixed_t y, wl_fixed_t w, wl_fixed_t h) {
    (void)c;
    (void)r;
    (void)x;
    (void)y;
    (void)w;
    (void)h;
}

static void vp_dst(struct wl_client *c, struct wl_resource *r, int32_t w, int32_t h) {
    (void)c;
    (void)r;
    (void)w;
    (void)h;
}

static const mock_vp_impl_s mock_vp_impl = {.destroy = generic_destroy, .set_src = vp_src, .set_dst = vp_dst};

typedef struct mock_vp_mgr_impl_s {
    void (*destroy)(struct wl_client *c, struct wl_resource *r);
    void (*get_vp)(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *s);
} mock_vp_mgr_impl_s;

static void vp_mgr_get(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *s) {
    (void)r;
    (void)s;
    struct wl_resource *vr = wl_resource_create(c, &mock_vp_iface, 1, id);
    wl_resource_set_implementation(vr, &mock_vp_impl, NULL, NULL);
}

static const mock_vp_mgr_impl_s mock_vp_mgr_impl = {.destroy = generic_destroy, .get_vp = vp_mgr_get};

static void bind_vp_mgr(struct wl_client *c, void *data, uint32_t ver, uint32_t id) {
    (void)ver;
    struct wl_resource *r = wl_resource_create(c, &mock_vp_mgr_iface, 1, id);
    wl_resource_set_implementation(r, &mock_vp_mgr_impl, data, NULL);
}

typedef struct mock_frac_mgr_impl_s {
    void (*destroy)(struct wl_client *c, struct wl_resource *r);
    void (*get_scale)(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *s);
} mock_frac_mgr_impl_s;

static void frac_mgr_get(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *s) {
    (void)s;
    mock_cap_server *mc = wl_resource_get_user_data(r);
    struct wl_resource *fr = wl_resource_create(c, &mock_frac_iface, 1, id);
    wl_resource_set_implementation(fr, &mock_xdg_out_impl, mc, NULL);
    wl_resource_post_event(fr, 0U, mc->frac_scale);
}

static const mock_frac_mgr_impl_s mock_frac_mgr_impl = {.destroy = generic_destroy, .get_scale = frac_mgr_get};

static void bind_frac_mgr(struct wl_client *c, void *data, uint32_t ver, uint32_t id) {
    (void)ver;
    struct wl_resource *r = wl_resource_create(c, &mock_frac_mgr_iface, 1, id);
    wl_resource_set_implementation(r, &mock_frac_mgr_impl, data, NULL);
}

typedef struct mock_ext_frame_impl_s {
    void (*destroy)(struct wl_client *c, struct wl_resource *r);
    void (*attach)(struct wl_client *c, struct wl_resource *r, struct wl_resource *buf);
    void (*damage)(struct wl_client *c, struct wl_resource *r, int32_t x, int32_t y, int32_t w, int32_t h);
    void (*capture)(struct wl_client *c, struct wl_resource *r);
} mock_ext_frame_impl_s;

static void ext_frame_on_destroy(struct wl_resource *r) {
    mock_cap_server *mc = wl_resource_get_user_data(r);
    pthread_mutex_lock(&mc->mu);
    if (mc->pending_ext_frame == r) {
        mc->pending_ext_frame = NULL;
        mc->pending_ext_buf = NULL;
    }
    pthread_mutex_unlock(&mc->mu);
}

static void ext_frame_attach(struct wl_client *c, struct wl_resource *r, struct wl_resource *buf) {
    (void)c;
    mock_cap_server *mc = wl_resource_get_user_data(r);
    pthread_mutex_lock(&mc->mu);
    mc->pending_ext_buf = buf;
    pthread_mutex_unlock(&mc->mu);
}

static void ext_frame_damage(struct wl_client *c, struct wl_resource *r, int32_t x, int32_t y, int32_t w, int32_t h) {
    (void)c;
    (void)r;
    (void)x;
    (void)y;
    (void)w;
    (void)h;
}

static void ext_frame_capture(struct wl_client *c, struct wl_resource *r) {
    (void)c;
    mock_cap_server *mc = wl_resource_get_user_data(r);
    pthread_mutex_lock(&mc->mu);
    mc->pending_ext_frame = r;
    if (!mc->hold_ready) {
        complete_ext_frame(mc);
    }
    pthread_mutex_unlock(&mc->mu);
}

static const mock_ext_frame_impl_s mock_ext_frame_impl = {
    .destroy = generic_destroy,
    .attach = ext_frame_attach,
    .damage = ext_frame_damage,
    .capture = ext_frame_capture,
};

typedef struct mock_ext_sess_impl_s {
    void (*create_frame)(struct wl_client *c, struct wl_resource *r, uint32_t id);
    void (*destroy)(struct wl_client *c, struct wl_resource *r);
} mock_ext_sess_impl_s;

static void ext_sess_create_frame(struct wl_client *c, struct wl_resource *r, uint32_t id) {
    mock_cap_server *mc = wl_resource_get_user_data(r);
    struct wl_resource *fr = wl_resource_create(c, &mock_ext_frame_iface, 1, id);
    wl_resource_set_implementation(fr, &mock_ext_frame_impl, mc, ext_frame_on_destroy);
}

static const mock_ext_sess_impl_s mock_ext_sess_impl = {
    .create_frame = ext_sess_create_frame,
    .destroy = generic_destroy,
};

typedef struct mock_ext_mgr_impl_s {
    void (*create_session)(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *src,
                           uint32_t opts);
    void (*create_cursor)(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *src,
                          struct wl_resource *ptr);
    void (*destroy)(struct wl_client *c, struct wl_resource *r);
} mock_ext_mgr_impl_s;

static void ext_mgr_create_session(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *src,
                                   uint32_t opts) {
    (void)src;
    assert(opts == 0U);
    mock_cap_server *mc = wl_resource_get_user_data(r);
    pthread_mutex_lock(&mc->mu);
    mc->ext_captures_started++;
    if (mc->surface_commits_with_buf == 0) {
        mc->capture_started_before_map = true;
    }
    uint32_t bw = mc->out_mode_w;
    uint32_t bh = mc->out_mode_h;
    uint32_t fmt = mc->cap_format;
    pthread_mutex_unlock(&mc->mu);
    struct wl_resource *sr = wl_resource_create(c, &mock_ext_sess_iface, 1, id);
    wl_resource_set_implementation(sr, &mock_ext_sess_impl, mc, NULL);
    wl_resource_post_event(sr, 0U, bw, bh);
    wl_resource_post_event(sr, 1U, fmt);
    wl_resource_post_event(sr, 4U);
}

static void ext_mgr_create_cursor(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *src,
                                  struct wl_resource *ptr) {
    (void)c;
    (void)r;
    (void)id;
    (void)src;
    (void)ptr;
}

static const mock_ext_mgr_impl_s mock_ext_mgr_impl = {
    .create_session = ext_mgr_create_session,
    .create_cursor = ext_mgr_create_cursor,
    .destroy = generic_destroy,
};

static void bind_ext_mgr(struct wl_client *c, void *data, uint32_t ver, uint32_t id) {
    (void)ver;
    struct wl_resource *r = wl_resource_create(c, &mock_ext_mgr_iface, 1, id);
    wl_resource_set_implementation(r, &mock_ext_mgr_impl, data, NULL);
}

typedef struct mock_ext_src_mgr_impl_s {
    void (*create_source)(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *out);
    void (*destroy)(struct wl_client *c, struct wl_resource *r);
} mock_ext_src_mgr_impl_s;

static void ext_src_create(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *out) {
    (void)r;
    (void)out;
    struct wl_resource *sr = wl_resource_create(c, &mock_ext_src_iface, 1, id);
    wl_resource_set_implementation(sr, &mock_xdg_out_impl, NULL, NULL);
}

static const mock_ext_src_mgr_impl_s mock_ext_src_mgr_impl = {
    .create_source = ext_src_create,
    .destroy = generic_destroy,
};

static void bind_ext_src_mgr(struct wl_client *c, void *data, uint32_t ver, uint32_t id) {
    (void)ver;
    struct wl_resource *r = wl_resource_create(c, &mock_ext_src_mgr_iface, 1, id);
    wl_resource_set_implementation(r, &mock_ext_src_mgr_impl, data, NULL);
}

typedef struct mock_wlr_frame_impl_s {
    void (*copy)(struct wl_client *c, struct wl_resource *r, struct wl_resource *buf);
    void (*destroy)(struct wl_client *c, struct wl_resource *r);
    void (*copy_with_damage)(struct wl_client *c, struct wl_resource *r, struct wl_resource *buf);
} mock_wlr_frame_impl_s;

static void wlr_frame_on_destroy(struct wl_resource *r) {
    mock_cap_server *mc = wl_resource_get_user_data(r);
    pthread_mutex_lock(&mc->mu);
    if (mc->pending_wlr_frame == r) {
        mc->pending_wlr_frame = NULL;
        mc->pending_wlr_buf = NULL;
    }
    pthread_mutex_unlock(&mc->mu);
}

static void wlr_frame_copy(struct wl_client *c, struct wl_resource *r, struct wl_resource *buf) {
    (void)c;
    mock_cap_server *mc = wl_resource_get_user_data(r);
    pthread_mutex_lock(&mc->mu);
    mc->pending_wlr_frame = r;
    mc->pending_wlr_buf = buf;
    if (!mc->hold_ready) {
        complete_wlr_frame(mc);
    }
    pthread_mutex_unlock(&mc->mu);
}

static const mock_wlr_frame_impl_s mock_wlr_frame_impl = {
    .copy = wlr_frame_copy,
    .destroy = generic_destroy,
    .copy_with_damage = wlr_frame_copy,
};

typedef struct mock_wlr_mgr_impl_s {
    void (*capture_output)(struct wl_client *c, struct wl_resource *r, uint32_t id, int32_t cursor,
                           struct wl_resource *out);
    void (*capture_region)(struct wl_client *c, struct wl_resource *r, uint32_t id, int32_t cursor,
                           struct wl_resource *out, int32_t x, int32_t y, int32_t w, int32_t h);
    void (*destroy)(struct wl_client *c, struct wl_resource *r);
} mock_wlr_mgr_impl_s;

static void wlr_send_buf_info(struct wl_client *c, struct wl_resource *r, uint32_t id, int32_t x, int32_t y, int32_t w,
                              int32_t h) {
    mock_cap_server *mc = wl_resource_get_user_data(r);
    pthread_mutex_lock(&mc->mu);
    mc->wlr_captures_started++;
    if (mc->surface_commits_with_buf == 0) {
        mc->capture_started_before_map = true;
    }
    mc->last_wlr_rx = x;
    mc->last_wlr_ry = y;
    mc->last_wlr_rw = w;
    mc->last_wlr_rh = h;
    uint32_t bw = mc->wlr_reply_w != 0U ? mc->wlr_reply_w : mc->out_mode_w;
    uint32_t bh = mc->wlr_reply_h != 0U ? mc->wlr_reply_h : mc->out_mode_h;
    uint32_t fmt = mc->cap_format;
    pthread_mutex_unlock(&mc->mu);
    struct wl_resource *fr = wl_resource_create(c, &mock_wlr_frame_iface, wl_resource_get_version(r), id);
    wl_resource_set_implementation(fr, &mock_wlr_frame_impl, mc, wlr_frame_on_destroy);
    wl_resource_post_event(fr, 0U, fmt, bw, bh, bw * 4U);
    wl_resource_post_event(fr, 6U);
}

static void wlr_cap_out(struct wl_client *c, struct wl_resource *r, uint32_t id, int32_t cur, struct wl_resource *out) {
    (void)cur;
    (void)out;
    wlr_send_buf_info(c, r, id, 0, 0, 0, 0);
}

static void wlr_cap_reg(struct wl_client *c, struct wl_resource *r, uint32_t id, int32_t cur, struct wl_resource *out,
                        int32_t x, int32_t y, int32_t w, int32_t h) {
    (void)cur;
    (void)out;
    wlr_send_buf_info(c, r, id, x, y, w, h);
}

static const mock_wlr_mgr_impl_s mock_wlr_mgr_impl = {
    .capture_output = wlr_cap_out,
    .capture_region = wlr_cap_reg,
    .destroy = generic_destroy,
};

static void bind_wlr_mgr(struct wl_client *c, void *data, uint32_t ver, uint32_t id) {
    struct wl_resource *r = wl_resource_create(c, &mock_wlr_mgr_iface, (int)(ver < 3U ? ver : 3U), id);
    wl_resource_set_implementation(r, &mock_wlr_mgr_impl, data, NULL);
}

static void *server_thread(void *arg) {
    mock_cap_server *mc = arg;
    int wl_fd = wl_event_loop_get_fd(mc->loop);
    for (;;) {
        pthread_mutex_lock(&mc->mu);
        bool keep = mc->running;
        if (mc->pending_release_ready != 0U) {
            mc->pending_release_ready = 0U;
            complete_ext_frame(mc);
            complete_wlr_frame(mc);
        }
        pthread_mutex_unlock(&mc->mu);
        wl_display_flush_clients(mc->dpy);
        if (!keep) {
            break;
        }
        struct pollfd pfds[2] = {
            {.fd = wl_fd, .events = POLLIN},
            {.fd = mc->wake_pipe[0], .events = POLLIN},
        };
        if (poll(pfds, 2U, 15) > 0) {
            if ((pfds[1].revents & POLLIN) != 0) {
                char drain[32];
                (void)read(mc->wake_pipe[0], drain, sizeof drain);
            }
            if ((pfds[0].revents & POLLIN) != 0) {
                (void)wl_event_loop_dispatch(mc->loop, 0);
            }
        }
    }
    return NULL;
}

static void server_wake(mock_cap_server *mc) {
    char b = 1;
    (void)write(mc->wake_pipe[1], &b, 1U);
}

static void server_start(mock_cap_server *mc, bool offer_ext, bool offer_wlr) {
    memset(mc, 0, sizeof *mc);
    pthread_mutex_init(&mc->mu, NULL);
    mc->offer_ext = offer_ext;
    mc->offer_wlr = offer_wlr;
    mc->out_mode_w = 200U;
    mc->out_mode_h = 150U;
    mc->out_logical_w = 160U;
    mc->out_logical_h = 120U;
    mc->frac_scale = 150U; /* 1.25x matching DP-2 */
    mc->cap_format = WL_SHM_FORMAT_XRGB8888;
    strcpy(mc->runtime_dir, "/tmp/ush-lcap-XXXXXX");
    assert(mkdtemp(mc->runtime_dir) != NULL);
    assert(chmod(mc->runtime_dir, 0700) == 0);
    assert(setenv("XDG_RUNTIME_DIR", mc->runtime_dir, 1) == 0);
    assert(pipe(mc->wake_pipe) == 0);

    mc->dpy = wl_display_create();
    assert(mc->dpy != NULL);
    mc->loop = wl_display_get_event_loop(mc->dpy);
    assert(wl_display_init_shm(mc->dpy) == 0);
    assert(wl_display_add_shm_format(mc->dpy, WL_SHM_FORMAT_ABGR8888) != NULL);
    assert(wl_display_add_shm_format(mc->dpy, WL_SHM_FORMAT_XBGR8888) != NULL);
    assert(wl_global_create(mc->dpy, &wl_compositor_interface, 4, mc, bind_compositor) != NULL);
    assert(wl_global_create(mc->dpy, &wl_output_interface, 4, mc, bind_output) != NULL);
    assert(wl_global_create(mc->dpy, &mock_xdg_mgr_iface, 3, mc, bind_xdg_mgr) != NULL);
    assert(wl_global_create(mc->dpy, &mock_shell_iface, 4, mc, bind_shell) != NULL);
    assert(wl_global_create(mc->dpy, &mock_vp_mgr_iface, 1, mc, bind_vp_mgr) != NULL);
    assert(wl_global_create(mc->dpy, &mock_frac_mgr_iface, 1, mc, bind_frac_mgr) != NULL);
    if (offer_ext) {
        assert(wl_global_create(mc->dpy, &mock_ext_src_mgr_iface, 1, mc, bind_ext_src_mgr) != NULL);
        assert(wl_global_create(mc->dpy, &mock_ext_mgr_iface, 1, mc, bind_ext_mgr) != NULL);
    }
    if (offer_wlr) {
        assert(wl_global_create(mc->dpy, &mock_wlr_mgr_iface, 3, mc, bind_wlr_mgr) != NULL);
    }
    const char *sock = wl_display_add_socket_auto(mc->dpy);
    assert(sock != NULL);
    snprintf(mc->socket_name, sizeof mc->socket_name, "%s", sock);
    mc->running = true;
    assert(pthread_create(&mc->thread, NULL, server_thread, mc) == 0);
}

static void server_stop(mock_cap_server *mc) {
    pthread_mutex_lock(&mc->mu);
    mc->running = false;
    pthread_mutex_unlock(&mc->mu);
    server_wake(mc);
    pthread_join(mc->thread, NULL);
    wl_display_destroy_clients(mc->dpy);
    wl_display_destroy(mc->dpy);
    close(mc->wake_pipe[0]);
    close(mc->wake_pipe[1]);
    free(mc->last_pixels);
    pthread_mutex_destroy(&mc->mu);
    char path[160];
    snprintf(path, sizeof path, "%s/%s", mc->runtime_dir, mc->socket_name);
    unlink(path);
    snprintf(path, sizeof path, "%s/%s.lock", mc->runtime_dir, mc->socket_name);
    unlink(path);
    rmdir(mc->runtime_dir);
}

typedef struct cb_spy {
    int calls;
    ush_layer_capture_result last;
    uint32_t sample_tl;
    uint32_t sample_br;
} cb_spy;

static void on_spy(void *ud, const ush_layer_capture_result *res) {
    cb_spy *spy = ud;
    spy->calls++;
    spy->last = *res;
    if (res->state == USH_LAYER_CAPTURE_READY && res->pixels != NULL && res->width > 0U && res->height > 0U) {
        memcpy(&spy->sample_tl, res->pixels, 4U);
        memcpy(&spy->sample_br, res->pixels + (size_t)(res->height - 1U) * res->stride + (size_t)(res->width - 1U) * 4U,
               4U);
    }
}

static void test_ext_capture_before_map_and_shed(void) {
    mock_cap_server mc;
    server_start(&mc, true, true);
    mc.hold_ready = true;

    ush_layer *layer = NULL;
    assert(ush_layer_open(mc.socket_name, &layer) == USH_OK);
    assert(ush_layer_roundtrip(layer) == USH_OK);
    assert(ush_layer_has_capture(layer));
    assert(ush_layer_capture_protocol_best(layer) == USH_LAYER_CAPTURE_EXT_IMAGE_COPY);

    ush_layer_surface_config scfg = ush_layer_surface_config_default();
    scfg.output_name = "DP-2";
    scfg.anchor = USH_LAYER_ANCHOR_TOP | USH_LAYER_ANCHOR_LEFT;
    scfg.margins = (ush_layer_margins){.top = 12, .left = 16};
    scfg.width = 80U;
    scfg.height = 40U;
    ush_layer_surface *surf = NULL;
    assert(ush_layer_surface_open(layer, &scfg, &surf) == USH_OK);
    assert(ush_layer_roundtrip(layer) == USH_OK);
    assert(ush_layer_surface_scale_num(surf) == 150U);

    ush_layer_rect lrect = {0};
    assert(ush_layer_surface_logical_rect(surf, &lrect));
    assert(lrect.x == 16 && lrect.y == 12 && lrect.width == 80 && lrect.height == 40);

    ush_layer_cpu_config ccfg = ush_layer_cpu_config_default();
    ush_layer_cpu_target *target = NULL;
    assert(ush_layer_surface_open_cpu_target(surf, &ccfg, &target) == USH_OK);

    /* Start capture before first buffer attach; compositor holds ready so frame 1 must draw fallback immediately. */
    cb_spy spy = {0};
    assert(ush_layer_cpu_target_capture_backdrop(target, 500U, on_spy, &spy) == USH_OK);
    assert(ush_layer_cpu_target_backdrop_state(target) == USH_LAYER_CAPTURE_PENDING);
    assert(ush_layer_cpu_target_backdrop_protocol(target) == USH_LAYER_CAPTURE_EXT_IMAGE_COPY);
    assert(!ush_layer_cpu_target_has_backdrop(target));
    assert(ush_layer_roundtrip(layer) == USH_OK);
    assert(mc.ext_captures_started == 1 && mc.wlr_captures_started == 0 && mc.capture_started_before_map);

    umber_lens lens = {.deviation = 0.0f, .opacity = 1.0f, .backdrop = 0U, .fallbacks = 1U};
    umber_command cmds[2] = {
        {.kind = UMBER_LENS, .x = 0.0f, .y = 0.0f, .w = 100.0f, .h = 50.0f, .ref = 0U},
        {.kind = UMBER_FILL, .x = 0.0f, .y = 0.0f, .w = 100.0f, .h = 50.0f, .colour = RGBA(220, 40, 40, 255)},
    };
    umber_frame fr = {.commands = cmds, .count = 2U, .lenses = &lens, .lens_count = 1U, .clear = 0U};

    /* Frame 1: immediate non-blocking fallback draw (bright red). */
    assert(ush_layer_cpu_target_draw(target, &fr) == USH_OK);
    assert(ush_layer_roundtrip(layer) == USH_OK);
    assert(mc.last_buf_w == 100 && mc.last_buf_h == 50);
    uint32_t mid_fb = 0U;
    memcpy(&mid_fb, mc.last_pixels + (size_t)25 * (size_t)mc.last_buf_stride + (size_t)50 * 4U, 4U);
    assert(mid_fb == 0xFFDC2828U);
    ush_layer_surface_clear_dirty(surf);

    /* Release capture ready: crop [16*1.25=20, 12*1.25=15, 100, 50] must land and mark surface dirty. */
    pthread_mutex_lock(&mc.mu);
    mc.pending_release_ready = 1U;
    pthread_mutex_unlock(&mc.mu);
    server_wake(&mc);
    assert(ush_layer_cpu_target_wait_backdrop(target, 500U) == USH_OK);
    assert(spy.calls == 1 && spy.last.state == USH_LAYER_CAPTURE_READY);
    assert(spy.last.protocol == USH_LAYER_CAPTURE_EXT_IMAGE_COPY);
    assert(spy.last.width == 100U && spy.last.height == 50U);
    assert(spy.sample_tl == pattern_xrgb(20U, 15U));
    assert(spy.sample_br == pattern_xrgb(119U, 64U));
    assert(ush_layer_cpu_target_has_backdrop(target));
    assert(ush_layer_surface_is_dirty(surf));

    /* Frame 2: same frame now draws glass lens from backdrop (not fallback red). */
    assert(ush_layer_cpu_target_draw(target, &fr) == USH_OK);
    assert(ush_layer_roundtrip(layer) == USH_OK);
    uint32_t mid_lens = 0U;
    memcpy(&mid_lens, mc.last_pixels + (size_t)25 * (size_t)mc.last_buf_stride + (size_t)50 * 4U, 4U);
    assert(mid_lens != mid_fb);
    uint32_t want_mid = pattern_xrgb(70U, 40U);
    assert(abs((int)((mid_lens >> 16U) & 0xFFU) - (int)((want_mid >> 16U) & 0xFFU)) <= 1);
    assert(abs((int)((mid_lens >> 8U) & 0xFFU) - (int)((want_mid >> 8U) & 0xFFU)) <= 1);
    assert(abs((int)(mid_lens & 0xFFU) - (int)(want_mid & 0xFFU)) <= 1);

    /* Shed drops backdrop; restore keeps backdrop empty until recaptured. */
    ush_layer_cpu_target_shed(target);
    assert(!ush_layer_cpu_target_has_backdrop(target));
    assert(ush_layer_cpu_target_backdrop_state(target) == USH_LAYER_CAPTURE_IDLE);
    assert(ush_layer_cpu_target_restore(target, NULL) == USH_OK);
    assert(!ush_layer_cpu_target_has_backdrop(target));

    /* Transform=180 + ABGR8888 format decoding on ext-image-copy-capture-v1. */
    pthread_mutex_lock(&mc.mu);
    mc.hold_ready = false;
    mc.cap_transform = 2U;
    mc.cap_format = WL_SHM_FORMAT_ABGR8888;
    pthread_mutex_unlock(&mc.mu);
    spy = (cb_spy){0};
    assert(ush_layer_cpu_target_capture_backdrop(target, 500U, on_spy, &spy) == USH_OK);
    assert(ush_layer_cpu_target_wait_backdrop(target, 500U) == USH_OK);
    assert(spy.calls == 1 && spy.last.state == USH_LAYER_CAPTURE_READY);
    assert(spy.sample_tl == pattern_xrgb(20U, 15U));
    assert(spy.sample_br == pattern_xrgb(119U, 64U));

    ush_layer_cpu_target_close(target);
    ush_layer_surface_close(surf);
    ush_layer_close(layer);
    server_stop(&mc);
}

static void test_wlr_fallback_yinvert_and_scale(void) {
    mock_cap_server mc;
    server_start(&mc, false, true);
    mc.cap_format = WL_SHM_FORMAT_XBGR8888;
    mc.wlr_flags = 1U; /* Y_INVERT */
    mc.wlr_reply_w = 80U;
    mc.wlr_reply_h = 40U;

    ush_layer *layer = NULL;
    assert(ush_layer_open(mc.socket_name, &layer) == USH_OK);
    assert(ush_layer_roundtrip(layer) == USH_OK);
    assert(ush_layer_has_capture(layer));
    assert(ush_layer_capture_protocol_best(layer) == USH_LAYER_CAPTURE_WLR_SCREENCOPY);

    ush_layer_surface_config scfg = ush_layer_surface_config_default();
    scfg.output_name = "DP-2";
    scfg.anchor = USH_LAYER_ANCHOR_TOP | USH_LAYER_ANCHOR_LEFT;
    scfg.margins = (ush_layer_margins){.top = 12, .left = 16};
    scfg.width = 80U;
    scfg.height = 40U;
    ush_layer_surface *surf = NULL;
    assert(ush_layer_surface_open(layer, &scfg, &surf) == USH_OK);
    assert(ush_layer_roundtrip(layer) == USH_OK);

    ush_layer_cpu_config ccfg = ush_layer_cpu_config_default();
    ush_layer_cpu_target *target = NULL;
    assert(ush_layer_surface_open_cpu_target(surf, &ccfg, &target) == USH_OK);

    cb_spy spy = {0};
    assert(ush_layer_cpu_target_capture_backdrop(target, 500U, on_spy, &spy) == USH_OK);
    assert(ush_layer_cpu_target_wait_backdrop(target, 500U) == USH_OK);
    assert(spy.calls == 1 && spy.last.state == USH_LAYER_CAPTURE_READY);
    assert(spy.last.protocol == USH_LAYER_CAPTURE_WLR_SCREENCOPY);
    assert(spy.last.width == 100U && spy.last.height == 50U);
    assert(mc.wlr_captures_started == 1 && mc.last_wlr_rx == 16 && mc.last_wlr_ry == 12 && mc.last_wlr_rw == 80 &&
           mc.last_wlr_rh == 40);
    /* Resampled corner pixels stay close to un-inverted pattern_xrgb(0, 0) and (79, 39). */
    uint32_t tl = pattern_xrgb(0U, 0U);
    uint32_t br = pattern_xrgb(79U, 39U);
    assert(abs((int)((spy.sample_tl >> 16U) & 0xFFU) - (int)((tl >> 16U) & 0xFFU)) <= 2);
    assert(abs((int)((spy.sample_br >> 8U) & 0xFFU) - (int)((br >> 8U) & 0xFFU)) <= 3);
    assert(ush_layer_cpu_target_has_backdrop(target));

    ush_layer_cpu_target_clear_backdrop(target);
    assert(!ush_layer_cpu_target_has_backdrop(target));

    ush_layer_cpu_target_close(target);
    ush_layer_surface_close(surf);
    ush_layer_close(layer);
    server_stop(&mc);
}

static void test_timeout_failure_and_cancel(void) {
    mock_cap_server mc;
    server_start(&mc, true, false);
    mc.hold_ready = true;

    ush_layer *layer = NULL;
    assert(ush_layer_open(mc.socket_name, &layer) == USH_OK);
    assert(ush_layer_roundtrip(layer) == USH_OK);

    ush_layer_surface_config scfg = ush_layer_surface_config_default();
    scfg.width = 40U;
    scfg.height = 30U;
    ush_layer_surface *surf = NULL;
    assert(ush_layer_surface_open(layer, &scfg, &surf) == USH_OK);
    assert(ush_layer_roundtrip(layer) == USH_OK);

    ush_layer_cpu_config ccfg = ush_layer_cpu_config_default();
    ush_layer_cpu_target *target = NULL;
    assert(ush_layer_surface_open_cpu_target(surf, &ccfg, &target) == USH_OK);

    /* Bounded wait_backdrop returns USH_ERR_TIMEOUT without stalling; full timeout fires callback once. */
    cb_spy spy = {0};
    assert(ush_layer_cpu_target_capture_backdrop(target, 60U, on_spy, &spy) == USH_OK);
    assert(ush_layer_cpu_target_backdrop_timeout_ms(target, 0U) >= 0);
    assert(ush_layer_cpu_target_wait_backdrop(target, 10U) == USH_ERR_TIMEOUT);
    assert(ush_layer_cpu_target_backdrop_state(target) == USH_LAYER_CAPTURE_PENDING);
    assert(ush_layer_cpu_target_wait_backdrop(target, 120U) == USH_ERR_TIMEOUT);
    assert(ush_layer_cpu_target_backdrop_state(target) == USH_LAYER_CAPTURE_TIMED_OUT);
    assert(spy.calls == 1 && spy.last.state == USH_LAYER_CAPTURE_TIMED_OUT);
    assert(!ush_layer_cpu_target_has_backdrop(target));

    /* Compositor failure path. */
    pthread_mutex_lock(&mc.mu);
    mc.hold_ready = false;
    mc.fail_next = true;
    pthread_mutex_unlock(&mc.mu);
    spy = (cb_spy){0};
    assert(ush_layer_cpu_target_capture_backdrop(target, 200U, on_spy, &spy) == USH_OK);
    assert(ush_layer_cpu_target_wait_backdrop(target, 200U) == USH_ERR_IO);
    assert(ush_layer_cpu_target_backdrop_state(target) == USH_LAYER_CAPTURE_FAILED);
    assert(spy.calls == 1 && spy.last.state == USH_LAYER_CAPTURE_FAILED);

    /* Cancel in-flight capture via shed (must not leak or fire stale callback). */
    pthread_mutex_lock(&mc.mu);
    mc.hold_ready = true;
    pthread_mutex_unlock(&mc.mu);
    spy = (cb_spy){0};
    assert(ush_layer_cpu_target_capture_backdrop(target, 500U, on_spy, &spy) == USH_OK);
    assert(ush_layer_roundtrip(layer) == USH_OK);
    ush_layer_cpu_target_shed(target);
    assert(spy.calls == 0 && ush_layer_cpu_target_backdrop_state(target) == USH_LAYER_CAPTURE_IDLE);

    ush_layer_cpu_target_close(target);
    ush_layer_surface_close(surf);
    ush_layer_close(layer);
    server_stop(&mc);
}

int main(void) {
    test_ext_capture_before_map_and_shed();
    test_wlr_fallback_yinvert_and_scale();
    test_timeout_failure_and_cancel();
    puts("test_layer_capture: OK");
    return 0;
}
