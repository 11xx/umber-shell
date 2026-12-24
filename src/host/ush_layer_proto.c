#define _GNU_SOURCE

#include "ush_layer_internal.h"

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

static bool load_sym(void *lib, const char *name, void *out_fn) {
    void *sym = dlsym(lib, name);
    if (sym == NULL) {
        return false;
    }
    memcpy(out_fn, &sym, sizeof sym);
    return true;
}

bool ush_layer_internal_load_wl(ush_wl_api *wl) {
    wl->lib = dlopen("libwayland-client.so.0", RTLD_LAZY | RTLD_LOCAL);
    if (wl->lib == NULL) {
        return false;
    }
    bool ok = load_sym(wl->lib, "wl_display_connect", &wl->display_connect) &&
              load_sym(wl->lib, "wl_display_disconnect", &wl->display_disconnect) &&
              load_sym(wl->lib, "wl_display_get_fd", &wl->display_get_fd) &&
              load_sym(wl->lib, "wl_display_roundtrip", &wl->display_roundtrip) &&
              load_sym(wl->lib, "wl_display_flush", &wl->display_flush) &&
              load_sym(wl->lib, "wl_display_dispatch_pending", &wl->display_dispatch_pending) &&
              load_sym(wl->lib, "wl_display_prepare_read", &wl->display_prepare_read) &&
              load_sym(wl->lib, "wl_display_cancel_read", &wl->display_cancel_read) &&
              load_sym(wl->lib, "wl_display_read_events", &wl->display_read_events) &&
              load_sym(wl->lib, "wl_proxy_add_listener", &wl->proxy_add_listener) &&
              load_sym(wl->lib, "wl_proxy_get_version", &wl->proxy_get_version) &&
              load_sym(wl->lib, "wl_proxy_marshal_flags", &wl->proxy_marshal_flags) &&
              load_sym(wl->lib, "wl_proxy_destroy", &wl->proxy_destroy) &&
              load_sym(wl->lib, "wl_registry_interface", &wl->registry_iface) &&
              load_sym(wl->lib, "wl_compositor_interface", &wl->compositor_iface) &&
              load_sym(wl->lib, "wl_surface_interface", &wl->surface_iface) &&
              load_sym(wl->lib, "wl_region_interface", &wl->region_iface) &&
              load_sym(wl->lib, "wl_callback_interface", &wl->callback_iface) &&
              load_sym(wl->lib, "wl_output_interface", &wl->output_iface) &&
              load_sym(wl->lib, "wl_subcompositor_interface", &wl->subcompositor_iface) &&
              load_sym(wl->lib, "wl_subsurface_interface", &wl->subsurface_iface) &&
              load_sym(wl->lib, "wl_shm_interface", &wl->shm_iface) &&
              load_sym(wl->lib, "wl_shm_pool_interface", &wl->shm_pool_iface) &&
              load_sym(wl->lib, "wl_buffer_interface", &wl->buffer_iface) &&
              load_sym(wl->lib, "wl_seat_interface", &wl->seat_iface) &&
              load_sym(wl->lib, "wl_pointer_interface", &wl->pointer_iface) &&
              load_sym(wl->lib, "wl_keyboard_interface", &wl->keyboard_iface);
    if (!ok) {
        dlclose(wl->lib);
        *wl = (ush_wl_api){0};
    }
    return ok;
}

void ush_layer_internal_unload_wl(ush_wl_api *wl) {
    if (wl->lib != NULL) {
        dlclose(wl->lib);
    }
    *wl = (ush_wl_api){0};
}

int ush_layer_internal_add_listener(const ush_wl_api *wl, void *proxy, const void *cb_struct, void *data) {
    void (**impl)(void) = NULL;
    memcpy(&impl, &cb_struct, sizeof impl);
    return wl->proxy_add_listener(proxy, impl, data);
}

static void init_layer_shell_ifaces(ush_layer_proto *p, const ush_wl_api *wl) {
    p->types[0] = NULL;
    p->types[1] = NULL;
    p->types[2] = NULL;
    p->types[3] = NULL;
    p->types[4] = &p->lsurf_iface;
    p->types[5] = wl->surface_iface;
    p->types[6] = wl->output_iface;
    p->types[7] = NULL;
    p->types[8] = NULL;
    p->types[9] = &p->vp_iface;
    p->types[10] = wl->surface_iface;
    p->types[11] = &p->frac_iface;
    p->types[12] = wl->surface_iface;
    p->types[13] = NULL;

    p->shell_reqs[0] = (ush_wl_msg){.name = "get_layer_surface", .signature = "no?ous", .types = p->types + 4};
    p->shell_reqs[1] = (ush_wl_msg){.name = "destroy", .signature = "3", .types = p->types + 0};
    p->shell_iface = (ush_wl_iface){
        .name = "zwlr_layer_shell_v1",
        .version = 4,
        .method_count = 2,
        .methods = p->shell_reqs,
        .event_count = 0,
        .events = NULL,
    };

    p->lsurf_reqs[0] = (ush_wl_msg){.name = "set_size", .signature = "uu", .types = p->types + 0};
    p->lsurf_reqs[1] = (ush_wl_msg){.name = "set_anchor", .signature = "u", .types = p->types + 0};
    p->lsurf_reqs[2] = (ush_wl_msg){.name = "set_exclusive_zone", .signature = "i", .types = p->types + 0};
    p->lsurf_reqs[3] = (ush_wl_msg){.name = "set_margin", .signature = "iiii", .types = p->types + 0};
    p->lsurf_reqs[4] = (ush_wl_msg){.name = "set_keyboard_interactivity", .signature = "u", .types = p->types + 0};
    p->lsurf_reqs[5] = (ush_wl_msg){.name = "get_popup", .signature = "o", .types = p->types + 13};
    p->lsurf_reqs[6] = (ush_wl_msg){.name = "ack_configure", .signature = "u", .types = p->types + 0};
    p->lsurf_reqs[7] = (ush_wl_msg){.name = "destroy", .signature = "", .types = p->types + 0};
    p->lsurf_reqs[8] = (ush_wl_msg){.name = "set_layer", .signature = "2u", .types = p->types + 0};
    p->lsurf_evts[0] = (ush_wl_msg){.name = "configure", .signature = "uuu", .types = p->types + 0};
    p->lsurf_evts[1] = (ush_wl_msg){.name = "closed", .signature = "", .types = p->types + 0};
    p->lsurf_iface = (ush_wl_iface){
        .name = "zwlr_layer_surface_v1",
        .version = 4,
        .method_count = 9,
        .methods = p->lsurf_reqs,
        .event_count = 2,
        .events = p->lsurf_evts,
    };
}

