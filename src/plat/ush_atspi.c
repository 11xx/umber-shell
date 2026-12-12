#define _POSIX_C_SOURCE 200809L

#include <umber-shell/atspi.h>

#if defined(USH_HAVE_SDBUS) && USH_HAVE_SDBUS && defined(USH_HAVE_ATSPI) && USH_HAVE_ATSPI

#include <atspi/atspi-constants.h>
#include <systemd/sd-bus.h>
#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define SPI "org.a11y.atspi."
#define OBJECTS "/org/a11y/atspi/accessible"
#define ROOT OBJECTS "/root"
#define NIL "/org/a11y/atspi/null"

typedef struct role_info {
    const char *token, *name;
    uint32_t role;
} role_info;

static const role_info roles[] = {
    {"application", "application", ATSPI_ROLE_APPLICATION},
    {"window", "frame", ATSPI_ROLE_FRAME},
    {"dialog", "dialog", ATSPI_ROLE_DIALOG},
    {"button", "push button", ATSPI_ROLE_PUSH_BUTTON},
    {"checkbox", "check box", ATSPI_ROLE_CHECK_BOX},
    {"slider", "slider", ATSPI_ROLE_SLIDER},
    {"tab", "page tab", ATSPI_ROLE_PAGE_TAB},
    {"list", "list", ATSPI_ROLE_LIST},
    {"row", "list item", ATSPI_ROLE_LIST_ITEM},
    {"menu", "menu", ATSPI_ROLE_MENU},
    {"menuitem", "menu item", ATSPI_ROLE_MENU_ITEM},
    {"entry", "entry", ATSPI_ROLE_ENTRY},
    {"label", "label", ATSPI_ROLE_LABEL},
    {"heading", "heading", ATSPI_ROLE_HEADING},
    {"link", "link", ATSPI_ROLE_LINK},
    {"status", "status bar", ATSPI_ROLE_STATUS_BAR},
    {"combobox", "combo box", ATSPI_ROLE_COMBO_BOX},
    {"separator", "separator", ATSPI_ROLE_SEPARATOR},
    {"panel", "panel", ATSPI_ROLE_PANEL},
    {"password", "password text", ATSPI_ROLE_PASSWORD_TEXT},
};

typedef struct accessible accessible;
struct accessible {
    ush_atspi *bridge;
    accessible *parent, *first, *last, *next, *prev;
    int32_t index, count;
    char *id, *label, *description;
    char path[64];
    const role_info *role;
    int32_t x, y, w, h;
    uint32_t flags, actions;
};

typedef struct snapshot {
    accessible *nodes;
    accessible **by_id;
    size_t n, capacity;
    uint64_t revision;
} snapshot;

struct ush_atspi {
    sd_bus *bus;
    const char *unique;
    char *desktop;
    snapshot current;
    uint64_t serial;
    int32_t origin_x, origin_y, app_id;
    ush_access_dispatch dispatch;
    void *app;
    bool called, owner_changed;
};

static void clear_snapshot(snapshot *s) {
    for (size_t i = 0; i < s->n; i++) {
        free(s->nodes[i].id);
        free(s->nodes[i].label);
        free(s->nodes[i].description);
    }
    free(s->nodes);
    free(s->by_id);
    *s = (snapshot){0};
}

static accessible **slot(const snapshot *s, const char *id) {
    size_t h = 0;
    for (const char *p = id; *p; p++) {
        h = h * 31 + (unsigned char)*p;
    }
    h %= s->capacity;
    while (s->by_id[h] && strcmp(s->by_id[h]->id, id) != 0) {
        h = (h + 1) % s->capacity;
    }
    return &s->by_id[h];
}

static accessible *lookup(const snapshot *s, const char *id) {
    return s->n ? *slot(s, id) : NULL;
}

static const role_info *role_for(const ush_access_node *node) {
    const char *token = (node->flags & USH_ACCESS_PROTECTED) ? "password" : node->role;
    for (size_t i = 1; i < sizeof roles / sizeof roles[0]; i++) {
        if (token && !strcmp(token, roles[i].token)) {
            return &roles[i];
        }
    }
    return NULL;
}

