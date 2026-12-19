#define _GNU_SOURCE

#include <umber-shell/controls.h>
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

enum {
    MOCK_MAX_HELD = 16,
    MOCK_MAX_DAMAGE = 32,
    MOCK_MAX_COMMITS = 128,
};

typedef struct mock_rect {
    int32_t x;
    int32_t y;
    int32_t w;
    int32_t h;
} mock_rect;

typedef struct mock_commit_rec {
    bool has_buf;
    int eff_buf_w;
    int eff_buf_h;
    int vp_w;
    int vp_h;
    int32_t margin_l;
    int32_t margin_t;
    uint32_t acked_serial;
    uint32_t set_size_w;
    uint32_t set_size_h;
} mock_commit_rec;

typedef struct mock_compositor {
    struct wl_display *dpy;
    struct wl_event_loop *loop;
    char runtime_dir[64];
    char socket_name[64];
    int wake_pipe[2];
    pthread_t thread;
    pthread_mutex_t mu;
    bool running;

    bool auto_release;
    bool pending_release_all;
    uint32_t pending_scale;

    bool delay_configure;
    bool pending_send_configure;
    uint32_t pending_conf_serial;
    uint32_t pending_conf_w;
    uint32_t pending_conf_h;

    struct wl_resource *lsurf_res;
    struct wl_resource *frac_res;
    struct wl_resource *attached_buf;
    struct wl_resource *held_bufs[MOCK_MAX_HELD];
    int held_count;

    mock_rect pending_dmg[MOCK_MAX_DAMAGE];
    int pending_dmg_count;

    int32_t pending_margin_l;
    int32_t pending_margin_t;
    int pending_vp_w;
    int pending_vp_h;
    uint32_t pending_set_size_w;
    uint32_t pending_set_size_h;
    uint32_t pending_ack_serial;

    int commit_count;
    int all_commit_count;
    mock_commit_rec commits[MOCK_MAX_COMMITS];
    int viewport_dst_w;
    int viewport_dst_h;
    int32_t committed_margin_l;
    int32_t committed_margin_t;
    int last_buf_w;
    int last_buf_h;
    int last_buf_stride;
    uint32_t last_buf_format;
    mock_rect last_dmg[MOCK_MAX_DAMAGE];
    int last_dmg_count;
    uint8_t *last_pixels;
    size_t last_pixels_cap;
    size_t last_pixels_size;
} mock_compositor;

static const struct wl_interface mock_lsurf_iface;
static const struct wl_interface mock_vp_iface;
static const struct wl_interface mock_frac_iface;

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

static const struct wl_interface *mock_null_types[] = {NULL, NULL, NULL, NULL};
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
static const struct wl_interface mock_vp_mgr_iface = {
    "wp_viewporter", 1, 2, mock_vp_mgr_reqs, 0, NULL,
};

static const struct wl_message mock_vp_reqs[] = {
    {"destroy", "", NULL},
    {"set_source", "ffff", mock_null_types},
    {"set_destination", "ii", mock_null_types},
};
static const struct wl_interface mock_vp_iface = {
    "wp_viewport", 1, 3, mock_vp_reqs, 0, NULL,
};

static const struct wl_interface *mock_frac_mgr_types[] = {&mock_frac_iface, &wl_surface_interface};
static const struct wl_message mock_frac_mgr_reqs[] = {
    {"destroy", "", NULL},
    {"get_fractional_scale", "no", mock_frac_mgr_types},
};
static const struct wl_interface mock_frac_mgr_iface = {
    "wp_fractional_scale_manager_v1", 1, 2, mock_frac_mgr_reqs, 0, NULL,
};

static const struct wl_message mock_frac_reqs[] = {
    {"destroy", "", NULL},
};
static const struct wl_message mock_frac_evts[] = {
    {"preferred_scale", "u", mock_null_types},
};
static const struct wl_interface mock_frac_iface = {
    "wp_fractional_scale_v1", 1, 1, mock_frac_reqs, 1, mock_frac_evts,
};

static void region_destroy(struct wl_client *client, struct wl_resource *res) {
    (void)client;
    wl_resource_destroy(res);
}

static void region_add(struct wl_client *client, struct wl_resource *res, int32_t x, int32_t y, int32_t w, int32_t h) {
    (void)client;
    (void)res;
    (void)x;
    (void)y;
    (void)w;
    (void)h;
}

static void region_subtract(struct wl_client *client, struct wl_resource *res, int32_t x, int32_t y, int32_t w,
                            int32_t h) {
    (void)client;
    (void)res;
    (void)x;
    (void)y;
    (void)w;
    (void)h;
}

static const struct wl_region_interface mock_region_impl = {
    .destroy = region_destroy,
    .add = region_add,
    .subtract = region_subtract,
};

static void surf_destroy(struct wl_client *client, struct wl_resource *res) {
    (void)client;
    wl_resource_destroy(res);
}

static void surf_attach(struct wl_client *client, struct wl_resource *res, struct wl_resource *buf, int32_t x,
                        int32_t y) {
    (void)client;
    (void)x;
    (void)y;
    mock_compositor *mc = wl_resource_get_user_data(res);
    pthread_mutex_lock(&mc->mu);
    mc->attached_buf = buf;
    pthread_mutex_unlock(&mc->mu);
}

static void surf_damage(struct wl_client *client, struct wl_resource *res, int32_t x, int32_t y, int32_t w, int32_t h) {
    (void)client;
    (void)res;
    (void)x;
    (void)y;
    (void)w;
    (void)h;
}

static void surf_frame(struct wl_client *client, struct wl_resource *res, uint32_t cb) {
    (void)res;
    struct wl_resource *r = wl_resource_create(client, &wl_callback_interface, 1, cb);
    wl_callback_send_done(r, 1U);
    wl_resource_destroy(r);
}

static void surf_set_opaque(struct wl_client *client, struct wl_resource *res, struct wl_resource *reg) {
    (void)client;
    (void)res;
    (void)reg;
}

static void surf_set_input(struct wl_client *client, struct wl_resource *res, struct wl_resource *reg) {
    (void)client;
    (void)res;
    (void)reg;
}