static void init_scale_ifaces(ush_layer_proto *p) {
    p->vp_mgr_reqs[0] = (ush_wl_msg){.name = "destroy", .signature = "", .types = p->types + 0};
    p->vp_mgr_reqs[1] = (ush_wl_msg){.name = "get_viewport", .signature = "no", .types = p->types + 9};
    p->vp_mgr_iface = (ush_wl_iface){
        .name = "wp_viewporter",
        .version = 1,
        .method_count = 2,
        .methods = p->vp_mgr_reqs,
        .event_count = 0,
        .events = NULL,
    };

    p->vp_reqs[0] = (ush_wl_msg){.name = "destroy", .signature = "", .types = p->types + 0};
    p->vp_reqs[1] = (ush_wl_msg){.name = "set_source", .signature = "ffff", .types = p->types + 0};
    p->vp_reqs[2] = (ush_wl_msg){.name = "set_destination", .signature = "ii", .types = p->types + 0};
    p->vp_iface = (ush_wl_iface){
        .name = "wp_viewport",
        .version = 1,
        .method_count = 3,
        .methods = p->vp_reqs,
        .event_count = 0,
        .events = NULL,
    };

    p->frac_mgr_reqs[0] = (ush_wl_msg){.name = "destroy", .signature = "", .types = p->types + 0};
    p->frac_mgr_reqs[1] = (ush_wl_msg){.name = "get_fractional_scale", .signature = "no", .types = p->types + 11};
    p->frac_mgr_iface = (ush_wl_iface){
        .name = "wp_fractional_scale_manager_v1",
        .version = 1,
        .method_count = 2,
        .methods = p->frac_mgr_reqs,
        .event_count = 0,
        .events = NULL,
    };

    p->frac_reqs[0] = (ush_wl_msg){.name = "destroy", .signature = "", .types = p->types + 0};
    p->frac_evts[0] = (ush_wl_msg){.name = "preferred_scale", .signature = "u", .types = p->types + 0};
    p->frac_iface = (ush_wl_iface){
        .name = "wp_fractional_scale_v1",
        .version = 1,
        .method_count = 1,
        .methods = p->frac_reqs,
        .event_count = 1,
        .events = p->frac_evts,
    };
}

static void init_extra_ifaces(ush_layer_proto *p, const ush_wl_api *wl) {
    p->types[14] = &p->xdg_out_iface;
    p->types[15] = wl->output_iface;
    p->types[16] = &p->cursor_dev_iface;
    p->types[17] = wl->pointer_iface;
    p->types[18] = &p->cursor_dev_iface;
    p->types[19] = NULL;

    p->xdg_out_mgr_reqs[0] = (ush_wl_msg){.name = "destroy", .signature = "", .types = p->types + 0};
    p->xdg_out_mgr_reqs[1] = (ush_wl_msg){.name = "get_xdg_output", .signature = "no", .types = p->types + 14};
    p->xdg_out_mgr_iface = (ush_wl_iface){
        .name = "zxdg_output_manager_v1",
        .version = 3,
        .method_count = 2,
        .methods = p->xdg_out_mgr_reqs,
        .event_count = 0,
        .events = NULL,
    };

    p->xdg_out_reqs[0] = (ush_wl_msg){.name = "destroy", .signature = "", .types = p->types + 0};
    p->xdg_out_evts[0] = (ush_wl_msg){.name = "logical_position", .signature = "ii", .types = p->types + 0};
    p->xdg_out_evts[1] = (ush_wl_msg){.name = "logical_size", .signature = "ii", .types = p->types + 0};
    p->xdg_out_evts[2] = (ush_wl_msg){.name = "done", .signature = "", .types = p->types + 0};
    p->xdg_out_evts[3] = (ush_wl_msg){.name = "name", .signature = "2s", .types = p->types + 0};
    p->xdg_out_evts[4] = (ush_wl_msg){.name = "description", .signature = "2s", .types = p->types + 0};
    p->xdg_out_iface = (ush_wl_iface){
        .name = "zxdg_output_v1",
        .version = 3,
        .method_count = 1,
        .methods = p->xdg_out_reqs,
        .event_count = 5,
        .events = p->xdg_out_evts,
    };

    p->cursor_mgr_reqs[0] = (ush_wl_msg){.name = "destroy", .signature = "", .types = p->types + 0};
    p->cursor_mgr_reqs[1] = (ush_wl_msg){.name = "get_pointer", .signature = "no", .types = p->types + 16};
    p->cursor_mgr_reqs[2] = (ush_wl_msg){.name = "get_tablet_tool_v2", .signature = "no", .types = p->types + 18};
    p->cursor_mgr_iface = (ush_wl_iface){
        .name = "wp_cursor_shape_manager_v1",
        .version = 1,
        .method_count = 3,
        .methods = p->cursor_mgr_reqs,
        .event_count = 0,
        .events = NULL,
    };

    p->cursor_dev_reqs[0] = (ush_wl_msg){.name = "destroy", .signature = "", .types = p->types + 0};
    p->cursor_dev_reqs[1] = (ush_wl_msg){.name = "set_shape", .signature = "uu", .types = p->types + 0};
    p->cursor_dev_iface = (ush_wl_iface){
        .name = "wp_cursor_shape_device_v1",
        .version = 1,
        .method_count = 2,
        .methods = p->cursor_dev_reqs,
        .event_count = 0,
        .events = NULL,
    };
}

