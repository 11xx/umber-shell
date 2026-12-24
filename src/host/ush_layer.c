#define _GNU_SOURCE
#define VK_USE_PLATFORM_WAYLAND_KHR

#include "ush_layer_internal.h"

#include <dlfcn.h>
#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <umber_vulkan.h>

static void on_sync_done(void *data, void *callback, uint32_t callback_data) {
    (void)callback;
    (void)callback_data;
    ush_layer *layer = data;
    layer->sync_complete = true;
}

static void on_frame_done(void *data, void *callback, uint32_t callback_data) {
    (void)callback;
    (void)callback_data;
    ush_layer_surface *s = data;
    ush_layer_surface_cancel_frame(s);
    s->dirty = true;
}

static ush_layer_output *find_output_by_proxy(const ush_layer *layer, const void *proxy) {
    for (ush_layer_output *o = layer->outputs; o != NULL; o = o->next) {
        if (o->proxy == proxy) {
            return o;
        }
    }
    return NULL;
}

static void on_surface_enter(void *data, void *wl_surface, void *output_proxy) {
    (void)wl_surface;
    ush_layer_surface *s = data;
    ush_layer_output *out = find_output_by_proxy(s->layer, output_proxy);
    if (out == NULL) {
        return;
    }
    for (ush_layer_entered *e = s->entered; e != NULL; e = e->next) {
        if (e->output == out) {
            return;
        }
    }
    ush_layer_entered *node = calloc(1U, sizeof *node);
    if (node == NULL) {
        return;
    }
    node->output = out;
    node->next = s->entered;
    s->entered = node;
    s->dirty = true;
}

static void on_surface_leave(void *data, void *wl_surface, void *output_proxy) {
    (void)wl_surface;
    ush_layer_surface *s = data;
    ush_layer_output *out = find_output_by_proxy(s->layer, output_proxy);
    if (out == NULL) {
        return;
    }
    for (ush_layer_entered **e = &s->entered; *e != NULL; e = &(*e)->next) {
        if ((*e)->output == out) {
            ush_layer_entered *dead = *e;
            *e = dead->next;
            free(dead);
            s->dirty = true;
            break;
        }
    }
}

static void on_surface_preferred_scale(void *data, void *wl_surface, int32_t factor) {
    (void)wl_surface;
    ush_layer_surface *s = data;
    if (factor > 0 && factor != s->preferred_scale) {
        s->preferred_scale = factor;
        s->dirty = true;
    }
}

static void on_surface_preferred_transform(void *data, void *wl_surface, uint32_t transform) {
    (void)data;
    (void)wl_surface;
    (void)transform;
}

static bool margins_equal(ush_layer_margins a, ush_layer_margins b) {
    return a.top == b.top && a.right == b.right && a.bottom == b.bottom && a.left == b.left;
}

/* The ack takes effect with the next commit and needs no buffer of its own. The viewport
 * destination is set only when a buffer of the matching size is attached, so a configure never
 * rescales the buffer on screen. A client-sized surface keeps drawing at the size it requested. */
static void on_layer_configure(void *data, void *zwlr_surface, uint32_t serial, uint32_t width, uint32_t height) {
    ush_layer_surface *s = data;
    const ush_wl_api *wl = &s->layer->wl;
    (void)wl->proxy_marshal_flags(zwlr_surface, USH_ZWLR_SURFACE_ACK_CONFIGURE, NULL,
                                  wl->proxy_get_version(zwlr_surface), 0U, serial);
    uint32_t eff_w = width != 0U ? width : s->requested_w;
    uint32_t eff_h = height != 0U ? height : s->requested_h;
    bool changed = !s->configured || eff_w != s->configured_w || eff_h != s->configured_h;
    s->configured = true;
    s->configured_w = eff_w;
    s->configured_h = eff_h;
    if (!s->client_sized) {
        s->applied_geom.width = eff_w;
        s->applied_geom.height = eff_h;
    }
    if (changed) {
        s->dirty = true;
    }
}

static void on_layer_closed(void *data, void *zwlr_surface) {
    (void)zwlr_surface;
    ush_layer_surface *s = data;
    s->closed = true;
}

static void on_frac_scale(void *data, void *frac, uint32_t scale) {
    (void)frac;
    ush_layer_surface *s = data;
    if (scale != 0U && scale != s->fractional_scale) {
        s->fractional_scale = scale;
        s->dirty = true;
    }
}

uint32_t ush_layer_scale_pixels(uint32_t logical, uint32_t scale_num) {
    if (logical == 0U || scale_num == 0U) {
        return 0U;
    }
    uint64_t scaled = ((uint64_t)logical * (uint64_t)scale_num + (uint64_t)(USH_LAYER_SCALE_UNIT / 2)) /
                      (uint64_t)USH_LAYER_SCALE_UNIT;
    if (scaled == 0U) {
        return 1U;
    }
    if (scaled > (uint64_t)INT32_MAX) {
        return 0U;
    }
    return (uint32_t)scaled;
}

uint32_t ush_layer_rgba_to_premul_argb(uint32_t rgba) {
    uint32_t r = rgba & 0xFFU;
    uint32_t g = (rgba >> 8U) & 0xFFU;
    uint32_t b = (rgba >> 16U) & 0xFFU;
    uint32_t a = (rgba >> 24U) & 0xFFU;
    uint32_t pr = (r * a + 127U) / 255U;
    uint32_t pg = (g * a + 127U) / 255U;
    uint32_t pb = (b * a + 127U) / 255U;
    return (a << 24U) | (pr << 16U) | (pg << 8U) | pb;
}

