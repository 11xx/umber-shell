#include <umber-shell/controls.h>

#include <math.h>
#include <stdlib.h>

struct ush_overlay_stack {
    ush_overlay_layer *layers;
    size_t count;
    size_t capacity;
};

static bool valid_bounds(ush_rect r) {
    return isfinite(r.x) && isfinite(r.y) && isfinite(r.width) && isfinite(r.height) && r.width >= 0.0f &&
           r.height >= 0.0f && isfinite(r.x + r.width) && isfinite(r.y + r.height);
}

static size_t find_layer(const ush_overlay_stack *st, uint64_t id) {
    for (size_t i = st->count; i > 0U; i--) {
        if (st->layers[i - 1U].id == id) {
            return i - 1U;
        }
    }
    return SIZE_MAX;
}

ush_status ush_overlay_stack_open(ush_overlay_stack **out) {
    if (out == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    ush_overlay_stack *st = calloc(1U, sizeof *st);
    if (st == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    *out = st;
    return USH_OK;
}

void ush_overlay_stack_close(ush_overlay_stack *st) {
    if (st != NULL) {
        free(st->layers);
        free(st);
    }
}

ush_status ush_overlay_stack_push(ush_overlay_stack *st, const ush_overlay_layer *layer) {
    if (st == NULL || layer == NULL || layer->id == 0U || layer->kind < USH_OVERLAY_MODAL ||
        layer->kind > USH_OVERLAY_TOOLTIP || !valid_bounds(layer->bounds) || find_layer(st, layer->id) != SIZE_MAX) {
        return USH_ERR_INVALID_ARG;
    }
    if (st->count == st->capacity) {
        if (st->capacity > SIZE_MAX / 2U / sizeof *st->layers) {
            return USH_ERR_OVERFLOW;
        }
        size_t capacity = st->capacity == 0U ? 4U : st->capacity * 2U;
        ush_overlay_layer *layers = realloc(st->layers, capacity * sizeof *layers);
        if (layers == NULL) {
            return USH_ERR_NO_MEMORY;
        }
        st->layers = layers;
        st->capacity = capacity;
    }
    st->layers[st->count++] = *layer;
    return USH_OK;
}

bool ush_overlay_stack_pop(ush_overlay_stack *st, ush_overlay_dismissal *out_dismissal) {
    if (st == NULL || st->count == 0U) {
        return false;
    }
    const ush_overlay_layer *layer = &st->layers[--st->count];
    if (out_dismissal != NULL) {
        *out_dismissal = (ush_overlay_dismissal){.id = layer->id, .opener_id = layer->opener_id};
    }
    return true;
}

size_t ush_overlay_stack_count(const ush_overlay_stack *st) {
    return st != NULL ? st->count : 0U;
}

bool ush_overlay_stack_get(const ush_overlay_stack *st, size_t index, ush_overlay_layer *out_layer) {
    if (st == NULL || out_layer == NULL || index >= st->count) {
        return false;
    }
    *out_layer = st->layers[index];
    return true;
}

bool ush_overlay_stack_set_bounds(ush_overlay_stack *st, uint64_t id, ush_rect bounds) {
    if (st == NULL) {
        return false;
    }
    size_t index = find_layer(st, id);
    if (index == SIZE_MAX || !valid_bounds(bounds)) {
        return false;
    }
    st->layers[index].bounds = bounds;
    return true;
}

ush_overlay_click_result ush_overlay_stack_click(ush_overlay_stack *st, float x, float y) {
    if (st == NULL || !isfinite(x) || !isfinite(y)) {
        return (ush_overlay_click_result){0};
    }
    for (size_t i = st->count; i > 0U; i--) {
        const ush_overlay_layer *layer = &st->layers[i - 1U];
        if (layer->kind == USH_OVERLAY_TOOLTIP && !layer->blocks_input && !layer->dismiss_on_outside_click) {
            continue;
        }
        if (ush_rect_contains(layer->bounds, x, y)) {
            return (ush_overlay_click_result){.action = USH_OVERLAY_CLICK_HIT, .id = layer->id};
        }
        if (layer->dismiss_on_outside_click) {
            st->count = i - 1U;
            return (ush_overlay_click_result){
                .action = USH_OVERLAY_CLICK_DISMISS,
                .id = layer->id,
                .opener_id = layer->opener_id,
            };
        }
        if (layer->blocks_input) {
            return (ush_overlay_click_result){.action = USH_OVERLAY_CLICK_BLOCK, .id = layer->id};
        }
    }
    return (ush_overlay_click_result){0};
}

bool ush_overlay_stack_suppresses_background_hover(const ush_overlay_stack *st) {
    if (st == NULL) {
        return false;
    }
    for (size_t i = 0U; i < st->count; i++) {
        if (st->layers[i].suppress_background_hover) {
            return true;
        }
    }
    return false;
}

uint64_t ush_overlay_stack_focus_trap(const ush_overlay_stack *st) {
    if (st == NULL) {
        return 0U;
    }
    for (size_t i = st->count; i > 0U; i--) {
        const ush_overlay_layer *layer = &st->layers[i - 1U];
        if (layer->trap_focus) {
            return layer->id;
        }
        if (layer->blocks_input) {
            break;
        }
    }
    return 0U;
}

ush_overlay_escape_action ush_overlay_stack_handle_escape(ush_overlay_stack *st, bool ime_composing,
                                                          ush_overlay_dismissal *out_dismissal) {
    if (ime_composing) {
        return USH_OVERLAY_ESC_CANCEL_IME;
    }
    return ush_overlay_stack_pop(st, out_dismissal) ? USH_OVERLAY_ESC_DISMISS : USH_OVERLAY_ESC_PASS;
}

static float clamp_f(float value, float low, float high) {
    return fminf(fmaxf(value, low), high);
}

ush_status ush_overlay_place(ush_rect anchor, ush_overlay_size size, ush_rect viewport, ush_overlay_side preferred_side,
                             bool allow_flip, ush_rect *out_rect, ush_overlay_side *out_placed_side,
                             bool *out_flipped) {
    if (!valid_bounds(anchor) || !valid_bounds(viewport) || viewport.width <= 0.0f || viewport.height <= 0.0f ||
        !isfinite(size.width) || !isfinite(size.height) || size.width < 0.0f || size.height < 0.0f ||
        preferred_side < USH_OVERLAY_BELOW || preferred_side > USH_OVERLAY_LEFT || out_rect == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    bool horizontal = preferred_side == USH_OVERLAY_LEFT || preferred_side == USH_OVERLAY_RIGHT;
    bool before = preferred_side == USH_OVERLAY_ABOVE || preferred_side == USH_OVERLAY_LEFT;
    float vp_start = horizontal ? viewport.x : viewport.y;
    float vp_end = vp_start + (horizontal ? viewport.width : viewport.height);
    float a_start = horizontal ? anchor.x : anchor.y;
    float a_end = a_start + (horizontal ? anchor.width : anchor.height);
    a_start = clamp_f(a_start, vp_start, vp_end);
    a_end = clamp_f(a_end, vp_start, vp_end);

    float before_room = a_start - vp_start;
    float after_room = vp_end - a_end;
    float room = before ? before_room : after_room;
    float other_room = before ? after_room : before_room;
    float extent = horizontal ? size.width : size.height;
    bool flipped = allow_flip && extent > room && other_room > room;
    if (flipped) {
        before = !before;
        room = other_room;
    }
    extent = fminf(extent, room);
    float origin = before ? a_start - extent : a_end;
    if (horizontal) {
        float height = fminf(size.height, viewport.height);
        float y = clamp_f(anchor.y, viewport.y, viewport.y + viewport.height - height);
        *out_rect = ush_rect_make(origin, y, extent, height);
        if (out_placed_side != NULL) {
            *out_placed_side = before ? USH_OVERLAY_LEFT : USH_OVERLAY_RIGHT;
        }
    } else {
        float width = fminf(size.width, viewport.width);
        float x = clamp_f(anchor.x, viewport.x, viewport.x + viewport.width - width);
        *out_rect = ush_rect_make(x, origin, width, extent);
        if (out_placed_side != NULL) {
            *out_placed_side = before ? USH_OVERLAY_ABOVE : USH_OVERLAY_BELOW;
        }
    }
    if (out_flipped != NULL) {
        *out_flipped = flipped;
    }
    return USH_OK;
}

static size_t cycle_index(size_t index, size_t count, bool backwards) {
    if (backwards) {
        return index == 0U ? count - 1U : index - 1U;
    }
    return index + 1U == count ? 0U : index + 1U;
}

bool ush_menu_nav_key(ush_key_event event, const bool *disabled, size_t count, size_t *io_highlight,
                      bool *out_activate) {
    if (io_highlight == NULL || (event.mods & (USH_MOD_CTRL | USH_MOD_ALT | USH_MOD_SUPER)) != 0U) {
        return false;
    }
    bool activate = false;
    switch (event.key) {
    case USH_KEY_ENTER:
    case USH_KEY_SPACE:
        activate = *io_highlight < count && (disabled == NULL || !disabled[*io_highlight]);
        break;
    case USH_KEY_UP:
    case USH_KEY_DOWN:
    case USH_KEY_HOME:
    case USH_KEY_END: {
        bool backwards = event.key == USH_KEY_UP || event.key == USH_KEY_END;
        bool from_edge = event.key == USH_KEY_HOME || event.key == USH_KEY_END || *io_highlight >= count;
        size_t index =
            from_edge ? (backwards && count > 0U ? count - 1U : 0U) : cycle_index(*io_highlight, count, backwards);
        *io_highlight = SIZE_MAX;
        for (size_t scanned = 0U; scanned < count; scanned++) {
            if (disabled == NULL || !disabled[index]) {
                *io_highlight = index;
                break;
            }
            index = cycle_index(index, count, backwards);
        }
        break;
    }
    default:
        return false;
    }
    if (out_activate != NULL) {
        *out_activate = activate;
    }
    return true;
}

bool ush_focus_trap_step(ush_key_event event, const uint64_t *ids, size_t count, uint64_t current_id,
                         uint64_t *out_id) {
    if (ids == NULL || out_id == NULL || event.key != USH_KEY_TAB || (event.mods & ~USH_MOD_SHIFT) != 0U ||
        count == 0U) {
        return false;
    }
    bool backwards = (event.mods & USH_MOD_SHIFT) != 0U;
    for (size_t i = 0U; i < count; i++) {
        if (ids[i] == current_id) {
            *out_id = ids[cycle_index(i, count, backwards)];
            return true;
        }
    }
    *out_id = ids[backwards ? count - 1U : 0U];
    return true;
}