static void init_ext_capture_ifaces(ush_layer_proto *p, const ush_wl_api *wl) {
    p->types[20] = &p->ext_src_iface;
    p->types[21] = wl->output_iface;
    p->types[22] = &p->ext_sess_iface;
    p->types[23] = &p->ext_src_iface;
    p->types[24] = NULL;
    p->types[25] = &p->ext_cursor_sess_iface;
    p->types[26] = &p->ext_src_iface;
    p->types[27] = wl->pointer_iface;
    p->types[28] = &p->ext_frame_iface;
    p->types[29] = wl->buffer_iface;

    p->ext_out_src_mgr_reqs[0] = (ush_wl_msg){.name = "create_source", .signature = "no", .types = p->types + 20};
    p->ext_out_src_mgr_reqs[1] = (ush_wl_msg){.name = "destroy", .signature = "", .types = p->types + 0};
    p->ext_out_src_mgr_iface = (ush_wl_iface){
        .name = "ext_output_image_capture_source_manager_v1",
        .version = 1,
        .method_count = 2,
        .methods = p->ext_out_src_mgr_reqs,
    };

    p->ext_src_reqs[0] = (ush_wl_msg){.name = "destroy", .signature = "", .types = p->types + 0};
    p->ext_src_iface = (ush_wl_iface){
        .name = "ext_image_capture_source_v1",
        .version = 1,
        .method_count = 1,
        .methods = p->ext_src_reqs,
    };

    p->ext_copy_mgr_reqs[0] = (ush_wl_msg){.name = "create_session", .signature = "nou", .types = p->types + 22};
    p->ext_copy_mgr_reqs[1] =
        (ush_wl_msg){.name = "create_pointer_cursor_session", .signature = "noo", .types = p->types + 25};
    p->ext_copy_mgr_reqs[2] = (ush_wl_msg){.name = "destroy", .signature = "", .types = p->types + 0};
    p->ext_copy_mgr_iface = (ush_wl_iface){
        .name = "ext_image_copy_capture_manager_v1",
        .version = 1,
        .method_count = 3,
        .methods = p->ext_copy_mgr_reqs,
    };

    p->ext_cursor_sess_reqs[0] = (ush_wl_msg){.name = "destroy", .signature = "", .types = p->types + 0};
    p->ext_cursor_sess_reqs[1] = (ush_wl_msg){.name = "get_capture_session", .signature = "n", .types = p->types + 22};
    p->ext_cursor_sess_evts[0] = (ush_wl_msg){.name = "enter", .signature = "", .types = p->types + 0};
    p->ext_cursor_sess_evts[1] = (ush_wl_msg){.name = "leave", .signature = "", .types = p->types + 0};
    p->ext_cursor_sess_evts[2] = (ush_wl_msg){.name = "position", .signature = "ii", .types = p->types + 0};
    p->ext_cursor_sess_evts[3] = (ush_wl_msg){.name = "hotspot", .signature = "ii", .types = p->types + 0};
    p->ext_cursor_sess_iface = (ush_wl_iface){
        .name = "ext_image_copy_capture_cursor_session_v1",
        .version = 1,
        .method_count = 2,
        .methods = p->ext_cursor_sess_reqs,
        .event_count = 4,
        .events = p->ext_cursor_sess_evts,
    };

    p->ext_sess_reqs[0] = (ush_wl_msg){.name = "create_frame", .signature = "n", .types = p->types + 28};
    p->ext_sess_reqs[1] = (ush_wl_msg){.name = "destroy", .signature = "", .types = p->types + 0};
    p->ext_sess_evts[0] = (ush_wl_msg){.name = "buffer_size", .signature = "uu", .types = p->types + 0};
    p->ext_sess_evts[1] = (ush_wl_msg){.name = "shm_format", .signature = "u", .types = p->types + 0};
    p->ext_sess_evts[2] = (ush_wl_msg){.name = "dmabuf_device", .signature = "a", .types = p->types + 0};
    p->ext_sess_evts[3] = (ush_wl_msg){.name = "dmabuf_format", .signature = "ua", .types = p->types + 0};
    p->ext_sess_evts[4] = (ush_wl_msg){.name = "done", .signature = "", .types = p->types + 0};
    p->ext_sess_evts[5] = (ush_wl_msg){.name = "stopped", .signature = "", .types = p->types + 0};
    p->ext_sess_iface = (ush_wl_iface){
        .name = "ext_image_copy_capture_session_v1",
        .version = 1,
        .method_count = 2,
        .methods = p->ext_sess_reqs,
        .event_count = 6,
        .events = p->ext_sess_evts,
    };

    p->ext_frame_reqs[0] = (ush_wl_msg){.name = "destroy", .signature = "", .types = p->types + 0};
    p->ext_frame_reqs[1] = (ush_wl_msg){.name = "attach_buffer", .signature = "o", .types = p->types + 29};
    p->ext_frame_reqs[2] = (ush_wl_msg){.name = "damage_buffer", .signature = "iiii", .types = p->types + 0};
    p->ext_frame_reqs[3] = (ush_wl_msg){.name = "capture", .signature = "", .types = p->types + 0};
    p->ext_frame_evts[0] = (ush_wl_msg){.name = "transform", .signature = "u", .types = p->types + 0};
    p->ext_frame_evts[1] = (ush_wl_msg){.name = "damage", .signature = "iiii", .types = p->types + 0};
    p->ext_frame_evts[2] = (ush_wl_msg){.name = "presentation_time", .signature = "uuu", .types = p->types + 0};
    p->ext_frame_evts[3] = (ush_wl_msg){.name = "ready", .signature = "", .types = p->types + 0};
    p->ext_frame_evts[4] = (ush_wl_msg){.name = "failed", .signature = "u", .types = p->types + 0};
    p->ext_frame_iface = (ush_wl_iface){
        .name = "ext_image_copy_capture_frame_v1",
        .version = 1,
        .method_count = 4,
        .methods = p->ext_frame_reqs,
        .event_count = 5,
        .events = p->ext_frame_evts,
    };
}

