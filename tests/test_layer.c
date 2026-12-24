#define _GNU_SOURCE

#include <umber-shell/layer.h>

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef USH_HAVE_WAYLAND_SERVER
#include <poll.h>
#include <pthread.h>
#include <sys/stat.h>
#include <unistd.h>
#include <wayland-server-core.h>
#include <wayland-server-protocol.h>
#endif

static void test_math_helpers(void) {
    assert(ush_layer_scale_pixels(0U, 120U) == 0U);
    assert(ush_layer_scale_pixels(100U, 0U) == 0U);
    assert(ush_layer_scale_pixels(200U, 120U) == 200U);
    assert(ush_layer_scale_pixels(200U, 150U) == 250U);
    assert(ush_layer_scale_pixels(100U, 180U) == 150U);
    assert(ush_layer_scale_pixels(1U, 1U) == 1U);
    assert(ush_layer_scale_pixels(132U, UINT32_MAX) == 0U);

    assert(ush_layer_rgba_to_premul_argb(0xFF0000FFU) == 0xFFFF0000U);
    assert(ush_layer_rgba_to_premul_argb(0xFF00FF00U) == 0xFF00FF00U);
    assert(ush_layer_rgba_to_premul_argb(0xFFFF0000U) == 0xFF0000FFU);
    assert(ush_layer_rgba_to_premul_argb(0x00123456U) == 0x00000000U);
    assert(ush_layer_rgba_to_premul_argb(0x80FFFFFFU) == 0x80808080U);
}

static void test_defaults_and_null_guards(void) {
    ush_layer_surface_config cfg = ush_layer_surface_config_default();
    assert(cfg.plane == USH_LAYER_OVERLAY);
    assert(cfg.keyboard == USH_LAYER_KEYBOARD_NONE);
    assert(cfg.input_mode == USH_LAYER_INPUT_NONE);

    assert(ush_layer_open(NULL, NULL) == USH_ERR_INVALID_ARG);
    ush_layer *bad = NULL;
    assert(ush_layer_open("ush-nonexistent-wayland-display-999999", &bad) == USH_ERR_UNAVAILABLE);
    assert(bad == NULL);

    ush_layer_close(NULL);
    ush_layer_surface_close(NULL);
    ush_layer_strip_close(NULL);
    ush_layer_cpu_target_close(NULL);
    ush_layer_cpu_target_shed(NULL);
    ush_layer_cpu_target_invalidate(NULL);
    assert(ush_layer_cpu_target_is_shed(NULL));
    assert(ush_layer_cpu_target_measure_core(NULL) == NULL);
    assert(ush_layer_cpu_target_cpu(NULL) == NULL);
    ush_layer_cpu_config ccfg = ush_layer_cpu_config_default();
    assert(ccfg.transparent && !ccfg.text_quarter && ccfg.face_count == 0);
    ush_layer_cpu_target *bad_cpu = NULL;
    assert(ush_layer_surface_open_cpu_target(NULL, &ccfg, &bad_cpu) == USH_ERR_INVALID_ARG);
    assert(ush_layer_cpu_target_resize(NULL, 120U) == USH_ERR_INVALID_ARG);
    assert(ush_layer_cpu_target_draw(NULL, NULL) == USH_ERR_INVALID_ARG);
    assert(ush_layer_cpu_target_restore(NULL, NULL) == USH_ERR_INVALID_ARG);
    ush_layer_cpu_stats cstats = {.frames_drawn = 99U};
    ush_layer_cpu_target_stats(NULL, &cstats);
    assert(cstats.frames_drawn == 0U);
    assert(ush_layer_display_fd(NULL) == -1);
    assert(!ush_layer_has_shell(NULL));
    assert(!ush_layer_has_subcompositor(NULL));
    ush_layer_surface *no_child = NULL;
    assert(ush_layer_child_open(NULL, 0, 0, 10U, 10U, &no_child) == USH_ERR_INVALID_ARG);
    assert(ush_layer_surface_parent(NULL) == NULL);
    assert(!ush_layer_has_shm(NULL));
    assert(!ush_layer_has_keyboard(NULL));
    assert(!ush_layer_has_cursor_shape(NULL));
    assert(!ush_layer_has_capture(NULL));
    assert(ush_layer_capture_protocol_best(NULL) == USH_LAYER_CAPTURE_NONE);
    ush_layer_capture_config cap_cfg = ush_layer_capture_config_default();
    assert(cap_cfg.timeout_ms > 0U && !cap_cfg.prefer_wlr_screencopy);
    ush_layer_capture *bad_cap = NULL;
    assert(ush_layer_capture_start(NULL, &cap_cfg, NULL, NULL, &bad_cap) == USH_ERR_INVALID_ARG);
    assert(ush_layer_capture_timeout_ms(NULL, 0U) == -1);
    ush_layer_capture_check_timeout(NULL, 0U);
    assert(ush_layer_capture_state_get(NULL) == USH_LAYER_CAPTURE_IDLE);
    ush_layer_capture_result cap_res = {0};
    assert(!ush_layer_capture_result_get(NULL, &cap_res));
    ush_layer_capture_close(NULL);
    ush_layer_rect lrect = {0};
    assert(!ush_layer_surface_logical_rect(NULL, &lrect));
    assert(ush_layer_cpu_target_capture_backdrop(NULL, 100U, NULL, NULL) == USH_ERR_INVALID_ARG);
    assert(ush_layer_cpu_target_capture_backdrop_region(NULL, &cap_cfg, NULL, NULL) == USH_ERR_INVALID_ARG);
    assert(ush_layer_cpu_target_backdrop_timeout_ms(NULL, 0U) == -1);
    ush_layer_cpu_target_check_backdrop_timeout(NULL, 0U);
    assert(ush_layer_cpu_target_wait_backdrop(NULL, 10U) == USH_ERR_INVALID_ARG);
    assert(ush_layer_cpu_target_backdrop_state(NULL) == USH_LAYER_CAPTURE_IDLE);
    assert(ush_layer_cpu_target_backdrop_protocol(NULL) == USH_LAYER_CAPTURE_NONE);
    assert(!ush_layer_cpu_target_has_backdrop(NULL));
    ush_layer_cpu_target_clear_backdrop(NULL);
    assert(ush_layer_surface_scale_num(NULL) == (uint32_t)USH_LAYER_SCALE_UNIT);
    assert(ush_layer_surface_open(NULL, &cfg, NULL) == USH_ERR_INVALID_ARG);
    assert(ush_layer_strip_open(NULL, NULL, NULL) == USH_ERR_INVALID_ARG);
    assert(ush_layer_surface_set_keyboard_interactivity(NULL, USH_LAYER_KEYBOARD_ON_DEMAND) == USH_ERR_INVALID_ARG);
    assert(ush_layer_surface_set_anchor(NULL, USH_LAYER_ANCHOR_TOP) == USH_ERR_INVALID_ARG);
    assert(ush_layer_surface_request_geometry(NULL, 0, 0, 32U, 16U) == USH_ERR_INVALID_ARG);
    ush_layer_geometry lgeom = {0};
    assert(!ush_layer_surface_applied_geometry(NULL, &lgeom));
    assert(!ush_layer_surface_pending_geometry(NULL, &lgeom));
    assert(!ush_layer_surface_geometry_pending(NULL));
    uint32_t ow = 123U;
    uint32_t oh = 456U;
    assert(!ush_layer_surface_output_size(NULL, &ow, &oh));
    assert(ow == 123U && oh == 456U);
    assert(ush_layer_surface_output_name(NULL) == NULL);
    assert(ush_layer_output_count(NULL) == 0U);
    ush_layer_output_info oi = {0};
    assert(!ush_layer_output_info_at(NULL, 0U, &oi));
    ush_layer_set_keyboard_callback(NULL, NULL, NULL);
    assert(ush_layer_repeat_timeout_ms(NULL, 1000ULL) == -1);
    ush_layer_dispatch_repeat(NULL, 1000ULL);
    assert(ush_layer_set_cursor_shape(NULL, 0U, USH_LAYER_CURSOR_DEFAULT) == USH_ERR_INVALID_ARG);

    ush_clipboard_ops clip = ush_layer_clipboard_ops();
    assert(clip.get_text != NULL && clip.set_text != NULL && clip.free_text != NULL);
    const char *orig_wl = getenv("WAYLAND_DISPLAY");
    char saved_wl[256] = "";
    if (orig_wl != NULL) {
        size_t n = strlen(orig_wl);
        if (n >= sizeof saved_wl) {
            n = sizeof saved_wl - 1U;
        }
        memcpy(saved_wl, orig_wl, n);
        saved_wl[n] = '\0';
    }
    assert(unsetenv("WAYLAND_DISPLAY") == 0);
    char *clip_text = NULL;
    size_t clip_len = 0U;
    assert(clip.get_text(clip.userdata, &clip_text, &clip_len) == USH_ERR_UNAVAILABLE);
    assert(clip.set_text(clip.userdata, "abc", 3U) == USH_ERR_UNAVAILABLE);
    assert(clip.set_text(clip.userdata, NULL, 1U) == USH_ERR_INVALID_ARG);
    if (orig_wl != NULL) {
        assert(setenv("WAYLAND_DISPLAY", saved_wl, 1) == 0);
    }
}