static void surf_commit(struct wl_client *client, struct wl_resource *res) {
    (void)client;
    mock_compositor *mc = wl_resource_get_user_data(res);
    pthread_mutex_lock(&mc->mu);
    bool has_buf = mc->attached_buf != NULL;
    if (mc->attached_buf != NULL) {
        struct wl_shm_buffer *sb = wl_shm_buffer_get(mc->attached_buf);
        if (sb != NULL) {
            wl_shm_buffer_begin_access(sb);
            int w = wl_shm_buffer_get_width(sb);
            int h = wl_shm_buffer_get_height(sb);
            int stride = wl_shm_buffer_get_stride(sb);
            uint32_t fmt = wl_shm_buffer_get_format(sb);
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
            mc->last_buf_format = fmt;
            wl_shm_buffer_end_access(sb);
        }
        mc->commit_count++;
        mc->last_dmg_count = mc->pending_dmg_count;
        if (mc->pending_dmg_count > 0) {
            memcpy(mc->last_dmg, mc->pending_dmg, (size_t)mc->pending_dmg_count * sizeof *mc->last_dmg);
        }
        mc->pending_dmg_count = 0;
        if (mc->auto_release) {
            wl_buffer_send_release(mc->attached_buf);
        } else if (mc->held_count < MOCK_MAX_HELD) {
            mc->held_bufs[mc->held_count++] = mc->attached_buf;
        }
        mc->attached_buf = NULL;
    } else {
        mc->pending_dmg_count = 0;
    }
    mc->committed_margin_l = mc->pending_margin_l;
    mc->committed_margin_t = mc->pending_margin_t;
    mc->viewport_dst_w = mc->pending_vp_w;
    mc->viewport_dst_h = mc->pending_vp_h;
    if (mc->all_commit_count < MOCK_MAX_COMMITS) {
        mc->commits[mc->all_commit_count++] = (mock_commit_rec){
            .has_buf = has_buf,
            .eff_buf_w = mc->last_buf_w,
            .eff_buf_h = mc->last_buf_h,
            .vp_w = mc->viewport_dst_w,
            .vp_h = mc->viewport_dst_h,
            .margin_l = mc->committed_margin_l,
            .margin_t = mc->committed_margin_t,
            .acked_serial = mc->pending_ack_serial,
            .set_size_w = mc->pending_set_size_w,
            .set_size_h = mc->pending_set_size_h,
        };
    }
    pthread_mutex_unlock(&mc->mu);
}

static void surf_set_transform(struct wl_client *client, struct wl_resource *res, int32_t t) {
    (void)client;
    (void)res;
    (void)t;
}

static void surf_set_scale(struct wl_client *client, struct wl_resource *res, int32_t s) {
    (void)client;
    (void)res;
    (void)s;
}

static void surf_damage_buffer(struct wl_client *client, struct wl_resource *res, int32_t x, int32_t y, int32_t w,
                               int32_t h) {
    (void)client;
    mock_compositor *mc = wl_resource_get_user_data(res);
    pthread_mutex_lock(&mc->mu);
    if (mc->pending_dmg_count < MOCK_MAX_DAMAGE) {
        mc->pending_dmg[mc->pending_dmg_count++] = (mock_rect){.x = x, .y = y, .w = w, .h = h};
    }
    pthread_mutex_unlock(&mc->mu);
}

static const struct wl_surface_interface mock_surface_impl = {
    .destroy = surf_destroy,
    .attach = surf_attach,
    .damage = surf_damage,
    .frame = surf_frame,
    .set_opaque_region = surf_set_opaque,
    .set_input_region = surf_set_input,
    .commit = surf_commit,
    .set_buffer_transform = surf_set_transform,
    .set_buffer_scale = surf_set_scale,
    .damage_buffer = surf_damage_buffer,
};

static void comp_create_surface(struct wl_client *client, struct wl_resource *res, uint32_t id) {
    mock_compositor *mc = wl_resource_get_user_data(res);
    struct wl_resource *sr = wl_resource_create(client, &wl_surface_interface, wl_resource_get_version(res), id);
    wl_resource_set_implementation(sr, &mock_surface_impl, mc, NULL);
}

static void comp_create_region(struct wl_client *client, struct wl_resource *res, uint32_t id) {
    (void)res;
    struct wl_resource *rr = wl_resource_create(client, &wl_region_interface, 1, id);
    wl_resource_set_implementation(rr, &mock_region_impl, NULL, NULL);
}

static const struct wl_compositor_interface mock_comp_impl = {
    .create_surface = comp_create_surface,
    .create_region = comp_create_region,
};

static void bind_compositor(struct wl_client *client, void *data, uint32_t ver, uint32_t id) {
    uint32_t v = ver < 4U ? ver : 4U;
    struct wl_resource *r = wl_resource_create(client, &wl_compositor_interface, (int)v, id);
    wl_resource_set_implementation(r, &mock_comp_impl, data, NULL);
}

typedef struct mock_lsurf_impl_t {
    void (*set_size)(struct wl_client *client, struct wl_resource *res, uint32_t w, uint32_t h);
    void (*set_anchor)(struct wl_client *client, struct wl_resource *res, uint32_t a);
    void (*set_exclusive_zone)(struct wl_client *client, struct wl_resource *res, int32_t z);
    void (*set_margin)(struct wl_client *client, struct wl_resource *res, int32_t t, int32_t r, int32_t b, int32_t l);
    void (*set_keyboard)(struct wl_client *client, struct wl_resource *res, uint32_t kb);
    void (*get_popup)(struct wl_client *client, struct wl_resource *res, struct wl_resource *popup);
    void (*ack_configure)(struct wl_client *client, struct wl_resource *res, uint32_t serial);
    void (*destroy)(struct wl_client *client, struct wl_resource *res);
    void (*set_layer)(struct wl_client *client, struct wl_resource *res, uint32_t layer);
} mock_lsurf_impl_t;

static void lsurf_on_destroy(struct wl_resource *r) {
    mock_compositor *mc = wl_resource_get_user_data(r);
    if (mc == NULL) {
        return;
    }
    pthread_mutex_lock(&mc->mu);
    if (mc->lsurf_res == r) {
        mc->lsurf_res = NULL;
    }
    pthread_mutex_unlock(&mc->mu);
}