static void init_wlr_screencopy_ifaces(ush_layer_proto *p, const ush_wl_api *wl) {
    p->types[30] = &p->wlr_sc_frame_iface;
    p->types[31] = NULL;
    p->types[32] = wl->output_iface;
    p->types[33] = NULL;
    p->types[34] = NULL;
    p->types[35] = NULL;
    p->types[36] = NULL;
    p->types[37] = wl->buffer_iface;

    p->wlr_sc_mgr_reqs[0] = (ush_wl_msg){.name = "capture_output", .signature = "nio", .types = p->types + 30};
    p->wlr_sc_mgr_reqs[1] =
        (ush_wl_msg){.name = "capture_output_region", .signature = "nioiiii", .types = p->types + 30};
    p->wlr_sc_mgr_reqs[2] = (ush_wl_msg){.name = "destroy", .signature = "", .types = p->types + 0};
    p->wlr_sc_mgr_iface = (ush_wl_iface){
        .name = "zwlr_screencopy_manager_v1",
        .version = 3,
        .method_count = 3,
        .methods = p->wlr_sc_mgr_reqs,
    };

    p->wlr_sc_frame_reqs[0] = (ush_wl_msg){.name = "copy", .signature = "o", .types = p->types + 37};
    p->wlr_sc_frame_reqs[1] = (ush_wl_msg){.name = "destroy", .signature = "", .types = p->types + 0};
    p->wlr_sc_frame_reqs[2] = (ush_wl_msg){.name = "copy_with_damage", .signature = "2o", .types = p->types + 37};
    p->wlr_sc_frame_evts[0] = (ush_wl_msg){.name = "buffer", .signature = "uuuu", .types = p->types + 0};
    p->wlr_sc_frame_evts[1] = (ush_wl_msg){.name = "flags", .signature = "u", .types = p->types + 0};
    p->wlr_sc_frame_evts[2] = (ush_wl_msg){.name = "ready", .signature = "uuu", .types = p->types + 0};
    p->wlr_sc_frame_evts[3] = (ush_wl_msg){.name = "failed", .signature = "", .types = p->types + 0};
    p->wlr_sc_frame_evts[4] = (ush_wl_msg){.name = "damage", .signature = "2uuuu", .types = p->types + 0};
    p->wlr_sc_frame_evts[5] = (ush_wl_msg){.name = "linux_dmabuf", .signature = "3uuu", .types = p->types + 0};
    p->wlr_sc_frame_evts[6] = (ush_wl_msg){.name = "buffer_done", .signature = "3", .types = p->types + 0};
    p->wlr_sc_frame_iface = (ush_wl_iface){
        .name = "zwlr_screencopy_frame_v1",
        .version = 3,
        .method_count = 3,
        .methods = p->wlr_sc_frame_reqs,
        .event_count = 7,
        .events = p->wlr_sc_frame_evts,
    };
}

static void on_output_geometry(void *data, void *output, int32_t x, int32_t y, int32_t phys_w, int32_t phys_h,
                               int32_t subpixel, const char *make, const char *model, int32_t transform) {
    (void)output;
    (void)phys_w;
    (void)phys_h;
    (void)subpixel;
    (void)make;
    (void)model;
    ush_layer_output *out = data;
    out->transform = transform;
    if (!out->has_logical_pos) {
        out->logical_x = x;
        out->logical_y = y;
    }
}

static void on_output_mode(void *data, void *output, uint32_t flags, int32_t w, int32_t h, int32_t refresh) {
    (void)output;
    ush_layer_output *out = data;
    if (w > 0 && h > 0 && ((flags & (uint32_t)USH_WL_OUTPUT_MODE_CURRENT) != 0U || out->mode_w <= 0)) {
        out->mode_w = w;
        out->mode_h = h;
        out->refresh_mhz = refresh;
    }
}

static void on_output_done(void *data, void *output) {
    (void)data;
    (void)output;
}

static void on_output_scale(void *data, void *proxy, int32_t factor) {
    (void)proxy;
    ush_layer_output *out = data;
    if (factor <= 0 || factor == out->scale) {
        return;
    }
    out->scale = factor;
    for (ush_layer_surface *s = out->layer->surfaces; s != NULL; s = s->next) {
        for (ush_layer_entered *e = s->entered; e != NULL; e = e->next) {
            if (e->output == out) {
                s->dirty = true;
                break;
            }
        }
    }
}

static void on_output_name(void *data, void *proxy, const char *name) {
    (void)proxy;
    ush_layer_output *out = data;
    if (name == NULL) {
        out->name[0] = '\0';
        return;
    }
    size_t len = strlen(name);
    if (len >= sizeof out->name) {
        len = sizeof out->name - 1U;
    }
    memcpy(out->name, name, len);
    out->name[len] = '\0';
}

static void on_output_description(void *data, void *proxy, const char *desc) {
    (void)data;
    (void)proxy;
    (void)desc;
}

static void on_xdg_output_logical_position(void *data, void *xdg_output, int32_t x, int32_t y) {
    (void)xdg_output;
    ush_layer_output *out = data;
    out->logical_x = x;
    out->logical_y = y;
    out->has_logical_pos = true;
}

static void on_xdg_output_logical_size(void *data, void *xdg_output, int32_t width, int32_t height) {
    (void)xdg_output;
    ush_layer_output *out = data;
    if (width > 0 && height > 0) {
        out->logical_w = (uint32_t)width;
        out->logical_h = (uint32_t)height;
        out->has_logical_size = true;
    }
}

static void on_xdg_output_done(void *data, void *xdg_output) {
    (void)data;
    (void)xdg_output;
}