static void noop_key_cb(void *user_data, const ush_layer_key_event *event) {
    (void)user_data;
    (void)event;
}

static void test_live_wayland_layer_and_strips(void) {
    const char *wl = getenv("WAYLAND_DISPLAY");
    if (wl == NULL || wl[0] == '\0') {
        return;
    }
    ush_layer *layer = NULL;
    if (ush_layer_open(NULL, &layer) != USH_OK) {
        return;
    }
    assert(ush_layer_display_fd(layer) >= 0);
    assert(ush_layer_roundtrip(layer) == USH_OK);
    if (!ush_layer_has_shell(layer)) {
        ush_layer_close(layer);
        return;
    }
    size_t out_n = ush_layer_output_count(layer);
    ush_layer_output_info oi = {0};
    assert(!ush_layer_output_info_at(layer, out_n, &oi));
    for (size_t i = 0U; i < out_n; ++i) {
        assert(ush_layer_output_info_at(layer, i, &oi));
        assert(oi.logical_w > 0U && oi.logical_h > 0U);
    }

    ush_layer_surface_config def = ush_layer_surface_config_default();
    ush_layer_surface *def_surf = NULL;
    assert(ush_layer_surface_open(layer, &def, &def_surf) == USH_OK);
    assert(ush_layer_roundtrip(layer) == USH_OK);
    assert(ush_layer_surface_is_configured(def_surf));
    ush_layer_surface_close(def_surf);

    ush_layer_surface_config bad = def;
    bad.width = 0U;
    ush_layer_surface *bad_surf = NULL;
    assert(ush_layer_surface_open(layer, &bad, &bad_surf) == USH_ERR_INVALID_ARG);
    bad = def;
    bad.plane = (ush_layer_plane)7;
    assert(ush_layer_surface_open(layer, &bad, &bad_surf) == USH_ERR_INVALID_ARG);
    bad = def;
    bad.anchor = 0x20U;
    assert(ush_layer_surface_open(layer, &bad, &bad_surf) == USH_ERR_INVALID_ARG);
    bad = def;
    bad.output_name = "USH-NO-SUCH-MONITOR-999";
    assert(ush_layer_surface_open(layer, &bad, &bad_surf) == USH_ERR_UNAVAILABLE);
    assert(ush_layer_roundtrip(layer) == USH_OK);

    ush_layer_surface_config cfg = ush_layer_surface_config_default();
    cfg.namespace_name = "ush-layer-test";
    cfg.plane = USH_LAYER_OVERLAY;
    cfg.anchor = USH_LAYER_ANCHOR_TOP | USH_LAYER_ANCHOR_LEFT;
    cfg.margins = (ush_layer_margins){.top = 8, .left = 8};
    cfg.width = 32U;
    cfg.height = 16U;
    cfg.keyboard = USH_LAYER_KEYBOARD_NONE;
    cfg.input_mode = USH_LAYER_INPUT_NONE;

    ush_layer_surface *surf = NULL;
    assert(ush_layer_surface_open(layer, &cfg, &surf) == USH_OK);
    assert(ush_layer_surface_set_size(surf, 0U, 16U) == USH_ERR_INVALID_ARG);
    assert(ush_layer_roundtrip(layer) == USH_OK);
    assert(ush_layer_surface_is_configured(surf));
    assert(!ush_layer_surface_is_closed(surf));
    assert(ush_layer_surface_scale_num(surf) >= (uint32_t)USH_LAYER_SCALE_UNIT);

    uint32_t lw = 0U;
    uint32_t lh = 0U;
    ush_layer_surface_logical_size(surf, &lw, &lh);
    assert(lw == 32U && lh == 16U);

    ush_layer_rect hit = {.x = 0, .y = 0, .width = 16, .height = 16};
    assert(ush_layer_surface_set_input_region(surf, USH_LAYER_INPUT_RECTS, &hit, 1U) == USH_OK);
    assert(ush_layer_surface_set_margin(surf, (ush_layer_margins){.top = 12, .left = 12}) == USH_OK);

    /* Dynamic keyboard interactivity & anchor updates. */
    assert(ush_layer_surface_set_keyboard_interactivity(surf, (ush_layer_keyboard)99) == USH_ERR_INVALID_ARG);
    assert(ush_layer_surface_set_keyboard_interactivity(surf, USH_LAYER_KEYBOARD_ON_DEMAND) == USH_OK);
    assert(ush_layer_surface_set_anchor(surf, 0x40U) == USH_ERR_INVALID_ARG);
    assert(ush_layer_surface_set_anchor(surf, USH_LAYER_ANCHOR_BOTTOM | USH_LAYER_ANCHOR_RIGHT) == USH_OK);
    assert(ush_layer_surface_commit(surf) == USH_OK);
    assert(ush_layer_roundtrip(layer) == USH_OK);
    assert(ush_layer_surface_set_keyboard_interactivity(surf, USH_LAYER_KEYBOARD_NONE) == USH_OK);
    assert(ush_layer_surface_commit(surf) == USH_OK);
    assert(ush_layer_roundtrip(layer) == USH_OK);

    /* Keyboard callback, repeat polling, and cursor shape validation. */
    ush_layer_set_keyboard_callback(layer, noop_key_cb, NULL);
    assert(ush_layer_repeat_timeout_ms(layer, 1000ULL) == -1);
    ush_layer_dispatch_repeat(layer, 1000ULL);
    assert(ush_layer_set_cursor_shape(layer, 0U, (ush_layer_cursor)99) == USH_ERR_INVALID_ARG);
    ush_status cur_st = ush_layer_set_cursor_shape(layer, 0U, USH_LAYER_CURSOR_TEXT);
    assert(cur_st == (ush_layer_has_cursor_shape(layer) ? USH_OK : USH_ERR_UNAVAILABLE));

    /* Output logical size query when output is resolved. */
    uint32_t out_w = 0U;
    uint32_t out_h = 0U;
    if (ush_layer_surface_output_size(surf, &out_w, &out_h)) {
        assert(out_w > 0U && out_h > 0U);
    }

    if (ush_layer_has_subcompositor(layer) && ush_layer_has_shm(layer)) {
        ush_layer_strip_spec spec = {
            .x = -2,
            .y = -2,
            .width = 36,
            .height = 2,
            .rgba = 0xE030B0FFU,
            .visible = true,
        };
        ush_layer_strip *strip = NULL;
        assert(ush_layer_strip_open(surf, &spec, &strip) == USH_OK);
        spec.rgba = 0xE0FF8020U;
        assert(ush_layer_strip_update(strip, &spec) == USH_OK);
        spec.visible = false;
        assert(ush_layer_strip_update(strip, &spec) == USH_OK);
        assert(ush_layer_surface_commit(surf) == USH_OK);
        assert(ush_layer_roundtrip(layer) == USH_OK);
        ush_layer_strip_close(strip);

        /* A child surface sits outside the parent's box, moves and resizes through request_geometry,
         * and closes with its parent's surfaces intact. */
        ush_layer_surface *child = NULL;
        assert(ush_layer_child_open(surf, 4, -40, 30U, 36U, &child) == USH_OK);
        assert(ush_layer_surface_parent(child) == surf);
        assert(ush_layer_surface_is_configured(child));
        ush_layer_surface *grandchild = NULL;
        assert(ush_layer_child_open(child, 0, 0, 4U, 4U, &grandchild) == USH_ERR_INVALID_ARG);
        assert(ush_layer_surface_request_geometry(child, 6, -44, 30U, 36U) == USH_OK);
        ush_layer_geometry cg = {0};
        assert(ush_layer_surface_applied_geometry(child, &cg));
        assert(cg.margins.left == 6 && cg.margins.top == -44 && cg.width == 30U && cg.height == 36U);
        assert(ush_layer_surface_request_geometry(child, 6, -60, 30U, 52U) == USH_OK);
        assert(!ush_layer_surface_geometry_pending(child));
        assert(ush_layer_surface_applied_geometry(child, &cg));
        assert(cg.height == 52U && cg.margins.top == -60);
        assert(ush_layer_surface_scale_num(child) == ush_layer_surface_scale_num(surf));
        assert(ush_layer_surface_commit(surf) == USH_OK);
        assert(ush_layer_roundtrip(layer) == USH_OK);
        ush_layer_surface_close(child);
        assert(ush_layer_surface_commit(surf) == USH_OK);
        assert(ush_layer_roundtrip(layer) == USH_OK);
    }

    ush_layer_surface_close(surf);
    ush_layer_close(layer);
}

