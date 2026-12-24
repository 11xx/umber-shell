/* Compositor glass beneath layer and child surfaces. */
#include "ush_layer_internal.h"

bool ush_layer_has_glass(const ush_layer *layer) {
    return layer != NULL && ush_glass_client_ready(&layer->glass);
}

ush_status ush_layer_surface_set_glass(ush_layer_surface *surface, const ush_glass *glass) {
    if (surface == NULL || surface->wl_surface == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    ush_glass_state state;
    ush_status st = ush_glass_pack(glass, &state);
    if (st != USH_OK) {
        return st;
    }
    ush_glass_slot_send(&surface->layer->glass, &surface->glass, surface->wl_surface, &state);
    return state.shape_count > 0U && !ush_layer_has_glass(surface->layer) ? USH_ERR_UNAVAILABLE : USH_OK;
}

bool ush_layer_surface_is_glass(const ush_layer_surface *surface) {
    return surface != NULL && ush_glass_slot_shown(&surface->layer->glass, &surface->glass);
}