static bool add_node(ush_atspi *b, snapshot *s, const ush_access_node *node) {
    const char *id = node->id;
    if (!id || !*id || lookup(s, id)) {
        return false;
    }
    accessible *parent = lookup(s, node->parent_id ? node->parent_id : "");
    if (!parent) {
        return false;
    }
    accessible *a = &s->nodes[s->n++];
    a->bridge = b;
    a->role = role_for(node);
    if (!a->role) {
        return false;
    }
    a->id = strdup(id);
    a->label = strdup(node->name ? node->name : "");
    bool editor = (node->flags & (USH_ACCESS_PROTECTED | USH_ACCESS_EDITABLE)) || a->role->role == ATSPI_ROLE_ENTRY;
    a->description = strdup(!editor && node->description ? node->description : "");
    if (!a->id || !a->label || !a->description) {
        return false;
    }
    a->x = node->x;
    a->y = node->y;
    a->w = node->width;
    a->h = node->height;
    a->flags = node->flags;
    a->actions = node->actions;
    a->parent = parent;
    a->index = parent->count++;
    a->prev = parent->last;
    if (parent->last) {
        parent->last->next = a;
    } else {
        parent->first = a;
    }
    parent->last = a;
    *slot(s, id) = a;
    const accessible *old = lookup(&b->current, id);
    if (old && old->role == a->role && old->actions == a->actions) {
        memcpy(a->path, old->path, sizeof a->path);
    } else {
        snprintf(a->path, sizeof a->path, OBJECTS "/n%" PRIu64, ++b->serial);
    }
    return true;
}

static bool build_snapshot(ush_atspi *b, snapshot *s, const ush_access_tree *tree) {
    if (tree->count > (SIZE_MAX - 3) / 2 || tree->count > INT32_MAX || (tree->count && !tree->nodes)) {
        return false;
    }
    s->capacity = 2 * (tree->count + 1) + 1;
    s->nodes = calloc(tree->count + 1, sizeof *s->nodes);
    s->by_id = calloc(s->capacity, sizeof *s->by_id);
    if (!s->nodes || !s->by_id) {
        return false;
    }
    s->revision = tree->revision;
    accessible *root = &s->nodes[s->n++];
    root->bridge = b;
    root->id = strdup("");
    root->label = strdup(tree->application ? tree->application : "Umber");
    root->description = strdup("");
    if (!root->id || !root->label || !root->description) {
        return false;
    }
    root->role = &roles[0];
    root->flags = USH_ACCESS_ENABLED;
    root->w = tree->width;
    root->h = tree->height;
    memcpy(root->path, ROOT, sizeof ROOT);
    *slot(s, "") = root;
    for (size_t i = 0; i < tree->count; i++) {
        if (!add_node(b, s, &tree->nodes[i])) {
            return false;
        }
    }
    return true;
}

static const struct {
    uint32_t flag;
    unsigned state;
    const char *name;
} states[] = {
    {USH_ACCESS_ENABLED, ATSPI_STATE_ENABLED, "enabled"},
    {USH_ACCESS_ENABLED, ATSPI_STATE_SENSITIVE, "sensitive"},
    {USH_ACCESS_FOCUSABLE, ATSPI_STATE_FOCUSABLE, "focusable"},
    {USH_ACCESS_FOCUSED, ATSPI_STATE_FOCUSED, "focused"},
    {USH_ACCESS_SELECTABLE, ATSPI_STATE_SELECTABLE, "selectable"},
    {USH_ACCESS_SELECTED, ATSPI_STATE_SELECTED, "selected"},
    {USH_ACCESS_CHECKABLE, ATSPI_STATE_CHECKABLE, "checkable"},
    {USH_ACCESS_CHECKED, ATSPI_STATE_CHECKED, "checked"},
    {USH_ACCESS_EXPANDED, ATSPI_STATE_EXPANDED, "expanded"},
    {USH_ACCESS_EDITABLE, ATSPI_STATE_EDITABLE, "editable"},
    {USH_ACCESS_MODAL, ATSPI_STATE_MODAL, "modal"},
};