#ifdef USH_HAVE_WAYLAND_SERVER
enum {
    MOCK_MAX_BUFS = 64,
    MOCK_MAX_SURFS = 16,
    MOCK_REGION = 64, /* covered logical pixels are tracked in a square this wide */
};

typedef struct mock_strip_server mock_strip_server;

typedef struct mock_buf_track {
    struct wl_resource *res;
    struct wl_listener destroy_listener;
    mock_strip_server *ms;
} mock_buf_track;

typedef struct mock_region {
    bool on[MOCK_REGION][MOCK_REGION];
} mock_region;

typedef struct mock_surf_state {
    struct wl_resource *res;
    mock_strip_server *ms;
    bool is_parent;
    bool is_subsurface;
    bool is_sync;
    struct wl_resource *attached_buf;
    int pending_vp_w;
    int pending_vp_h;
    int vp_w;
    int vp_h;
    int attach_count;
    int commit_count;
    bool last_commit_had_buf;
    int last_buf_w;
    int last_buf_h;
    uint32_t last_buf_fmt;
    uint32_t last_pixel0;
    bool has_effect;
    int region_sets;
    mock_region pending_blur;
    mock_region blur; /* as of the last commit */
    int glass_objects;
    int glass_sends;
    int glass_pending;
    int glass_shapes; /* as of the last commit */
    double glass_shape[9];
    float glass_values[41];
} mock_surf_state;

struct mock_strip_server {
    struct wl_display *dpy;
    struct wl_event_loop *loop;
    char runtime_dir[64];
    char socket_name[64];
    char saved_xdg[256];
    bool had_xdg;
    int wake_pipe[2];
    pthread_t thread;
    pthread_mutex_t mu;
    bool running;

    bool expose_viewporter;
    bool expose_frac_mgr;
    bool delay_configure;
    uint32_t blur_capabilities;
    struct wl_global *glass_global;
    struct wl_resource *glass_mgr;
    int glass_step; /* 1 stops drawing, 2 withdraws the global, 3 offers it again */
    bool pending_send_configure;
    uint32_t pending_conf_serial;
    uint32_t pending_conf_w;
    uint32_t pending_conf_h;

    struct wl_resource *lsurf_res;
    mock_surf_state *parent;
    uint32_t acked_serial;
    int subsurface_count;
    int sync_count;

    mock_surf_state surfs[MOCK_MAX_SURFS];
    int surf_count;
    mock_buf_track bufs[MOCK_MAX_BUFS];
    int buf_seen;
    int buf_destroyed;
};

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

static void on_mock_buf_destroy(struct wl_listener *listener, void *data) {
    (void)data;
    mock_buf_track *bt = wl_container_of(listener, bt, destroy_listener);
    mock_strip_server *ms = bt->ms;
    wl_list_remove(&bt->destroy_listener.link);
    bt->res = NULL;
    pthread_mutex_lock(&ms->mu);
    ms->buf_destroyed++;
    pthread_mutex_unlock(&ms->mu);
}

static void track_mock_buf(mock_strip_server *ms, struct wl_resource *buf) {
    if (buf == NULL) {
        return;
    }
    for (int i = 0; i < ms->buf_seen; i++) {
        if (ms->bufs[i].res == buf) {
            return;
        }
    }
    assert(ms->buf_seen < MOCK_MAX_BUFS);
    mock_buf_track *bt = &ms->bufs[ms->buf_seen++];
    bt->res = buf;
    bt->ms = ms;
    bt->destroy_listener.notify = on_mock_buf_destroy;
    wl_resource_add_destroy_listener(buf, &bt->destroy_listener);
}

static void mock_region_destroy(struct wl_client *client, struct wl_resource *res) {
    (void)client;
    wl_resource_destroy(res);
}

static void mock_region_add(struct wl_client *client, struct wl_resource *res, int32_t x, int32_t y, int32_t w,
                            int32_t h) {
    (void)client;
    mock_region *region = wl_resource_get_user_data(res);
    for (int32_t py = y < 0 ? 0 : y; py < y + h && py < MOCK_REGION; py++) {
        for (int32_t px = x < 0 ? 0 : x; px < x + w && px < MOCK_REGION; px++) {
            region->on[py][px] = true;
        }
    }
}

static void mock_region_free(struct wl_resource *res) {
    free(wl_resource_get_user_data(res));
}

static void mock_region_subtract(struct wl_client *client, struct wl_resource *res, int32_t x, int32_t y, int32_t w,
                                 int32_t h) {
    (void)client;
    (void)res;
    (void)x;
    (void)y;
    (void)w;
    (void)h;
}

static const struct wl_region_interface mock_region_impl = {
    .destroy = mock_region_destroy,
    .add = mock_region_add,
    .subtract = mock_region_subtract,
};

static void mock_surf_destroy(struct wl_client *client, struct wl_resource *res) {
    (void)client;
    wl_resource_destroy(res);
}

static void mock_surf_attach(struct wl_client *client, struct wl_resource *res, struct wl_resource *buf, int32_t x,
                             int32_t y) {
    (void)client;
    (void)x;
    (void)y;
    mock_surf_state *ss = wl_resource_get_user_data(res);
    mock_strip_server *ms = ss->ms;
    pthread_mutex_lock(&ms->mu);
    ss->attached_buf = buf;
    if (buf != NULL) {
        ss->attach_count++;
        track_mock_buf(ms, buf);
    }
    pthread_mutex_unlock(&ms->mu);
}

static void mock_surf_damage(struct wl_client *client, struct wl_resource *res, int32_t x, int32_t y, int32_t w,
                             int32_t h) {
    (void)client;
    (void)res;
    (void)x;
    (void)y;
    (void)w;
    (void)h;
}

static void mock_surf_frame(struct wl_client *client, struct wl_resource *res, uint32_t cb) {
    (void)res;
    struct wl_resource *r = wl_resource_create(client, &wl_callback_interface, 1, cb);
    wl_callback_send_done(r, 1U);
    wl_resource_destroy(r);
}

static void mock_surf_set_opaque(struct wl_client *client, struct wl_resource *res, struct wl_resource *reg) {
    (void)client;
    (void)res;
    (void)reg;
}

static void mock_surf_set_input(struct wl_client *client, struct wl_resource *res, struct wl_resource *reg) {
    (void)client;
    (void)res;
    (void)reg;
}

static void mock_surf_commit(struct wl_client *client, struct wl_resource *res) {
    (void)client;
    mock_surf_state *ss = wl_resource_get_user_data(res);
    mock_strip_server *ms = ss->ms;
    pthread_mutex_lock(&ms->mu);
    ss->commit_count++;
    ss->last_commit_had_buf = ss->attached_buf != NULL;
    if (ss->attached_buf != NULL) {
        struct wl_shm_buffer *sb = wl_shm_buffer_get(ss->attached_buf);
        if (sb != NULL) {
            wl_shm_buffer_begin_access(sb);
            ss->last_buf_w = wl_shm_buffer_get_width(sb);
            ss->last_buf_h = wl_shm_buffer_get_height(sb);
            ss->last_buf_fmt = wl_shm_buffer_get_format(sb);
            const uint32_t *px = wl_shm_buffer_get_data(sb);
            ss->last_pixel0 = px != NULL ? px[0] : 0xDEADBEEFU;
            wl_shm_buffer_end_access(sb);
        }
        wl_buffer_send_release(ss->attached_buf);
        ss->attached_buf = NULL;
    }
    ss->blur = ss->pending_blur;
    ss->glass_shapes = ss->glass_pending;
    ss->vp_w = ss->pending_vp_w;
    ss->vp_h = ss->pending_vp_h;
    pthread_mutex_unlock(&ms->mu);
}

static void mock_surf_set_transform(struct wl_client *client, struct wl_resource *res, int32_t t) {
    (void)client;
    (void)res;
    (void)t;
}

static void mock_surf_set_scale(struct wl_client *client, struct wl_resource *res, int32_t s) {
    (void)client;
    (void)res;
    (void)s;
}

static void mock_surf_damage_buffer(struct wl_client *client, struct wl_resource *res, int32_t x, int32_t y, int32_t w,
                                    int32_t h) {
    (void)client;
    (void)res;
    (void)x;
    (void)y;
    (void)w;
    (void)h;
}

static const struct wl_surface_interface mock_surface_impl = {
    .destroy = mock_surf_destroy,
    .attach = mock_surf_attach,
    .damage = mock_surf_damage,
    .frame = mock_surf_frame,
    .set_opaque_region = mock_surf_set_opaque,
    .set_input_region = mock_surf_set_input,
    .commit = mock_surf_commit,
    .set_buffer_transform = mock_surf_set_transform,
    .set_buffer_scale = mock_surf_set_scale,
    .damage_buffer = mock_surf_damage_buffer,
};