static void on_xdg_output_name(void *data, void *xdg_output, const char *name) {
    (void)xdg_output;
    ush_layer_output *out = data;
    if (out->name[0] == '\0' && name != NULL) {
        on_output_name(out, out->proxy, name);
    }
}

static void on_xdg_output_description(void *data, void *xdg_output, const char *desc) {
    (void)data;
    (void)xdg_output;
    (void)desc;
}

static void attach_xdg_output(ush_layer *layer, ush_layer_output *out) {
    if (layer->xdg_output_mgr == NULL || out->proxy == NULL || out->xdg_output != NULL) {
        return;
    }
    const ush_wl_api *wl = &layer->wl;
    uint32_t ver = wl->proxy_get_version(layer->xdg_output_mgr);
    out->xdg_output = wl->proxy_marshal_flags(layer->xdg_output_mgr, USH_ZXDG_OUTPUT_MGR_GET_XDG_OUTPUT,
                                              &layer->proto.xdg_out_iface, ver, 0U, NULL, out->proxy);
    if (out->xdg_output != NULL) {
        (void)ush_layer_internal_add_listener(wl, out->xdg_output, &layer->xdg_output_cb, out);
        layer->outputs_bound_since_roundtrip = true;
    }
}

ush_layer_surface *ush_layer_internal_find_surface_by_wl(const ush_layer *layer, const void *wl_surface) {
    for (ush_layer_surface *s = layer->surfaces; s != NULL; s = s->next) {
        if (s->wl_surface == wl_surface) {
            return s;
        }
    }
    return NULL;
}

static void emit_pointer(const ush_layer *layer, const ush_layer_pointer_event *ev) {
    if (layer->pointer_fn == NULL || ev->surface == NULL) {
        return;
    }
    if (ev->surface->parent != NULL) {
        ush_layer_pointer_event pe = *ev;
        pe.surface = ev->surface->parent;
        pe.x += (double)ev->surface->applied_geom.margins.left;
        pe.y += (double)ev->surface->applied_geom.margins.top;
        layer->pointer_fn(layer->pointer_user_data, &pe);
        return;
    }
    layer->pointer_fn(layer->pointer_user_data, ev);
}

static void on_ptr_enter(void *data, void *pointer, uint32_t serial, void *surface, int32_t sx, int32_t sy) {
    (void)pointer;
    ush_layer *layer = data;
    ush_layer_surface *surf = ush_layer_internal_find_surface_by_wl(layer, surface);
    layer->pointer_focus = surf;
    layer->pointer_x = (double)sx / 256.0;
    layer->pointer_y = (double)sy / 256.0;
    ush_layer_pointer_event ev = {
        .kind = USH_LAYER_POINTER_ENTER,
        .surface = surf,
        .x = layer->pointer_x,
        .y = layer->pointer_y,
        .serial = serial,
    };
    emit_pointer(layer, &ev);
}

static void on_ptr_leave(void *data, void *pointer, uint32_t serial, void *surface) {
    (void)pointer;
    ush_layer *layer = data;
    ush_layer_surface *surf = ush_layer_internal_find_surface_by_wl(layer, surface);
    if (layer->pointer_focus == surf) {
        layer->pointer_focus = NULL;
    }
    ush_layer_pointer_event ev = {
        .kind = USH_LAYER_POINTER_LEAVE,
        .surface = surf,
        .x = layer->pointer_x,
        .y = layer->pointer_y,
        .serial = serial,
    };
    emit_pointer(layer, &ev);
}

static void on_ptr_motion(void *data, void *pointer, uint32_t time_ms, int32_t sx, int32_t sy) {
    (void)pointer;
    ush_layer *layer = data;
    layer->pointer_x = (double)sx / 256.0;
    layer->pointer_y = (double)sy / 256.0;
    ush_layer_pointer_event ev = {
        .kind = USH_LAYER_POINTER_MOTION,
        .surface = layer->pointer_focus,
        .x = layer->pointer_x,
        .y = layer->pointer_y,
        .time_ms = time_ms,
    };
    emit_pointer(layer, &ev);
}

static void on_ptr_button(void *data, void *pointer, uint32_t serial, uint32_t time_ms, uint32_t button,
                          uint32_t state) {
    (void)pointer;
    ush_layer *layer = data;
    ush_layer_pointer_event ev = {
        .kind = USH_LAYER_POINTER_BUTTON,
        .surface = layer->pointer_focus,
        .x = layer->pointer_x,
        .y = layer->pointer_y,
        .serial = serial,
        .time_ms = time_ms,
        .button = button,
        .pressed = state != 0U,
    };
    emit_pointer(layer, &ev);
}

static void flush_pending_axes(ush_layer *layer) {
    for (uint32_t axis = 0U; axis < 2U; axis++) {
        if (!layer->axis_pending[axis]) {
            continue;
        }
        ush_layer_pointer_event ev = {
            .kind = USH_LAYER_POINTER_AXIS,
            .surface = layer->pointer_focus,
            .x = layer->pointer_x,
            .y = layer->pointer_y,
            .time_ms = layer->axis_time[axis],
            .axis = axis,
            .axis_value = layer->axis_value[axis],
            .axis_discrete = layer->axis_discrete[axis],
        };
        layer->axis_pending[axis] = false;
        layer->axis_time[axis] = 0U;
        layer->axis_value[axis] = 0.0;
        layer->axis_discrete[axis] = 0;
        emit_pointer(layer, &ev);
    }
}

static void on_ptr_axis(void *data, void *pointer, uint32_t time_ms, uint32_t axis, int32_t value) {
    ush_layer *layer = data;
    if (axis < 2U && layer->wl.proxy_get_version(pointer) >= 5U) {
        layer->axis_pending[axis] = true;
        layer->axis_time[axis] = time_ms;
        layer->axis_value[axis] += (double)value / 256.0;
        return;
    }
    ush_layer_pointer_event ev = {
        .kind = USH_LAYER_POINTER_AXIS,
        .surface = layer->pointer_focus,
        .x = layer->pointer_x,
        .y = layer->pointer_y,
        .time_ms = time_ms,
        .axis = axis,
        .axis_value = (double)value / 256.0,
    };
    emit_pointer(layer, &ev);
}