static void state_changed(const accessible *a, const char *detail, bool active) {
    sd_bus_emit_signal(a->bridge->bus, a->path, SPI "Event.Object", "StateChanged", "siiva{sv}", detail, (int)active, 0,
                       "i", 0, 0);
}

static void child_changed(const accessible *a, bool added) {
    sd_bus_emit_signal(a->bridge->bus, a->parent->path, SPI "Event.Object", "ChildrenChanged", "siiva{sv}",
                       added ? "add" : "remove", a->index, 0, "(so)", a->bridge->unique, a->path, 0);
}

static void property_changed(const accessible *a, const char *detail, const char *value) {
    sd_bus_emit_signal(a->bridge->bus, a->path, SPI "Event.Object", "PropertyChange", "siiva{sv}", detail, 0, 0, "s",
                       value, 0);
}

static void state_changes(const accessible *a, uint32_t from, uint32_t to) {
    for (size_t j = 0; j < sizeof states / sizeof states[0]; j++) {
        if ((from ^ to) & states[j].flag) {
            state_changed(a, states[j].name, (to & states[j].flag) != 0);
        }
    }
    if (a->parent && ((from ^ to) & USH_ACCESS_SELECTED)) {
        sd_bus_emit_signal(a->bridge->bus, a->parent->path, SPI "Event.Object", "SelectionChanged", "siiva{sv}", "", 0,
                           0, "i", 0, 0);
    }
}

static bool same_place(const accessible *a, const accessible *other) {
    return other && !strcmp(a->path, other->path) && a->index == other->index &&
           !strcmp(a->parent->path, other->parent->path);
}

static void notify_changes(const snapshot *before, const snapshot *after) {
    for (size_t i = before->n; i > 1; i--) {
        const accessible *a = &before->nodes[i - 1];
        const accessible *next = lookup(after, a->id);
        if (!same_place(a, next)) {
            if (!next || strcmp(a->path, next->path)) {
                state_changes(a, a->flags & (USH_ACCESS_FOCUSED | USH_ACCESS_SELECTED), 0);
                state_changed(a, "defunct", true);
                sd_bus_emit_signal(a->bridge->bus, "/org/a11y/atspi/cache", SPI "Cache", "RemoveAccessible", "(so)",
                                   a->bridge->unique, a->path);
            }
            child_changed(a, false);
        }
    }
    for (size_t i = 0; i < after->n; i++) {
        const accessible *a = &after->nodes[i];
        const accessible *old = lookup(before, a->id);
        if (i && !same_place(a, old)) {
            child_changed(a, true);
        }
        if (!old || strcmp(a->path, old->path)) {
            state_changes(a, 0, a->flags & (USH_ACCESS_FOCUSED | USH_ACCESS_SELECTED));
            continue;
        }
        state_changes(a, old->flags, a->flags);
        if (strcmp(old->label, a->label)) {
            property_changed(a, "accessible-name", a->label);
        }
        if (strcmp(old->description, a->description)) {
            property_changed(a, "accessible-description", a->description);
        }
        if (old->x != a->x || old->y != a->y || old->w != a->w || old->h != a->h) {
            sd_bus_emit_signal(a->bridge->bus, a->path, SPI "Event.Object", "BoundsChanged", "siiva{sv}", "", 0, 0,
                               "(iiii)", a->x, a->y, a->w, a->h, 0);
        }
    }
}

bool ush_atspi_publish(ush_atspi *b, const ush_access_tree *tree) {
    if (!ush_atspi_active(b)) {
        return false;
    }
    snapshot next = {0};
    const ush_access_tree empty = {.application = b->current.n ? b->current.nodes[0].label : NULL};
    bool ok = build_snapshot(b, &next, tree ? tree : &empty);
    if (!ok) {
        clear_snapshot(&next);
        if (!build_snapshot(b, &next, &empty)) {
            clear_snapshot(&next);
        }
    }
    notify_changes(&b->current, &next);
    clear_snapshot(&b->current);
    b->current = next;
    return ok;
}

static bool has_action(const accessible *a) {
    return a->bridge->dispatch && (a->actions & USH_ACCESS_ACTIVATE);
}