static void mock_comp_create_surface(struct wl_client *client, struct wl_resource *res, uint32_t id) {
    mock_strip_server *ms = wl_resource_get_user_data(res);
    pthread_mutex_lock(&ms->mu);
    assert(ms->surf_count < MOCK_MAX_SURFS);
    mock_surf_state *ss = &ms->surfs[ms->surf_count++];
    memset(ss, 0, sizeof *ss);
    ss->ms = ms;
    pthread_mutex_unlock(&ms->mu);
    struct wl_resource *sr = wl_resource_create(client, &wl_surface_interface, wl_resource_get_version(res), id);
    ss->res = sr;
    wl_resource_set_implementation(sr, &mock_surface_impl, ss, NULL);
}

static void mock_comp_create_region(struct wl_client *client, struct wl_resource *res, uint32_t id) {
    (void)res;
    struct wl_resource *rr = wl_resource_create(client, &wl_region_interface, 1, id);
    wl_resource_set_implementation(rr, &mock_region_impl, calloc(1U, sizeof(mock_region)), mock_region_free);
}

static const struct wl_compositor_interface mock_comp_impl = {
    .create_surface = mock_comp_create_surface,
    .create_region = mock_comp_create_region,
};

static void mock_bind_compositor(struct wl_client *client, void *data, uint32_t ver, uint32_t id) {
    uint32_t v = ver < 4U ? ver : 4U;
    struct wl_resource *r = wl_resource_create(client, &wl_compositor_interface, (int)v, id);
    wl_resource_set_implementation(r, &mock_comp_impl, data, NULL);
}

static void mock_sub_destroy(struct wl_client *client, struct wl_resource *res) {
    (void)client;
    wl_resource_destroy(res);
}

static void mock_sub_set_pos(struct wl_client *client, struct wl_resource *res, int32_t x, int32_t y) {
    (void)client;
    (void)res;
    (void)x;
    (void)y;
}

static void mock_sub_place_above(struct wl_client *client, struct wl_resource *res, struct wl_resource *sib) {
    (void)client;
    (void)res;
    (void)sib;
}

static void mock_sub_place_below(struct wl_client *client, struct wl_resource *res, struct wl_resource *sib) {
    (void)client;
    (void)res;
    (void)sib;
}

static void mock_sub_set_sync(struct wl_client *client, struct wl_resource *res) {
    (void)client;
    mock_surf_state *ss = wl_resource_get_user_data(res);
    mock_strip_server *ms = ss->ms;
    pthread_mutex_lock(&ms->mu);
    if (!ss->is_sync) {
        ss->is_sync = true;
        ms->sync_count++;
    }
    pthread_mutex_unlock(&ms->mu);
}

static void mock_sub_set_desync(struct wl_client *client, struct wl_resource *res) {
    (void)client;
    mock_surf_state *ss = wl_resource_get_user_data(res);
    mock_strip_server *ms = ss->ms;
    pthread_mutex_lock(&ms->mu);
    if (ss->is_sync) {
        ss->is_sync = false;
        ms->sync_count--;
    }
    pthread_mutex_unlock(&ms->mu);
}

static const struct wl_subsurface_interface mock_sub_impl = {
    .destroy = mock_sub_destroy,
    .set_position = mock_sub_set_pos,
    .place_above = mock_sub_place_above,
    .place_below = mock_sub_place_below,
    .set_sync = mock_sub_set_sync,
    .set_desync = mock_sub_set_desync,
};

static void mock_subcomp_destroy(struct wl_client *client, struct wl_resource *res) {
    (void)client;
    wl_resource_destroy(res);
}

static void mock_subcomp_get(struct wl_client *client, struct wl_resource *res, uint32_t id, struct wl_resource *surf,
                             struct wl_resource *parent) {
    (void)res;
    (void)parent;
    mock_surf_state *ss = wl_resource_get_user_data(surf);
    mock_strip_server *ms = ss->ms;
    pthread_mutex_lock(&ms->mu);
    ss->is_subsurface = true;
    ms->subsurface_count++;
    pthread_mutex_unlock(&ms->mu);
    struct wl_resource *sr = wl_resource_create(client, &wl_subsurface_interface, 1, id);
    wl_resource_set_implementation(sr, &mock_sub_impl, ss, NULL);
}

static const struct wl_subcompositor_interface mock_subcomp_impl = {
    .destroy = mock_subcomp_destroy,
    .get_subsurface = mock_subcomp_get,
};

static void mock_bind_subcompositor(struct wl_client *client, void *data, uint32_t ver, uint32_t id) {
    (void)ver;
    struct wl_resource *r = wl_resource_create(client, &wl_subcompositor_interface, 1, id);
    wl_resource_set_implementation(r, &mock_subcomp_impl, data, NULL);
}

typedef struct mock_lsurf_impl {
    void (*set_size)(struct wl_client *c, struct wl_resource *r, uint32_t w, uint32_t h);
    void (*set_anchor)(struct wl_client *c, struct wl_resource *r, uint32_t a);
    void (*set_exclusive_zone)(struct wl_client *c, struct wl_resource *r, int32_t z);
    void (*set_margin)(struct wl_client *c, struct wl_resource *r, int32_t t, int32_t ri, int32_t b, int32_t l);
    void (*set_keyboard)(struct wl_client *c, struct wl_resource *r, uint32_t kb);
    void (*get_popup)(struct wl_client *c, struct wl_resource *r, struct wl_resource *p);
    void (*ack_configure)(struct wl_client *c, struct wl_resource *r, uint32_t s);
    void (*destroy)(struct wl_client *c, struct wl_resource *r);
    void (*set_layer)(struct wl_client *c, struct wl_resource *r, uint32_t l);
} mock_lsurf_impl;

static void mock_lsurf_on_destroy(struct wl_resource *r) {
    mock_strip_server *ms = wl_resource_get_user_data(r);
    pthread_mutex_lock(&ms->mu);
    if (ms->lsurf_res == r) {
        ms->lsurf_res = NULL;
    }
    pthread_mutex_unlock(&ms->mu);
}

static void mock_lsurf_set_size(struct wl_client *c, struct wl_resource *r, uint32_t w, uint32_t h) {
    (void)c;
    (void)r;
    (void)w;
    (void)h;
}

static void mock_lsurf_set_anchor(struct wl_client *c, struct wl_resource *r, uint32_t a) {
    (void)c;
    (void)r;
    (void)a;
}

static void mock_lsurf_set_ez(struct wl_client *c, struct wl_resource *r, int32_t z) {
    (void)c;
    (void)r;
    (void)z;
}

static void mock_lsurf_set_margin(struct wl_client *c, struct wl_resource *r, int32_t t, int32_t ri, int32_t b,
                                  int32_t l) {
    (void)c;
    (void)r;
    (void)t;
    (void)ri;
    (void)b;
    (void)l;
}

static void mock_lsurf_set_kb(struct wl_client *c, struct wl_resource *r, uint32_t kb) {
    (void)c;
    (void)r;
    (void)kb;
}

static void mock_lsurf_get_popup(struct wl_client *c, struct wl_resource *r, struct wl_resource *p) {
    (void)c;
    (void)r;
    (void)p;
}

static void mock_lsurf_ack(struct wl_client *c, struct wl_resource *r, uint32_t serial) {
    (void)c;
    mock_strip_server *ms = wl_resource_get_user_data(r);
    pthread_mutex_lock(&ms->mu);
    ms->acked_serial = serial;
    pthread_mutex_unlock(&ms->mu);
}

static void mock_lsurf_destroy(struct wl_client *c, struct wl_resource *r) {
    (void)c;
    wl_resource_destroy(r);
}

static void mock_lsurf_set_layer(struct wl_client *c, struct wl_resource *r, uint32_t l) {
    (void)c;
    (void)r;
    (void)l;
}

static const mock_lsurf_impl mock_lsurf_methods = {
    .set_size = mock_lsurf_set_size,
    .set_anchor = mock_lsurf_set_anchor,
    .set_exclusive_zone = mock_lsurf_set_ez,
    .set_margin = mock_lsurf_set_margin,
    .set_keyboard = mock_lsurf_set_kb,
    .get_popup = mock_lsurf_get_popup,
    .ack_configure = mock_lsurf_ack,
    .destroy = mock_lsurf_destroy,
    .set_layer = mock_lsurf_set_layer,
};

typedef struct mock_shell_impl {
    void (*get_layer_surface)(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *surf,
                              struct wl_resource *output, uint32_t layer, const char *ns);
    void (*destroy)(struct wl_client *c, struct wl_resource *r);
} mock_shell_impl;