static void lsurf_set_size(struct wl_client *c, struct wl_resource *r, uint32_t w, uint32_t h) {
    (void)c;
    mock_compositor *mc = wl_resource_get_user_data(r);
    bool delay = false;
    if (mc != NULL) {
        pthread_mutex_lock(&mc->mu);
        mc->pending_set_size_w = w;
        mc->pending_set_size_h = h;
        delay = mc->delay_configure;
        pthread_mutex_unlock(&mc->mu);
    }
    if (!delay) {
        wl_resource_post_event(r, 0U, 2U, w, h);
    }
}

static void lsurf_set_anchor(struct wl_client *c, struct wl_resource *r, uint32_t a) {
    (void)c;
    (void)r;
    (void)a;
}

static void lsurf_set_ez(struct wl_client *c, struct wl_resource *r, int32_t z) {
    (void)c;
    (void)r;
    (void)z;
}

static void lsurf_set_margin(struct wl_client *c, struct wl_resource *r, int32_t t, int32_t ri, int32_t b, int32_t l) {
    (void)c;
    (void)ri;
    (void)b;
    mock_compositor *mc = wl_resource_get_user_data(r);
    if (mc != NULL) {
        pthread_mutex_lock(&mc->mu);
        mc->pending_margin_l = l;
        mc->pending_margin_t = t;
        pthread_mutex_unlock(&mc->mu);
    }
}

static void lsurf_set_kb(struct wl_client *c, struct wl_resource *r, uint32_t kb) {
    (void)c;
    (void)r;
    (void)kb;
}

static void lsurf_get_popup(struct wl_client *c, struct wl_resource *r, struct wl_resource *p) {
    (void)c;
    (void)r;
    (void)p;
}

static void lsurf_ack(struct wl_client *c, struct wl_resource *r, uint32_t s) {
    (void)c;
    mock_compositor *mc = wl_resource_get_user_data(r);
    if (mc != NULL) {
        pthread_mutex_lock(&mc->mu);
        mc->pending_ack_serial = s;
        pthread_mutex_unlock(&mc->mu);
    }
}

static void lsurf_destroy(struct wl_client *c, struct wl_resource *r) {
    (void)c;
    wl_resource_destroy(r);
}

static void lsurf_set_layer(struct wl_client *c, struct wl_resource *r, uint32_t l) {
    (void)c;
    (void)r;
    (void)l;
}

static const mock_lsurf_impl_t mock_lsurf_impl = {
    .set_size = lsurf_set_size,
    .set_anchor = lsurf_set_anchor,
    .set_exclusive_zone = lsurf_set_ez,
    .set_margin = lsurf_set_margin,
    .set_keyboard = lsurf_set_kb,
    .get_popup = lsurf_get_popup,
    .ack_configure = lsurf_ack,
    .destroy = lsurf_destroy,
    .set_layer = lsurf_set_layer,
};

typedef struct mock_shell_impl_t {
    void (*get_layer_surface)(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *surf,
                              struct wl_resource *output, uint32_t layer, const char *ns);
    void (*destroy)(struct wl_client *c, struct wl_resource *r);
} mock_shell_impl_t;

static void shell_get_layer_surface(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *surf,
                                    struct wl_resource *output, uint32_t layer, const char *ns) {
    (void)surf;
    (void)output;
    (void)layer;
    (void)ns;
    mock_compositor *mc = wl_resource_get_user_data(r);
    struct wl_resource *lr = wl_resource_create(c, &mock_lsurf_iface, wl_resource_get_version(r), id);
    wl_resource_set_implementation(lr, &mock_lsurf_impl, mc, lsurf_on_destroy);
    pthread_mutex_lock(&mc->mu);
    mc->lsurf_res = lr;
    pthread_mutex_unlock(&mc->mu);
    wl_resource_post_event(lr, 0U, 1U, 0U, 0U);
}

static void shell_destroy(struct wl_client *c, struct wl_resource *r) {
    (void)c;
    wl_resource_destroy(r);
}

static const mock_shell_impl_t mock_shell_impl = {
    .get_layer_surface = shell_get_layer_surface,
    .destroy = shell_destroy,
};

static void bind_shell(struct wl_client *c, void *data, uint32_t ver, uint32_t id) {
    struct wl_resource *r = wl_resource_create(c, &mock_shell_iface, (int)ver, id);
    wl_resource_set_implementation(r, &mock_shell_impl, data, NULL);
}

typedef struct mock_vp_impl_t {
    void (*destroy)(struct wl_client *c, struct wl_resource *r);
    void (*set_source)(struct wl_client *c, struct wl_resource *r, wl_fixed_t x, wl_fixed_t y, wl_fixed_t w,
                       wl_fixed_t h);
    void (*set_destination)(struct wl_client *c, struct wl_resource *r, int32_t w, int32_t h);
} mock_vp_impl_t;

static void vp_destroy(struct wl_client *c, struct wl_resource *r) {
    (void)c;
    wl_resource_destroy(r);
}

static void vp_set_source(struct wl_client *c, struct wl_resource *r, wl_fixed_t x, wl_fixed_t y, wl_fixed_t w,
                          wl_fixed_t h) {
    (void)c;
    (void)r;
    (void)x;
    (void)y;
    (void)w;
    (void)h;
}

static void vp_set_dest(struct wl_client *c, struct wl_resource *r, int32_t w, int32_t h) {
    (void)c;
    mock_compositor *mc = wl_resource_get_user_data(r);
    pthread_mutex_lock(&mc->mu);
    mc->pending_vp_w = w;
    mc->pending_vp_h = h;
    pthread_mutex_unlock(&mc->mu);
}

static const mock_vp_impl_t mock_vp_impl = {
    .destroy = vp_destroy,
    .set_source = vp_set_source,
    .set_destination = vp_set_dest,
};

typedef struct mock_vp_mgr_impl_t {
    void (*destroy)(struct wl_client *c, struct wl_resource *r);
    void (*get_viewport)(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *surf);
} mock_vp_mgr_impl_t;

