/* Client side of umber_glass_v1, independent of how the Wayland connection was opened. */
#ifndef USH_GLASS_INTERNAL_H
#define USH_GLASS_INTERNAL_H

#include <umber-shell/glass.h>

#include <stdbool.h>
#include <stddef.h>

enum { USH_GLASS_VALUES = 41 };

/* An ush_glass as it is sent: comparable with memcmp and free of the caller's pointers. */
typedef struct ush_glass_state {
    float values[USH_GLASS_MAX_MATERIALS][USH_GLASS_VALUES];
    ush_glass_shape shapes[USH_GLASS_MAX_SHAPES];
    uint32_t material_count;
    uint32_t shape_count;
} ush_glass_state;

typedef struct ush_glass_iface ush_glass_iface;
typedef struct ush_glass_msg {
    const char *name;
    const char *signature;
    const ush_glass_iface **types;
} ush_glass_msg;
struct ush_glass_iface { /* laid out as wl_interface */
    const char *name;
    int version;
    int method_count;
    const ush_glass_msg *methods;
    int event_count;
    const ush_glass_msg *events;
};

typedef struct ush_glass_client {
    void *(*marshal)(void *proxy, uint32_t opcode, const ush_glass_iface *iface, uint32_t version, uint32_t flags, ...);
    int (*add_listener)(void *proxy, void (**impl)(void), void *data);
    const ush_glass_iface *types[12];
    ush_glass_msg manager_requests[2];
    ush_glass_msg manager_events[1];
    ush_glass_msg surface_requests[4];
    ush_glass_iface manager_iface;
    ush_glass_iface surface_iface;
    struct {
        void (*capabilities)(void *data, void *manager, uint32_t flags);
    } manager_cb;
    void *manager;
    uint32_t manager_name;
    uint32_t binding; /* counts managers, so objects of a withdrawn one are recognised */
    uint32_t capabilities;
} ush_glass_client;

/* The glass of one surface. */
typedef struct ush_glass_slot {
    void *object;
    uint32_t binding;
    ush_glass_state sent;
    bool staged; /* a change awaits the next commit */
} ush_glass_slot;

/* MARSHAL and ADD_LISTENER point to libwayland's wl_proxy_marshal_flags and wl_proxy_add_listener;
 * WL_SURFACE_IFACE is its wl_surface_interface. */
void ush_glass_client_init(ush_glass_client *c, const void *marshal, const void *add_listener,
                           const void *wl_surface_iface);
/* True when INTERFACE is the glass manager. A manager may come and go while the client runs. */
bool ush_glass_client_bind(ush_glass_client *c, void *registry, uint32_t name, const char *interface);
void ush_glass_client_withdraw(ush_glass_client *c, uint32_t name);
void ush_glass_client_close(ush_glass_client *c);
bool ush_glass_client_ready(const ush_glass_client *c);

ush_status ush_glass_pack(const ush_glass *glass, ush_glass_state *out);
/* Sends STATE for WL_SURFACE unless it is already in effect; no shapes, or no support, withdraws the glass. */
void ush_glass_slot_send(ush_glass_client *c, ush_glass_slot *slot, void *wl_surface, const ush_glass_state *state);
bool ush_glass_slot_shown(const ush_glass_client *c, const ush_glass_slot *slot);
/* Must run before the wl_surface is destroyed or the connection closes. */
void ush_glass_slot_drop(ush_glass_client *c, ush_glass_slot *slot);

#endif
