/* Background blur behind layer and child surfaces, requested through ext_background_effect_v1. */
#include "ush_layer_internal.h"

#include <math.h>
#include <string.h>

enum {
    BLUR_MANAGER_DESTROY = 0,
    BLUR_MANAGER_GET_EFFECT = 1,
    BLUR_EFFECT_DESTROY = 0,
    BLUR_EFFECT_SET_REGION = 1,
    BLUR_CAPABILITY = 1,
};

static void on_capabilities(void *data, void *manager, uint32_t flags) {
    (void)manager;
    ush_layer *layer = data;
    layer->blur_capabilities = flags;
}

void ush_layer_internal_init_blur(ush_layer *layer) {
    ush_layer_blur_proto *p = &layer->blur;
    p->types[0] = &p->effect_iface;
    p->types[1] = layer->wl.surface_iface;
    p->types[2] = layer->wl.region_iface;
    p->types[3] = NULL;
    p->mgr_reqs[0] = (ush_wl_msg){.name = "destroy", .signature = "", .types = p->types + 3};
    p->mgr_reqs[1] = (ush_wl_msg){.name = "get_background_effect", .signature = "no", .types = p->types + 0};
    p->mgr_evts[0] = (ush_wl_msg){.name = "capabilities", .signature = "u", .types = p->types + 3};
    p->mgr_iface = (ush_wl_iface){
        .name = "ext_background_effect_manager_v1",
        .version = 1,
        .method_count = 2,
        .methods = p->mgr_reqs,
        .event_count = 1,
        .events = p->mgr_evts,
    };
    p->effect_reqs[0] = (ush_wl_msg){.name = "destroy", .signature = "", .types = p->types + 3};
    p->effect_reqs[1] = (ush_wl_msg){.name = "set_blur_region", .signature = "?o", .types = p->types + 2};
    p->effect_iface = (ush_wl_iface){
        .name = "ext_background_effect_surface_v1",
        .version = 1,
        .method_count = 2,
        .methods = p->effect_reqs,
    };
    p->mgr_cb.capabilities = on_capabilities;
}

bool ush_layer_internal_bind_blur(ush_layer *layer, void *registry, uint32_t name, const char *interface) {
    const ush_wl_iface *iface = &layer->blur.mgr_iface;
    if (layer->blur_mgr != NULL || strcmp(interface, iface->name) != 0) {
        return false;
    }
    layer->blur_mgr =
        layer->wl.proxy_marshal_flags(registry, USH_WL_REGISTRY_BIND, iface, 1U, 0U, name, iface->name, 1U, NULL);
    if (layer->blur_mgr != NULL) {
        (void)ush_layer_internal_add_listener(&layer->wl, layer->blur_mgr, &layer->blur.mgr_cb, layer);
    }
    return true;
}

void ush_layer_internal_unbind_blur(ush_layer *layer) {
    if (layer->blur_mgr != NULL) {
        (void)layer->wl.proxy_marshal_flags(layer->blur_mgr, BLUR_MANAGER_DESTROY, NULL, 1U,
                                            USH_WL_MARSHAL_FLAG_DESTROY);
        layer->blur_mgr = NULL;
    }
}

void ush_layer_internal_drop_blur(ush_layer_surface *surface) {
    if (surface->blur_effect != NULL) {
        (void)surface->layer->wl.proxy_marshal_flags(surface->blur_effect, BLUR_EFFECT_DESTROY, NULL, 1U,
                                                     USH_WL_MARSHAL_FLAG_DESTROY);
        surface->blur_effect = NULL;
        surface->blur_staged = true;
    }
    surface->blur_count = 0U;
}

bool ush_layer_has_blur(const ush_layer *layer) {
    return layer != NULL && layer->blur_mgr != NULL && layer->compositor != NULL &&
           (layer->blur_capabilities & (uint32_t)BLUR_CAPABILITY) != 0U;
}

bool ush_layer_surface_is_blurred(const ush_layer_surface *surface) {
    return surface != NULL && surface->blur_count > 0U;
}