static void vp_mgr_destroy(struct wl_client *c, struct wl_resource *r) {
    (void)c;
    wl_resource_destroy(r);
}

static void vp_mgr_get(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *surf) {
    (void)surf;
    mock_compositor *mc = wl_resource_get_user_data(r);
    struct wl_resource *vr = wl_resource_create(c, &mock_vp_iface, 1, id);
    wl_resource_set_implementation(vr, &mock_vp_impl, mc, NULL);
}

static const mock_vp_mgr_impl_t mock_vp_mgr_impl = {
    .destroy = vp_mgr_destroy,
    .get_viewport = vp_mgr_get,
};

static void bind_viewporter(struct wl_client *c, void *data, uint32_t ver, uint32_t id) {
    (void)ver;
    struct wl_resource *r = wl_resource_create(c, &mock_vp_mgr_iface, 1, id);
    wl_resource_set_implementation(r, &mock_vp_mgr_impl, data, NULL);
}

typedef struct mock_frac_impl_t {
    void (*destroy)(struct wl_client *c, struct wl_resource *r);
} mock_frac_impl_t;

static void frac_on_destroy(struct wl_resource *r) {
    mock_compositor *mc = wl_resource_get_user_data(r);
    pthread_mutex_lock(&mc->mu);
    if (mc->frac_res == r) {
        mc->frac_res = NULL;
    }
    pthread_mutex_unlock(&mc->mu);
}

static void frac_destroy(struct wl_client *c, struct wl_resource *r) {
    (void)c;
    wl_resource_destroy(r);
}

static const mock_frac_impl_t mock_frac_impl = {
    .destroy = frac_destroy,
};

typedef struct mock_frac_mgr_impl_t {
    void (*destroy)(struct wl_client *c, struct wl_resource *r);
    void (*get_scale)(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *surf);
} mock_frac_mgr_impl_t;

static void frac_mgr_destroy(struct wl_client *c, struct wl_resource *r) {
    (void)c;
    wl_resource_destroy(r);
}

static void frac_mgr_get(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *surf) {
    (void)surf;
    mock_compositor *mc = wl_resource_get_user_data(r);
    struct wl_resource *fr = wl_resource_create(c, &mock_frac_iface, 1, id);
    wl_resource_set_implementation(fr, &mock_frac_impl, mc, frac_on_destroy);
    pthread_mutex_lock(&mc->mu);
    mc->frac_res = fr;
    pthread_mutex_unlock(&mc->mu);
}

static const mock_frac_mgr_impl_t mock_frac_mgr_impl = {
    .destroy = frac_mgr_destroy,
    .get_scale = frac_mgr_get,
};

static void bind_frac_mgr(struct wl_client *c, void *data, uint32_t ver, uint32_t id) {
    (void)ver;
    struct wl_resource *r = wl_resource_create(c, &mock_frac_mgr_iface, 1, id);
    wl_resource_set_implementation(r, &mock_frac_mgr_impl, data, NULL);
}