static int find_object(sd_bus *bus, const char *path, const char *interface, void *data, void **found,
                       sd_bus_error *error) {
    (void)bus;
    (void)error;
    const ush_atspi *b = data;
    for (size_t i = 0; i < b->current.n; i++) {
        accessible *a = &b->current.nodes[i];
        if (strcmp(a->path, path)) {
            continue;
        }
        if ((!strcmp(interface, SPI "Application") && a->parent) ||
            (!strcmp(interface, SPI "Action") && !has_action(a))) {
            return 0;
        }
        *found = a;
        return 1;
    }
    return 0;
}

static int get_property(sd_bus *bus, const char *path, const char *interface, const char *key, sd_bus_message *reply,
                        void *data, sd_bus_error *error) {
    (void)bus;
    (void)path;
    (void)interface;
    (void)error;
    const accessible *a = data;
    const ush_atspi *b = a->bridge;
    if (!strcmp(key, "ChildCount")) {
        return sd_bus_message_append(reply, "i", a->count);
    }
    if (!strcmp(key, "Parent")) {
        return sd_bus_message_append(reply, "(so)", a->parent ? b->unique : b->desktop,
                                     a->parent ? a->parent->path : ROOT);
    }
    if (!strcmp(key, "Id")) {
        return sd_bus_message_append(reply, "i", b->app_id);
    }
    if (!strcmp(key, "NActions")) {
        return sd_bus_message_append(reply, "i", 1);
    }
    const char *value = "";
    if (!strcmp(key, "Name")) {
        value = a->label;
    } else if (!strcmp(key, "Description")) {
        value = a->description;
    } else if (!strcmp(key, "AccessibleId")) {
        value = (a->flags & USH_ACCESS_PROTECTED) ? "" : a->id;
    } else if (!strcmp(key, "ToolkitName")) {
        value = "Umber";
    } else if (!strcmp(key, "AtspiVersion")) {
        value = "2.1";
    }
    return sd_bus_message_append(reply, "s", value);
}

static int set_app_id(sd_bus *bus, const char *path, const char *interface, const char *key, sd_bus_message *value,
                      void *data, sd_bus_error *error) {
    (void)bus;
    (void)path;
    (void)interface;
    (void)key;
    (void)error;
    accessible *a = data;
    return sd_bus_message_read(value, "i", &a->bridge->app_id);
}

static int reply_children(sd_bus_message *m, const accessible *a) {
    sd_bus_message *reply = NULL;
    int rc = sd_bus_message_new_method_return(m, &reply);
    if (rc >= 0) {
        rc = sd_bus_message_open_container(reply, 'a', "(so)");
    }
    for (const accessible *child = a->first; child && rc >= 0; child = child->next) {
        rc = sd_bus_message_append(reply, "(so)", a->bridge->unique, child->path);
    }
    if (rc >= 0) {
        rc = sd_bus_message_close_container(reply);
    }
    if (rc >= 0) {
        rc = sd_bus_send(NULL, reply, NULL);
    }
    sd_bus_message_unref(reply);
    return rc;
}

static int reply_reference(sd_bus_message *m, const accessible *a) {
    return sd_bus_reply_method_return(m, "(so)", a ? a->bridge->unique : "", a ? a->path : NIL);
}