static void mock_shell_get_layer_surface(struct wl_client *c, struct wl_resource *r, uint32_t id,
                                         struct wl_resource *surf, struct wl_resource *output, uint32_t layer,
                                         const char *ns) {
    (void)output;
    (void)layer;
    (void)ns;
    mock_strip_server *ms = wl_resource_get_user_data(r);
    mock_surf_state *ss = wl_resource_get_user_data(surf);
    struct wl_resource *lr = wl_resource_create(c, &mock_lsurf_iface, wl_resource_get_version(r), id);
    wl_resource_set_implementation(lr, &mock_lsurf_methods, ms, mock_lsurf_on_destroy);
    pthread_mutex_lock(&ms->mu);
    ss->is_parent = true;
    ms->parent = ss;
    ms->lsurf_res = lr;
    bool delay = ms->delay_configure;
    pthread_mutex_unlock(&ms->mu);
    if (!delay) {
        wl_resource_post_event(lr, 0U, 1U, 800U, 600U);
    }
}

static void mock_shell_destroy(struct wl_client *c, struct wl_resource *r) {
    (void)c;
    wl_resource_destroy(r);
}

static const mock_shell_impl mock_shell_methods = {
    .get_layer_surface = mock_shell_get_layer_surface,
    .destroy = mock_shell_destroy,
};

static void mock_bind_shell(struct wl_client *c, void *data, uint32_t ver, uint32_t id) {
    struct wl_resource *r = wl_resource_create(c, &mock_shell_iface, (int)ver, id);
    wl_resource_set_implementation(r, &mock_shell_methods, data, NULL);
}

typedef struct mock_vp_impl {
    void (*destroy)(struct wl_client *c, struct wl_resource *r);
    void (*set_source)(struct wl_client *c, struct wl_resource *r, wl_fixed_t x, wl_fixed_t y, wl_fixed_t w,
                       wl_fixed_t h);
    void (*set_destination)(struct wl_client *c, struct wl_resource *r, int32_t w, int32_t h);
} mock_vp_impl;

static void mock_vp_destroy(struct wl_client *c, struct wl_resource *r) {
    (void)c;
    wl_resource_destroy(r);
}

static void mock_vp_set_source(struct wl_client *c, struct wl_resource *r, wl_fixed_t x, wl_fixed_t y, wl_fixed_t w,
                               wl_fixed_t h) {
    (void)c;
    (void)r;
    (void)x;
    (void)y;
    (void)w;
    (void)h;
}

static void mock_vp_set_dest(struct wl_client *c, struct wl_resource *r, int32_t w, int32_t h) {
    (void)c;
    mock_surf_state *ss = wl_resource_get_user_data(r);
    mock_strip_server *ms = ss->ms;
    pthread_mutex_lock(&ms->mu);
    ss->pending_vp_w = w;
    ss->pending_vp_h = h;
    pthread_mutex_unlock(&ms->mu);
}

static const mock_vp_impl mock_vp_methods = {
    .destroy = mock_vp_destroy,
    .set_source = mock_vp_set_source,
    .set_destination = mock_vp_set_dest,
};

typedef struct mock_vp_mgr_impl {
    void (*destroy)(struct wl_client *c, struct wl_resource *r);
    void (*get_viewport)(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *surf);
} mock_vp_mgr_impl;

static void mock_vp_mgr_destroy(struct wl_client *c, struct wl_resource *r) {
    (void)c;
    wl_resource_destroy(r);
}

static void mock_vp_mgr_get(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *surf) {
    (void)r;
    mock_surf_state *ss = wl_resource_get_user_data(surf);
    struct wl_resource *vr = wl_resource_create(c, &mock_vp_iface, 1, id);
    wl_resource_set_implementation(vr, &mock_vp_methods, ss, NULL);
}

static const mock_vp_mgr_impl mock_vp_mgr_methods = {
    .destroy = mock_vp_mgr_destroy,
    .get_viewport = mock_vp_mgr_get,
};

static void mock_bind_viewporter(struct wl_client *c, void *data, uint32_t ver, uint32_t id) {
    (void)ver;
    struct wl_resource *r = wl_resource_create(c, &mock_vp_mgr_iface, 1, id);
    wl_resource_set_implementation(r, &mock_vp_mgr_methods, data, NULL);
}

typedef struct mock_frac_impl {
    void (*destroy)(struct wl_client *c, struct wl_resource *r);
} mock_frac_impl;

static void mock_frac_destroy(struct wl_client *c, struct wl_resource *r) {
    (void)c;
    wl_resource_destroy(r);
}

static const mock_frac_impl mock_frac_methods = {
    .destroy = mock_frac_destroy,
};

typedef struct mock_frac_mgr_impl {
    void (*destroy)(struct wl_client *c, struct wl_resource *r);
    void (*get_scale)(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *surf);
} mock_frac_mgr_impl;

static void mock_frac_mgr_destroy(struct wl_client *c, struct wl_resource *r) {
    (void)c;
    wl_resource_destroy(r);
}

static void mock_frac_mgr_get(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *surf) {
    (void)r;
    (void)surf;
    struct wl_resource *fr = wl_resource_create(c, &mock_frac_iface, 1, id);
    wl_resource_set_implementation(fr, &mock_frac_methods, NULL, NULL);
}

static const mock_frac_mgr_impl mock_frac_mgr_methods = {
    .destroy = mock_frac_mgr_destroy,
    .get_scale = mock_frac_mgr_get,
};

static void mock_bind_frac_mgr(struct wl_client *c, void *data, uint32_t ver, uint32_t id) {
    (void)ver;
    struct wl_resource *r = wl_resource_create(c, &mock_frac_mgr_iface, 1, id);
    wl_resource_set_implementation(r, &mock_frac_mgr_methods, data, NULL);
}

static const struct wl_interface mock_effect_iface;
static const struct wl_interface *mock_blur_mgr_types[] = {&mock_effect_iface, &wl_surface_interface};
static const struct wl_interface *mock_effect_types[] = {&wl_region_interface};
static const struct wl_message mock_blur_mgr_reqs[] = {
    {"destroy", "", NULL},
    {"get_background_effect", "no", mock_blur_mgr_types},
};
static const struct wl_message mock_blur_mgr_evts[] = {{"capabilities", "u", mock_null_types}};
static const struct wl_interface mock_blur_mgr_iface = {
    "ext_background_effect_manager_v1", 1, 2, mock_blur_mgr_reqs, 1, mock_blur_mgr_evts,
};
static const struct wl_message mock_effect_reqs[] = {
    {"destroy", "", NULL},
    {"set_blur_region", "?o", mock_effect_types},
};
static const struct wl_interface mock_effect_iface = {
    "ext_background_effect_surface_v1", 1, 2, mock_effect_reqs, 0, NULL,
};

typedef struct mock_effect_impl {
    void (*destroy)(struct wl_client *c, struct wl_resource *r);
    void (*set_blur_region)(struct wl_client *c, struct wl_resource *r, struct wl_resource *region);
} mock_effect_impl;

static void mock_effect_destroy(struct wl_client *c, struct wl_resource *r) {
    (void)c;
    mock_surf_state *ss = wl_resource_get_user_data(r);
    ss->has_effect = false;
    ss->pending_blur = (mock_region){0};
    wl_resource_destroy(r);
}

static void mock_effect_set(struct wl_client *c, struct wl_resource *r, struct wl_resource *region) {
    (void)c;
    mock_surf_state *ss = wl_resource_get_user_data(r);
    ss->region_sets++;
    ss->pending_blur = region != NULL ? *(mock_region *)wl_resource_get_user_data(region) : (mock_region){0};
}

static const mock_effect_impl mock_effect_methods = {
    .destroy = mock_effect_destroy,
    .set_blur_region = mock_effect_set,
};

typedef struct mock_blur_mgr_impl {
    void (*destroy)(struct wl_client *c, struct wl_resource *r);
    void (*get_effect)(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *surf);
} mock_blur_mgr_impl;

static void mock_blur_mgr_destroy(struct wl_client *c, struct wl_resource *r) {
    (void)c;
    wl_resource_destroy(r);
}

static void mock_blur_mgr_get(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *surf) {
    (void)r;
    mock_surf_state *ss = wl_resource_get_user_data(surf);
    assert(!ss->has_effect);
    ss->has_effect = true;
    struct wl_resource *er = wl_resource_create(c, &mock_effect_iface, 1, id);
    wl_resource_set_implementation(er, &mock_effect_methods, ss, NULL);
}

static const mock_blur_mgr_impl mock_blur_mgr_methods = {
    .destroy = mock_blur_mgr_destroy,
    .get_effect = mock_blur_mgr_get,
};

static void mock_bind_blur_mgr(struct wl_client *c, void *data, uint32_t ver, uint32_t id) {
    (void)ver;
    mock_strip_server *ms = data;
    struct wl_resource *r = wl_resource_create(c, &mock_blur_mgr_iface, 1, id);
    wl_resource_set_implementation(r, &mock_blur_mgr_methods, ms, NULL);
    wl_resource_post_event(r, 0U, ms->blur_capabilities);
}