static void add_rect(ush_layer *layer, void *region, int32_t x, int32_t y, int32_t w, int32_t h) {
    if (w > 0 && h > 0) {
        (void)layer->wl.proxy_marshal_flags(region, USH_WL_REGION_ADD, NULL, 1U, 0U, x, y, w, h);
    }
}

/* How far row ROW of a corner of radius R starts from the side: pixels whose centre lies inside the curve. */
static int32_t corner_inset(int32_t r, int32_t row) {
    double rise = (double)r - (double)row - 0.5;
    double edge = (double)r - sqrt((double)r * (double)r - rise * rise);
    return (int32_t)floor(edge + 0.5);
}

/* A region holds only rectangles, so round corners become strips of equal rows. */
static void add_shape(ush_layer *layer, void *region, const ush_layer_blur_shape *shape) {
    const ush_layer_rect b = shape->rect;
    int32_t most = (b.width < b.height ? b.width : b.height) / 2;
    int32_t r = shape->radius < most ? shape->radius : most;
    if (r <= 0) {
        add_rect(layer, region, b.x, b.y, b.width, b.height);
        return;
    }
    add_rect(layer, region, b.x, b.y + r, b.width, b.height - 2 * r);
    for (int32_t row = 0; row < r;) {
        int32_t inset = corner_inset(r, row);
        int32_t rows = 1;
        while (row + rows < r && corner_inset(r, row + rows) == inset) {
            rows++;
        }
        add_rect(layer, region, b.x + inset, b.y + row, b.width - 2 * inset, rows);
        add_rect(layer, region, b.x + inset, b.y + b.height - row - rows, b.width - 2 * inset, rows);
        row += rows;
    }
}

static bool same_shapes(const ush_layer_surface *surface, const ush_layer_blur_shape *shapes, uint32_t count) {
    return surface->blur_count == count && memcmp(surface->blur_shapes, shapes, count * sizeof *shapes) == 0;
}

ush_status ush_layer_surface_set_blur(ush_layer_surface *surface, const ush_layer_blur_shape *shapes, uint32_t count) {
    if (surface == NULL || surface->wl_surface == NULL || (count > 0U && shapes == NULL)) {
        return USH_ERR_INVALID_ARG;
    }
    if (count > (uint32_t)USH_LAYER_MAX_BLUR_SHAPES) {
        return USH_ERR_CAPACITY;
    }
    if (count == 0U) {
        ush_layer_internal_drop_blur(surface);
        return USH_OK;
    }
    ush_layer *layer = surface->layer;
    if (!ush_layer_has_blur(layer)) {
        return USH_ERR_UNAVAILABLE;
    }
    if (surface->blur_effect != NULL && same_shapes(surface, shapes, count)) {
        return USH_OK;
    }
    const ush_wl_api *wl = &layer->wl;
    if (surface->blur_effect == NULL) {
        surface->blur_effect = wl->proxy_marshal_flags(layer->blur_mgr, BLUR_MANAGER_GET_EFFECT,
                                                       &layer->blur.effect_iface, 1U, 0U, NULL, surface->wl_surface);
    }
    void *region =
        wl->proxy_marshal_flags(layer->compositor, USH_WL_COMPOSITOR_CREATE_REGION, wl->region_iface, 1U, 0U, NULL);
    if (surface->blur_effect == NULL || region == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    for (uint32_t i = 0U; i < count; i++) {
        add_shape(layer, region, &shapes[i]);
    }
    (void)wl->proxy_marshal_flags(surface->blur_effect, BLUR_EFFECT_SET_REGION, NULL, 1U, 0U, region);
    (void)wl->proxy_marshal_flags(region, USH_WL_REGION_DESTROY, NULL, 1U, USH_WL_MARSHAL_FLAG_DESTROY);
    memcpy(surface->blur_shapes, shapes, count * sizeof *shapes);
    surface->blur_count = count;
    surface->blur_staged = true;
    return USH_OK;
}
