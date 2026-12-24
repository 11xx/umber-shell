/* Client side of umber_glass_v1: packs materials and shapes, and keeps up with a manager that comes and goes. */
#include "ush_glass_internal.h"

#include <math.h>
#include <string.h>

enum {
    REGISTRY_BIND = 0,
    MANAGER_DESTROY = 0,
    MANAGER_GET_GLASS = 1,
    GLASS_DESTROY = 0,
    GLASS_CLEAR = 1,
    GLASS_SET_MATERIAL = 2,
    GLASS_ADD_SHAPE = 3,
    CAPABILITY_GLASS = 1,
    FLAG_DESTROY = 1,
};

/* wl_array, whose layout is part of libwayland's stable interface. */
typedef struct float_array {
    size_t size;
    size_t alloc;
    void *data;
} float_array;

ush_glass_material ush_glass_material_default(void) {
    ush_glass_material m = {.optics = umber_default_material(), .clear_tint = 1.0f};
    m.optics.transmission = 1.0f;
    m.optics.studio_gain = 0.0f;
    m.optics.light_anchor = UMBER_ANCHOR_ELEMENT;
    return m;
}

static void on_capabilities(void *data, void *manager, uint32_t flags) {
    (void)manager;
    ush_glass_client *c = data;
    c->capabilities = flags;
}

void ush_glass_client_init(ush_glass_client *c, const void *marshal, const void *add_listener,
                           const void *wl_surface_iface) {
    memcpy(&c->marshal, marshal, sizeof c->marshal);
    memcpy(&c->add_listener, add_listener, sizeof c->add_listener);
    c->types[0] = &c->surface_iface;
    c->types[1] = wl_surface_iface;
    const ush_glass_iface **plain = c->types + 2; /* ten arguments that are not objects */
    c->manager_requests[0] = (ush_glass_msg){.name = "destroy", .signature = "", .types = plain};
    c->manager_requests[1] = (ush_glass_msg){.name = "get_glass", .signature = "no", .types = c->types};
    c->manager_events[0] = (ush_glass_msg){.name = "capabilities", .signature = "u", .types = plain};
    c->manager_iface = (ush_glass_iface){
        .name = "umber_glass_manager_v1",
        .version = 1,
        .method_count = 2,
        .methods = c->manager_requests,
        .event_count = 1,
        .events = c->manager_events,
    };
    c->surface_requests[0] = (ush_glass_msg){.name = "destroy", .signature = "", .types = plain};
    c->surface_requests[1] = (ush_glass_msg){.name = "clear", .signature = "", .types = plain};
    c->surface_requests[2] = (ush_glass_msg){.name = "set_material", .signature = "ua", .types = plain};
    c->surface_requests[3] = (ush_glass_msg){.name = "add_shape", .signature = "uffffffff", .types = plain};
    c->surface_iface = (ush_glass_iface){
        .name = "umber_glass_surface_v1",
        .version = 1,
        .method_count = 4,
        .methods = c->surface_requests,
    };
    c->manager_cb.capabilities = on_capabilities;
}

bool ush_glass_client_bind(ush_glass_client *c, void *registry, uint32_t name, const char *interface) {
    if (strcmp(interface, c->manager_iface.name) != 0) {
        return false;
    }
    if (c->manager != NULL) {
        return true;
    }
    c->manager = c->marshal(registry, REGISTRY_BIND, &c->manager_iface, 1U, 0U, name, c->manager_iface.name, 1U, NULL);
    if (c->manager != NULL) {
        void (**impl)(void) = NULL;
        void *cb = &c->manager_cb;
        memcpy(&impl, &cb, sizeof impl);
        (void)c->add_listener(c->manager, impl, c);
        c->manager_name = name;
        c->binding++;
    }
    return true;
}

void ush_glass_client_withdraw(ush_glass_client *c, uint32_t name) {
    if (c->manager != NULL && c->manager_name == name) {
        ush_glass_client_close(c);
    }
}

void ush_glass_client_close(ush_glass_client *c) {
    if (c->manager != NULL) {
        (void)c->marshal(c->manager, MANAGER_DESTROY, NULL, 1U, FLAG_DESTROY);
        c->manager = NULL;
    }
    c->capabilities = 0U;
}

bool ush_glass_client_ready(const ush_glass_client *c) {
    return c->manager != NULL && (c->capabilities & (uint32_t)CAPABILITY_GLASS) != 0U;
}