static int accessible_method(sd_bus_message *m, void *data, sd_bus_error *error) {
    (void)error;
    const accessible *a = data;
    const char *name = sd_bus_message_get_member(m);
    if (!strcmp(name, "GetChildren")) {
        return reply_children(m, a);
    }
    if (!strcmp(name, "GetChildAtIndex")) {
        int32_t index;
        if (sd_bus_message_read(m, "i", &index) < 0) {
            return -EINVAL;
        }
        const accessible *child = a->first;
        while (child && child->index != index) {
            child = child->next;
        }
        return reply_reference(m, child);
    }
    if (!strcmp(name, "GetIndexInParent")) {
        return sd_bus_reply_method_return(m, "i", a->index);
    }
    if (!strcmp(name, "GetApplication")) {
        return reply_reference(m, a->bridge->current.nodes);
    }
    if (!strcmp(name, "GetRole")) {
        return sd_bus_reply_method_return(m, "u", a->role->role);
    }
    if (!strcmp(name, "GetRoleName") || !strcmp(name, "GetLocalizedRoleName")) {
        return sd_bus_reply_method_return(m, "s", a->role->name);
    }
    if (!strcmp(name, "GetState")) {
        uint64_t bits = (UINT64_C(1) << ATSPI_STATE_VISIBLE) | (UINT64_C(1) << ATSPI_STATE_SHOWING);
        for (size_t i = 0; i < sizeof states / sizeof states[0]; i++) {
            if (a->flags & states[i].flag) {
                bits |= UINT64_C(1) << states[i].state;
            }
        }
        return sd_bus_reply_method_return(m, "au", 2, (uint32_t)bits, (uint32_t)(bits >> 32));
    }
    if (!strcmp(name, "GetInterfaces")) {
        if (!a->parent || has_action(a)) {
            return sd_bus_reply_method_return(m, "as", 3, SPI "Accessible", SPI "Component",
                                              a->parent ? SPI "Action" : SPI "Application");
        }
        return sd_bus_reply_method_return(m, "as", 2, SPI "Accessible", SPI "Component");
    }
    if (!strcmp(name, "GetRelationSet")) {
        return sd_bus_reply_method_return(m, "a(ua(so))", 0);
    }
    return sd_bus_reply_method_return(m, "a{ss}", 0);
}

static int invoke(sd_bus_message *m, const accessible *a, bool focus) {
    ush_atspi *b = a->bridge;
    const ush_access_request request = {
        .op = focus ? "act.focus" : "act.activate",
        .node = a->id,
        .revision = b->current.revision,
    };
    bool accepted = false;
    if (b->dispatch && (a->flags & USH_ACCESS_ENABLED) &&
        (a->actions & (focus ? USH_ACCESS_FOCUS : USH_ACCESS_ACTIVATE))) {
        b->called = true;
        accepted = b->dispatch(b->app, &request) == NULL;
    }
    return sd_bus_reply_method_return(m, "b", (int)accepted);
}

static int action_method(sd_bus_message *m, void *data, sd_bus_error *error) {
    (void)error;
    const char *name = sd_bus_message_get_member(m);
    if (!strcmp(name, "GetActions")) {
        return sd_bus_reply_method_return(m, "a(sss)", 1, "activate", "", "");
    }
    int32_t index;
    if (sd_bus_message_read(m, "i", &index) < 0) {
        return -EINVAL;
    }
    if (!strcmp(name, "DoAction")) {
        return index == 0 ? invoke(m, data, false) : sd_bus_reply_method_return(m, "b", 0);
    }
    bool label = !strcmp(name, "GetName") || !strcmp(name, "GetLocalizedName");
    return sd_bus_reply_method_return(m, "s", label && index == 0 ? "activate" : "");
}

static int32_t clamp_position(int64_t value) {
    return value < INT32_MIN ? INT32_MIN : value > INT32_MAX ? INT32_MAX : (int32_t)value;
}

static int component_method(sd_bus_message *m, void *data, sd_bus_error *error) {
    (void)error;
    const accessible *a = data;
    const char *name = sd_bus_message_get_member(m);
    if (!strcmp(name, "GrabFocus")) {
        return invoke(m, a, true);
    }
    if (!strcmp(name, "GetSize")) {
        return sd_bus_reply_method_return(m, "ii", a->w, a->h);
    }
    if (!strcmp(name, "GetLayer")) {
        return sd_bus_reply_method_return(
            m, "u", (uint32_t)(a->role->role == ATSPI_ROLE_FRAME ? ATSPI_LAYER_WINDOW : ATSPI_LAYER_WIDGET));
    }
    if (!strcmp(name, "GetAlpha")) {
        return sd_bus_reply_method_return(m, "d", 1.0);
    }
    int32_t px = 0, py = 0;
    uint32_t coords;
    bool hit = !strcmp(name, "Contains") || !strcmp(name, "GetAccessibleAtPoint");
    if ((hit && sd_bus_message_read(m, "ii", &px, &py) < 0) || sd_bus_message_read(m, "u", &coords) < 0 ||
        coords > ATSPI_COORD_TYPE_PARENT) {
        return -EINVAL;
    }
    int64_t dx = 0, dy = 0;
    if (coords == ATSPI_COORD_TYPE_SCREEN) {
        dx = a->bridge->origin_x;
        dy = a->bridge->origin_y;
    } else if (coords == ATSPI_COORD_TYPE_PARENT && a->parent) {
        dx = -(int64_t)a->parent->x;
        dy = -(int64_t)a->parent->y;
    }
    int32_t x = clamp_position(a->x + dx), y = clamp_position(a->y + dy);
    if (!strcmp(name, "GetPosition")) {
        return sd_bus_reply_method_return(m, "ii", x, y);
    }
    if (!hit) {
        return sd_bus_reply_method_return(m, "(iiii)", x, y, a->w, a->h);
    }
    int64_t wx = px - dx, wy = py - dy;
    for (const accessible *n = !strcmp(name, "Contains") ? a : a->last; n; n = n->prev) {
        bool inside = wx >= n->x && wy >= n->y && wx - n->x < n->w && wy - n->y < n->h;
        if (n == a) {
            return sd_bus_reply_method_return(m, "b", (int)inside);
        }
        if (inside) {
            return reply_reference(m, n);
        }
    }
    return reply_reference(m, NULL);
}