ush_status ush_layer_open(const char *display_name, ush_layer **out) {
    if (out == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    ush_layer *layer = calloc(1U, sizeof *layer);
    if (layer == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    if (!ush_layer_internal_load_wl(&layer->wl)) {
        free(layer);
        return USH_ERR_UNAVAILABLE;
    }
    ush_layer_internal_init_proto(layer);
    ush_layer_internal_init_keyboard(layer);
    layer->sync_cb.done = on_sync_done;
    layer->frame_cb.done = on_frame_done;
    layer->surface_cb.enter = on_surface_enter;
    layer->surface_cb.leave = on_surface_leave;
    layer->surface_cb.preferred_scale = on_surface_preferred_scale;
    layer->surface_cb.preferred_transform = on_surface_preferred_transform;
    layer->layer_surface_cb.configure = on_layer_configure;
    layer->layer_surface_cb.closed = on_layer_closed;
    layer->frac_cb.preferred_scale = on_frac_scale;

    layer->display = layer->wl.display_connect(display_name);
    if (layer->display == NULL) {
        ush_layer_internal_destroy_keyboard(layer);
        ush_layer_internal_unload_wl(&layer->wl);
        free(layer);
        return USH_ERR_UNAVAILABLE;
    }
    layer->registry = layer->wl.proxy_marshal_flags(layer->display, USH_WL_DISPLAY_GET_REGISTRY,
                                                    layer->wl.registry_iface, 1U, 0U, NULL);
    if (layer->registry == NULL ||
        ush_layer_internal_add_listener(&layer->wl, layer->registry, &layer->reg_cb, layer) < 0) {
        ush_layer_close(layer);
        return USH_ERR_IO;
    }
    *out = layer;
    return USH_OK;
}

static void destroy_globals(ush_layer *layer) {
    const ush_wl_api *wl = &layer->wl;
    ush_layer_internal_destroy_cursor_dev(layer);
    ush_layer_internal_unbind_blur(layer);
    ush_glass_client_close(&layer->glass);
    if (layer->cursor_shape_mgr != NULL) {
        (void)wl->proxy_marshal_flags(layer->cursor_shape_mgr, USH_WP_CURSOR_MGR_DESTROY, NULL, 1U,
                                      USH_WL_MARSHAL_FLAG_DESTROY);
    }
    if (layer->ext_copy_mgr != NULL) {
        (void)wl->proxy_marshal_flags(layer->ext_copy_mgr, USH_EXT_COPY_MGR_DESTROY, NULL, 1U,
                                      USH_WL_MARSHAL_FLAG_DESTROY);
    }
    if (layer->ext_output_src_mgr != NULL) {
        (void)wl->proxy_marshal_flags(layer->ext_output_src_mgr, USH_EXT_OUTPUT_SRC_MGR_DESTROY, NULL, 1U,
                                      USH_WL_MARSHAL_FLAG_DESTROY);
    }
    if (layer->wlr_screencopy_mgr != NULL) {
        (void)wl->proxy_marshal_flags(layer->wlr_screencopy_mgr, USH_WLR_SCREENCOPY_MGR_DESTROY, NULL,
                                      wl->proxy_get_version(layer->wlr_screencopy_mgr), USH_WL_MARSHAL_FLAG_DESTROY);
    }
    if (layer->xdg_output_mgr != NULL) {
        (void)wl->proxy_marshal_flags(layer->xdg_output_mgr, USH_ZXDG_OUTPUT_MGR_DESTROY, NULL,
                                      wl->proxy_get_version(layer->xdg_output_mgr), USH_WL_MARSHAL_FLAG_DESTROY);
    }
    if (layer->keyboard != NULL) {
        uint32_t v = wl->proxy_get_version(layer->keyboard);
        if (v >= 3U) {
            (void)wl->proxy_marshal_flags(layer->keyboard, USH_WL_KEYBOARD_RELEASE, NULL, v,
                                          USH_WL_MARSHAL_FLAG_DESTROY);
        } else {
            wl->proxy_destroy(layer->keyboard);
        }
    }
    if (layer->pointer != NULL) {
        uint32_t v = wl->proxy_get_version(layer->pointer);
        if (v >= 3U) {
            (void)wl->proxy_marshal_flags(layer->pointer, USH_WL_POINTER_RELEASE, NULL, v, USH_WL_MARSHAL_FLAG_DESTROY);
        } else {
            wl->proxy_destroy(layer->pointer);
        }
    }
    if (layer->seat != NULL) {
        uint32_t v = wl->proxy_get_version(layer->seat);
        if (v >= 5U) {
            (void)wl->proxy_marshal_flags(layer->seat, USH_WL_SEAT_RELEASE, NULL, v, USH_WL_MARSHAL_FLAG_DESTROY);
        } else {
            wl->proxy_destroy(layer->seat);
        }
    }
    if (layer->shm != NULL) {
        wl->proxy_destroy(layer->shm);
    }
    if (layer->subcompositor != NULL) {
        (void)wl->proxy_marshal_flags(layer->subcompositor, USH_WL_SUBCOMPOSITOR_DESTROY, NULL, 1U,
                                      USH_WL_MARSHAL_FLAG_DESTROY);
    }
    if (layer->frac_mgr != NULL) {
        (void)wl->proxy_marshal_flags(layer->frac_mgr, USH_WP_FRAC_MGR_DESTROY, NULL, 1U, USH_WL_MARSHAL_FLAG_DESTROY);
    }
    if (layer->viewporter != NULL) {
        (void)wl->proxy_marshal_flags(layer->viewporter, USH_WP_VIEWPORTER_DESTROY, NULL, 1U,
                                      USH_WL_MARSHAL_FLAG_DESTROY);
    }
    if (layer->shell != NULL) {
        uint32_t v = wl->proxy_get_version(layer->shell);
        if (v >= 3U) {
            (void)wl->proxy_marshal_flags(layer->shell, USH_ZWLR_SHELL_DESTROY, NULL, v, USH_WL_MARSHAL_FLAG_DESTROY);
        } else {
            wl->proxy_destroy(layer->shell);
        }
    }
    if (layer->compositor != NULL) {
        wl->proxy_destroy(layer->compositor);
    }
    if (layer->registry != NULL) {
        wl->proxy_destroy(layer->registry);
    }
}

void ush_layer_close(ush_layer *layer) {
    if (layer == NULL) {
        return;
    }
    ush_layer_internal_close_all_captures(layer);
    while (layer->surfaces != NULL) {
        ush_layer_surface_close(layer->surfaces);
    }
    ush_layer_cancel_sync(layer);
    ush_layer_internal_free_outputs(layer, &layer->outputs);
    ush_layer_internal_free_outputs(layer, &layer->removed_outputs);
    destroy_globals(layer);
    ush_layer_internal_destroy_keyboard(layer);
    if (layer->display != NULL) {
        (void)layer->wl.display_flush(layer->display);
        layer->wl.display_disconnect(layer->display);
    }
    ush_layer_internal_unload_wl(&layer->wl);
    free(layer);
}

int ush_layer_display_fd(const ush_layer *layer) {
    if (layer == NULL || layer->display == NULL) {
        return -1;
    }
    return layer->wl.display_get_fd(layer->display);
}

void *ush_layer_wl_display(const ush_layer *layer) {
    return layer != NULL ? layer->display : NULL;
}

bool ush_layer_has_shell(const ush_layer *layer) {
    return layer != NULL && layer->compositor != NULL && layer->shell != NULL;
}

bool ush_layer_has_subcompositor(const ush_layer *layer) {
    return layer != NULL && layer->compositor != NULL && layer->subcompositor != NULL;
}

bool ush_layer_has_shm(const ush_layer *layer) {
    return layer != NULL && layer->shm != NULL;
}

bool ush_layer_has_fractional_scale(const ush_layer *layer) {
    return layer != NULL && layer->frac_mgr != NULL && layer->viewporter != NULL;
}

bool ush_layer_has_keyboard(const ush_layer *layer) {
    return layer != NULL && layer->keyboard != NULL;
}

bool ush_layer_has_cursor_shape(const ush_layer *layer) {
    return layer != NULL && layer->cursor_shape_mgr != NULL && layer->pointer != NULL;
}

ush_layer_capture_protocol ush_layer_capture_protocol_best(const ush_layer *layer) {
    if (layer == NULL || layer->shm == NULL) {
        return USH_LAYER_CAPTURE_NONE;
    }
    if (layer->ext_output_src_mgr != NULL && layer->ext_copy_mgr != NULL) {
        return USH_LAYER_CAPTURE_EXT_IMAGE_COPY;
    }
    if (layer->wlr_screencopy_mgr != NULL) {
        return USH_LAYER_CAPTURE_WLR_SCREENCOPY;
    }
    return USH_LAYER_CAPTURE_NONE;
}

bool ush_layer_has_capture(const ush_layer *layer) {
    return ush_layer_capture_protocol_best(layer) != USH_LAYER_CAPTURE_NONE;
}

ush_status ush_layer_roundtrip(ush_layer *layer) {
    if (layer == NULL || layer->display == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    if (layer->wl.display_roundtrip(layer->display) < 0) {
        return USH_ERR_IO;
    }
    if (layer->outputs_bound_since_roundtrip) {
        layer->outputs_bound_since_roundtrip = false;
        if (layer->wl.display_roundtrip(layer->display) < 0) {
            return USH_ERR_IO;
        }
    }
    ush_layer_internal_free_outputs(layer, &layer->removed_outputs);
    return USH_OK;
}

ush_status ush_layer_request_sync(ush_layer *layer) {
    if (layer == NULL || layer->display == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    ush_layer_cancel_sync(layer);
    layer->sync_complete = false;
    layer->sync_callback =
        layer->wl.proxy_marshal_flags(layer->display, USH_WL_DISPLAY_SYNC, layer->wl.callback_iface, 1U, 0U, NULL);
    if (layer->sync_callback == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    if (ush_layer_internal_add_listener(&layer->wl, layer->sync_callback, &layer->sync_cb, layer) < 0) {
        ush_layer_cancel_sync(layer);
        return USH_ERR_IO;
    }
    return USH_OK;
}

bool ush_layer_sync_done(const ush_layer *layer) {
    return layer != NULL && layer->sync_complete;
}

void ush_layer_cancel_sync(ush_layer *layer) {
    if (layer != NULL && layer->sync_callback != NULL) {
        layer->wl.proxy_destroy(layer->sync_callback);
        layer->sync_callback = NULL;
    }
}

ush_status ush_layer_prepare_read(ush_layer *layer) {
    if (layer == NULL || layer->display == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    return layer->wl.display_prepare_read(layer->display) == 0 ? USH_OK : USH_ERR_BUSY;
}

void ush_layer_cancel_read(ush_layer *layer) {
    if (layer != NULL && layer->display != NULL) {
        layer->wl.display_cancel_read(layer->display);
    }
}

ush_status ush_layer_flush(ush_layer *layer) {
    if (layer == NULL || layer->display == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    if (layer->wl.display_flush(layer->display) >= 0) {
        return USH_OK;
    }
    return errno == EAGAIN ? USH_ERR_BUSY : USH_ERR_IO;
}

ush_status ush_layer_read_events(ush_layer *layer) {
    if (layer == NULL || layer->display == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    return layer->wl.display_read_events(layer->display) < 0 ? USH_ERR_IO : USH_OK;
}

ush_status ush_layer_dispatch(ush_layer *layer) {
    if (layer == NULL || layer->display == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    if (layer->wl.display_dispatch_pending(layer->display) < 0) {
        return USH_ERR_IO;
    }
    ush_layer_internal_free_outputs(layer, &layer->removed_outputs);
    return USH_OK;
}

void ush_layer_set_pointer_callback(ush_layer *layer, ush_layer_pointer_fn fn, void *user_data) {
    if (layer == NULL) {
        return;
    }
    layer->pointer_fn = fn;
    layer->pointer_user_data = user_data;
}

ush_layer_surface_config ush_layer_surface_config_default(void) {
    ush_layer_surface_config cfg = {
        .namespace_name = "umber-shell",
        .output_name = NULL,
        .plane = USH_LAYER_OVERLAY,
        .anchor = 0U,
        .margins = {0, 0, 0, 0},
        .width = 1U,
        .height = 1U,
        .exclusive_zone = 0,
        .keyboard = USH_LAYER_KEYBOARD_NONE,
        .input_mode = USH_LAYER_INPUT_NONE,
        .input_rects = NULL,
        .input_rect_count = 0U,
    };
    return cfg;
}

static bool valid_size_for_anchor(uint32_t anchor, uint32_t width, uint32_t height) {
    const uint32_t horiz = USH_LAYER_ANCHOR_LEFT | USH_LAYER_ANCHOR_RIGHT;
    const uint32_t vert = USH_LAYER_ANCHOR_TOP | USH_LAYER_ANCHOR_BOTTOM;
    if (width == 0U && (anchor & horiz) != horiz) {
        return false;
    }
    if (height == 0U && (anchor & vert) != vert) {
        return false;
    }
    return width <= (uint32_t)INT32_MAX && height <= (uint32_t)INT32_MAX;
}

static bool valid_surface_config(const ush_layer_surface_config *cfg) {
    const uint32_t all_anchors =
        USH_LAYER_ANCHOR_TOP | USH_LAYER_ANCHOR_BOTTOM | USH_LAYER_ANCHOR_LEFT | USH_LAYER_ANCHOR_RIGHT;
    if ((uint32_t)cfg->plane >= (uint32_t)USH_LAYER_PLANE_COUNT) {
        return false;
    }
    if ((uint32_t)cfg->keyboard >= (uint32_t)USH_LAYER_KEYBOARD_COUNT) {
        return false;
    }
    if ((uint32_t)cfg->input_mode >= (uint32_t)USH_LAYER_INPUT_MODE_COUNT) {
        return false;
    }
    if ((cfg->anchor & ~all_anchors) != 0U) {
        return false;
    }
    if (cfg->input_mode == USH_LAYER_INPUT_RECTS && cfg->input_rect_count > 0U && cfg->input_rects == NULL) {
        return false;
    }
    return valid_size_for_anchor(cfg->anchor, cfg->width, cfg->height);
}

static ush_status apply_input_region(ush_layer *layer, void *wl_surface, ush_layer_input_mode mode,
                                     const ush_layer_rect *rects, uint32_t count) {
    const ush_wl_api *wl = &layer->wl;
    uint32_t sver = wl->proxy_get_version(wl_surface);
    if (mode == USH_LAYER_INPUT_FULL) {
        (void)wl->proxy_marshal_flags(wl_surface, USH_WL_SURFACE_SET_INPUT_REGION, NULL, sver, 0U, NULL);
        return USH_OK;
    }
    if (mode == USH_LAYER_INPUT_RECTS && count > 0U && rects == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    if (count > (uint32_t)USH_LAYER_MAX_INPUT_RECTS) {
        return USH_ERR_CAPACITY;
    }
    void *region =
        wl->proxy_marshal_flags(layer->compositor, USH_WL_COMPOSITOR_CREATE_REGION, wl->region_iface, 1U, 0U, NULL);
    if (region == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    if (mode == USH_LAYER_INPUT_RECTS) {
        for (uint32_t i = 0U; i < count; i++) {
            if (rects[i].width > 0 && rects[i].height > 0) {
                (void)wl->proxy_marshal_flags(region, USH_WL_REGION_ADD, NULL, 1U, 0U, rects[i].x, rects[i].y,
                                              rects[i].width, rects[i].height);
            }
        }
    }
    (void)wl->proxy_marshal_flags(wl_surface, USH_WL_SURFACE_SET_INPUT_REGION, NULL, sver, 0U, region);
    (void)wl->proxy_marshal_flags(region, USH_WL_REGION_DESTROY, NULL, 1U, USH_WL_MARSHAL_FLAG_DESTROY);
    return USH_OK;
}

static ush_status configure_layer_surface(ush_layer_surface *s, const ush_layer_surface_config *cfg) {
    const ush_wl_api *wl = &s->layer->wl;
    uint32_t lver = wl->proxy_get_version(s->zwlr_surface);
    (void)wl->proxy_marshal_flags(s->zwlr_surface, USH_ZWLR_SURFACE_SET_SIZE, NULL, lver, 0U, cfg->width, cfg->height);
    (void)wl->proxy_marshal_flags(s->zwlr_surface, USH_ZWLR_SURFACE_SET_ANCHOR, NULL, lver, 0U, cfg->anchor);
    if (cfg->exclusive_zone != 0) {
        (void)wl->proxy_marshal_flags(s->zwlr_surface, USH_ZWLR_SURFACE_SET_EXCLUSIVE_ZONE, NULL, lver, 0U,
                                      cfg->exclusive_zone);
    }
    (void)wl->proxy_marshal_flags(s->zwlr_surface, USH_ZWLR_SURFACE_SET_MARGIN, NULL, lver, 0U, cfg->margins.top,
                                  cfg->margins.right, cfg->margins.bottom, cfg->margins.left);
    uint32_t kb = (uint32_t)cfg->keyboard;
    if (cfg->keyboard == USH_LAYER_KEYBOARD_ON_DEMAND && lver < 4U) {
        kb = (uint32_t)USH_LAYER_KEYBOARD_NONE;
    }
    (void)wl->proxy_marshal_flags(s->zwlr_surface, USH_ZWLR_SURFACE_SET_KEYBOARD, NULL, lver, 0U, kb);

    ush_status st =
        apply_input_region(s->layer, s->wl_surface, cfg->input_mode, cfg->input_rects, cfg->input_rect_count);
    if (st != USH_OK) {
        return st;
    }
    if (s->layer->frac_mgr != NULL && s->layer->viewporter != NULL) {
        s->viewport = wl->proxy_marshal_flags(s->layer->viewporter, USH_WP_VIEWPORTER_GET_VIEWPORT,
                                              &s->layer->proto.vp_iface, 1U, 0U, NULL, s->wl_surface);
        s->frac_scale = wl->proxy_marshal_flags(s->layer->frac_mgr, USH_WP_FRAC_MGR_GET_SCALE,
                                                &s->layer->proto.frac_iface, 1U, 0U, NULL, s->wl_surface);
        if (s->viewport == NULL || s->frac_scale == NULL) {
            return USH_ERR_NO_MEMORY;
        }
        if (cfg->width > 0U && cfg->height > 0U) {
            (void)wl->proxy_marshal_flags(s->viewport, USH_WP_VIEWPORT_SET_DESTINATION, NULL, 1U, 0U,
                                          (int32_t)cfg->width, (int32_t)cfg->height);
        }
        if (ush_layer_internal_add_listener(wl, s->frac_scale, &s->layer->frac_cb, s) < 0) {
            return USH_ERR_IO;
        }
    }
    return USH_OK;
}

ush_status ush_layer_surface_open(ush_layer *layer, const ush_layer_surface_config *cfg, ush_layer_surface **out) {
    if (layer == NULL || cfg == NULL || out == NULL || !valid_surface_config(cfg)) {
        return USH_ERR_INVALID_ARG;
    }
    if (!ush_layer_has_shell(layer)) {
        return USH_ERR_UNAVAILABLE;
    }
    void *output_proxy = NULL;
    ush_layer_output *cfg_output = NULL;
    if (cfg->output_name != NULL && cfg->output_name[0] != '\0') {
        cfg_output = ush_layer_internal_find_output_by_name(layer, cfg->output_name);
        if (cfg_output == NULL) {
            return USH_ERR_UNAVAILABLE;
        }
        output_proxy = cfg_output->proxy;
    }
    ush_layer_surface *s = calloc(1U, sizeof *s);
    if (s == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    s->layer = layer;
    s->configured_output = cfg_output;
    s->requested_w = cfg->width;
    s->requested_h = cfg->height;
    s->configured_w = cfg->width;
    s->configured_h = cfg->height;
    s->anchor = cfg->anchor;
    s->margins = cfg->margins;
    s->applied_geom = (ush_layer_geometry){
        .margins = cfg->margins,
        .width = cfg->width,
        .height = cfg->height,
    };
    s->pending_geom = s->applied_geom;

    const ush_wl_api *wl = &layer->wl;
    uint32_t cver = wl->proxy_get_version(layer->compositor);
    s->wl_surface =
        wl->proxy_marshal_flags(layer->compositor, USH_WL_COMPOSITOR_CREATE_SURFACE, wl->surface_iface, cver, 0U, NULL);
    if (s->wl_surface == NULL || ush_layer_internal_add_listener(wl, s->wl_surface, &layer->surface_cb, s) < 0) {
        ush_layer_surface_close(s);
        return USH_ERR_IO;
    }
    const char *ns =
        (cfg->namespace_name != NULL && cfg->namespace_name[0] != '\0') ? cfg->namespace_name : "umber-shell";
    uint32_t shver = wl->proxy_get_version(layer->shell);
    s->zwlr_surface = wl->proxy_marshal_flags(layer->shell, USH_ZWLR_SHELL_GET_LAYER_SURFACE, &layer->proto.lsurf_iface,
                                              shver, 0U, NULL, s->wl_surface, output_proxy, (uint32_t)cfg->plane, ns);
    if (s->zwlr_surface == NULL ||
        ush_layer_internal_add_listener(wl, s->zwlr_surface, &layer->layer_surface_cb, s) < 0) {
        ush_layer_surface_close(s);
        return USH_ERR_IO;
    }
    ush_status st = configure_layer_surface(s, cfg);
    if (st != USH_OK) {
        ush_layer_surface_close(s);
        return st;
    }
    s->next = layer->surfaces;
    layer->surfaces = s;
    (void)ush_layer_surface_commit(s);
    if (ush_layer_flush(layer) == USH_ERR_IO) {
        ush_layer_surface_close(s);
        return USH_ERR_IO;
    }
    *out = s;
    return USH_OK;
}

ush_status ush_layer_child_open(ush_layer_surface *parent, int32_t x, int32_t y, uint32_t width, uint32_t height,
                                ush_layer_surface **out) {
    if (parent == NULL || out == NULL || parent->wl_surface == NULL || parent->parent != NULL || width == 0U ||
        height == 0U) {
        return USH_ERR_INVALID_ARG;
    }
    ush_layer *layer = parent->layer;
    if (!ush_layer_has_subcompositor(layer)) {
        return USH_ERR_UNAVAILABLE;
    }
    ush_layer_surface *s = calloc(1U, sizeof *s);
    if (s == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    s->layer = layer;
    s->parent = parent;
    s->anchor = USH_LAYER_ANCHOR_TOP | USH_LAYER_ANCHOR_LEFT;
    s->client_sized = true;
    s->configured = true;
    s->requested_w = width;
    s->requested_h = height;
    s->configured_w = width;
    s->configured_h = height;
    s->margins = (ush_layer_margins){.top = y, .left = x};
    s->applied_geom = (ush_layer_geometry){.margins = s->margins, .width = width, .height = height};
    s->pending_geom = s->applied_geom;

    const ush_wl_api *wl = &layer->wl;
    uint32_t cver = wl->proxy_get_version(layer->compositor);
    s->wl_surface =
        wl->proxy_marshal_flags(layer->compositor, USH_WL_COMPOSITOR_CREATE_SURFACE, wl->surface_iface, cver, 0U, NULL);
    if (s->wl_surface == NULL || ush_layer_internal_add_listener(wl, s->wl_surface, &layer->surface_cb, s) < 0) {
        ush_layer_surface_close(s);
        return USH_ERR_IO;
    }
    s->child_subsurface =
        wl->proxy_marshal_flags(layer->subcompositor, USH_WL_SUBCOMPOSITOR_GET_SUBSURFACE, wl->subsurface_iface, 1U, 0U,
                                NULL, s->wl_surface, parent->wl_surface);
    if (s->child_subsurface == NULL) {
        ush_layer_surface_close(s);
        return USH_ERR_IO;
    }
    (void)wl->proxy_marshal_flags(s->child_subsurface, USH_WL_SUBSURFACE_SET_SYNC, NULL, 1U, 0U);
    (void)wl->proxy_marshal_flags(s->child_subsurface, USH_WL_SUBSURFACE_SET_POSITION, NULL, 1U, 0U, x, y);
    if (layer->frac_mgr != NULL && layer->viewporter != NULL) {
        s->viewport = wl->proxy_marshal_flags(layer->viewporter, USH_WP_VIEWPORTER_GET_VIEWPORT, &layer->proto.vp_iface,
                                              1U, 0U, NULL, s->wl_surface);
        if (s->viewport == NULL) {
            ush_layer_surface_close(s);
            return USH_ERR_NO_MEMORY;
        }
    }
    s->next = layer->surfaces;
    layer->surfaces = s;
    *out = s;
    return USH_OK;
}

ush_layer_surface *ush_layer_surface_parent(const ush_layer_surface *surface) {
    return surface != NULL ? surface->parent : NULL;
}

void ush_layer_surface_close(ush_layer_surface *surface) {
    if (surface == NULL) {
        return;
    }
    ush_layer *layer = surface->layer;
    const ush_wl_api *wl = &layer->wl;
    for (ush_layer_surface *c = layer->surfaces; c != NULL;) {
        ush_layer_surface *next = c->next;
        if (c->parent == surface) {
            ush_layer_surface_close(c);
            next = layer->surfaces;
        }
        c = next;
    }
    if (layer->pointer_focus == surface) {
        layer->pointer_focus = NULL;
    }
    if (layer->keyboard_focus == surface) {
        layer->keyboard_focus = NULL;
        ush_layer_internal_cancel_repeat(layer);
    }
    for (ush_layer_surface **p = &layer->surfaces; *p != NULL; p = &(*p)->next) {
        if (*p == surface) {
            *p = surface->next;
            break;
        }
    }
    ush_layer_internal_detach_cpu_targets(surface);
    ush_layer_surface_cancel_frame(surface);
    ush_layer_internal_drop_blur(surface);
    ush_glass_slot_drop(&layer->glass, &surface->glass);
    if (surface->frac_scale != NULL) {
        (void)wl->proxy_marshal_flags(surface->frac_scale, USH_WP_FRAC_SCALE_DESTROY, NULL, 1U,
                                      USH_WL_MARSHAL_FLAG_DESTROY);
    }
    if (surface->viewport != NULL) {
        (void)wl->proxy_marshal_flags(surface->viewport, USH_WP_VIEWPORT_DESTROY, NULL, 1U,
                                      USH_WL_MARSHAL_FLAG_DESTROY);
    }
    if (surface->zwlr_surface != NULL) {
        (void)wl->proxy_marshal_flags(surface->zwlr_surface, USH_ZWLR_SURFACE_DESTROY, NULL,
                                      wl->proxy_get_version(surface->zwlr_surface), USH_WL_MARSHAL_FLAG_DESTROY);
    }
    if (surface->child_subsurface != NULL) {
        (void)wl->proxy_marshal_flags(surface->child_subsurface, USH_WL_SUBSURFACE_DESTROY, NULL, 1U,
                                      USH_WL_MARSHAL_FLAG_DESTROY);
    }
    if (surface->wl_surface != NULL) {
        (void)wl->proxy_marshal_flags(surface->wl_surface, USH_WL_SURFACE_DESTROY, NULL,
                                      wl->proxy_get_version(surface->wl_surface), USH_WL_MARSHAL_FLAG_DESTROY);
    }
    if (surface->strip_parent_buf != NULL) {
        (void)wl->proxy_marshal_flags(surface->strip_parent_buf, USH_WL_BUFFER_DESTROY, NULL, 1U,
                                      USH_WL_MARSHAL_FLAG_DESTROY);
        surface->strip_parent_buf = NULL;
    }
    while (surface->entered != NULL) {
        ush_layer_entered *e = surface->entered;
        surface->entered = e->next;
        free(e);
    }
    free(surface);
}

void *ush_layer_surface_wl_surface(const ush_layer_surface *surface) {
    return surface != NULL ? surface->wl_surface : NULL;
}

bool ush_layer_surface_is_configured(const ush_layer_surface *surface) {
    return surface != NULL && surface->configured;
}

bool ush_layer_surface_is_closed(const ush_layer_surface *surface) {
    return surface != NULL && surface->closed;
}

bool ush_layer_surface_is_dirty(const ush_layer_surface *surface) {
    return surface != NULL && surface->dirty;
}

void ush_layer_surface_mark_dirty(ush_layer_surface *surface) {
    if (surface != NULL) {
        surface->dirty = true;
    }
}

void ush_layer_surface_clear_dirty(ush_layer_surface *surface) {
    if (surface != NULL) {
        surface->dirty = false;
    }
}

uint32_t ush_layer_surface_scale_num(const ush_layer_surface *surface) {
    if (surface == NULL) {
        return (uint32_t)USH_LAYER_SCALE_UNIT;
    }
    if (surface->parent != NULL) {
        return ush_layer_surface_scale_num(surface->parent);
    }
    if (surface->fractional_scale != 0U) {
        return surface->fractional_scale;
    }
    if (surface->viewport == NULL && surface->wl_surface != NULL &&
        surface->layer->wl.proxy_get_version(surface->wl_surface) < 3U) {
        return (uint32_t)USH_LAYER_SCALE_UNIT;
    }
    int32_t scale = surface->preferred_scale;
    if (scale <= 0) {
        scale = 1;
        for (ush_layer_entered *e = surface->entered; e != NULL; e = e->next) {
            if (e->output->scale > scale) {
                scale = e->output->scale;
            }
        }
    }
    if (scale > INT32_MAX / USH_LAYER_SCALE_UNIT) {
        return (uint32_t)USH_LAYER_SCALE_UNIT;
    }
    return (uint32_t)scale * (uint32_t)USH_LAYER_SCALE_UNIT;
}

float ush_layer_surface_scale(const ush_layer_surface *surface) {
    return (float)ush_layer_surface_scale_num(surface) / (float)USH_LAYER_SCALE_UNIT;
}

void ush_layer_surface_logical_size(const ush_layer_surface *surface, uint32_t *out_w, uint32_t *out_h) {
    if (surface == NULL) {
        return;
    }
    if (out_w != NULL) {
        *out_w = (surface->client_sized || surface->configured_w == 0U) ? surface->requested_w : surface->configured_w;
    }
    if (out_h != NULL) {
        *out_h = (surface->client_sized || surface->configured_h == 0U) ? surface->requested_h : surface->configured_h;
    }
}

void ush_layer_surface_pixel_size(const ush_layer_surface *surface, uint32_t *out_w, uint32_t *out_h) {
    if (surface == NULL) {
        return;
    }
    uint32_t lw = 0U;
    uint32_t lh = 0U;
    ush_layer_surface_logical_size(surface, &lw, &lh);
    uint32_t s = ush_layer_surface_scale_num(surface);
    if (out_w != NULL) {
        *out_w = ush_layer_scale_pixels(lw, s);
    }
    if (out_h != NULL) {
        *out_h = ush_layer_scale_pixels(lh, s);
    }
}

static const ush_layer_output *resolve_surface_output(const ush_layer_surface *surface) {
    if (surface == NULL || surface->layer == NULL) {
        return NULL;
    }
    if (surface->entered != NULL && surface->entered->output != NULL) {
        return surface->entered->output;
    }
    if (surface->configured_output != NULL) {
        return surface->configured_output;
    }
    if (surface->layer->outputs != NULL && surface->layer->outputs->next == NULL) {
        return surface->layer->outputs;
    }
    return NULL;
}

bool ush_layer_internal_output_logical_size(const ush_layer_output *out, uint32_t *out_w, uint32_t *out_h) {
    if (out == NULL) {
        return false;
    }
    uint32_t lw = 0U;
    uint32_t lh = 0U;
    if (out->has_logical_size && out->logical_w > 0U && out->logical_h > 0U) {
        lw = out->logical_w;
        lh = out->logical_h;
    } else if (out->mode_w > 0 && out->mode_h > 0) {
        int32_t mw = out->mode_w;
        int32_t mh = out->mode_h;
        if ((out->transform & 1) != 0) {
            int32_t tmp = mw;
            mw = mh;
            mh = tmp;
        }
        int32_t sc = out->scale > 0 ? out->scale : 1;
        lw = (uint32_t)((mw + sc - 1) / sc);
        lh = (uint32_t)((mh + sc - 1) / sc);
    } else {
        return false;
    }
    if (out_w != NULL) {
        *out_w = lw;
    }
    if (out_h != NULL) {
        *out_h = lh;
    }
    return true;
}

bool ush_layer_surface_output_size(const ush_layer_surface *surface, uint32_t *out_w, uint32_t *out_h) {
    return ush_layer_internal_output_logical_size(resolve_surface_output(surface), out_w, out_h);
}

const char *ush_layer_surface_output_name(const ush_layer_surface *surface) {
    const ush_layer_output *out = resolve_surface_output(surface);
    if (out == NULL || out->name[0] == '\0') {
        return NULL;
    }
    return out->name;
}

size_t ush_layer_output_count(const ush_layer *layer) {
    if (layer == NULL) {
        return 0U;
    }
    size_t count = 0U;
    for (const ush_layer_output *o = layer->outputs; o != NULL; o = o->next) {
        count++;
    }
    return count;
}

bool ush_layer_output_info_at(const ush_layer *layer, size_t index, ush_layer_output_info *out) {
    if (layer == NULL || out == NULL) {
        return false;
    }
    size_t i = 0U;
    for (const ush_layer_output *o = layer->outputs; o != NULL; o = o->next, ++i) {
        if (i == index) {
            uint32_t lw = 0U;
            uint32_t lh = 0U;
            (void)ush_layer_internal_output_logical_size(o, &lw, &lh);
            *out = (ush_layer_output_info){
                .logical_x = o->logical_x,
                .logical_y = o->logical_y,
                .logical_w = lw,
                .logical_h = lh,
                .scale = o->scale > 0 ? o->scale : 1,
                .refresh_mhz = o->refresh_mhz,
            };
            size_t n = strlen(o->name);
            if (n >= sizeof out->name) {
                n = sizeof out->name - 1U;
            }
            memcpy(out->name, o->name, n);
            out->name[n] = '\0';
            return true;
        }
    }
    return false;
}

bool ush_layer_surface_logical_rect(const ush_layer_surface *surface, ush_layer_rect *out_rect) {
    if (surface == NULL || out_rect == NULL) {
        return false;
    }
    uint32_t sw = 0U;
    uint32_t sh = 0U;
    ush_layer_surface_logical_size(surface, &sw, &sh);
    if (sw == 0U || sh == 0U || sw > (uint32_t)INT32_MAX || sh > (uint32_t)INT32_MAX) {
        return false;
    }
    uint32_t ow = 0U;
    uint32_t oh = 0U;
    bool has_out = ush_layer_surface_output_size(surface, &ow, &oh) && ow > 0U && oh > 0U;
    uint32_t a = surface->anchor;
    int32_t x = 0;
    int32_t y = 0;
    if ((a & USH_LAYER_ANCHOR_LEFT) != 0U) {
        x = surface->margins.left;
    } else if ((a & USH_LAYER_ANCHOR_RIGHT) != 0U) {
        if (!has_out) {
            return false;
        }
        x = (int32_t)ow - surface->margins.right - (int32_t)sw;
    } else {
        if (!has_out) {
            return false;
        }
        x = ((int32_t)ow - (int32_t)sw) / 2;
    }
    if ((a & USH_LAYER_ANCHOR_TOP) != 0U) {
        y = surface->margins.top;
    } else if ((a & USH_LAYER_ANCHOR_BOTTOM) != 0U) {
        if (!has_out) {
            return false;
        }
        y = (int32_t)oh - surface->margins.bottom - (int32_t)sh;
    } else {
        if (!has_out) {
            return false;
        }
        y = ((int32_t)oh - (int32_t)sh) / 2;
    }
    *out_rect = (ush_layer_rect){.x = x, .y = y, .width = (int32_t)sw, .height = (int32_t)sh};
    return true;
}

ush_status ush_layer_surface_set_margin(ush_layer_surface *surface, ush_layer_margins margins) {
    if (surface == NULL || surface->zwlr_surface == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    const ush_wl_api *wl = &surface->layer->wl;
    surface->margins = margins;
    surface->applied_geom.margins = margins;
    (void)wl->proxy_marshal_flags(surface->zwlr_surface, USH_ZWLR_SURFACE_SET_MARGIN, NULL,
                                  wl->proxy_get_version(surface->zwlr_surface), 0U, margins.top, margins.right,
                                  margins.bottom, margins.left);
    surface->dirty = true;
    return USH_OK;
}

ush_status ush_layer_surface_set_size(ush_layer_surface *surface, uint32_t width, uint32_t height) {
    if (surface == NULL || surface->zwlr_surface == NULL || !valid_size_for_anchor(surface->anchor, width, height)) {
        return USH_ERR_INVALID_ARG;
    }
    const ush_wl_api *wl = &surface->layer->wl;
    surface->client_sized = false;
    surface->has_pending_geom = false;
    surface->requested_w = width;
    surface->requested_h = height;
    (void)wl->proxy_marshal_flags(surface->zwlr_surface, USH_ZWLR_SURFACE_SET_SIZE, NULL,
                                  wl->proxy_get_version(surface->zwlr_surface), 0U, width, height);
    surface->dirty = true;
    return USH_OK;
}

static void send_size_and_margin(ush_layer_surface *surface, const ush_layer_geometry *from,
                                 const ush_layer_geometry *to) {
    const ush_wl_api *wl = &surface->layer->wl;
    if (surface->child_subsurface != NULL) {
        if (!margins_equal(to->margins, from->margins)) {
            (void)wl->proxy_marshal_flags(surface->child_subsurface, USH_WL_SUBSURFACE_SET_POSITION, NULL, 1U, 0U,
                                          to->margins.left, to->margins.top);
        }
        surface->margins = to->margins;
        return;
    }
    uint32_t lver = wl->proxy_get_version(surface->zwlr_surface);
    if (to->width != from->width || to->height != from->height) {
        (void)wl->proxy_marshal_flags(surface->zwlr_surface, USH_ZWLR_SURFACE_SET_SIZE, NULL, lver, 0U, to->width,
                                      to->height);
    }
    if (!margins_equal(to->margins, from->margins)) {
        (void)wl->proxy_marshal_flags(surface->zwlr_surface, USH_ZWLR_SURFACE_SET_MARGIN, NULL, lver, 0U,
                                      to->margins.top, to->margins.right, to->margins.bottom, to->margins.left);
    }
    surface->margins = to->margins;
}

ush_status ush_layer_surface_request_geometry(ush_layer_surface *surface, int32_t left, int32_t top, uint32_t width,
                                              uint32_t height) {
    if (surface == NULL || (surface->zwlr_surface == NULL && surface->child_subsurface == NULL) ||
        surface->wl_surface == NULL || !valid_size_for_anchor(surface->anchor, width, height)) {
        return USH_ERR_INVALID_ARG;
    }
    const ush_wl_api *wl = &surface->layer->wl;
    ush_layer_geometry next = {
        .margins = {.top = top, .right = 0, .bottom = 0, .left = left}, .width = width, .height = height};
    ush_layer_geometry *cur = &surface->applied_geom;
    bool same_size = width == cur->width && height == cur->height;
    surface->client_sized = true;
    surface->requested_w = width;
    surface->requested_h = height;

    if (same_size && !surface->has_pending_geom) {
        if (margins_equal(next.margins, cur->margins)) {
            return USH_OK;
        }
        /* A move keeps the presented buffer, so it commits at once. */
        send_size_and_margin(surface, cur, &next);
        *cur = next;
        surface->pending_geom = next;
        (void)wl->proxy_marshal_flags(surface->wl_surface, USH_WL_SURFACE_COMMIT, NULL,
                                      wl->proxy_get_version(surface->wl_surface), 0U);
        return USH_OK;
    }

    surface->pending_geom = next;
    surface->has_pending_geom = !(same_size && margins_equal(next.margins, cur->margins));
    if (surface->has_pending_geom && surface->cpu_targets == NULL) {
        send_size_and_margin(surface, cur, &next);
        *cur = next;
        surface->has_pending_geom = false;
        (void)wl->proxy_marshal_flags(surface->wl_surface, USH_WL_SURFACE_COMMIT, NULL,
                                      wl->proxy_get_version(surface->wl_surface), 0U);
    }
    surface->dirty = true;
    return USH_OK;
}

bool ush_layer_surface_applied_geometry(const ush_layer_surface *surface, ush_layer_geometry *out) {
    if (surface == NULL || out == NULL) {
        return false;
    }
    *out = surface->applied_geom;
    return true;
}

bool ush_layer_surface_pending_geometry(const ush_layer_surface *surface, ush_layer_geometry *out) {
    if (surface == NULL || out == NULL) {
        return false;
    }
    *out = surface->has_pending_geom ? surface->pending_geom : surface->applied_geom;
    return surface->has_pending_geom;
}

bool ush_layer_surface_geometry_pending(const ush_layer_surface *surface) {
    return surface != NULL && surface->has_pending_geom;
}

bool ush_layer_internal_surface_needs_commit(const ush_layer_surface *surface) {
    return surface != NULL && surface->has_pending_geom;
}

void ush_layer_internal_surface_stage_present(ush_layer_surface *surface, uint32_t logical_w, uint32_t logical_h,
                                              uint32_t scale_num) {
    if (surface == NULL || surface->wl_surface == NULL) {
        return;
    }
    const ush_wl_api *wl = &surface->layer->wl;
    if (surface->has_pending_geom) {
        send_size_and_margin(surface, &surface->applied_geom, &surface->pending_geom);
        surface->applied_geom = surface->pending_geom;
        surface->has_pending_geom = false;
    }
    if (surface->viewport != NULL && logical_w > 0U && logical_h > 0U) {
        (void)wl->proxy_marshal_flags(surface->viewport, USH_WP_VIEWPORT_SET_DESTINATION, NULL, 1U, 0U,
                                      (int32_t)logical_w, (int32_t)logical_h);
    }
    surface->strip_parent_attached = false;
    surface->strip_parent_dst_w = 0U;
    surface->strip_parent_dst_h = 0U;
    (void)ush_layer_surface_apply_buffer_scale(surface, scale_num);
}

ush_status ush_layer_surface_set_anchor(ush_layer_surface *surface, uint32_t anchor) {
    const uint32_t all_anchors =
        USH_LAYER_ANCHOR_TOP | USH_LAYER_ANCHOR_BOTTOM | USH_LAYER_ANCHOR_LEFT | USH_LAYER_ANCHOR_RIGHT;
    if (surface == NULL || surface->zwlr_surface == NULL || (anchor & ~all_anchors) != 0U) {
        return USH_ERR_INVALID_ARG;
    }
    const ush_wl_api *wl = &surface->layer->wl;
    surface->anchor = anchor;
    (void)wl->proxy_marshal_flags(surface->zwlr_surface, USH_ZWLR_SURFACE_SET_ANCHOR, NULL,
                                  wl->proxy_get_version(surface->zwlr_surface), 0U, anchor);
    surface->dirty = true;
    return USH_OK;
}

ush_status ush_layer_surface_set_keyboard_interactivity(ush_layer_surface *surface, ush_layer_keyboard mode) {
    if (surface == NULL || surface->zwlr_surface == NULL || (uint32_t)mode >= (uint32_t)USH_LAYER_KEYBOARD_COUNT) {
        return USH_ERR_INVALID_ARG;
    }
    const ush_wl_api *wl = &surface->layer->wl;
    uint32_t lver = wl->proxy_get_version(surface->zwlr_surface);
    uint32_t kb = (uint32_t)mode;
    if (mode == USH_LAYER_KEYBOARD_ON_DEMAND && lver < 4U) {
        kb = (uint32_t)USH_LAYER_KEYBOARD_NONE;
    }
    (void)wl->proxy_marshal_flags(surface->zwlr_surface, USH_ZWLR_SURFACE_SET_KEYBOARD, NULL, lver, 0U, kb);
    surface->dirty = true;
    return USH_OK;
}

ush_status ush_layer_surface_set_input_region(ush_layer_surface *surface, ush_layer_input_mode mode,
                                              const ush_layer_rect *rects, uint32_t count) {
    if (surface == NULL || surface->wl_surface == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    return apply_input_region(surface->layer, surface->wl_surface, mode, rects, count);
}

static ush_status ensure_strip_parent_buffer(ush_layer_surface *surface) {
    if (surface->strip_count == 0U || !surface->configured || surface->cpu_targets != NULL ||
        surface->has_umber_target || surface->layer->shm == NULL) {
        return USH_OK;
    }
    ush_layer *layer = surface->layer;
    const ush_wl_api *wl = &layer->wl;
    if (surface->viewport == NULL && layer->viewporter != NULL) {
        surface->viewport = wl->proxy_marshal_flags(layer->viewporter, USH_WP_VIEWPORTER_GET_VIEWPORT,
                                                    &layer->proto.vp_iface, 1U, 0U, NULL, surface->wl_surface);
        if (surface->viewport == NULL) {
            return USH_ERR_NO_MEMORY;
        }
    }
    uint32_t dst_w = 1U;
    uint32_t dst_h = 1U;
    if (surface->viewport != NULL && surface->configured_w > 0U && surface->configured_h > 0U &&
        surface->configured_w <= (uint32_t)INT32_MAX && surface->configured_h <= (uint32_t)INT32_MAX) {
        dst_w = surface->configured_w;
        dst_h = surface->configured_h;
    }
    bool size_changed =
        surface->viewport != NULL && (dst_w != surface->strip_parent_dst_w || dst_h != surface->strip_parent_dst_h);
    if (surface->strip_parent_attached && !size_changed) {
        return USH_OK;
    }
    if (surface->strip_parent_buf == NULL) {
        ush_status st = ush_layer_internal_make_shm_buffer(layer, 1U, 1U, 0x00000000U, &surface->strip_parent_buf);
        if (st != USH_OK) {
            return st;
        }
    }
    uint32_t sver = wl->proxy_get_version(surface->wl_surface);
    (void)wl->proxy_marshal_flags(surface->wl_surface, USH_WL_SURFACE_ATTACH, NULL, sver, 0U, surface->strip_parent_buf,
                                  0, 0);
    if (surface->viewport != NULL) {
        (void)wl->proxy_marshal_flags(surface->viewport, USH_WP_VIEWPORT_SET_DESTINATION, NULL, 1U, 0U, (int32_t)dst_w,
                                      (int32_t)dst_h);
    }
    if (sver >= 4U) {
        (void)wl->proxy_marshal_flags(surface->wl_surface, USH_WL_SURFACE_DAMAGE_BUFFER, NULL, sver, 0U, 0, 0, 1, 1);
    } else {
        (void)wl->proxy_marshal_flags(surface->wl_surface, USH_WL_SURFACE_DAMAGE, NULL, sver, 0U, 0, 0, (int32_t)dst_w,
                                      (int32_t)dst_h);
    }
    surface->strip_parent_attached = true;
    surface->strip_parent_dst_w = dst_w;
    surface->strip_parent_dst_h = dst_h;
    return USH_OK;
}

ush_status ush_layer_surface_commit(ush_layer_surface *surface) {
    if (surface == NULL || surface->wl_surface == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    ush_status st = ensure_strip_parent_buffer(surface);
    if (st != USH_OK) {
        return st;
    }
    const ush_wl_api *wl = &surface->layer->wl;
    (void)wl->proxy_marshal_flags(surface->wl_surface, USH_WL_SURFACE_COMMIT, NULL,
                                  wl->proxy_get_version(surface->wl_surface), 0U);
    surface->blur_staged = false;
    surface->glass.staged = false;
    return USH_OK;
}

ush_status ush_layer_surface_request_frame(ush_layer_surface *surface) {
    if (surface == NULL || surface->wl_surface == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    if (surface->frame_callback != NULL) {
        return USH_OK;
    }
    const ush_wl_api *wl = &surface->layer->wl;
    surface->frame_callback =
        wl->proxy_marshal_flags(surface->wl_surface, USH_WL_SURFACE_FRAME, wl->callback_iface, 1U, 0U, NULL);
    if (surface->frame_callback == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    if (ush_layer_internal_add_listener(wl, surface->frame_callback, &surface->layer->frame_cb, surface) < 0) {
        ush_layer_surface_cancel_frame(surface);
        return USH_ERR_IO;
    }
    return USH_OK;
}

void ush_layer_surface_cancel_frame(ush_layer_surface *surface) {
    if (surface != NULL && surface->frame_callback != NULL) {
        surface->layer->wl.proxy_destroy(surface->frame_callback);
        surface->frame_callback = NULL;
    }
}

bool ush_layer_surface_frame_pending(const ush_layer_surface *surface) {
    return surface != NULL && surface->frame_callback != NULL;
}

ush_status ush_layer_surface_apply_buffer_scale(ush_layer_surface *surface, uint32_t scale_num) {
    if (surface == NULL || surface->wl_surface == NULL || scale_num == 0U) {
        return USH_ERR_INVALID_ARG;
    }
    const ush_wl_api *wl = &surface->layer->wl;
    if (surface->viewport == NULL && wl->proxy_get_version(surface->wl_surface) >= 3U) {
        int32_t int_scale = (int32_t)(scale_num / (uint32_t)USH_LAYER_SCALE_UNIT);
        if (int_scale < 1) {
            int_scale = 1;
        }
        (void)wl->proxy_marshal_flags(surface->wl_surface, USH_WL_SURFACE_SET_BUFFER_SCALE, NULL,
                                      wl->proxy_get_version(surface->wl_surface), 0U, int_scale);
    }
    return USH_OK;
}

static VkSurfaceKHR make_vk_wayland_surface(void *data, VkInstance instance) {
    const ush_layer_surface *s = data;
    void *sym = dlsym(RTLD_DEFAULT, "vkGetInstanceProcAddr");
    if (sym == NULL) {
        return VK_NULL_HANDLE;
    }
    PFN_vkGetInstanceProcAddr get_proc = NULL;
    memcpy(&get_proc, &sym, sizeof get_proc);
    PFN_vkVoidFunction fn = get_proc(instance, "vkCreateWaylandSurfaceKHR");
    if (fn == NULL) {
        return VK_NULL_HANDLE;
    }
    PFN_vkCreateWaylandSurfaceKHR create_fn = NULL;
    memcpy(&create_fn, &fn, sizeof create_fn);
    VkWaylandSurfaceCreateInfoKHR info = {
        .sType = VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR,
        .display = s->layer->display,
        .surface = s->wl_surface,
    };
    VkSurfaceKHR vk_surf = VK_NULL_HANDLE;
    return create_fn(instance, &info, NULL, &vk_surf) == VK_SUCCESS ? vk_surf : VK_NULL_HANDLE;
}

ush_status ush_layer_surface_open_umber_target(ush_layer_surface *surface, umber_backend *backend, bool transparent,
                                               bool vsync, uint32_t scale_num, umber_target **out_target) {
    if (surface == NULL || backend == NULL || out_target == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    uint32_t lw = 0U;
    uint32_t lh = 0U;
    ush_layer_surface_logical_size(surface, &lw, &lh);
    uint32_t sn = scale_num != 0U ? scale_num : ush_layer_surface_scale_num(surface);
    uint32_t pw = ush_layer_scale_pixels(lw, sn);
    uint32_t ph = ush_layer_scale_pixels(lh, sn);
    if (pw == 0U || ph == 0U) {
        return USH_ERR_INVALID_ARG;
    }
    (void)ush_layer_surface_apply_buffer_scale(surface, sn);
    VkSurfaceKHR vk_surf = make_vk_wayland_surface(surface, umber_vulkan_instance(backend));
    if (vk_surf == VK_NULL_HANDLE) {
        return USH_ERR_UNAVAILABLE;
    }
    const umber_window_options opts = {
        .width = (int)pw,
        .height = (int)ph,
        .transparent = transparent,
        .vsync = vsync,
        .make_surface = make_vk_wayland_surface,
        .surface_context = surface,
    };
    char why[256] = {0};
    umber_target *target = umber_window_target(backend, vk_surf, &opts, why, sizeof why);
    if (target == NULL) {
        return USH_ERR_IO;
    }
    surface->has_umber_target = true;
    *out_target = target;
    return USH_OK;
}

ush_status ush_layer_surface_resize_umber_target(ush_layer_surface *surface, umber_target *target, uint32_t scale_num) {
    if (surface == NULL || target == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    uint32_t lw = 0U;
    uint32_t lh = 0U;
    ush_layer_surface_logical_size(surface, &lw, &lh);
    uint32_t sn = scale_num != 0U ? scale_num : ush_layer_surface_scale_num(surface);
    uint32_t pw = ush_layer_scale_pixels(lw, sn);
    uint32_t ph = ush_layer_scale_pixels(lh, sn);
    if (pw == 0U || ph == 0U) {
        return USH_ERR_INVALID_ARG;
    }
    (void)ush_layer_surface_apply_buffer_scale(surface, sn);
    return umber_target_resize(target, (int)pw, (int)ph) ? USH_OK : USH_ERR_IO;
}

static ush_status apply_strip_spec(ush_layer_strip *strip, const ush_layer_strip_spec *spec) {
    ush_layer *layer = strip->parent->layer;
    const ush_wl_api *wl = &layer->wl;
    uint32_t sver = wl->proxy_get_version(strip->wl_surface);

    (void)wl->proxy_marshal_flags(strip->wl_subsurface, USH_WL_SUBSURFACE_SET_POSITION, NULL, 1U, 0U, spec->x, spec->y);
    if (!spec->visible || spec->width <= 0 || spec->height <= 0) {
        (void)wl->proxy_marshal_flags(strip->wl_surface, USH_WL_SURFACE_ATTACH, NULL, sver, 0U, NULL, 0, 0);
        (void)wl->proxy_marshal_flags(strip->wl_surface, USH_WL_SURFACE_COMMIT, NULL, sver, 0U);
        strip->spec = *spec;
        strip->parent->dirty = true;
        return USH_OK;
    }

    uint32_t argb = ush_layer_rgba_to_premul_argb(spec->rgba);
    uint32_t bw = strip->viewport != NULL ? 1U : (uint32_t)spec->width;
    uint32_t bh = strip->viewport != NULL ? 1U : (uint32_t)spec->height;
    if (strip->wl_buffer == NULL || strip->argb != argb || strip->buf_w != bw || strip->buf_h != bh) {
        void *new_buf = NULL;
        ush_status st = ush_layer_internal_make_shm_buffer(layer, bw, bh, argb, &new_buf);
        if (st != USH_OK) {
            return st;
        }
        void *old_buf = strip->wl_buffer;
        strip->wl_buffer = new_buf;
        strip->buf_w = bw;
        strip->buf_h = bh;
        strip->argb = argb;
        (void)wl->proxy_marshal_flags(strip->wl_surface, USH_WL_SURFACE_ATTACH, NULL, sver, 0U, new_buf, 0, 0);
        if (old_buf != NULL) {
            (void)wl->proxy_marshal_flags(old_buf, USH_WL_BUFFER_DESTROY, NULL, 1U, USH_WL_MARSHAL_FLAG_DESTROY);
        }
    } else {
        (void)wl->proxy_marshal_flags(strip->wl_surface, USH_WL_SURFACE_ATTACH, NULL, sver, 0U, strip->wl_buffer, 0, 0);
    }

    if (strip->viewport != NULL) {
        (void)wl->proxy_marshal_flags(strip->viewport, USH_WP_VIEWPORT_SET_DESTINATION, NULL, 1U, 0U, spec->width,
                                      spec->height);
    }
    if (sver >= 4U) {
        (void)wl->proxy_marshal_flags(strip->wl_surface, USH_WL_SURFACE_DAMAGE_BUFFER, NULL, sver, 0U, 0, 0,
                                      (int32_t)bw, (int32_t)bh);
    } else {
        (void)wl->proxy_marshal_flags(strip->wl_surface, USH_WL_SURFACE_DAMAGE, NULL, sver, 0U, 0, 0, spec->width,
                                      spec->height);
    }
    (void)wl->proxy_marshal_flags(strip->wl_surface, USH_WL_SURFACE_COMMIT, NULL, sver, 0U);
    strip->spec = *spec;
    strip->parent->dirty = true;
    return USH_OK;
}

ush_status ush_layer_strip_open(ush_layer_surface *parent, const ush_layer_strip_spec *spec, ush_layer_strip **out) {
    if (parent == NULL || spec == NULL || out == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    ush_layer *layer = parent->layer;
    if (!ush_layer_has_subcompositor(layer) || !ush_layer_has_shm(layer)) {
        return USH_ERR_UNAVAILABLE;
    }
    ush_layer_strip *strip = calloc(1U, sizeof *strip);
    if (strip == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    strip->parent = parent;
    const ush_wl_api *wl = &layer->wl;
    uint32_t cver = wl->proxy_get_version(layer->compositor);
    strip->wl_surface =
        wl->proxy_marshal_flags(layer->compositor, USH_WL_COMPOSITOR_CREATE_SURFACE, wl->surface_iface, cver, 0U, NULL);
    if (strip->wl_surface == NULL) {
        ush_layer_strip_close(strip);
        return USH_ERR_NO_MEMORY;
    }
    ush_status st = apply_input_region(layer, strip->wl_surface, USH_LAYER_INPUT_NONE, NULL, 0U);
    if (st != USH_OK) {
        ush_layer_strip_close(strip);
        return st;
    }
    strip->wl_subsurface =
        wl->proxy_marshal_flags(layer->subcompositor, USH_WL_SUBCOMPOSITOR_GET_SUBSURFACE, wl->subsurface_iface, 1U, 0U,
                                NULL, strip->wl_surface, parent->wl_surface);
    if (strip->wl_subsurface == NULL) {
        ush_layer_strip_close(strip);
        return USH_ERR_NO_MEMORY;
    }
    (void)wl->proxy_marshal_flags(strip->wl_subsurface, USH_WL_SUBSURFACE_SET_SYNC, NULL, 1U, 0U);
    if (layer->viewporter != NULL) {
        strip->viewport = wl->proxy_marshal_flags(layer->viewporter, USH_WP_VIEWPORTER_GET_VIEWPORT,
                                                  &layer->proto.vp_iface, 1U, 0U, NULL, strip->wl_surface);
    }
    st = apply_strip_spec(strip, spec);
    if (st != USH_OK) {
        ush_layer_strip_close(strip);
        return st;
    }
    strip->counted = true;
    parent->strip_count++;
    *out = strip;
    return USH_OK;
}

ush_status ush_layer_strip_update(ush_layer_strip *strip, const ush_layer_strip_spec *spec) {
    if (strip == NULL || spec == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    return apply_strip_spec(strip, spec);
}

void ush_layer_strip_close(ush_layer_strip *strip) {
    if (strip == NULL) {
        return;
    }
    if (strip->counted && strip->parent != NULL && strip->parent->strip_count > 0U) {
        strip->parent->strip_count--;
        strip->counted = false;
    }
    const ush_wl_api *wl = &strip->parent->layer->wl;
    if (strip->wl_buffer != NULL) {
        (void)wl->proxy_marshal_flags(strip->wl_buffer, USH_WL_BUFFER_DESTROY, NULL, 1U, USH_WL_MARSHAL_FLAG_DESTROY);
    }
    if (strip->viewport != NULL) {
        (void)wl->proxy_marshal_flags(strip->viewport, USH_WP_VIEWPORT_DESTROY, NULL, 1U, USH_WL_MARSHAL_FLAG_DESTROY);
    }
    if (strip->wl_subsurface != NULL) {
        (void)wl->proxy_marshal_flags(strip->wl_subsurface, USH_WL_SUBSURFACE_DESTROY, NULL, 1U,
                                      USH_WL_MARSHAL_FLAG_DESTROY);
    }
    if (strip->wl_surface != NULL) {
        (void)wl->proxy_marshal_flags(strip->wl_surface, USH_WL_SURFACE_DESTROY, NULL,
                                      wl->proxy_get_version(strip->wl_surface), USH_WL_MARSHAL_FLAG_DESTROY);
    }
    free(strip);
}
