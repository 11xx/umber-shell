#define _GNU_SOURCE

#include "ush_host_internal.h"

#include <umber-shell/host.h>

#include <dlfcn.h>
#include <stdlib.h>
#include <string.h>

enum {
    WL_MARSHAL_FLAG_DESTROY = 1,
    WL_DISPLAY_GET_REGISTRY = 1,
    WL_REGISTRY_BIND = 0,
    WL_COMPOSITOR_CREATE_REGION = 1,
    WL_SURFACE_SET_OPAQUE_REGION = 4,
    WL_REGION_DESTROY = 0,
    WL_REGION_ADD = 1,
    BG_MANAGER_DESTROY = 0,
    BG_MANAGER_GET_EFFECT = 1,
    BG_SURFACE_DESTROY = 0,
    BG_SURFACE_SET_BLUR_REGION = 1,
    BG_CAPABILITY_BLUR = 1,
};

typedef struct wl_iface wl_iface;

typedef struct wl_msg {
    const char *name;
    const char *signature;
    const wl_iface **types;
} wl_msg;

struct wl_iface {
    const char *name;
    int version;
    int method_count;
    const wl_msg *methods;
    int event_count;
    const wl_msg *events;
};

typedef struct wl_registry_callbacks {
    void (*global)(void *data, void *registry, uint32_t name, const char *interface, uint32_t version);
    void (*global_remove)(void *data, void *registry, uint32_t name);
} wl_registry_callbacks;

typedef struct bg_manager_callbacks {
    void (*capabilities)(void *data, void *manager, uint32_t flags);
} bg_manager_callbacks;

typedef struct wl_api {
    void *lib;
    void *(*display_create_queue)(void *display);
    void (*event_queue_destroy)(void *queue);
    void *(*proxy_create_wrapper)(void *proxy);
    void (*proxy_wrapper_destroy)(void *wrapper);
    void (*proxy_set_queue)(void *proxy, void *queue);
    int (*proxy_add_listener)(void *proxy, void (**impl)(void), void *data);
    uint32_t (*proxy_get_version)(void *proxy);
    void *(*proxy_marshal_flags)(void *proxy, uint32_t opcode, const wl_iface *iface, uint32_t version, uint32_t flags,
                                 ...);
    void (*proxy_destroy)(void *proxy);
    int (*display_roundtrip_queue)(void *display, void *queue);
    int (*display_dispatch_queue_pending)(void *display, void *queue);
    const wl_iface *registry_iface;
    const wl_iface *compositor_iface;
    const wl_iface *region_iface;
    const wl_iface *surface_iface;
} wl_api;

struct ush_see_through {
    ush_see_through_state state;
    bool transparent;
    bool given;
    int width;
    int height;
    uint32_t count;
    ush_blur_rect regions[USH_BLUR_MAX_REGIONS];

    wl_api wl;
    const wl_iface *proto_types[4];
    wl_msg mgr_reqs[2];
    wl_msg mgr_evts[1];
    wl_iface mgr_iface;
    wl_msg surf_reqs[2];
    wl_iface surf_iface;
    wl_registry_callbacks reg_cb;
    bg_manager_callbacks mgr_cb;
    ush_glass_client glass_client;
    ush_glass_slot glass;

    void *display;
    void *queue;
    void *wrapper;
    void *registry;
    void *compositor;
    void *manager;
    void *effect;
    void *surface;
    uint32_t capabilities;
};

static bool load_sym(void *lib, const char *name, void *out_fn) {
    void *sym = dlsym(lib, name);
    if (sym == NULL) {
        return false;
    }
    memcpy(out_fn, &sym, sizeof sym);
    return true;
}

static bool load_wayland_api(wl_api *wl) {
    wl->lib = dlopen("libwayland-client.so.0", RTLD_LAZY | RTLD_LOCAL);
    if (wl->lib == NULL) {
        return false;
    }
    bool ok = load_sym(wl->lib, "wl_display_create_queue", &wl->display_create_queue) &&
              load_sym(wl->lib, "wl_event_queue_destroy", &wl->event_queue_destroy) &&
              load_sym(wl->lib, "wl_proxy_create_wrapper", &wl->proxy_create_wrapper) &&
              load_sym(wl->lib, "wl_proxy_wrapper_destroy", &wl->proxy_wrapper_destroy) &&
              load_sym(wl->lib, "wl_proxy_set_queue", &wl->proxy_set_queue) &&
              load_sym(wl->lib, "wl_proxy_add_listener", &wl->proxy_add_listener) &&
              load_sym(wl->lib, "wl_proxy_get_version", &wl->proxy_get_version) &&
              load_sym(wl->lib, "wl_proxy_marshal_flags", &wl->proxy_marshal_flags) &&
              load_sym(wl->lib, "wl_proxy_destroy", &wl->proxy_destroy) &&
              load_sym(wl->lib, "wl_display_roundtrip_queue", &wl->display_roundtrip_queue) &&
              load_sym(wl->lib, "wl_display_dispatch_queue_pending", &wl->display_dispatch_queue_pending) &&
              load_sym(wl->lib, "wl_registry_interface", &wl->registry_iface) &&
              load_sym(wl->lib, "wl_compositor_interface", &wl->compositor_iface) &&
              load_sym(wl->lib, "wl_region_interface", &wl->region_iface) &&
              load_sym(wl->lib, "wl_surface_interface", &wl->surface_iface);
    if (!ok) {
        dlclose(wl->lib);
        *wl = (wl_api){0};
    }
    return ok;
}