#define METHOD(name, in, out, fn) SD_BUS_METHOD(name, in, out, fn, SD_BUS_VTABLE_UNPRIVILEGED)
#define PROPERTY(name, type) SD_BUS_PROPERTY(name, type, get_property, 0, 0)
static const sd_bus_vtable accessible_table[] = {SD_BUS_VTABLE_START(0),
                                                 PROPERTY("Name", "s"),
                                                 PROPERTY("Description", "s"),
                                                 PROPERTY("Parent", "(so)"),
                                                 PROPERTY("ChildCount", "i"),
                                                 PROPERTY("Locale", "s"),
                                                 PROPERTY("AccessibleId", "s"),
                                                 METHOD("GetChildren", "", "a(so)", accessible_method),
                                                 METHOD("GetChildAtIndex", "i", "(so)", accessible_method),
                                                 METHOD("GetIndexInParent", "", "i", accessible_method),
                                                 METHOD("GetRole", "", "u", accessible_method),
                                                 METHOD("GetRoleName", "", "s", accessible_method),
                                                 METHOD("GetLocalizedRoleName", "", "s", accessible_method),
                                                 METHOD("GetState", "", "au", accessible_method),
                                                 METHOD("GetAttributes", "", "a{ss}", accessible_method),
                                                 METHOD("GetRelationSet", "", "a(ua(so))", accessible_method),
                                                 METHOD("GetApplication", "", "(so)", accessible_method),
                                                 METHOD("GetInterfaces", "", "as", accessible_method),
                                                 SD_BUS_VTABLE_END};
static const sd_bus_vtable action_table[] = {SD_BUS_VTABLE_START(0),
                                             PROPERTY("NActions", "i"),
                                             METHOD("GetName", "i", "s", action_method),
                                             METHOD("GetLocalizedName", "i", "s", action_method),
                                             METHOD("GetDescription", "i", "s", action_method),
                                             METHOD("GetKeyBinding", "i", "s", action_method),
                                             METHOD("GetActions", "", "a(sss)", action_method),
                                             METHOD("DoAction", "i", "b", action_method),
                                             SD_BUS_VTABLE_END};
static const sd_bus_vtable component_table[] = {SD_BUS_VTABLE_START(0),
                                                METHOD("GrabFocus", "", "b", component_method),
                                                METHOD("GetExtents", "u", "(iiii)", component_method),
                                                METHOD("GetPosition", "u", "ii", component_method),
                                                METHOD("GetSize", "", "ii", component_method),
                                                METHOD("GetLayer", "", "u", component_method),
                                                METHOD("GetAlpha", "", "d", component_method),
                                                METHOD("Contains", "iiu", "b", component_method),
                                                METHOD("GetAccessibleAtPoint", "iiu", "(so)", component_method),
                                                SD_BUS_VTABLE_END};