static void pack_material(const ush_glass_material *g, float v[USH_GLASS_VALUES]) {
    const umber_material *m = &g->optics;
    bool exact = m->frost_space == UMBER_FROST_EXACT || (m->flags & UMBER_MATERIAL_FLAG_EXACT) != 0U;
    bool mitred = (m->flags & UMBER_MATERIAL_FLAG_MITRED_CORNERS) != 0U;
    /* The order is the protocol's. */
    /* clang-format off */
    const float values[USH_GLASS_VALUES] = {
        m->transmission, m->frost, m->refraction, m->ior, m->rim_band, m->rim_curve, m->edge_gain, m->rim_scatter,
        m->rim_softness, m->vivid, m->bulge, m->elevation, m->studio_gain, m->roughness, m->metallic,
        exact ? 1.0f : 0.0f, mitred ? 1.0f : 0.0f,
        m->base_colour[0], m->base_colour[1], m->base_colour[2], m->base_colour[3],
        m->tint[0], m->tint[1], m->tint[2], m->tint[3],
        m->absorption[0], m->absorption[1], m->absorption[2],
        m->rim_light_colour[0], m->rim_light_colour[1], m->rim_light_colour[2], m->rim_light_colour[3],
        m->rim_light_colour2[0], m->rim_light_colour2[1], m->rim_light_colour2[2], m->rim_light_colour2[3],
        m->rim_light_width, m->rim_light_angle, m->rim_light_tail, g->clear_rim, g->clear_tint,
    };
    /* clang-format on */
    memcpy(v, values, sizeof values);
}

static bool usable(const ush_glass_shape *s, uint32_t material_count) {
    return isfinite(s->x) && isfinite(s->y) && isfinite(s->width) && isfinite(s->height) && isfinite(s->radii[0]) &&
           isfinite(s->radii[1]) && isfinite(s->radii[2]) && isfinite(s->radii[3]) && s->width > 0.0f &&
           s->height > 0.0f && s->material < material_count;
}

ush_status ush_glass_pack(const ush_glass *glass, ush_glass_state *out) {
    *out = (ush_glass_state){0};
    if (glass == NULL || glass->shape_count == 0U) {
        return USH_OK;
    }
    if (glass->shape_count > (uint32_t)USH_GLASS_MAX_SHAPES ||
        glass->material_count > (uint32_t)USH_GLASS_MAX_MATERIALS) {
        return USH_ERR_CAPACITY;
    }
    if (glass->shapes == NULL || glass->materials == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    for (uint32_t i = 0U; i < glass->shape_count; i++) {
        if (!usable(&glass->shapes[i], glass->material_count)) {
            return USH_ERR_INVALID_ARG;
        }
        out->shapes[i] = glass->shapes[i];
    }
    for (uint32_t i = 0U; i < glass->material_count; i++) {
        pack_material(&glass->materials[i], out->values[i]);
    }
    out->material_count = glass->material_count;
    out->shape_count = glass->shape_count;
    return USH_OK;
}

static int32_t fixed(float v) {
    double scaled = round((double)v * 256.0);
    return (int32_t)(scaled < -2147483647.0 ? -2147483647.0 : (scaled > 2147483647.0 ? 2147483647.0 : scaled));
}

static void send_state(ush_glass_client *c, void *object, const ush_glass_state *state) {
    (void)c->marshal(object, GLASS_CLEAR, NULL, 1U, 0U);
    for (uint32_t i = 0U; i < state->material_count; i++) {
        float values[USH_GLASS_VALUES];
        memcpy(values, state->values[i], sizeof values);
        float_array array = {.size = sizeof values, .data = values};
        (void)c->marshal(object, GLASS_SET_MATERIAL, NULL, 1U, 0U, i, &array);
    }
    for (uint32_t i = 0U; i < state->shape_count; i++) {
        const ush_glass_shape *s = &state->shapes[i];
        (void)c->marshal(object, GLASS_ADD_SHAPE, NULL, 1U, 0U, s->material, fixed(s->x), fixed(s->y), fixed(s->width),
                         fixed(s->height), fixed(s->radii[0]), fixed(s->radii[1]), fixed(s->radii[2]),
                         fixed(s->radii[3]));
    }
}

void ush_glass_slot_send(ush_glass_client *c, ush_glass_slot *slot, void *wl_surface, const ush_glass_state *state) {
    static const ush_glass_state none = {0};
    if (slot->object != NULL && slot->binding != c->binding) {
        ush_glass_slot_drop(c, slot);
    }
    const ush_glass_state *want = ush_glass_client_ready(c) ? state : &none;
    if (memcmp(&slot->sent, want, sizeof *want) == 0) {
        return;
    }
    if (slot->object == NULL && c->manager != NULL) {
        slot->object = c->marshal(c->manager, MANAGER_GET_GLASS, &c->surface_iface, 1U, 0U, NULL, wl_surface);
        slot->binding = c->binding;
    }
    if (slot->object != NULL) {
        send_state(c, slot->object, want);
        slot->sent = *want;
        slot->staged = true;
    }
}

bool ush_glass_slot_shown(const ush_glass_client *c, const ush_glass_slot *slot) {
    return ush_glass_client_ready(c) && slot->object != NULL && slot->binding == c->binding &&
           slot->sent.shape_count > 0U;
}

void ush_glass_slot_drop(ush_glass_client *c, ush_glass_slot *slot) {
    if (slot->object != NULL) {
        (void)c->marshal(slot->object, GLASS_DESTROY, NULL, 1U, FLAG_DESTROY);
    }
    *slot = (ush_glass_slot){0};
}