static void on_manager_capabilities(void *data, void *manager, uint32_t flags) {
    (void)manager;
    ush_see_through *st = data;
    st->capabilities = flags;
}

static void on_registry_global(void *data, void *registry, uint32_t name, const char *interface, uint32_t version) {
    ush_see_through *st = data;
    if (ush_glass_client_bind(&st->glass_client, registry, name, interface)) {
        return;
    }
    if (strcmp(interface, st->wl.compositor_iface->name) == 0 && st->compositor == NULL) {
        uint32_t bind_ver = version < 4U ? version : 4U;
        st->compositor = st->wl.proxy_marshal_flags(registry, WL_REGISTRY_BIND, st->wl.compositor_iface, bind_ver, 0U,
                                                    name, st->wl.compositor_iface->name, bind_ver, NULL);
    } else if (strcmp(interface, st->mgr_iface.name) == 0 && st->manager == NULL) {
        st->manager = st->wl.proxy_marshal_flags(registry, WL_REGISTRY_BIND, &st->mgr_iface, 1U, 0U, name,
                                                 st->mgr_iface.name, 1U, NULL);
        if (st->manager != NULL) {
            void (**impl)(void) = NULL;
            void *cb_ptr = &st->mgr_cb;
            memcpy(&impl, &cb_ptr, sizeof impl);
            (void)st->wl.proxy_add_listener(st->manager, impl, st);
        }
    }
}

static void on_registry_global_remove(void *data, void *registry, uint32_t name) {
    (void)registry;
    ush_see_through *st = data;
    ush_glass_client_withdraw(&st->glass_client, name);
}

static void init_protocol_tables(ush_see_through *st) {
    st->proto_types[0] = NULL;
    st->proto_types[1] = &st->surf_iface;
    st->proto_types[2] = st->wl.surface_iface;
    st->proto_types[3] = st->wl.region_iface;

    st->mgr_reqs[0] = (wl_msg){.name = "destroy", .signature = "", .types = st->proto_types + 0};
    st->mgr_reqs[1] = (wl_msg){.name = "get_background_effect", .signature = "no", .types = st->proto_types + 1};
    st->mgr_evts[0] = (wl_msg){.name = "capabilities", .signature = "u", .types = st->proto_types + 0};
    st->mgr_iface = (wl_iface){
        .name = "ext_background_effect_manager_v1",
        .version = 1,
        .method_count = 2,
        .methods = st->mgr_reqs,
        .event_count = 1,
        .events = st->mgr_evts,
    };

    st->surf_reqs[0] = (wl_msg){.name = "destroy", .signature = "", .types = st->proto_types + 0};
    st->surf_reqs[1] = (wl_msg){.name = "set_blur_region", .signature = "?o", .types = st->proto_types + 3};
    st->surf_iface = (wl_iface){
        .name = "ext_background_effect_surface_v1",
        .version = 1,
        .method_count = 2,
        .methods = st->surf_reqs,
        .event_count = 0,
        .events = NULL,
    };

    st->reg_cb.global = on_registry_global;
    st->reg_cb.global_remove = on_registry_global_remove;
    st->mgr_cb.capabilities = on_manager_capabilities;
    ush_glass_client_init(&st->glass_client, &st->wl.proxy_marshal_flags, &st->wl.proxy_add_listener,
                          st->wl.surface_iface);
}

static void release_wayland_objects(ush_see_through *st) {
    if (st->wl.lib == NULL) {
        return;
    }
    ush_glass_slot_drop(&st->glass_client, &st->glass);
    ush_glass_client_close(&st->glass_client);
    if (st->effect != NULL) {
        (void)st->wl.proxy_marshal_flags(st->effect, BG_SURFACE_DESTROY, NULL, st->wl.proxy_get_version(st->effect),
                                         WL_MARSHAL_FLAG_DESTROY);
        st->effect = NULL;
    }
    if (st->manager != NULL) {
        (void)st->wl.proxy_marshal_flags(st->manager, BG_MANAGER_DESTROY, NULL, st->wl.proxy_get_version(st->manager),
                                         WL_MARSHAL_FLAG_DESTROY);
        st->manager = NULL;
    }
    if (st->compositor != NULL) {
        st->wl.proxy_destroy(st->compositor);
        st->compositor = NULL;
    }
    if (st->registry != NULL) {
        st->wl.proxy_destroy(st->registry);
        st->registry = NULL;
    }
    if (st->wrapper != NULL) {
        st->wl.proxy_wrapper_destroy(st->wrapper);
        st->wrapper = NULL;
    }
    if (st->queue != NULL) {
        st->wl.event_queue_destroy(st->queue);
        st->queue = NULL;
    }
    st->surface = NULL;
    dlclose(st->wl.lib);
    st->wl = (wl_api){0};
}