static void *compositor_thread(void *arg) {
    mock_compositor *mc = arg;
    int wl_fd = wl_event_loop_get_fd(mc->loop);
    for (;;) {
        pthread_mutex_lock(&mc->mu);
        bool keep = mc->running;
        if (mc->pending_release_all) {
            for (int i = 0; i < mc->held_count; i++) {
                wl_buffer_send_release(mc->held_bufs[i]);
            }
            mc->held_count = 0;
            mc->pending_release_all = false;
        }
        if (mc->pending_scale != 0U) {
            if (mc->frac_res != NULL) {
                wl_resource_post_event(mc->frac_res, 0U, mc->pending_scale);
            }
            mc->pending_scale = 0U;
        }
        if (mc->pending_send_configure) {
            if (mc->lsurf_res != NULL) {
                wl_resource_post_event(mc->lsurf_res, 0U, mc->pending_conf_serial, mc->pending_conf_w,
                                       mc->pending_conf_h);
            }
            mc->pending_send_configure = false;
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
        int pr = poll(pfds, 2U, 20);
        if (pr > 0) {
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

static void mock_wake(mock_compositor *mc) {
    char b = 1;
    (void)write(mc->wake_pipe[1], &b, 1U);
}

static void mock_start(mock_compositor *mc) {
    memset(mc, 0, sizeof *mc);
    pthread_mutex_init(&mc->mu, NULL);
    mc->auto_release = true;
    strcpy(mc->runtime_dir, "/tmp/ush-lcpu-XXXXXX");
    assert(mkdtemp(mc->runtime_dir) != NULL);
    assert(chmod(mc->runtime_dir, 0700) == 0);
    assert(setenv("XDG_RUNTIME_DIR", mc->runtime_dir, 1) == 0);
    assert(pipe(mc->wake_pipe) == 0);

    mc->dpy = wl_display_create();
    assert(mc->dpy != NULL);
    mc->loop = wl_display_get_event_loop(mc->dpy);
    assert(wl_display_init_shm(mc->dpy) == 0);
    assert(wl_global_create(mc->dpy, &wl_compositor_interface, 4, mc, bind_compositor) != NULL);
    assert(wl_global_create(mc->dpy, &mock_shell_iface, 4, mc, bind_shell) != NULL);
    assert(wl_global_create(mc->dpy, &mock_vp_mgr_iface, 1, mc, bind_viewporter) != NULL);
    assert(wl_global_create(mc->dpy, &mock_frac_mgr_iface, 1, mc, bind_frac_mgr) != NULL);

    const char *sock = wl_display_add_socket_auto(mc->dpy);
    assert(sock != NULL);
    snprintf(mc->socket_name, sizeof mc->socket_name, "%s", sock);
    mc->running = true;
    assert(pthread_create(&mc->thread, NULL, compositor_thread, mc) == 0);
}

static void mock_stop(mock_compositor *mc) {
    pthread_mutex_lock(&mc->mu);
    mc->running = false;
    pthread_mutex_unlock(&mc->mu);
    mock_wake(mc);
    pthread_join(mc->thread, NULL);
    wl_display_destroy_clients(mc->dpy);
    wl_display_destroy(mc->dpy);
    close(mc->wake_pipe[0]);
    close(mc->wake_pipe[1]);
    free(mc->last_pixels);
    pthread_mutex_destroy(&mc->mu);
    char sock_path[160];
    snprintf(sock_path, sizeof sock_path, "%s/%s", mc->runtime_dir, mc->socket_name);
    unlink(sock_path);
    snprintf(sock_path, sizeof sock_path, "%s/%s.lock", mc->runtime_dir, mc->socket_name);
    unlink(sock_path);
    rmdir(mc->runtime_dir);
}

static void assert_pixels_match_reference(const mock_compositor *mc, const umber_frame *frame, bool transparent) {
    char why[128] = "";
    umber_cpu *ref = umber_cpu_open(NULL, 0, why, sizeof why);
    assert(ref != NULL);
    size_t sz = (size_t)mc->last_buf_h * (size_t)mc->last_buf_stride;
    uint8_t *expected = calloc(1U, sz);
    assert(expected != NULL);
    umber_cpu_target rt = {
        .pixels = expected,
        .width = mc->last_buf_w,
        .height = mc->last_buf_h,
        .stride = (size_t)mc->last_buf_stride,
        .format = transparent ? UMBER_CPU_FORMAT_ARGB8888 : UMBER_CPU_FORMAT_XRGB8888,
    };
    assert(umber_cpu_draw_target(ref, frame, &rt));
    assert(mc->last_pixels_size == sz);
    assert(memcmp(mc->last_pixels, expected, sz) == 0);
    free(expected);
    umber_cpu_close(ref);
}

static void test_buffer_reuse_release_and_scale(mock_compositor *mc) {
    ush_layer *layer = NULL;
    assert(ush_layer_open(mc->socket_name, &layer) == USH_OK);
    assert(ush_layer_roundtrip(layer) == USH_OK);
    assert(ush_layer_has_shell(layer) && ush_layer_has_shm(layer) && ush_layer_has_fractional_scale(layer));

    ush_layer_surface_config scfg = ush_layer_surface_config_default();
    scfg.width = 80U;
    scfg.height = 40U;
    ush_layer_surface *surf = NULL;
    assert(ush_layer_surface_open(layer, &scfg, &surf) == USH_OK);
    assert(ush_layer_roundtrip(layer) == USH_OK);

    ush_layer_cpu_config ccfg = ush_layer_cpu_config_default();
    ccfg.transparent = true;
    ccfg.text_quarter = true;
    ush_layer_cpu_target *target = NULL;
    assert(ush_layer_surface_open_cpu_target(surf, &ccfg, &target) == USH_OK);

    /* Immediate release: 3 distinct frames reuse 1 slot. */
    for (int i = 0; i < 3; i++) {
        umber_command cmd = {.kind = UMBER_FILL,
                             .x = 4.0f,
                             .y = 4.0f,
                             .w = 20.0f,
                             .h = 12.0f,
                             .colour = RGBA(40 + i * 50, 100, 200, 220)};
        umber_frame fr = {.commands = &cmd, .count = 1U, .clear = RGBA(0, 0, 0, 0)};
        assert(ush_layer_cpu_target_draw(target, &fr) == USH_OK);
        assert(ush_layer_roundtrip(layer) == USH_OK);
        assert_pixels_match_reference(mc, &fr, true);
    }
    ush_layer_cpu_stats st = {0};
    ush_layer_cpu_target_stats(target, &st);
    assert(st.buffers_created == 1U && st.buffers_reused == 2U && st.buffers_released == 3U);
    assert(st.active_slots == 1U && st.retired_slots == 0U);

    /* Delayed release: exercises double/triple buffering, retirement, and reap. */
    pthread_mutex_lock(&mc->mu);
    mc->auto_release = false;
    pthread_mutex_unlock(&mc->mu);
    for (int i = 0; i < 4; i++) {
        umber_command cmd = {.kind = UMBER_FILL,
                             .x = 4.0f,
                             .y = 4.0f,
                             .w = 20.0f,
                             .h = 12.0f,
                             .colour = RGBA(10, 40 + i * 40, 180, 255)};
        umber_frame fr = {.commands = &cmd, .count = 1U, .clear = RGBA(0, 0, 0, 0)};
        assert(ush_layer_cpu_target_draw(target, &fr) == USH_OK);
        assert(ush_layer_roundtrip(layer) == USH_OK);
    }
    ush_layer_cpu_target_stats(target, &st);
    assert(st.buffers_created == 4U && st.active_slots == 3U && st.retired_slots == 1U);

    pthread_mutex_lock(&mc->mu);
    mc->pending_release_all = true;
    mc->auto_release = true;
    pthread_mutex_unlock(&mc->mu);
    mock_wake(mc);
    assert(ush_layer_roundtrip(layer) == USH_OK);

    umber_command post_cmd = {
        .kind = UMBER_FILL, .x = 4.0f, .y = 4.0f, .w = 20.0f, .h = 12.0f, .colour = RGBA(200, 200, 10, 255)};
    umber_frame post_fr = {.commands = &post_cmd, .count = 1U, .clear = RGBA(0, 0, 0, 0)};
    assert(ush_layer_cpu_target_draw(target, &post_fr) == USH_OK);
    assert(ush_layer_roundtrip(layer) == USH_OK);
    ush_layer_cpu_target_stats(target, &st);
    assert(st.buffers_created == 4U && st.retired_slots == 0U && st.buffers_reused >= 3U);

    /* Fractional scale 1.25x (150/120) and 2.0x (240/120) over wp_viewporter. */
    pthread_mutex_lock(&mc->mu);
    mc->pending_scale = 150U;
    pthread_mutex_unlock(&mc->mu);
    mock_wake(mc);
    assert(ush_layer_roundtrip(layer) == USH_OK);
    assert(ush_layer_surface_scale_num(surf) == 150U);
    assert(ush_layer_cpu_target_draw(target, &post_fr) == USH_OK);
    assert(ush_layer_roundtrip(layer) == USH_OK);
    assert(mc->last_buf_w == 100 && mc->last_buf_h == 50);
    assert(mc->viewport_dst_w == 80 && mc->viewport_dst_h == 40);
    assert(mc->last_buf_format == WL_SHM_FORMAT_ARGB8888);
    assert_pixels_match_reference(mc, &post_fr, true);

    assert(ush_layer_cpu_target_resize(target, 240U) == USH_OK);
    assert(ush_layer_cpu_target_draw(target, &post_fr) == USH_OK);
    assert(ush_layer_roundtrip(layer) == USH_OK);
    assert(mc->last_buf_w == 160 && mc->last_buf_h == 80);
    assert(mc->viewport_dst_w == 80 && mc->viewport_dst_h == 40);

    ush_layer_cpu_target_close(target);
    ush_layer_surface_close(surf);
    ush_layer_close(layer);
}

static void test_damage_and_buffer_age(mock_compositor *mc) {
    ush_layer *layer = NULL;
    assert(ush_layer_open(mc->socket_name, &layer) == USH_OK);
    assert(ush_layer_roundtrip(layer) == USH_OK);

    ush_layer_surface_config scfg = ush_layer_surface_config_default();
    scfg.width = 120U;
    scfg.height = 80U;
    ush_layer_surface *surf = NULL;
    assert(ush_layer_surface_open(layer, &scfg, &surf) == USH_OK);
    assert(ush_layer_roundtrip(layer) == USH_OK);

    ush_layer_cpu_config ccfg = ush_layer_cpu_config_default();
    ccfg.transparent = false; /* Exercise XRGB8888 format too. */
    ush_layer_cpu_target *target = NULL;
    assert(ush_layer_surface_open_cpu_target(surf, &ccfg, &target) == USH_OK);

    umber_command cmds[4] = {
        {.kind = UMBER_FILL, .x = 0.0f, .y = 0.0f, .w = 120.0f, .h = 80.0f, .colour = RGBA(24, 28, 36, 255)},
        {.kind = UMBER_FILL, .x = 8.0f, .y = 8.0f, .w = 24.0f, .h = 20.0f, .colour = RGBA(200, 60, 60, 255)},
        {.kind = UMBER_FILL, .x = 88.0f, .y = 8.0f, .w = 24.0f, .h = 20.0f, .colour = RGBA(60, 200, 60, 255)},
        {.kind = UMBER_FILL, .x = 8.0f, .y = 56.0f, .w = 40.0f, .h = 16.0f, .colour = RGBA(60, 120, 220, 255)},
    };
    umber_frame fr = {.commands = cmds, .count = 4U, .clear = RGBA(0, 0, 0, 255)};

    /* Frame 1: full redraw, XRGB8888 format. */
    assert(ush_layer_cpu_target_draw(target, &fr) == USH_OK);
    assert(ush_layer_roundtrip(layer) == USH_OK);
    assert(mc->last_buf_format == WL_SHM_FORMAT_XRGB8888);
    assert_pixels_match_reference(mc, &fr, false);
    int commits_after_1 = mc->commit_count;

    /* Identical frame skips rasterization and commit. */
    assert(ush_layer_cpu_target_draw(target, &fr) == USH_OK);
    assert(ush_layer_roundtrip(layer) == USH_OK);
    assert(mc->commit_count == commits_after_1);

    /* Auto-diff partial redraw: change only right box (cmds[2]). */
    cmds[2].colour = RGBA(240, 220, 40, 255);
    assert(ush_layer_cpu_target_draw(target, &fr) == USH_OK);
    assert(ush_layer_roundtrip(layer) == USH_OK);
    assert(mc->commit_count == commits_after_1 + 1);
    assert(mc->last_dmg_count == 1);
    assert(mc->last_dmg[0].x >= 80 && mc->last_dmg[0].w <= 30 && mc->last_dmg[0].h <= 26);
    assert_pixels_match_reference(mc, &fr, false);

    /* Double-buffered age=2 damage: hold slot 0 busy while frame C edits left box and frame D edits bottom bar. */
    pthread_mutex_lock(&mc->mu);
    mc->auto_release = false;
    pthread_mutex_unlock(&mc->mu);

    cmds[1].colour = RGBA(180, 40, 220, 255);
    assert(ush_layer_cpu_target_draw(target, &fr) == USH_OK);
    assert(ush_layer_roundtrip(layer) == USH_OK);
    assert_pixels_match_reference(mc, &fr, false);

    cmds[3].colour = RGBA(40, 220, 220, 255);
    assert(ush_layer_cpu_target_draw(target, &fr) == USH_OK);
    assert(ush_layer_roundtrip(layer) == USH_OK);
    assert(mc->last_dmg_count == 1 && mc->last_dmg[0].y >= 50);
    assert_pixels_match_reference(mc, &fr, false);

    /* Release both slots, draw one more partial edit into the age=2 slot to verify multi-frame damage accumulation. */
    pthread_mutex_lock(&mc->mu);
    mc->pending_release_all = true;
    mc->auto_release = true;
    pthread_mutex_unlock(&mc->mu);
    mock_wake(mc);
    assert(ush_layer_roundtrip(layer) == USH_OK);

    /* Explicit caller damage rect. */
    cmds[2].colour = RGBA(255, 100, 100, 255);
    umber_cpu_rect exp = {.x = 88, .y = 8, .w = 24, .h = 20};
    assert(ush_layer_cpu_target_draw_damaged(target, &fr, &exp, 1U) == USH_OK);
    assert(ush_layer_roundtrip(layer) == USH_OK);
    assert(mc->last_dmg_count == 1 && mc->last_dmg[0].x == 88 && mc->last_dmg[0].y == 8 && mc->last_dmg[0].w == 24 &&
           mc->last_dmg[0].h == 20);
    assert_pixels_match_reference(mc, &fr, false);

    ush_layer_cpu_stats st = {0};
    ush_layer_cpu_target_stats(target, &st);
    assert(st.partial_redraws >= 2U && st.frames_skipped_unchanged == 1U);

    ush_layer_cpu_target_close(target);
    ush_layer_surface_close(surf);
    ush_layer_close(layer);
}

static void test_shed_restore_and_measure(mock_compositor *mc) {
    ush_layer *layer = NULL;
    assert(ush_layer_open(mc->socket_name, &layer) == USH_OK);
    assert(ush_layer_roundtrip(layer) == USH_OK);

    ush_layer_surface_config scfg = ush_layer_surface_config_default();
    scfg.width = 64U;
    scfg.height = 48U;
    ush_layer_surface *surf = NULL;
    assert(ush_layer_surface_open(layer, &scfg, &surf) == USH_OK);
    assert(ush_layer_roundtrip(layer) == USH_OK);

    ush_layer_cpu_config ccfg = ush_layer_cpu_config_default();
    ccfg.text_quarter = true;
    ush_layer_cpu_target *target = NULL;
    assert(ush_layer_surface_open_cpu_target(surf, &ccfg, &target) == USH_OK);
    assert(!ush_layer_cpu_target_is_shed(target));
    assert(ush_layer_cpu_target_cpu(target) != NULL);

    /* GPU-free measure core works with umber-shell's text_area measure ops. */
    umber *mc_core = ush_layer_cpu_target_measure_core(target);
    assert(mc_core != NULL);
    ush_text_measure_umber_ctx mctx = {.core = mc_core, .size = 14.0f, .weight = 400, .family = 0U};
    ush_text_area_ops ops = ush_text_area_ops_from_umber(&mctx);
    ush_text_area *ta = NULL;
    assert(ush_text_area_open(&ta) == USH_OK);
    bool changed = false;
    assert(ush_text_area_insert_utf8(ta, "hello cpu target", 16U, 0U, 200.0f, 80.0f, &ops, &changed) == USH_OK);
    assert(changed && ush_text_area_line_count(ta) >= 1U);
    ush_text_area_close(ta);

    umber_command cmd = {
        .kind = UMBER_FILL, .x = 6.0f, .y = 6.0f, .w = 40.0f, .h = 28.0f, .colour = RGBA(90, 140, 220, 240)};
    umber_frame fr = {.commands = &cmd, .count = 1U, .clear = RGBA(0, 0, 0, 0)};
    assert(ush_layer_cpu_target_draw(target, &fr) == USH_OK);
    assert(ush_layer_roundtrip(layer) == USH_OK);
    assert_pixels_match_reference(mc, &fr, true);

    /* Shed on same surface, then restore and redraw. */
    ush_layer_cpu_target_shed(target);
    assert(ush_layer_cpu_target_is_shed(target));
    assert(ush_layer_cpu_target_measure_core(target) == NULL);
    assert(ush_layer_cpu_target_cpu(target) == NULL);
    ush_layer_cpu_stats st = {0};
    ush_layer_cpu_target_stats(target, &st);
    assert(st.shed && st.active_slots == 0U && st.retired_slots == 0U);

    assert(ush_layer_cpu_target_restore(target, NULL) == USH_OK);
    assert(!ush_layer_cpu_target_is_shed(target));
    assert(ush_layer_cpu_target_measure_core(target) != NULL);
    assert(ush_layer_cpu_target_draw(target, &fr) == USH_OK);
    assert(ush_layer_roundtrip(layer) == USH_OK);
    assert_pixels_match_reference(mc, &fr, true);

    /* Shed, close surface, reopen a new surface, rebind via restore, and draw. */
    ush_layer_cpu_target_shed(target);
    ush_layer_surface_close(surf);
    assert(ush_layer_cpu_target_draw(target, &fr) == USH_ERR_UNAVAILABLE);

    scfg.width = 72U;
    scfg.height = 56U;
    ush_layer_surface *surf2 = NULL;
    assert(ush_layer_surface_open(layer, &scfg, &surf2) == USH_OK);
    assert(ush_layer_roundtrip(layer) == USH_OK);
    assert(ush_layer_cpu_target_restore(target, surf2) == USH_OK);
    assert(ush_layer_cpu_target_draw(target, &fr) == USH_OK);
    assert(ush_layer_roundtrip(layer) == USH_OK);
    assert(mc->last_buf_w == 72 && mc->last_buf_h == 56);
    assert_pixels_match_reference(mc, &fr, true);

    ush_layer_cpu_target_close(target);
    ush_layer_surface_close(surf2);
    ush_layer_close(layer);
}

static void mock_trigger_configure(mock_compositor *mc, uint32_t serial, uint32_t w, uint32_t h) {
    pthread_mutex_lock(&mc->mu);
    mc->pending_conf_serial = serial;
    mc->pending_conf_w = w;
    mc->pending_conf_h = h;
    mc->pending_send_configure = true;
    pthread_mutex_unlock(&mc->mu);
    mock_wake(mc);
}

static void test_atomic_geometry_delayed_configure(mock_compositor *mc) {
    pthread_mutex_lock(&mc->mu);
    mc->delay_configure = true;
    mc->all_commit_count = 0;
    mc->last_buf_w = 0;
    mc->last_buf_h = 0;
    mc->pending_ack_serial = 0U;
    pthread_mutex_unlock(&mc->mu);

    ush_layer *layer = NULL;
    assert(ush_layer_open(mc->socket_name, &layer) == USH_OK);
    assert(ush_layer_roundtrip(layer) == USH_OK);

    ush_layer_surface_config scfg = ush_layer_surface_config_default();
    scfg.anchor = USH_LAYER_ANCHOR_TOP | USH_LAYER_ANCHOR_LEFT;
    scfg.margins = (ush_layer_margins){.top = 200, .left = 100};
    scfg.width = 120U;
    scfg.height = 80U;
    ush_layer_surface *surf = NULL;
    assert(ush_layer_surface_open(layer, &scfg, &surf) == USH_OK);
    assert(ush_layer_roundtrip(layer) == USH_OK);

    ush_layer_cpu_config ccfg = ush_layer_cpu_config_default();
    ush_layer_cpu_target *target = NULL;
    assert(ush_layer_surface_open_cpu_target(surf, &ccfg, &target) == USH_OK);

    umber_command c1 = {
        .kind = UMBER_FILL, .x = 0.0f, .y = 0.0f, .w = 120.0f, .h = 80.0f, .colour = RGBA(40, 80, 160, 255)};
    umber_frame fr1 = {.commands = &c1, .count = 1U, .clear = RGBA(0, 0, 0, 0)};
    assert(ush_layer_cpu_target_draw(target, &fr1) == USH_OK);
    assert(ush_layer_roundtrip(layer) == USH_OK);

    ush_layer_geometry ag = {0};
    ush_layer_geometry pg = {0};
    assert(ush_layer_surface_applied_geometry(surf, &ag));
    assert(ag.margins.left == 100 && ag.margins.top == 200 && ag.width == 120U && ag.height == 80U);
    assert(!ush_layer_surface_geometry_pending(surf));

    /* Margin-only move (drag): applies immediately without waiting for configure. */
    assert(ush_layer_surface_request_geometry(surf, 140, 210, 120U, 80U) == USH_OK);
    assert(ush_layer_roundtrip(layer) == USH_OK);
    assert(!ush_layer_surface_geometry_pending(surf));
    assert(ush_layer_surface_applied_geometry(surf, &ag));
    assert(ag.margins.left == 140 && ag.margins.top == 210);
    assert(mc->committed_margin_l == 140 && mc->committed_margin_t == 210);

    /* Grow upward (e.g. dropdown opens above): set_size commits alone; margin & viewport stay old. */
    int log_start = mc->all_commit_count;
    assert(ush_layer_surface_request_geometry(surf, 140, 60, 120U, 230U) == USH_OK);
    assert(ush_layer_roundtrip(layer) == USH_OK);
    assert(ush_layer_surface_geometry_pending(surf));
    assert(ush_layer_surface_applied_geometry(surf, &ag));
    assert(ag.margins.left == 140 && ag.margins.top == 210 && ag.width == 120U && ag.height == 80U);
    assert(ush_layer_surface_pending_geometry(surf, &pg));
    assert(pg.margins.left == 140 && pg.margins.top == 60 && pg.width == 120U && pg.height == 230U);
    assert(mc->committed_margin_t == 210 && mc->viewport_dst_h == 80 && mc->last_buf_h == 80);

    /* Drawing while configure is delayed must still use applied geometry (120x80, top=210). */
    c1.colour = RGBA(50, 90, 170, 255);
    assert(ush_layer_cpu_target_draw(target, &fr1) == USH_OK);
    assert(ush_layer_roundtrip(layer) == USH_OK);
    assert(mc->committed_margin_t == 210 && mc->viewport_dst_h == 80 && mc->last_buf_h == 80);

    /* Compositor sends delayed configure; unrelated empty commit before draw must NOT leak new margin. */
    mock_trigger_configure(mc, 10U, 120U, 230U);
    assert(ush_layer_roundtrip(layer) == USH_OK);
    assert(!ush_layer_surface_geometry_pending(surf));
    assert(ush_layer_surface_applied_geometry(surf, &ag));
    assert(ag.margins.top == 60 && ag.width == 120U && ag.height == 230U);
    assert(ush_layer_surface_commit(surf) == USH_OK);
    assert(ush_layer_roundtrip(layer) == USH_OK);
    assert(mc->committed_margin_t == 210 && mc->viewport_dst_h == 80 && mc->last_buf_h == 80);

    /* Drawing the new size atomically commits margin, ack_configure, viewport, and 120x230 buffer. */
    umber_command c2 = {
        .kind = UMBER_FILL, .x = 0.0f, .y = 0.0f, .w = 120.0f, .h = 230.0f, .colour = RGBA(80, 160, 80, 255)};
    umber_frame fr2 = {.commands = &c2, .count = 1U, .clear = RGBA(0, 0, 0, 0)};
    assert(ush_layer_cpu_target_draw(target, &fr2) == USH_OK);
    assert(ush_layer_roundtrip(layer) == USH_OK);
    assert(mc->committed_margin_t == 60 && mc->viewport_dst_h == 230 && mc->last_buf_h == 230);
    assert(mc->commits[mc->all_commit_count - 1].acked_serial == 10U);

    /* Shrink back down with rapid double resize: stale configure (120x160) is ignored until 120x80 arrives. */
    assert(ush_layer_surface_request_geometry(surf, 140, 130, 120U, 160U) == USH_OK);
    assert(ush_layer_surface_request_geometry(surf, 140, 210, 120U, 80U) == USH_OK);
    assert(ush_layer_roundtrip(layer) == USH_OK);
    mock_trigger_configure(mc, 11U, 120U, 160U);
    assert(ush_layer_roundtrip(layer) == USH_OK);
    assert(ush_layer_surface_geometry_pending(surf));
    assert(ush_layer_surface_applied_geometry(surf, &ag));
    assert(ag.height == 230U && ag.margins.top == 60);

    mock_trigger_configure(mc, 12U, 120U, 80U);
    assert(ush_layer_roundtrip(layer) == USH_OK);
    assert(!ush_layer_surface_geometry_pending(surf));
    assert(ush_layer_surface_applied_geometry(surf, &ag));
    assert(ag.height == 80U && ag.margins.top == 210);
    assert(ush_layer_cpu_target_draw(target, &fr1) == USH_OK);
    assert(ush_layer_roundtrip(layer) == USH_OK);
    assert(mc->committed_margin_t == 210 && mc->viewport_dst_h == 80 && mc->last_buf_h == 80);

    /* Audit every commit during grow + shrink: never pair new margin or viewport with old buffer. */
    for (int i = log_start; i < mc->all_commit_count; i++) {
        mock_commit_rec r = mc->commits[i];
        assert(r.eff_buf_h == r.vp_h);
        if (r.eff_buf_h == 80) {
            assert(r.margin_t == 210);
        } else if (r.eff_buf_h == 230) {
            assert(r.margin_t == 60);
        } else {
            assert(0 && "unexpected buffer height");
        }
    }

    pthread_mutex_lock(&mc->mu);
    mc->delay_configure = false;
    pthread_mutex_unlock(&mc->mu);

    ush_layer_cpu_target_close(target);
    ush_layer_surface_close(surf);
    ush_layer_close(layer);
}

int main(void) {
    mock_compositor mc;
    mock_start(&mc);
    test_buffer_reuse_release_and_scale(&mc);
    test_damage_and_buffer_age(&mc);
    test_shed_restore_and_measure(&mc);
    test_atomic_geometry_delayed_configure(&mc);
    mock_stop(&mc);
    puts("test_layer_cpu: OK");
    return 0;
}