static void on_ptr_frame(void *data, void *pointer) {
    (void)pointer;
    ush_layer *layer = data;
    flush_pending_axes(layer);
}

static void on_ptr_axis_source(void *data, void *pointer, uint32_t source) {
    (void)data;
    (void)pointer;
    (void)source;
}

static void on_ptr_axis_stop(void *data, void *pointer, uint32_t time_ms, uint32_t axis) {
    (void)data;
    (void)pointer;
    (void)time_ms;
    (void)axis;
}

static void on_ptr_axis_discrete(void *data, void *pointer, uint32_t axis, int32_t discrete) {
    ush_layer *layer = data;
    if (axis < 2U && layer->wl.proxy_get_version(pointer) >= 5U) {
        layer->axis_pending[axis] = true;
        layer->axis_discrete[axis] += discrete;
        return;
    }
    ush_layer_pointer_event ev = {
        .kind = USH_LAYER_POINTER_AXIS,
        .surface = layer->pointer_focus,
        .x = layer->pointer_x,
        .y = layer->pointer_y,
        .axis = axis,
        .axis_discrete = discrete,
    };
    emit_pointer(layer, &ev);
}

static void on_seat_capabilities(void *data, void *seat, uint32_t capabilities) {
    ush_layer *layer = data;
    bool has_ptr = (capabilities & (uint32_t)USH_WL_SEAT_CAP_POINTER) != 0U;
    if (has_ptr && layer->pointer == NULL) {
        uint32_t ver = layer->wl.proxy_get_version(seat);
        layer->pointer =
            layer->wl.proxy_marshal_flags(seat, USH_WL_SEAT_GET_POINTER, layer->wl.pointer_iface, ver, 0U, NULL);
        if (layer->pointer != NULL) {
            (void)ush_layer_internal_add_listener(&layer->wl, layer->pointer, &layer->pointer_cb, layer);
        }
    } else if (!has_ptr && layer->pointer != NULL) {
        ush_layer_internal_destroy_cursor_dev(layer);
        uint32_t ver = layer->wl.proxy_get_version(layer->pointer);
        if (ver >= 3U) {
            (void)layer->wl.proxy_marshal_flags(layer->pointer, USH_WL_POINTER_RELEASE, NULL, ver,
                                                USH_WL_MARSHAL_FLAG_DESTROY);
        } else {
            layer->wl.proxy_destroy(layer->pointer);
        }
        layer->pointer = NULL;
        layer->pointer_focus = NULL;
    }

    bool has_kbd = (capabilities & (uint32_t)USH_WL_SEAT_CAP_KEYBOARD) != 0U;
    if (has_kbd && layer->keyboard == NULL) {
        uint32_t ver = layer->wl.proxy_get_version(seat);
        layer->keyboard =
            layer->wl.proxy_marshal_flags(seat, USH_WL_SEAT_GET_KEYBOARD, layer->wl.keyboard_iface, ver, 0U, NULL);
        if (layer->keyboard != NULL) {
            (void)ush_layer_internal_add_listener(&layer->wl, layer->keyboard, &layer->keyboard_cb, layer);
        }
    } else if (!has_kbd && layer->keyboard != NULL) {
        ush_layer_internal_cancel_repeat(layer);
        uint32_t ver = layer->wl.proxy_get_version(layer->keyboard);
        if (ver >= 3U) {
            (void)layer->wl.proxy_marshal_flags(layer->keyboard, USH_WL_KEYBOARD_RELEASE, NULL, ver,
                                                USH_WL_MARSHAL_FLAG_DESTROY);
        } else {
            layer->wl.proxy_destroy(layer->keyboard);
        }
        layer->keyboard = NULL;
        layer->keyboard_focus = NULL;
    }
}

static void on_seat_name(void *data, void *seat, const char *name) {
    (void)data;
    (void)seat;
    (void)name;
}

static void on_buffer_release(void *data, void *buffer) {
    (void)data;
    (void)buffer;
}

static void bind_output_global(ush_layer *layer, void *registry, uint32_t name, uint32_t version) {
    if (version < 2U) {
        return;
    }
    ush_layer_output *out = calloc(1U, sizeof *out);
    if (out == NULL) {
        return;
    }
    uint32_t bind_ver = version < 4U ? version : 4U;
    out->proxy = layer->wl.proxy_marshal_flags(registry, USH_WL_REGISTRY_BIND, layer->wl.output_iface, bind_ver, 0U,
                                               name, layer->wl.output_iface->name, bind_ver, NULL);
    if (out->proxy == NULL) {
        free(out);
        return;
    }
    out->layer = layer;
    out->global_name = name;
    out->scale = 1;
    out->next = layer->outputs;
    layer->outputs = out;
    layer->outputs_bound_since_roundtrip = true;
    (void)ush_layer_internal_add_listener(&layer->wl, out->proxy, &layer->output_cb, out);
    attach_xdg_output(layer, out);
}