static bool same_regions(const ush_see_through *st, const ush_blur_rect *regions, uint32_t count, int width,
                         int height) {
    if (!st->given || st->width != width || st->height != height || st->count != count) {
        return false;
    }
    for (uint32_t i = 0U; i < count; i++) {
        if (st->regions[i].x != regions[i].x || st->regions[i].y != regions[i].y ||
            st->regions[i].width != regions[i].width || st->regions[i].height != regions[i].height) {
            return false;
        }
    }
    return true;
}

ush_status ush_see_through_open(bool enabled, ush_see_through **out) {
    if (out == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    ush_see_through *st = calloc(1U, sizeof *st);
    if (st == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    if (!enabled) {
        st->state = USH_SEE_THROUGH_OFF;
        *out = st;
        return USH_OK;
    }

    const char *driver = SDL_GetCurrentVideoDriver();
    st->display =
        SDL_GetPointerProperty(SDL_GetGlobalProperties(), SDL_PROP_GLOBAL_VIDEO_WAYLAND_WL_DISPLAY_POINTER, NULL);
    if (driver == NULL || strcmp(driver, "wayland") != 0 || st->display == NULL) {
        st->state = USH_SEE_THROUGH_NOT_WAYLAND;
        *out = st;
        return USH_OK;
    }
    if (!load_wayland_api(&st->wl)) {
        st->state = USH_SEE_THROUGH_NO_PROTOCOL;
        *out = st;
        return USH_OK;
    }
    init_protocol_tables(st);

    st->queue = st->wl.display_create_queue(st->display);
    st->wrapper = st->queue != NULL ? st->wl.proxy_create_wrapper(st->display) : NULL;
    if (st->wrapper == NULL) {
        release_wayland_objects(st);
        st->state = USH_SEE_THROUGH_NO_PROTOCOL;
        *out = st;
        return USH_OK;
    }
    st->wl.proxy_set_queue(st->wrapper, st->queue);
    st->registry = st->wl.proxy_marshal_flags(st->wrapper, WL_DISPLAY_GET_REGISTRY, st->wl.registry_iface,
                                              st->wl.proxy_get_version(st->wrapper), 0U, NULL);
    if (st->registry == NULL) {
        release_wayland_objects(st);
        st->state = USH_SEE_THROUGH_NO_PROTOCOL;
        *out = st;
        return USH_OK;
    }

    void (**impl)(void) = NULL;
    void *cb_ptr = &st->reg_cb;
    memcpy(&impl, &cb_ptr, sizeof impl);
    (void)st->wl.proxy_add_listener(st->registry, impl, st);

    if (st->wl.display_roundtrip_queue(st->display, st->queue) < 0 ||
        (st->manager != NULL && st->wl.display_roundtrip_queue(st->display, st->queue) < 0) || st->manager == NULL ||
        st->compositor == NULL) {
        release_wayland_objects(st);
        st->state = USH_SEE_THROUGH_NO_PROTOCOL;
        *out = st;
        return USH_OK;
    }
    if ((st->capabilities & (uint32_t)BG_CAPABILITY_BLUR) == 0U) {
        release_wayland_objects(st);
        st->state = USH_SEE_THROUGH_NO_BLUR;
        *out = st;
        return USH_OK;
    }
    st->state = USH_SEE_THROUGH_ON;
    *out = st;
    return USH_OK;
}

void ush_see_through_close(ush_see_through *st) {
    if (st == NULL) {
        return;
    }
    release_wayland_objects(st);
    free(st);
}

ush_see_through_state ush_see_through_state_get(const ush_see_through *st) {
    return st != NULL ? st->state : USH_SEE_THROUGH_OFF;
}

bool ush_see_through_is_transparent(const ush_see_through *st) {
    return st != NULL && st->transparent;
}

bool ush_see_through_is_opaque(const ush_see_through *st) {
    return st != NULL && st->transparent && st->given && st->count == 0U;
}

bool ush_see_through_attach(ush_see_through *st, SDL_Window *window) {
    if (st == NULL || window == NULL || st->state != USH_SEE_THROUGH_ON || st->manager == NULL) {
        return false;
    }
    st->surface =
        SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER, NULL);
    if (st->surface == NULL) {
        return false;
    }
    st->effect = st->wl.proxy_marshal_flags(st->manager, BG_MANAGER_GET_EFFECT, &st->surf_iface,
                                            st->wl.proxy_get_version(st->manager), 0U, NULL, st->surface);
    if (st->effect == NULL) {
        st->surface = NULL;
        return false;
    }
    st->transparent = true;
    st->given = false;
    return true;
}

bool ush_see_through_update(ush_see_through *st, const ush_blur_rect *regions, uint32_t count, int width, int height) {
    if (st == NULL || !st->transparent || st->effect == NULL || st->compositor == NULL || st->surface == NULL) {
        return false;
    }
    if (count > 0U && regions == NULL) {
        return false;
    }
    (void)st->wl.display_dispatch_queue_pending(st->display, st->queue);
    st->state = (st->capabilities & BG_CAPABILITY_BLUR) != 0U ? USH_SEE_THROUGH_ON : USH_SEE_THROUGH_NO_BLUR;
    if (st->state != USH_SEE_THROUGH_ON) {
        count = 0U;
    }
    if (count > (uint32_t)USH_BLUR_MAX_REGIONS) {
        count = (uint32_t)USH_BLUR_MAX_REGIONS;
    }
    if (same_regions(st, regions, count, width, height)) {
        return false;
    }

    void *region = st->wl.proxy_marshal_flags(st->compositor, WL_COMPOSITOR_CREATE_REGION, st->wl.region_iface,
                                              st->wl.proxy_get_version(st->compositor), 0U, NULL);
    if (region == NULL) {
        return false;
    }
    uint32_t reg_ver = st->wl.proxy_get_version(region);
    uint32_t eff_ver = st->wl.proxy_get_version(st->effect);
    uint32_t surf_ver = st->wl.proxy_get_version(st->surface);
    if (count == 0U) {
        (void)st->wl.proxy_marshal_flags(region, WL_REGION_ADD, NULL, reg_ver, 0U, (int32_t)0, (int32_t)0,
                                         (int32_t)width, (int32_t)height);
        (void)st->wl.proxy_marshal_flags(st->effect, BG_SURFACE_SET_BLUR_REGION, NULL, eff_ver, 0U, NULL);
        (void)st->wl.proxy_marshal_flags(st->surface, WL_SURFACE_SET_OPAQUE_REGION, NULL, surf_ver, 0U, region);
    } else {
        for (uint32_t i = 0U; i < count; i++) {
            (void)st->wl.proxy_marshal_flags(region, WL_REGION_ADD, NULL, reg_ver, 0U, regions[i].x, regions[i].y,
                                             regions[i].width, regions[i].height);
        }
        (void)st->wl.proxy_marshal_flags(st->effect, BG_SURFACE_SET_BLUR_REGION, NULL, eff_ver, 0U, region);
        (void)st->wl.proxy_marshal_flags(st->surface, WL_SURFACE_SET_OPAQUE_REGION, NULL, surf_ver, 0U, NULL);
    }
    (void)st->wl.proxy_marshal_flags(region, WL_REGION_DESTROY, NULL, reg_ver, WL_MARSHAL_FLAG_DESTROY);

    st->given = true;
    st->width = width;
    st->height = height;
    st->count = count;
    if (count > 0U) {
        memcpy(st->regions, regions, (size_t)count * sizeof *regions);
    }
    return true;
}

bool ush_see_through_has_glass(const ush_see_through *st) {
    return st != NULL && st->transparent && ush_glass_client_ready(&st->glass_client);
}

void ush_see_through_send_glass(ush_see_through *st, const ush_glass_state *state) {
    if (st != NULL && st->transparent && st->surface != NULL) {
        (void)st->wl.display_dispatch_queue_pending(st->display, st->queue);
        ush_glass_slot_send(&st->glass_client, &st->glass, st->surface, state);
    }
}

ush_status ush_see_through_set_glass(ush_see_through *st, const ush_glass *glass) {
    if (st == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    ush_glass_state state;
    ush_status status = ush_glass_pack(glass, &state);
    if (status != USH_OK) {
        return status;
    }
    ush_see_through_send_glass(st, &state);
    return state.shape_count > 0U && !ush_see_through_has_glass(st) ? USH_ERR_UNAVAILABLE : USH_OK;
}

uint32_t ush_see_through_shown(const ush_see_through *st, ush_blur_rect *out_regions, uint32_t capacity) {
    if (st == NULL || out_regions == NULL || capacity == 0U) {
        return 0U;
    }
    uint32_t n = st->count < capacity ? st->count : capacity;
    if (n > 0U) {
        memcpy(out_regions, st->regions, (size_t)n * sizeof *out_regions);
    }
    return n;
}