static const struct wl_interface mock_glass_iface;
static const struct wl_interface *mock_glass_get_types[] = {&mock_glass_iface, &wl_surface_interface};
static const struct wl_message mock_glass_mgr_reqs[] = {
    {"destroy", "", NULL},
    {"get_glass", "no", mock_glass_get_types},
};
static const struct wl_interface mock_glass_mgr_iface = {
    "umber_glass_manager_v1", 1, 2, mock_glass_mgr_reqs, 1, mock_blur_mgr_evts,
};
static const struct wl_interface *mock_nine_types[9];
static const struct wl_message mock_glass_reqs[] = {
    {"destroy", "", NULL},
    {"clear", "", NULL},
    {"set_material", "ua", mock_nine_types},
    {"add_shape", "uffffffff", mock_nine_types},
};
static const struct wl_interface mock_glass_iface = {"umber_glass_surface_v1", 1, 4, mock_glass_reqs, 0, NULL};

typedef struct mock_glass_impl {
    void (*destroy)(struct wl_client *c, struct wl_resource *r);
    void (*clear)(struct wl_client *c, struct wl_resource *r);
    void (*set_material)(struct wl_client *c, struct wl_resource *r, uint32_t index, struct wl_array *values);
    void (*add_shape)(struct wl_client *c, struct wl_resource *r, uint32_t material, wl_fixed_t x, wl_fixed_t y,
                      wl_fixed_t w, wl_fixed_t h, wl_fixed_t tl, wl_fixed_t tr, wl_fixed_t br, wl_fixed_t bl);
} mock_glass_impl;

static void mock_glass_destroy(struct wl_client *c, struct wl_resource *r) {
    (void)c;
    ((mock_surf_state *)wl_resource_get_user_data(r))->glass_objects--;
    wl_resource_destroy(r);
}

static void mock_glass_clear(struct wl_client *c, struct wl_resource *r) {
    (void)c;
    mock_surf_state *ss = wl_resource_get_user_data(r);
    ss->glass_pending = 0;
    ss->glass_sends++;
}

static void mock_glass_material(struct wl_client *c, struct wl_resource *r, uint32_t index, struct wl_array *values) {
    (void)c;
    mock_surf_state *ss = wl_resource_get_user_data(r);
    assert(index == 0U && values->size == sizeof ss->glass_values);
    memcpy(ss->glass_values, values->data, values->size);
}

static void mock_glass_shape(struct wl_client *c, struct wl_resource *r, uint32_t material, wl_fixed_t x, wl_fixed_t y,
                             wl_fixed_t w, wl_fixed_t h, wl_fixed_t tl, wl_fixed_t tr, wl_fixed_t br, wl_fixed_t bl) {
    (void)c;
    mock_surf_state *ss = wl_resource_get_user_data(r);
    const wl_fixed_t all[8] = {x, y, w, h, tl, tr, br, bl};
    ss->glass_pending++;
    ss->glass_shape[8] = (double)material;
    for (int i = 0; i < 8; i++) {
        ss->glass_shape[i] = wl_fixed_to_double(all[i]);
    }
}

static const mock_glass_impl mock_glass_methods = {
    .destroy = mock_glass_destroy,
    .clear = mock_glass_clear,
    .set_material = mock_glass_material,
    .add_shape = mock_glass_shape,
};

static void mock_glass_get(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *surf) {
    (void)r;
    mock_surf_state *ss = wl_resource_get_user_data(surf);
    ss->glass_objects++;
    wl_resource_set_implementation(wl_resource_create(c, &mock_glass_iface, 1, id), &mock_glass_methods, ss, NULL);
}

static const mock_blur_mgr_impl mock_glass_mgr_methods = {
    .destroy = mock_blur_mgr_destroy,
    .get_effect = mock_glass_get,
};

static void mock_bind_glass_mgr(struct wl_client *c, void *data, uint32_t ver, uint32_t id) {
    (void)ver;
    mock_strip_server *ms = data;
    ms->glass_mgr = wl_resource_create(c, &mock_glass_mgr_iface, 1, id);
    wl_resource_set_implementation(ms->glass_mgr, &mock_glass_mgr_methods, ms, NULL);
    wl_resource_post_event(ms->glass_mgr, 0U, 1U);
}

static void mock_glass_step(mock_strip_server *ms) {
    if (ms->glass_step == 1) {
        wl_resource_post_event(ms->glass_mgr, 0U, 0U);
    } else if (ms->glass_step == 2) {
        wl_global_remove(ms->glass_global);
    } else if (ms->glass_step == 3) {
        ms->glass_global = wl_global_create(ms->dpy, &mock_glass_mgr_iface, 1, ms, mock_bind_glass_mgr);
    }
    ms->glass_step = 0;
}

static void *mock_strip_thread(void *arg) {
    mock_strip_server *ms = arg;
    int wl_fd = wl_event_loop_get_fd(ms->loop);
    for (;;) {
        pthread_mutex_lock(&ms->mu);
        bool keep = ms->running;
        if (ms->pending_send_configure) {
            if (ms->lsurf_res != NULL) {
                wl_resource_post_event(ms->lsurf_res, 0U, ms->pending_conf_serial, ms->pending_conf_w,
                                       ms->pending_conf_h);
            }
            ms->pending_send_configure = false;
        }
        mock_glass_step(ms);
        pthread_mutex_unlock(&ms->mu);
        wl_display_flush_clients(ms->dpy);
        if (!keep) {
            break;
        }
        struct pollfd pfds[2] = {
            {.fd = wl_fd, .events = POLLIN},
            {.fd = ms->wake_pipe[0], .events = POLLIN},
        };
        int pr = poll(pfds, 2U, 20);
        if (pr > 0) {
            if ((pfds[1].revents & POLLIN) != 0) {
                char drain[32];
                (void)read(ms->wake_pipe[0], drain, sizeof drain);
            }
            if ((pfds[0].revents & POLLIN) != 0) {
                (void)wl_event_loop_dispatch(ms->loop, 0);
            }
        }
    }
    return NULL;
}

static void mock_strip_wake(mock_strip_server *ms) {
    char b = 1;
    (void)write(ms->wake_pipe[1], &b, 1U);
}

static void mock_strip_start(mock_strip_server *ms, bool expose_viewporter, bool expose_frac_mgr,
                             bool delay_configure) {
    memset(ms, 0, sizeof *ms);
    ms->expose_viewporter = expose_viewporter;
    ms->expose_frac_mgr = expose_frac_mgr;
    ms->delay_configure = delay_configure;
    pthread_mutex_init(&ms->mu, NULL);
    const char *orig_xdg = getenv("XDG_RUNTIME_DIR");
    if (orig_xdg != NULL) {
        ms->had_xdg = true;
        snprintf(ms->saved_xdg, sizeof ms->saved_xdg, "%s", orig_xdg);
    }
    strcpy(ms->runtime_dir, "/tmp/ush-layer-XXXXXX");
    assert(mkdtemp(ms->runtime_dir) != NULL);
    assert(chmod(ms->runtime_dir, 0700) == 0);
    assert(setenv("XDG_RUNTIME_DIR", ms->runtime_dir, 1) == 0);
    assert(pipe(ms->wake_pipe) == 0);

    ms->dpy = wl_display_create();
    assert(ms->dpy != NULL);
    ms->loop = wl_display_get_event_loop(ms->dpy);
    assert(wl_display_init_shm(ms->dpy) == 0);
    assert(wl_global_create(ms->dpy, &wl_compositor_interface, 4, ms, mock_bind_compositor) != NULL);
    assert(wl_global_create(ms->dpy, &wl_subcompositor_interface, 1, ms, mock_bind_subcompositor) != NULL);
    assert(wl_global_create(ms->dpy, &mock_shell_iface, 4, ms, mock_bind_shell) != NULL);
    if (expose_viewporter) {
        assert(wl_global_create(ms->dpy, &mock_vp_mgr_iface, 1, ms, mock_bind_viewporter) != NULL);
    }
    if (expose_frac_mgr) {
        assert(wl_global_create(ms->dpy, &mock_frac_mgr_iface, 1, ms, mock_bind_frac_mgr) != NULL);
    }

    const char *sock = wl_display_add_socket_auto(ms->dpy);
    assert(sock != NULL);
    snprintf(ms->socket_name, sizeof ms->socket_name, "%s", sock);
    ms->running = true;
    assert(pthread_create(&ms->thread, NULL, mock_strip_thread, ms) == 0);
}