static void on_registry_global(void *data, void *registry, uint32_t name, const char *interface, uint32_t version) {
    ush_layer *layer = data;
    const ush_wl_api *wl = &layer->wl;
    if (strcmp(interface, wl->compositor_iface->name) == 0 && layer->compositor == NULL) {
        uint32_t v = version < 6U ? version : 6U;
        layer->compositor = wl->proxy_marshal_flags(registry, USH_WL_REGISTRY_BIND, wl->compositor_iface, v, 0U, name,
                                                    wl->compositor_iface->name, v, NULL);
    } else if (strcmp(interface, layer->proto.shell_iface.name) == 0 && layer->shell == NULL) {
        uint32_t v = version < 4U ? version : 4U;
        layer->shell = wl->proxy_marshal_flags(registry, USH_WL_REGISTRY_BIND, &layer->proto.shell_iface, v, 0U, name,
                                               layer->proto.shell_iface.name, v, NULL);
    } else if (strcmp(interface, layer->proto.vp_mgr_iface.name) == 0 && layer->viewporter == NULL) {
        layer->viewporter = wl->proxy_marshal_flags(registry, USH_WL_REGISTRY_BIND, &layer->proto.vp_mgr_iface, 1U, 0U,
                                                    name, layer->proto.vp_mgr_iface.name, 1U, NULL);
    } else if (strcmp(interface, layer->proto.frac_mgr_iface.name) == 0 && layer->frac_mgr == NULL) {
        layer->frac_mgr = wl->proxy_marshal_flags(registry, USH_WL_REGISTRY_BIND, &layer->proto.frac_mgr_iface, 1U, 0U,
                                                  name, layer->proto.frac_mgr_iface.name, 1U, NULL);
    } else if (strcmp(interface, layer->proto.xdg_out_mgr_iface.name) == 0 && layer->xdg_output_mgr == NULL) {
        uint32_t v = version < 3U ? version : 3U;
        layer->xdg_output_mgr = wl->proxy_marshal_flags(registry, USH_WL_REGISTRY_BIND, &layer->proto.xdg_out_mgr_iface,
                                                        v, 0U, name, layer->proto.xdg_out_mgr_iface.name, v, NULL);
        for (ush_layer_output *o = layer->outputs; o != NULL; o = o->next) {
            attach_xdg_output(layer, o);
        }
    } else if (strcmp(interface, layer->proto.cursor_mgr_iface.name) == 0 && layer->cursor_shape_mgr == NULL) {
        layer->cursor_shape_mgr =
            wl->proxy_marshal_flags(registry, USH_WL_REGISTRY_BIND, &layer->proto.cursor_mgr_iface, 1U, 0U, name,
                                    layer->proto.cursor_mgr_iface.name, 1U, NULL);
    } else if (strcmp(interface, layer->proto.ext_out_src_mgr_iface.name) == 0 && layer->ext_output_src_mgr == NULL) {
        layer->ext_output_src_mgr =
            wl->proxy_marshal_flags(registry, USH_WL_REGISTRY_BIND, &layer->proto.ext_out_src_mgr_iface, 1U, 0U, name,
                                    layer->proto.ext_out_src_mgr_iface.name, 1U, NULL);
    } else if (strcmp(interface, layer->proto.ext_copy_mgr_iface.name) == 0 && layer->ext_copy_mgr == NULL) {
        layer->ext_copy_mgr = wl->proxy_marshal_flags(registry, USH_WL_REGISTRY_BIND, &layer->proto.ext_copy_mgr_iface,
                                                      1U, 0U, name, layer->proto.ext_copy_mgr_iface.name, 1U, NULL);
    } else if (strcmp(interface, layer->proto.wlr_sc_mgr_iface.name) == 0 && layer->wlr_screencopy_mgr == NULL) {
        uint32_t v = version < 3U ? version : 3U;
        layer->wlr_screencopy_mgr =
            wl->proxy_marshal_flags(registry, USH_WL_REGISTRY_BIND, &layer->proto.wlr_sc_mgr_iface, v, 0U, name,
                                    layer->proto.wlr_sc_mgr_iface.name, v, NULL);
    } else if (strcmp(interface, wl->subcompositor_iface->name) == 0 && layer->subcompositor == NULL) {
        layer->subcompositor = wl->proxy_marshal_flags(registry, USH_WL_REGISTRY_BIND, wl->subcompositor_iface, 1U, 0U,
                                                       name, wl->subcompositor_iface->name, 1U, NULL);
    } else if (strcmp(interface, wl->shm_iface->name) == 0 && layer->shm == NULL) {
        layer->shm = wl->proxy_marshal_flags(registry, USH_WL_REGISTRY_BIND, wl->shm_iface, 1U, 0U, name,
                                             wl->shm_iface->name, 1U, NULL);
    } else if (strcmp(interface, wl->seat_iface->name) == 0 && layer->seat == NULL) {
        uint32_t v = version < 5U ? version : 5U;
        layer->seat = wl->proxy_marshal_flags(registry, USH_WL_REGISTRY_BIND, wl->seat_iface, v, 0U, name,
                                              wl->seat_iface->name, v, NULL);
        if (layer->seat != NULL) {
            (void)ush_layer_internal_add_listener(wl, layer->seat, &layer->seat_cb, layer);
        }
    } else if (strcmp(interface, wl->output_iface->name) == 0) {
        bind_output_global(layer, registry, name, version);
    } else if (!ush_glass_client_bind(&layer->glass, registry, name, interface)) {
        (void)ush_layer_internal_bind_blur(layer, registry, name, interface);
    }
}

static void on_registry_global_remove(void *data, void *registry, uint32_t name) {
    (void)registry;
    ush_layer *layer = data;
    ush_glass_client_withdraw(&layer->glass, name);
    for (ush_layer_output **p = &layer->outputs; *p != NULL; p = &(*p)->next) {
        ush_layer_output *out = *p;
        if (out->global_name == name) {
            *p = out->next;
            out->next = layer->removed_outputs;
            layer->removed_outputs = out;
            ush_layer_internal_drop_output_refs(layer, out);
            break;
        }
    }
}