static const sd_bus_vtable app_table[] = {
    SD_BUS_VTABLE_START(0),
    PROPERTY("ToolkitName", "s"),
    PROPERTY("Version", "s"),
    PROPERTY("AtspiVersion", "s"),
    SD_BUS_WRITABLE_PROPERTY("Id", "i", get_property, set_app_id, 0, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_VTABLE_END};

static int get_items(sd_bus_message *m, void *data, sd_bus_error *error) {
    (void)data;
    (void)error;
    /* Clients query live objects on demand. No prefetched entries. */
    return sd_bus_reply_method_return(m, "a((so)(so)(so)iiassusau)", 0);
}

static const sd_bus_vtable cache_table[] = {SD_BUS_VTABLE_START(0),
                                            METHOD("GetItems", "", "a((so)(so)(so)iiassusau)", get_items),
                                            SD_BUS_SIGNAL("RemoveAccessible", "(so)", 0), SD_BUS_VTABLE_END};

/* Complete the initial Hello before invoking synchronous sd-bus helpers, whose
 * method deadlines do not cover authentication. */
static uint64_t now_usec(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000 + (uint64_t)t.tv_nsec / 1000;
}

static bool ready(sd_bus *bus) {
    const uint64_t deadline = now_usec() + 150000;
    while (sd_bus_is_ready(bus) <= 0) {
        int rc = sd_bus_process(bus, NULL);
        const uint64_t now = now_usec();
        if (rc < 0 || now >= deadline || (!rc && sd_bus_wait(bus, deadline - now) < 0)) {
            return false;
        }
    }
    return sd_bus_set_method_call_timeout(bus, 150000) >= 0;
}

static int handle_owner(sd_bus_message *m, void *data, sd_bus_error *error) {
    (void)m;
    (void)error;
    ush_atspi *b = data;
    b->owner_changed = true;
    return 0;
}

#define DBUS "org.freedesktop.DBus"
#define WATCH(name) "type='signal',sender='" DBUS "',interface='" DBUS "',member='NameOwnerChanged',arg0='" name "'"

/* Address only an existing owner. A service exiting between discovery and
 * the call must not trigger activation or target a replacement owner. */
static char *owner(ush_atspi *b, const char *name) {
    sd_bus_message *reply = NULL;
    const char *unique;
    char *result = NULL;
    if (sd_bus_call_method(b->bus, DBUS, "/org/freedesktop/DBus", DBUS, "GetNameOwner", NULL, &reply, "s", name) >= 0 &&
        sd_bus_message_read(reply, "s", &unique) > 0) {
        result = strdup(unique);
    }
    sd_bus_message_unref(reply);
    return result;
}

static bool attach_bus(ush_atspi *b, const char *address) {
    sd_bus *bus = NULL;
    if (sd_bus_new(&bus) < 0 || sd_bus_set_address(bus, address) < 0 || sd_bus_set_bus_client(bus, 1) < 0 ||
        sd_bus_start(bus) < 0 || !ready(bus) ||
        sd_bus_add_match(bus, NULL, WATCH(SPI "Registry"), handle_owner, b) < 0 ||
        sd_bus_add_fallback_vtable(bus, NULL, OBJECTS, SPI "Accessible", accessible_table, find_object, b) < 0 ||
        sd_bus_add_fallback_vtable(bus, NULL, OBJECTS, SPI "Action", action_table, find_object, b) < 0 ||
        sd_bus_add_fallback_vtable(bus, NULL, OBJECTS, SPI "Application", app_table, find_object, b) < 0 ||
        sd_bus_add_fallback_vtable(bus, NULL, OBJECTS, SPI "Component", component_table, find_object, b) < 0 ||
        sd_bus_add_object_vtable(bus, NULL, "/org/a11y/atspi/cache", SPI "Cache", cache_table, b) < 0 ||
        sd_bus_get_unique_name(bus, &b->unique) < 0) {
        sd_bus_close_unref(bus);
        return false;
    }
    sd_bus_close_unref(b->bus);
    b->bus = bus;
    return true;
}

static bool discover(ush_atspi *b, const char *service) {
    sd_bus_message *reply = NULL;
    const char *address;
    bool ok =
        sd_bus_call_method(b->bus, service, "/org/a11y/bus", "org.a11y.Bus", "GetAddress", NULL, &reply, "") >= 0 &&
        sd_bus_message_read(reply, "s", &address) > 0 && attach_bus(b, address);
    sd_bus_message_unref(reply);
    return ok;
}

static bool register_app(ush_atspi *b, const char *registry) {
    sd_bus_message *reply = NULL;
    const char *desktop, *path;
    bool ok =
        sd_bus_call_method(b->bus, registry, ROOT, SPI "Socket", "Embed", NULL, &reply, "(so)", b->unique, ROOT) >= 0 &&
        sd_bus_message_read(reply, "(so)", &desktop, &path) > 0 && !strcmp(path, ROOT);
    if (ok) {
        b->desktop = strdup(desktop);
    }
    sd_bus_message_unref(reply);
    return b->desktop != NULL;
}

static void refresh(ush_atspi *b) {
    b->owner_changed = false;
    if (!b->unique) {
        char *service = owner(b, "org.a11y.Bus");
        bool found = service && discover(b, service);
        free(service);
        if (!found) {
            return;
        }
    }
    char *registry = owner(b, SPI "Registry");
    if (b->desktop && registry && !strcmp(registry, b->desktop)) {
        free(registry);
        return;
    }
    if (b->desktop) {
        clear_snapshot(&b->current);
        free(b->desktop);
        b->desktop = NULL;
    }
    if (registry && register_app(b, registry)) {
        ush_atspi_publish(b, NULL);
    }
    free(registry);
}

bool ush_atspi_active(const ush_atspi *b) {
    return b && b->bus && b->desktop;
}

ush_atspi *ush_atspi_open(ush_access_dispatch dispatch, void *app) {
    ush_atspi *b = calloc(1, sizeof *b);
    if (!b) {
        return NULL;
    }
    b->dispatch = dispatch;
    b->app = app;
    const char *address = getenv("AT_SPI_BUS_ADDRESS");
    bool ok = address && *address ? attach_bus(b, address)
                                  : sd_bus_open_user(&b->bus) >= 0 && ready(b->bus) &&
                                        sd_bus_add_match(b->bus, NULL, WATCH("org.a11y.Bus"), handle_owner, b) >= 0;
    if (!ok) {
        ush_atspi_close(b);
        return NULL;
    }
    refresh(b);
    return b;
}

void ush_atspi_set_origin(ush_atspi *b, int32_t x, int32_t y) {
    if (b) {
        b->origin_x = x;
        b->origin_y = y;
    }
}

int ush_atspi_fd(const ush_atspi *b) {
    return b && b->bus ? sd_bus_get_fd(b->bus) : -1;
}

bool ush_atspi_pump(ush_atspi *b) {
    if (!b || !b->bus) {
        return false;
    }
    b->called = false;
    for (int i = 0; i < 32; i++) {
        int rc = sd_bus_process(b->bus, NULL);
        if (rc < 0) {
            b->bus = sd_bus_close_unref(b->bus);
            return false;
        }
        if (b->owner_changed) {
            refresh(b);
            return true;
        }
        if (b->called || !rc) {
            return b->called;
        }
    }
    return true;
}

void ush_atspi_close(ush_atspi *b) {
    if (b) {
        sd_bus_close_unref(b->bus);
        clear_snapshot(&b->current);
        free(b->desktop);
        free(b);
    }
}

#else

bool ush_atspi_active(const ush_atspi *b) {
    (void)b;
    return false;
}

ush_atspi *ush_atspi_open(ush_access_dispatch dispatch, void *app) {
    (void)dispatch;
    (void)app;
    return NULL;
}

bool ush_atspi_publish(ush_atspi *b, const ush_access_tree *tree) {
    (void)b;
    (void)tree;
    return false;
}

void ush_atspi_set_origin(ush_atspi *b, int32_t x, int32_t y) {
    (void)b;
    (void)x;
    (void)y;
}

int ush_atspi_fd(const ush_atspi *b) {
    (void)b;
    return -1;
}

bool ush_atspi_pump(ush_atspi *b) {
    (void)b;
    return false;
}

void ush_atspi_close(ush_atspi *b) {
    (void)b;
}

#endif