static void mock_strip_stop(mock_strip_server *ms) {
    pthread_mutex_lock(&ms->mu);
    ms->running = false;
    pthread_mutex_unlock(&ms->mu);
    mock_strip_wake(ms);
    pthread_join(ms->thread, NULL);
    wl_display_destroy_clients(ms->dpy);
    wl_display_destroy(ms->dpy);
    close(ms->wake_pipe[0]);
    close(ms->wake_pipe[1]);
    pthread_mutex_destroy(&ms->mu);
    char sock_path[160];
    snprintf(sock_path, sizeof sock_path, "%s/%s", ms->runtime_dir, ms->socket_name);
    unlink(sock_path);
    snprintf(sock_path, sizeof sock_path, "%s/%s.lock", ms->runtime_dir, ms->socket_name);
    unlink(sock_path);
    rmdir(ms->runtime_dir);
    if (ms->had_xdg) {
        assert(setenv("XDG_RUNTIME_DIR", ms->saved_xdg, 1) == 0);
    } else {
        assert(unsetenv("XDG_RUNTIME_DIR") == 0);
    }
}

static void mock_strip_configure(mock_strip_server *ms, uint32_t serial, uint32_t w, uint32_t h) {
    pthread_mutex_lock(&ms->mu);
    ms->pending_conf_serial = serial;
    ms->pending_conf_w = w;
    ms->pending_conf_h = h;
    ms->pending_send_configure = true;
    pthread_mutex_unlock(&ms->mu);
    mock_strip_wake(ms);
}

static void test_strip_parent_buffer_delayed_configure_and_resize(void) {
    mock_strip_server ms;
    mock_strip_start(&ms, true, true, true);

    ush_layer *layer = NULL;
    assert(ush_layer_open(ms.socket_name, &layer) == USH_OK);
    assert(ush_layer_roundtrip(layer) == USH_OK);
    assert(ush_layer_has_shell(layer) && ush_layer_has_subcompositor(layer) && ush_layer_has_shm(layer));

    ush_layer_surface_config cfg = ush_layer_surface_config_default();
    cfg.namespace_name = "ush-strip-parent-test";
    cfg.plane = USH_LAYER_OVERLAY;
    cfg.anchor = USH_LAYER_ANCHOR_TOP | USH_LAYER_ANCHOR_BOTTOM | USH_LAYER_ANCHOR_LEFT | USH_LAYER_ANCHOR_RIGHT;
    cfg.width = 0U;
    cfg.height = 0U;
    cfg.exclusive_zone = -1;
    cfg.input_mode = USH_LAYER_INPUT_NONE;

    ush_layer_surface *surf = NULL;
    assert(ush_layer_surface_open(layer, &cfg, &surf) == USH_OK);
    assert(ush_layer_roundtrip(layer) == USH_OK);
    assert(!ush_layer_surface_is_configured(surf));

    /* Opening strips and committing before configure must not attach a parent buffer. */
    ush_layer_strip_spec specs[4] = {
        {.x = 10, .y = 10, .width = 100, .height = 4, .rgba = 0xF6C177FFU, .visible = true},
        {.x = 10, .y = 114, .width = 100, .height = 4, .rgba = 0xF6C177FFU, .visible = true},
        {.x = 10, .y = 14, .width = 4, .height = 100, .rgba = 0xF6C177FFU, .visible = true},
        {.x = 106, .y = 14, .width = 4, .height = 100, .rgba = 0xF6C177FFU, .visible = true},
    };
    ush_layer_strip *strips[4] = {NULL, NULL, NULL, NULL};
    for (size_t i = 0U; i < 4U; i++) {
        assert(ush_layer_strip_open(surf, &specs[i], &strips[i]) == USH_OK);
    }
    assert(ush_layer_surface_commit(surf) == USH_OK);
    assert(ush_layer_roundtrip(layer) == USH_OK);
    assert(ms.parent != NULL && ms.parent->attach_count == 0 && !ms.parent->last_commit_had_buf);
    assert(ms.subsurface_count == 4 && ms.sync_count == 4);

    /* After configure is acked, committing maps the parent with a 1x1 transparent buffer scaled to size. */
    mock_strip_configure(&ms, 7U, 1920U, 1080U);
    assert(ush_layer_roundtrip(layer) == USH_OK);
    assert(ush_layer_surface_is_configured(surf));
    assert(ush_layer_roundtrip(layer) == USH_OK);
    assert(ms.acked_serial == 7U && ms.parent->attach_count == 0);
    assert(ush_layer_surface_commit(surf) == USH_OK);
    assert(ush_layer_roundtrip(layer) == USH_OK);
    assert(ms.parent->attach_count == 1 && ms.parent->last_commit_had_buf);
    assert(ms.parent->last_buf_w == 1 && ms.parent->last_buf_h == 1);
    assert(ms.parent->last_buf_fmt == WL_SHM_FORMAT_ARGB8888 && ms.parent->last_pixel0 == 0x00000000U);
    assert(ms.parent->vp_w == 1920 && ms.parent->vp_h == 1080);

    /* Strip updates reuse the already-attached parent buffer without redundant attaches. */
    int seen_before_update = ms.buf_seen;
    for (size_t i = 0U; i < 4U; i++) {
        specs[i].rgba = 0xEB6F92FFU;
        assert(ush_layer_strip_update(strips[i], &specs[i]) == USH_OK);
    }
    assert(ush_layer_surface_commit(surf) == USH_OK);
    assert(ush_layer_roundtrip(layer) == USH_OK);
    assert(ms.parent->attach_count == 1);

    /* A reconfigure updates the parent viewport destination while reusing the same 1x1 buffer. */
    int seen_before_reconf = ms.buf_seen;
    assert(seen_before_reconf > seen_before_update);
    mock_strip_configure(&ms, 8U, 1280U, 720U);
    assert(ush_layer_roundtrip(layer) == USH_OK);
    assert(ush_layer_surface_commit(surf) == USH_OK);
    assert(ush_layer_roundtrip(layer) == USH_OK);
    assert(ms.acked_serial == 8U && ms.parent->attach_count == 2);
    assert(ms.parent->vp_w == 1280 && ms.parent->vp_h == 720);
    assert(ms.buf_seen == seen_before_reconf);

    for (size_t i = 0U; i < 4U; i++) {
        ush_layer_strip_close(strips[i]);
    }
    ush_layer_surface_close(surf);
    assert(ush_layer_roundtrip(layer) == USH_OK);
    assert(ms.buf_seen >= 5 && ms.buf_destroyed == ms.buf_seen);
    ush_layer_close(layer);
    mock_strip_stop(&ms);
}

static void test_blur_region(void) {
    for (uint32_t offered = 0U; offered < 2U; offered++) {
        mock_strip_server ms;
        mock_strip_start(&ms, true, false, false);
        ms.blur_capabilities = offered;
        assert(wl_global_create(ms.dpy, &mock_blur_mgr_iface, 1, &ms, mock_bind_blur_mgr) != NULL);
        ush_layer *layer = NULL;
        assert(ush_layer_open(ms.socket_name, &layer) == USH_OK);
        assert(ush_layer_roundtrip(layer) == USH_OK && ush_layer_roundtrip(layer) == USH_OK);
        assert(ush_layer_has_blur(layer) == (offered == 1U));
        ush_layer_surface_config cfg = ush_layer_surface_config_default();
        cfg.width = 60U;
        cfg.height = 40U;
        ush_layer_surface *surf = NULL;
        assert(ush_layer_surface_open(layer, &cfg, &surf) == USH_OK && ush_layer_roundtrip(layer) == USH_OK);
        ush_layer_blur_shape pill = {.rect = {.x = 4, .y = 6, .width = 50, .height = 20}, .radius = 99};
        assert(ush_layer_surface_set_blur(surf, NULL, 1U) == USH_ERR_INVALID_ARG);
        assert(ush_layer_surface_set_blur(surf, &pill, USH_LAYER_MAX_BLUR_SHAPES + 1U) == USH_ERR_CAPACITY);
        if (offered == 0U) {
            assert(ush_layer_surface_set_blur(surf, &pill, 1U) == USH_ERR_UNAVAILABLE);
        } else {
            assert(ush_layer_surface_set_blur(surf, &pill, 1U) == USH_OK && ush_layer_surface_is_blurred(surf));
            assert(ush_layer_surface_set_blur(surf, &pill, 1U) == USH_OK);
            assert(ush_layer_surface_commit(surf) == USH_OK && ush_layer_roundtrip(layer) == USH_OK);
            const mock_surf_state *ss = ms.parent;
            assert(ss->has_effect && ss->region_sets == 1);
            /* Full across the middle, inside the curve at the ends, symmetric, and nowhere else. */
            assert(ss->blur.on[16][4] && ss->blur.on[16][53] && !ss->blur.on[16][3] && !ss->blur.on[16][54]);
            assert(ss->blur.on[6][29] && ss->blur.on[25][29] && !ss->blur.on[5][29] && !ss->blur.on[26][29]);
            for (int y = 0; y < MOCK_REGION; y++) {
                for (int x = 0; x < MOCK_REGION; x++) {
                    double dx = fmax(fabs((double)x + 0.5 - 29.0) - 15.0, 0.0);
                    double dy = (double)y + 0.5 - 16.0;
                    double d = sqrt(dx * dx + dy * dy);
                    assert(!ss->blur.on[y][x] || d <= 10.0);
                    assert(ss->blur.on[y][x] || d > 8.5);
                }
            }
            assert(ush_layer_surface_set_blur(surf, NULL, 0U) == USH_OK && !ush_layer_surface_is_blurred(surf));
            assert(ush_layer_surface_commit(surf) == USH_OK && ush_layer_roundtrip(layer) == USH_OK);
            assert(!ss->has_effect && !ss->blur.on[16][29]);
            assert(ush_layer_surface_set_blur(surf, &pill, 1U) == USH_OK);
        }
        ush_layer_surface_close(surf);
        assert(ush_layer_roundtrip(layer) == USH_OK);
        ush_layer_close(layer);
        mock_strip_stop(&ms);
    }
}