void ush_layer_internal_init_proto(ush_layer *layer) {
    init_layer_shell_ifaces(&layer->proto, &layer->wl);
    init_scale_ifaces(&layer->proto);
    init_extra_ifaces(&layer->proto, &layer->wl);
    init_ext_capture_ifaces(&layer->proto, &layer->wl);
    init_wlr_screencopy_ifaces(&layer->proto, &layer->wl);
    ush_layer_internal_init_blur(layer);
    ush_glass_client_init(&layer->glass, &layer->wl.proxy_marshal_flags, &layer->wl.proxy_add_listener,
                          layer->wl.surface_iface);

    layer->reg_cb.global = on_registry_global;
    layer->reg_cb.global_remove = on_registry_global_remove;
    layer->output_cb.geometry = on_output_geometry;
    layer->output_cb.mode = on_output_mode;
    layer->output_cb.done = on_output_done;
    layer->output_cb.scale = on_output_scale;
    layer->output_cb.name = on_output_name;
    layer->output_cb.description = on_output_description;
    layer->xdg_output_cb.logical_position = on_xdg_output_logical_position;
    layer->xdg_output_cb.logical_size = on_xdg_output_logical_size;
    layer->xdg_output_cb.done = on_xdg_output_done;
    layer->xdg_output_cb.name = on_xdg_output_name;
    layer->xdg_output_cb.description = on_xdg_output_description;
    layer->seat_cb.capabilities = on_seat_capabilities;
    layer->seat_cb.name = on_seat_name;
    layer->pointer_cb.enter = on_ptr_enter;
    layer->pointer_cb.leave = on_ptr_leave;
    layer->pointer_cb.motion = on_ptr_motion;
    layer->pointer_cb.button = on_ptr_button;
    layer->pointer_cb.axis = on_ptr_axis;
    layer->pointer_cb.frame = on_ptr_frame;
    layer->pointer_cb.axis_source = on_ptr_axis_source;
    layer->pointer_cb.axis_stop = on_ptr_axis_stop;
    layer->pointer_cb.axis_discrete = on_ptr_axis_discrete;
    layer->buffer_cb.release = on_buffer_release;
}

void ush_layer_internal_free_outputs(ush_layer *layer, ush_layer_output **list) {
    while (*list != NULL) {
        ush_layer_output *out = *list;
        *list = out->next;
        if (out->xdg_output != NULL) {
            (void)layer->wl.proxy_marshal_flags(out->xdg_output, USH_ZXDG_OUTPUT_DESTROY, NULL,
                                                layer->wl.proxy_get_version(out->xdg_output),
                                                USH_WL_MARSHAL_FLAG_DESTROY);
        }
        if (out->proxy != NULL) {
            uint32_t ver = layer->wl.proxy_get_version(out->proxy);
            if (ver >= 3U) {
                (void)layer->wl.proxy_marshal_flags(out->proxy, USH_WL_OUTPUT_RELEASE, NULL, ver,
                                                    USH_WL_MARSHAL_FLAG_DESTROY);
            } else {
                layer->wl.proxy_destroy(out->proxy);
            }
        }
        free(out);
    }
}

ush_layer_output *ush_layer_internal_find_output_by_name(const ush_layer *layer, const char *name) {
    if (name == NULL || name[0] == '\0') {
        return NULL;
    }
    for (ush_layer_output *out = layer->outputs; out != NULL; out = out->next) {
        if (strcmp(out->name, name) == 0) {
            return out;
        }
    }
    return NULL;
}

void *ush_layer_internal_find_output_proxy(const ush_layer *layer, const char *name) {
    ush_layer_output *out = ush_layer_internal_find_output_by_name(layer, name);
    return out != NULL ? out->proxy : NULL;
}

void ush_layer_internal_drop_output_refs(ush_layer *layer, const ush_layer_output *output) {
    ush_layer_internal_drop_capture_output(layer, output);
    for (ush_layer_surface *s = layer->surfaces; s != NULL; s = s->next) {
        if (s->configured_output == output) {
            s->configured_output = NULL;
        }
        for (ush_layer_entered **e = &s->entered; *e != NULL;) {
            if ((*e)->output == output) {
                ush_layer_entered *dead = *e;
                *e = dead->next;
                free(dead);
                s->dirty = true;
            } else {
                e = &(*e)->next;
            }
        }
    }
}

ush_status ush_layer_internal_make_shm_buffer(ush_layer *layer, uint32_t width, uint32_t height, uint32_t argb,
                                              void **out_buffer) {
    if (layer->shm == NULL || width == 0U || height == 0U || width > 16384U || height > 16384U) {
        return USH_ERR_INVALID_ARG;
    }
    uint64_t stride64 = (uint64_t)width * 4U;
    uint64_t size64 = stride64 * (uint64_t)height;
    if (size64 == 0U || size64 > (uint64_t)INT32_MAX) {
        return USH_ERR_OVERFLOW;
    }
    int fd = memfd_create("ush-layer-strip", MFD_CLOEXEC);
    if (fd < 0) {
        return USH_ERR_IO;
    }
    if (ftruncate(fd, (off_t)size64) < 0) {
        close(fd);
        return USH_ERR_IO;
    }
    void *mem = mmap(NULL, (size_t)size64, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (mem == MAP_FAILED) {
        close(fd);
        return USH_ERR_NO_MEMORY;
    }
    uint32_t *pixels = mem;
    size_t count = (size_t)width * (size_t)height;
    for (size_t i = 0U; i < count; i++) {
        pixels[i] = argb;
    }
    (void)munmap(mem, (size_t)size64);

    const ush_wl_api *wl = &layer->wl;
    void *pool = wl->proxy_marshal_flags(layer->shm, USH_WL_SHM_CREATE_POOL, wl->shm_pool_iface, 1U, 0U, NULL, fd,
                                         (int32_t)size64);
    close(fd);
    if (pool == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    void *buf =
        wl->proxy_marshal_flags(pool, USH_WL_SHM_POOL_CREATE_BUFFER, wl->buffer_iface, 1U, 0U, NULL, 0, (int32_t)width,
                                (int32_t)height, (int32_t)stride64, (uint32_t)USH_WL_SHM_FORMAT_ARGB8888);
    (void)wl->proxy_marshal_flags(pool, USH_WL_SHM_POOL_DESTROY, NULL, 1U, USH_WL_MARSHAL_FLAG_DESTROY);
    if (buf == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    (void)ush_layer_internal_add_listener(wl, buf, &layer->buffer_cb, NULL);
    *out_buffer = buf;
    return USH_OK;
}