static void glass_step_until(mock_strip_server *ms, ush_layer *layer, int step, bool ready) {
    pthread_mutex_lock(&ms->mu);
    ms->glass_step = step;
    pthread_mutex_unlock(&ms->mu);
    mock_strip_wake(ms);
    for (bool taken = false; !taken;) {
        assert(ush_layer_roundtrip(layer) == USH_OK);
        pthread_mutex_lock(&ms->mu);
        taken = ms->glass_step == 0;
        pthread_mutex_unlock(&ms->mu);
    }
    assert(ush_layer_roundtrip(layer) == USH_OK && ush_layer_roundtrip(layer) == USH_OK);
    assert(ush_layer_has_glass(layer) == ready);
}

/* What a surface asks for arrives whole, once, with its commit, and survives a manager that comes and goes. */
static void test_glass(void) {
    mock_strip_server ms;
    mock_strip_start(&ms, true, false, false);
    ms.glass_global = wl_global_create(ms.dpy, &mock_glass_mgr_iface, 1, &ms, mock_bind_glass_mgr);
    ush_layer *layer = NULL;
    assert(ush_layer_open(ms.socket_name, &layer) == USH_OK && !ush_layer_has_glass(layer));
    assert(ush_layer_roundtrip(layer) == USH_OK && ush_layer_roundtrip(layer) == USH_OK && ush_layer_has_glass(layer));
    ush_layer_surface_config cfg = ush_layer_surface_config_default();
    cfg.width = 60U;
    cfg.height = 40U;
    ush_layer_surface *surf = NULL;
    assert(ush_layer_surface_open(layer, &cfg, &surf) == USH_OK && ush_layer_roundtrip(layer) == USH_OK);

    ush_glass_material material = ush_glass_material_default();
    material.optics.frost = 12.0f;
    material.optics.rim_light_tail = 0.25f;
    material.clear_rim = 7.0f;
    ush_glass_shape shape = {.x = 1.5f, .y = 2.0f, .width = 50.0f, .height = 20.0f, .radii = {10, 9, 8, 7}};
    ush_glass glass = {.materials = &material, .material_count = 1U, .shapes = &shape, .shape_count = 1U};
    assert(ush_layer_surface_set_glass(NULL, &glass) == USH_ERR_INVALID_ARG);
    shape.width = NAN;
    assert(ush_layer_surface_set_glass(surf, &glass) == USH_ERR_INVALID_ARG);
    shape.width = 50.0f;
    glass.shape_count = USH_GLASS_MAX_SHAPES + 1U;
    assert(ush_layer_surface_set_glass(surf, &glass) == USH_ERR_CAPACITY);
    glass.shape_count = 1U;
    assert(ush_layer_surface_set_glass(surf, &glass) == USH_OK && ush_layer_surface_is_glass(surf));
    assert(ush_layer_surface_set_glass(surf, &glass) == USH_OK && ush_layer_roundtrip(layer) == USH_OK);
    const mock_surf_state *ss = ms.parent;
    assert(ss->glass_objects == 1 && ss->glass_sends == 1 && ss->glass_shapes == 0);
    assert(ush_layer_surface_commit(surf) == USH_OK && ush_layer_roundtrip(layer) == USH_OK);
    assert(ss->glass_shapes == 1 && fabs(ss->glass_shape[0] - 1.5) < 1e-6 && fabs(ss->glass_shape[7] - 7.0) < 1e-6);
    assert(fabsf(ss->glass_values[0] - 1.0f) < 1e-6f && fabsf(ss->glass_values[1] - 12.0f) < 1e-6f);
    assert(fabsf(ss->glass_values[38] - 0.25f) < 1e-6f && fabsf(ss->glass_values[39] - 7.0f) < 1e-6f &&
           fabsf(ss->glass_values[40] - 1.0f) < 1e-6f);

    glass_step_until(&ms, layer, 1, false);
    assert(ush_layer_surface_set_glass(surf, &glass) == USH_ERR_UNAVAILABLE && !ush_layer_surface_is_glass(surf));
    assert(ush_layer_surface_commit(surf) == USH_OK && ush_layer_roundtrip(layer) == USH_OK && ss->glass_shapes == 0);
    glass_step_until(&ms, layer, 2, false);
    glass_step_until(&ms, layer, 3, true);
    assert(!ush_layer_surface_is_glass(surf) && ush_layer_surface_set_glass(surf, &glass) == USH_OK);
    assert(ush_layer_surface_commit(surf) == USH_OK && ush_layer_roundtrip(layer) == USH_OK);
    assert(ss->glass_shapes == 1 && ss->glass_objects == 1);
    assert(ush_layer_surface_set_glass(surf, NULL) == USH_OK && !ush_layer_surface_is_glass(surf));
    ush_layer_surface_close(surf);
    assert(ush_layer_roundtrip(layer) == USH_OK);
    ush_layer_close(layer);
    mock_strip_stop(&ms);
}

static void test_strip_parent_buffer_viewport_modes(void) {
    for (int mode = 0; mode < 2; mode++) {
        bool has_vp = (mode == 0);
        mock_strip_server ms;
        mock_strip_start(&ms, has_vp, false, false);

        ush_layer *layer = NULL;
        assert(ush_layer_open(ms.socket_name, &layer) == USH_OK);
        assert(ush_layer_roundtrip(layer) == USH_OK);

        ush_layer_surface_config cfg = ush_layer_surface_config_default();
        cfg.anchor = USH_LAYER_ANCHOR_TOP | USH_LAYER_ANCHOR_BOTTOM | USH_LAYER_ANCHOR_LEFT | USH_LAYER_ANCHOR_RIGHT;
        cfg.width = 0U;
        cfg.height = 0U;
        cfg.exclusive_zone = -1;
        cfg.input_mode = USH_LAYER_INPUT_NONE;

        ush_layer_surface *surf = NULL;
        assert(ush_layer_surface_open(layer, &cfg, &surf) == USH_OK);
        assert(ush_layer_roundtrip(layer) == USH_OK);
        assert(ush_layer_surface_is_configured(surf));

        ush_layer_strip_spec spec = {.x = 4, .y = 4, .width = 40, .height = 4, .rgba = 0xFFFFFFFFU, .visible = true};
        ush_layer_strip *strip = NULL;
        assert(ush_layer_strip_open(surf, &spec, &strip) == USH_OK);
        assert(ush_layer_surface_commit(surf) == USH_OK);
        assert(ush_layer_roundtrip(layer) == USH_OK);

        assert(ms.parent != NULL && ms.parent->attach_count == 1 && ms.parent->last_commit_had_buf);
        assert(ms.parent->last_buf_w == 1 && ms.parent->last_buf_h == 1);
        assert(ms.parent->last_buf_fmt == WL_SHM_FORMAT_ARGB8888 && ms.parent->last_pixel0 == 0x00000000U);
        if (has_vp) {
            assert(ms.parent->vp_w == 800 && ms.parent->vp_h == 600);
        } else {
            assert(ms.parent->vp_w == 0 && ms.parent->vp_h == 0);
        }

        ush_layer_strip_close(strip);
        ush_layer_surface_close(surf);
        assert(ush_layer_roundtrip(layer) == USH_OK);
        assert(ms.buf_seen >= 2 && ms.buf_destroyed == ms.buf_seen);
        ush_layer_close(layer);
        mock_strip_stop(&ms);
    }
}
#endif

int main(void) {
    test_math_helpers();
    test_defaults_and_null_guards();
#ifdef USH_HAVE_WAYLAND_SERVER
    test_strip_parent_buffer_delayed_configure_and_resize();
    test_strip_parent_buffer_viewport_modes();
    test_blur_region();
    test_glass();
#endif
    test_live_wayland_layer_and_strips();
    puts("test_layer: OK");
    return 0;
}
