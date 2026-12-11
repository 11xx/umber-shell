#define _POSIX_C_SOURCE 200809L

#include "ush_plat_internal.h"

#include <stdlib.h>
#include <string.h>

#if defined(USH_HAVE_SDBUS) && USH_HAVE_SDBUS

#include <systemd/sd-bus.h>

enum {
    TRAY_CALL_TIMEOUT_USEC = 250000,
    TRAY_MAX_PUMP_ITERS = 256,
};

typedef struct owned_menu_item {
    int32_t id;
    char *label;
    bool is_separator;
    bool enabled;
    bool visible;
} owned_menu_item;

struct ush_tray {
    sd_bus *bus;
    sd_bus_slot *sni_slot;
    sd_bus_slot *menu_slot;
    sd_bus_slot *watcher_slot;
    sd_bus_slot *host_reg_slot;
    sd_bus_slot *host_unreg_slot;
    sd_bus_slot *item_unreg_slot;

    char *app_id;
    char *title;
    char *category;
    char *icon_name;
    char *status;
    char *tooltip_title;
    char *tooltip_subtitle;

    unsigned char *icon_argb;
    int32_t icon_width;
    int32_t icon_height;

    owned_menu_item *items;
    size_t item_count;
    uint32_t menu_revision;

    bool watcher_owned;
    bool host_registered;
    bool registered;
    bool need_reregister;
    bool need_host_check;

    ush_tray_event *events;
    size_t event_head;
    size_t event_count;
    size_t event_cap;
};

static void free_menu_items(owned_menu_item *items, size_t count) {
    if (items == NULL) {
        return;
    }
    for (size_t i = 0U; i < count; i++) {
        free(items[i].label);
    }
    free(items);
}

static void free_strv(char **v) {
    if (v == NULL) {
        return;
    }
    for (size_t i = 0U; v[i] != NULL; i++) {
        free(v[i]);
    }
    free(v);
}

static void enqueue_event(ush_tray *t, ush_tray_event ev) {
    if (t == NULL || ev.kind == USH_TRAY_EVENT_NONE) {
        return;
    }
    if (t->event_count >= t->event_cap) {
        size_t ncap = (t->event_cap == 0U) ? 16U : t->event_cap * 2U;
        if (ncap > SIZE_MAX / sizeof *t->events) {
            return;
        }
        ush_tray_event *buf = malloc(ncap * sizeof *buf);
        if (buf == NULL) {
            return;
        }
        for (size_t i = 0U; i < t->event_count; i++) {
            buf[i] = t->events[(t->event_head + i) % t->event_cap];
        }
        free(t->events);
        t->events = buf;
        t->event_head = 0U;
        t->event_cap = ncap;
    }
    size_t tail = (t->event_head + t->event_count) % t->event_cap;
    t->events[tail] = ev;
    t->event_count++;
}

static bool dequeue_event(ush_tray *t, ush_tray_event *out) {
    if (t == NULL || t->event_count == 0U) {
        return false;
    }
    *out = t->events[t->event_head];
    t->event_head = (t->event_head + 1U) % t->event_cap;
    t->event_count--;
    return true;
}

static const owned_menu_item *find_menu_item(const ush_tray *t, int32_t id) {
    for (size_t i = 0U; i < t->item_count; i++) {
        if (t->items[i].id == id) {
            return &t->items[i];
        }
    }
    return NULL;
}

static int sni_get_category(sd_bus *bus, const char *path, const char *iface, const char *prop, sd_bus_message *reply,
                            void *userdata, sd_bus_error *err) {
    (void)bus;
    (void)path;
    (void)iface;
    (void)prop;
    (void)err;
    const ush_tray *t = userdata;
    return sd_bus_message_append(reply, "s", t->category != NULL ? t->category : "ApplicationStatus");
}

static int sni_get_id(sd_bus *bus, const char *path, const char *iface, const char *prop, sd_bus_message *reply,
                      void *userdata, sd_bus_error *err) {
    (void)bus;
    (void)path;
    (void)iface;
    (void)prop;
    (void)err;
    const ush_tray *t = userdata;
    return sd_bus_message_append(reply, "s", t->app_id != NULL ? t->app_id : "");
}

static int sni_get_title(sd_bus *bus, const char *path, const char *iface, const char *prop, sd_bus_message *reply,
                         void *userdata, sd_bus_error *err) {
    (void)bus;
    (void)path;
    (void)iface;
    (void)prop;
    (void)err;
    const ush_tray *t = userdata;
    return sd_bus_message_append(reply, "s", t->title != NULL ? t->title : "");
}

static int sni_get_status(sd_bus *bus, const char *path, const char *iface, const char *prop, sd_bus_message *reply,
                          void *userdata, sd_bus_error *err) {
    (void)bus;
    (void)path;
    (void)iface;
    (void)prop;
    (void)err;
    const ush_tray *t = userdata;
    return sd_bus_message_append(reply, "s", (t->status != NULL && t->status[0] != '\0') ? t->status : "Active");
}

static int sni_get_window_id(sd_bus *bus, const char *path, const char *iface, const char *prop, sd_bus_message *reply,
                             void *userdata, sd_bus_error *err) {
    (void)bus;
    (void)path;
    (void)iface;
    (void)prop;
    (void)userdata;
    (void)err;
    return sd_bus_message_append(reply, "i", (int32_t)0);
}

static int sni_get_icon_name(sd_bus *bus, const char *path, const char *iface, const char *prop, sd_bus_message *reply,
                             void *userdata, sd_bus_error *err) {
    (void)bus;
    (void)path;
    (void)iface;
    (void)prop;
    (void)err;
    const ush_tray *t = userdata;
    return sd_bus_message_append(reply, "s", t->icon_name != NULL ? t->icon_name : "");
}

static int sni_get_empty_str(sd_bus *bus, const char *path, const char *iface, const char *prop, sd_bus_message *reply,
                             void *userdata, sd_bus_error *err) {
    (void)bus;
    (void)path;
    (void)iface;
    (void)prop;
    (void)userdata;
    (void)err;
    return sd_bus_message_append(reply, "s", "");
}

static int sni_get_item_is_menu(sd_bus *bus, const char *path, const char *iface, const char *prop,
                                sd_bus_message *reply, void *userdata, sd_bus_error *err) {
    (void)bus;
    (void)path;
    (void)iface;
    (void)prop;
    (void)userdata;
    (void)err;
    return sd_bus_message_append(reply, "b", 0);
}

static int sni_get_menu_path(sd_bus *bus, const char *path, const char *iface, const char *prop, sd_bus_message *reply,
                             void *userdata, sd_bus_error *err) {
    (void)bus;
    (void)path;
    (void)iface;
    (void)prop;
    (void)userdata;
    (void)err;
    return sd_bus_message_append(reply, "o", "/MenuBar");
}

static int sni_get_icon_pixmap(sd_bus *bus, const char *path, const char *iface, const char *prop,
                               sd_bus_message *reply, void *userdata, sd_bus_error *err) {
    (void)bus;
    (void)path;
    (void)iface;
    (void)prop;
    (void)err;
    const ush_tray *t = userdata;
    int r = sd_bus_message_open_container(reply, 'a', "(iiay)");
    if (r < 0) {
        return r;
    }
    if (t->icon_argb != NULL && t->icon_width > 0 && t->icon_height > 0) {
        size_t bytes = (size_t)t->icon_width * (size_t)t->icon_height * 4U;
        r = sd_bus_message_open_container(reply, 'r', "iiay");
        if (r >= 0) {
            r = sd_bus_message_append(reply, "ii", t->icon_width, t->icon_height);
        }
        if (r >= 0) {
            r = sd_bus_message_append_array(reply, 'y', t->icon_argb, bytes);
        }
        if (r >= 0) {
            r = sd_bus_message_close_container(reply);
        }
    }
    if (r < 0) {
        return r;
    }
    return sd_bus_message_close_container(reply);
}

static int sni_get_empty_pixmap(sd_bus *bus, const char *path, const char *iface, const char *prop,
                                sd_bus_message *reply, void *userdata, sd_bus_error *err) {
    (void)bus;
    (void)path;
    (void)iface;
    (void)prop;
    (void)userdata;
    (void)err;
    int r = sd_bus_message_open_container(reply, 'a', "(iiay)");
    if (r < 0) {
        return r;
    }
    return sd_bus_message_close_container(reply);
}

static int sni_get_tooltip(sd_bus *bus, const char *path, const char *iface, const char *prop, sd_bus_message *reply,
                           void *userdata, sd_bus_error *err) {
    (void)bus;
    (void)path;
    (void)iface;
    (void)prop;
    (void)err;
    const ush_tray *t = userdata;
    int r = sd_bus_message_open_container(reply, 'r', "sa(iiay)ss");
    if (r >= 0) {
        r = sd_bus_message_append(reply, "s", "");
    }
    if (r >= 0) {
        r = sd_bus_message_open_container(reply, 'a', "(iiay)");
    }
    if (r >= 0) {
        r = sd_bus_message_close_container(reply);
    }
    if (r >= 0) {
        r = sd_bus_message_append(reply, "ss", t->tooltip_title != NULL ? t->tooltip_title : "",
                                  t->tooltip_subtitle != NULL ? t->tooltip_subtitle : "");
    }
    if (r >= 0) {
        r = sd_bus_message_close_container(reply);
    }
    return r;
}

static int sni_method_noop_xy(sd_bus_message *m, void *userdata, sd_bus_error *err) {
    (void)userdata;
    (void)err;
    int32_t x = 0;
    int32_t y = 0;
    int r = sd_bus_message_read(m, "ii", &x, &y);
    return r < 0 ? r : sd_bus_reply_method_return(m, "");
}

static int sni_method_provide_token(sd_bus_message *m, void *userdata, sd_bus_error *err) {
    (void)userdata;
    (void)err;
    const char *token = NULL;
    int r = sd_bus_message_read(m, "s", &token);
    return r < 0 ? r : sd_bus_reply_method_return(m, "");
}

static int sni_method_activate(sd_bus_message *m, void *userdata, sd_bus_error *err) {
    (void)err;
    ush_tray *t = userdata;
    int32_t x = 0;
    int32_t y = 0;
    int r = sd_bus_message_read(m, "ii", &x, &y);
    if (r < 0) {
        return r;
    }
    enqueue_event(t, (ush_tray_event){.kind = USH_TRAY_EVENT_ACTIVATE});
    return sd_bus_reply_method_return(m, "");
}

static int sni_method_secondary_activate(sd_bus_message *m, void *userdata, sd_bus_error *err) {
    (void)err;
    ush_tray *t = userdata;
    int32_t x = 0;
    int32_t y = 0;
    int r = sd_bus_message_read(m, "ii", &x, &y);
    if (r < 0) {
        return r;
    }
    enqueue_event(t, (ush_tray_event){.kind = USH_TRAY_EVENT_SECONDARY_ACTIVATE});
    return sd_bus_reply_method_return(m, "");
}

static int sni_method_scroll(sd_bus_message *m, void *userdata, sd_bus_error *err) {
    (void)err;
    ush_tray *t = userdata;
    int32_t delta = 0;
    const char *orientation = NULL;
    int r = sd_bus_message_read(m, "is", &delta, &orientation);
    if (r < 0) {
        return r;
    }
    bool horiz = (orientation != NULL && strcmp(orientation, "horizontal") == 0);
    enqueue_event(t, (ush_tray_event){
                         .kind = USH_TRAY_EVENT_SCROLL,
                         .scroll_delta = delta,
                         .scroll_horizontal = horiz,
                     });
    return sd_bus_reply_method_return(m, "");
}

static bool want_prop(char *const *names, const char *name) {
    if (names == NULL || names[0] == NULL) {
        return true;
    }
    for (size_t i = 0U; names[i] != NULL; i++) {
        if (strcmp(names[i], name) == 0) {
            return true;
        }
    }
    return false;
}

static int append_menu_props(sd_bus_message *reply, const ush_tray *t, int32_t id, char *const *prop_names) {
    int r = sd_bus_message_open_container(reply, 'a', "{sv}");
    if (r < 0) {
        return r;
    }
    if (id == 0) {
        if (want_prop(prop_names, "children-display")) {
            r = sd_bus_message_append(reply, "{sv}", "children-display", "s", "submenu");
        }
    } else {
        const owned_menu_item *it = find_menu_item(t, id);
        if (it != NULL) {
            if (it->is_separator) {
                if (r >= 0 && want_prop(prop_names, "type")) {
                    r = sd_bus_message_append(reply, "{sv}", "type", "s", "separator");
                }
                if (r >= 0 && want_prop(prop_names, "visible")) {
                    r = sd_bus_message_append(reply, "{sv}", "visible", "b", it->visible ? 1 : 0);
                }
            } else {
                if (r >= 0 && want_prop(prop_names, "label")) {
                    r = sd_bus_message_append(reply, "{sv}", "label", "s", it->label != NULL ? it->label : "");
                }
                if (r >= 0 && want_prop(prop_names, "enabled")) {
                    r = sd_bus_message_append(reply, "{sv}", "enabled", "b", it->enabled ? 1 : 0);
                }
                if (r >= 0 && want_prop(prop_names, "visible")) {
                    r = sd_bus_message_append(reply, "{sv}", "visible", "b", it->visible ? 1 : 0);
                }
            }
        }
    }
    if (r < 0) {
        return r;
    }
    return sd_bus_message_close_container(reply);
}

static int append_menu_node(sd_bus_message *reply, const ush_tray *t, int32_t id, int32_t depth,
                            char *const *prop_names) {
    int r = sd_bus_message_open_container(reply, 'r', "ia{sv}av");
    if (r >= 0) {
        r = sd_bus_message_append(reply, "i", id);
    }
    if (r >= 0) {
        r = append_menu_props(reply, t, id, prop_names);
    }
    if (r >= 0) {
        r = sd_bus_message_open_container(reply, 'a', "v");
    }
    if (r >= 0 && id == 0 && depth != 0) {
        int32_t next_depth = depth > 0 ? (depth - 1) : -1;
        for (size_t i = 0U; i < t->item_count && r >= 0; i++) {
            r = sd_bus_message_open_container(reply, 'v', "(ia{sv}av)");
            if (r >= 0) {
                r = append_menu_node(reply, t, t->items[i].id, next_depth, prop_names);
            }
            if (r >= 0) {
                r = sd_bus_message_close_container(reply);
            }
        }
    }
    if (r >= 0) {
        r = sd_bus_message_close_container(reply);
    }
    if (r >= 0) {
        r = sd_bus_message_close_container(reply);
    }
    return r;
}

static int menu_get_version(sd_bus *bus, const char *path, const char *iface, const char *prop, sd_bus_message *reply,
                            void *userdata, sd_bus_error *err) {
    (void)bus;
    (void)path;
    (void)iface;
    (void)prop;
    (void)userdata;
    (void)err;
    return sd_bus_message_append(reply, "u", (uint32_t)3U);
}

static int menu_get_text_dir(sd_bus *bus, const char *path, const char *iface, const char *prop, sd_bus_message *reply,
                             void *userdata, sd_bus_error *err) {
    (void)bus;
    (void)path;
    (void)iface;
    (void)prop;
    (void)userdata;
    (void)err;
    return sd_bus_message_append(reply, "s", "ltr");
}

static int menu_get_status(sd_bus *bus, const char *path, const char *iface, const char *prop, sd_bus_message *reply,
                           void *userdata, sd_bus_error *err) {
    (void)bus;
    (void)path;
    (void)iface;
    (void)prop;
    (void)userdata;
    (void)err;
    return sd_bus_message_append(reply, "s", "normal");
}

static int menu_get_icon_theme_path(sd_bus *bus, const char *path, const char *iface, const char *prop,
                                    sd_bus_message *reply, void *userdata, sd_bus_error *err) {
    (void)bus;
    (void)path;
    (void)iface;
    (void)prop;
    (void)userdata;
    (void)err;
    int r = sd_bus_message_open_container(reply, 'a', "s");
    return r < 0 ? r : sd_bus_message_close_container(reply);
}

static int menu_method_get_layout(sd_bus_message *m, void *userdata, sd_bus_error *err) {
    (void)err;
    const ush_tray *t = userdata;
    int32_t parent_id = 0;
    int32_t depth = -1;
    char **prop_names = NULL;
    int r = sd_bus_message_read(m, "ii", &parent_id, &depth);
    if (r < 0) {
        return r;
    }
    r = sd_bus_message_read_strv(m, &prop_names);
    if (r < 0) {
        return r;
    }
    sd_bus_message *reply = NULL;
    r = sd_bus_message_new_method_return(m, &reply);
    if (r >= 0) {
        int32_t node_id = (parent_id == 0 || find_menu_item(t, parent_id) != NULL) ? parent_id : 0;
        r = sd_bus_message_append(reply, "u", t->menu_revision);
        if (r >= 0) {
            r = append_menu_node(reply, t, node_id, depth, prop_names);
        }
        if (r >= 0) {
            r = sd_bus_send(sd_bus_message_get_bus(m), reply, NULL);
        }
        sd_bus_message_unref(reply);
    }
    free_strv(prop_names);
    return r >= 0 ? 1 : r;
}

static int menu_method_get_group_props(sd_bus_message *m, void *userdata, sd_bus_error *err) {
    (void)err;
    const ush_tray *t = userdata;
    const void *ids_raw = NULL;
    size_t ids_bytes = 0U;
    char **prop_names = NULL;
    int r = sd_bus_message_read_array(m, 'i', &ids_raw, &ids_bytes);
    if (r < 0) {
        return r;
    }
    r = sd_bus_message_read_strv(m, &prop_names);
    if (r < 0) {
        return r;
    }
    sd_bus_message *reply = NULL;
    r = sd_bus_message_new_method_return(m, &reply);
    if (r >= 0) {
        r = sd_bus_message_open_container(reply, 'a', "(ia{sv})");
        size_t n_ids = ids_bytes / sizeof(int32_t);
        const unsigned char *bytes = ids_raw;
        for (size_t i = 0U; i < n_ids && r >= 0; i++) {
            int32_t id = 0;
            memcpy(&id, bytes + i * sizeof id, sizeof id);
            if (id != 0 && find_menu_item(t, id) == NULL) {
                continue;
            }
            r = sd_bus_message_open_container(reply, 'r', "ia{sv}");
            if (r >= 0) {
                r = sd_bus_message_append(reply, "i", id);
            }
            if (r >= 0) {
                r = append_menu_props(reply, t, id, prop_names);
            }
            if (r >= 0) {
                r = sd_bus_message_close_container(reply);
            }
        }
        if (r >= 0) {
            r = sd_bus_message_close_container(reply);
        }
        if (r >= 0) {
            r = sd_bus_send(sd_bus_message_get_bus(m), reply, NULL);
        }
        sd_bus_message_unref(reply);
    }
    free_strv(prop_names);
    return r >= 0 ? 1 : r;
}

static int menu_method_get_property(sd_bus_message *m, void *userdata, sd_bus_error *err) {
    (void)err;
    const ush_tray *t = userdata;
    int32_t id = 0;
    const char *name = NULL;
    int r = sd_bus_message_read(m, "is", &id, &name);
    if (r < 0) {
        return r;
    }
    if (id == 0 && name != NULL && strcmp(name, "children-display") == 0) {
        return sd_bus_reply_method_return(m, "v", "s", "submenu");
    }
    const owned_menu_item *it = find_menu_item(t, id);
    if (it != NULL && name != NULL) {
        if (it->is_separator && strcmp(name, "type") == 0) {
            return sd_bus_reply_method_return(m, "v", "s", "separator");
        }
        if (!it->is_separator && strcmp(name, "label") == 0) {
            return sd_bus_reply_method_return(m, "v", "s", it->label != NULL ? it->label : "");
        }
        if (!it->is_separator && strcmp(name, "enabled") == 0) {
            return sd_bus_reply_method_return(m, "v", "b", it->enabled ? 1 : 0);
        }
        if (strcmp(name, "visible") == 0) {
            return sd_bus_reply_method_return(m, "v", "b", it->visible ? 1 : 0);
        }
    }
    return sd_bus_reply_method_errorf(m, SD_BUS_ERROR_UNKNOWN_PROPERTY, "Unknown menu property");
}

static int menu_method_event(sd_bus_message *m, void *userdata, sd_bus_error *err) {
    (void)err;
    ush_tray *t = userdata;
    int32_t id = 0;
    const char *event_id = NULL;
    uint32_t ts = 0U;
    int r = sd_bus_message_read(m, "is", &id, &event_id);
    if (r >= 0) {
        r = sd_bus_message_skip(m, "v");
    }
    if (r >= 0) {
        r = sd_bus_message_read(m, "u", &ts);
    }
    if (r < 0) {
        return r;
    }
    if (event_id != NULL && strcmp(event_id, "clicked") == 0 && find_menu_item(t, id) != NULL) {
        enqueue_event(t, (ush_tray_event){.kind = USH_TRAY_EVENT_MENU_CLICK, .menu_item_id = id});
    }
    return sd_bus_reply_method_return(m, "");
}

static int menu_method_event_group(sd_bus_message *m, void *userdata, sd_bus_error *err) {
    (void)err;
    ush_tray *t = userdata;
    int r = sd_bus_message_enter_container(m, 'a', "(isvu)");
    if (r < 0) {
        return r;
    }
    while ((r = sd_bus_message_enter_container(m, 'r', "isvu")) > 0) {
        int32_t id = 0;
        const char *event_id = NULL;
        uint32_t ts = 0U;
        r = sd_bus_message_read(m, "is", &id, &event_id);
        if (r >= 0) {
            r = sd_bus_message_skip(m, "v");
        }
        if (r >= 0) {
            r = sd_bus_message_read(m, "u", &ts);
        }
        if (r >= 0) {
            r = sd_bus_message_exit_container(m);
        }
        if (r < 0) {
            return r;
        }
        if (event_id != NULL && strcmp(event_id, "clicked") == 0 && find_menu_item(t, id) != NULL) {
            enqueue_event(t, (ush_tray_event){.kind = USH_TRAY_EVENT_MENU_CLICK, .menu_item_id = id});
        }
    }
    if (r < 0) {
        return r;
    }
    r = sd_bus_message_exit_container(m);
    if (r < 0) {
        return r;
    }
    sd_bus_message *reply = NULL;
    r = sd_bus_message_new_method_return(m, &reply);
    if (r >= 0) {
        r = sd_bus_message_open_container(reply, 'a', "i");
        if (r >= 0) {
            r = sd_bus_message_close_container(reply);
        }
        if (r >= 0) {
            r = sd_bus_send(sd_bus_message_get_bus(m), reply, NULL);
        }
        sd_bus_message_unref(reply);
    }
    return r >= 0 ? 1 : r;
}

static int menu_method_about_to_show(sd_bus_message *m, void *userdata, sd_bus_error *err) {
    (void)userdata;
    (void)err;
    int32_t id = 0;
    int r = sd_bus_message_read(m, "i", &id);
    return r < 0 ? r : sd_bus_reply_method_return(m, "b", 0);
}

static int menu_method_about_to_show_group(sd_bus_message *m, void *userdata, sd_bus_error *err) {
    (void)userdata;
    (void)err;
    int r = sd_bus_message_skip(m, "ai");
    if (r < 0) {
        return r;
    }
    sd_bus_message *reply = NULL;
    r = sd_bus_message_new_method_return(m, &reply);
    if (r >= 0) {
        r = sd_bus_message_open_container(reply, 'a', "i");
        if (r >= 0) {
            r = sd_bus_message_close_container(reply);
        }
        if (r >= 0) {
            r = sd_bus_message_open_container(reply, 'a', "i");
        }
        if (r >= 0) {
            r = sd_bus_message_close_container(reply);
        }
        if (r >= 0) {
            r = sd_bus_send(sd_bus_message_get_bus(m), reply, NULL);
        }
        sd_bus_message_unref(reply);
    }
    return r >= 0 ? 1 : r;
}

static const sd_bus_vtable SNI_VTABLE[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_PROPERTY("Category", "s", sni_get_category, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("Id", "s", sni_get_id, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("Title", "s", sni_get_title, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("Status", "s", sni_get_status, 0, 0),
    SD_BUS_PROPERTY("WindowId", "i", sni_get_window_id, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("IconThemePath", "s", sni_get_empty_str, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("Menu", "o", sni_get_menu_path, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("ItemIsMenu", "b", sni_get_item_is_menu, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("IconName", "s", sni_get_icon_name, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("IconPixmap", "a(iiay)", sni_get_icon_pixmap, 0, 0),
    SD_BUS_PROPERTY("OverlayIconName", "s", sni_get_empty_str, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("OverlayIconPixmap", "a(iiay)", sni_get_empty_pixmap, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("AttentionIconName", "s", sni_get_empty_str, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("AttentionIconPixmap", "a(iiay)", sni_get_empty_pixmap, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("AttentionMovieName", "s", sni_get_empty_str, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("ToolTip", "(sa(iiay)ss)", sni_get_tooltip, 0, 0),
    SD_BUS_METHOD("ProvideXdgActivationToken", "s", "", sni_method_provide_token, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("ContextMenu", "ii", "", sni_method_noop_xy, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("Activate", "ii", "", sni_method_activate, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("SecondaryActivate", "ii", "", sni_method_secondary_activate, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("Scroll", "is", "", sni_method_scroll, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_SIGNAL("NewTitle", "", 0),
    SD_BUS_SIGNAL("NewIcon", "", 0),
    SD_BUS_SIGNAL("NewMenu", "", 0),
    SD_BUS_SIGNAL("NewToolTip", "", 0),
    SD_BUS_SIGNAL("NewStatus", "s", 0),
    SD_BUS_VTABLE_END,
};

static const sd_bus_vtable DBUSMENU_VTABLE[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_PROPERTY("Version", "u", menu_get_version, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("TextDirection", "s", menu_get_text_dir, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("Status", "s", menu_get_status, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("IconThemePath", "as", menu_get_icon_theme_path, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_METHOD("GetLayout", "iias", "u(ia{sv}av)", menu_method_get_layout, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("GetGroupProperties", "aias", "a(ia{sv})", menu_method_get_group_props, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("GetProperty", "is", "v", menu_method_get_property, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("Event", "isvu", "", menu_method_event, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("EventGroup", "a(isvu)", "ai", menu_method_event_group, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("AboutToShow", "i", "b", menu_method_about_to_show, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("AboutToShowGroup", "ai", "aiai", menu_method_about_to_show_group, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_SIGNAL("ItemsPropertiesUpdated", "a(ia{sv})a(ias)", 0),
    SD_BUS_SIGNAL("LayoutUpdated", "ui", 0),
    SD_BUS_SIGNAL("ItemActivationRequested", "iu", 0),
    SD_BUS_VTABLE_END,
};

static bool query_watcher_owned(ush_tray *t) {
    sd_bus_message *call = NULL;
    sd_bus_message *reply = NULL;
    int r = sd_bus_message_new_method_call(t->bus, &call, "org.freedesktop.DBus", "/org/freedesktop/DBus",
                                           "org.freedesktop.DBus", "NameHasOwner");
    if (r >= 0) {
        r = sd_bus_message_append(call, "s", "org.kde.StatusNotifierWatcher");
    }
    if (r >= 0) {
        r = sd_bus_call(t->bus, call, (uint64_t)TRAY_CALL_TIMEOUT_USEC, NULL, &reply);
    }
    sd_bus_message_unref(call);
    int owned = 0;
    if (r >= 0 && reply != NULL) {
        if (sd_bus_message_read(reply, "b", &owned) < 0) {
            owned = 0;
        }
    }
    sd_bus_message_unref(reply);
    return owned != 0;
}

static bool query_host_registered(ush_tray *t) {
    sd_bus_message *call = NULL;
    sd_bus_message *reply = NULL;
    int r = sd_bus_message_new_method_call(t->bus, &call, "org.kde.StatusNotifierWatcher", "/StatusNotifierWatcher",
                                           "org.freedesktop.DBus.Properties", "Get");
    if (r >= 0) {
        r = sd_bus_message_append(call, "ss", "org.kde.StatusNotifierWatcher", "IsStatusNotifierHostRegistered");
    }
    if (r >= 0) {
        r = sd_bus_call(t->bus, call, (uint64_t)TRAY_CALL_TIMEOUT_USEC, NULL, &reply);
    }
    sd_bus_message_unref(call);
    int host_reg = 0;
    if (r >= 0 && reply != NULL && sd_bus_message_enter_container(reply, 'v', "b") >= 0) {
        if (sd_bus_message_read(reply, "b", &host_reg) < 0) {
            host_reg = 0;
        }
        (void)sd_bus_message_exit_container(reply);
    }
    sd_bus_message_unref(reply);
    return host_reg != 0;
}

static void tray_try_register(ush_tray *t) {
    if (t->bus == NULL) {
        return;
    }
    t->watcher_owned = query_watcher_owned(t);
    if (!t->watcher_owned) {
        t->host_registered = false;
        t->registered = false;
        return;
    }
    t->host_registered = query_host_registered(t);
    const char *unique_name = NULL;
    if (sd_bus_get_unique_name(t->bus, &unique_name) < 0 || unique_name == NULL || unique_name[0] == '\0') {
        t->registered = false;
        return;
    }
    sd_bus_message *call = NULL;
    sd_bus_message *reply = NULL;
    int r = sd_bus_message_new_method_call(t->bus, &call, "org.kde.StatusNotifierWatcher", "/StatusNotifierWatcher",
                                           "org.kde.StatusNotifierWatcher", "RegisterStatusNotifierItem");
    if (r >= 0) {
        r = sd_bus_message_append(call, "s", unique_name);
    }
    if (r >= 0) {
        r = sd_bus_call(t->bus, call, (uint64_t)TRAY_CALL_TIMEOUT_USEC, NULL, &reply);
    }
    sd_bus_message_unref(call);
    t->registered = r >= 0 && reply != NULL && sd_bus_message_is_empty(reply) > 0;
    sd_bus_message_unref(reply);
}

static int on_watcher_owner(sd_bus_message *m, void *userdata, sd_bus_error *err) {
    (void)err;
    ush_tray *t = userdata;
    const char *name = NULL;
    const char *old_o = NULL;
    const char *new_o = NULL;
    if (sd_bus_message_read(m, "sss", &name, &old_o, &new_o) < 0 || name == NULL ||
        strcmp(name, "org.kde.StatusNotifierWatcher") != 0) {
        return 0;
    }
    t->watcher_owned = false;
    t->host_registered = false;
    t->registered = false;
    t->need_host_check = false;
    t->need_reregister = new_o != NULL && new_o[0] != '\0';
    return 0;
}

static int on_host_reg(sd_bus_message *m, void *userdata, sd_bus_error *err) {
    (void)m;
    (void)err;
    ush_tray *t = userdata;
    t->need_reregister = true;
    return 0;
}

static int on_host_unreg(sd_bus_message *m, void *userdata, sd_bus_error *err) {
    (void)m;
    (void)err;
    ush_tray *t = userdata;
    t->need_host_check = true;
    return 0;
}

static int on_item_unreg(sd_bus_message *m, void *userdata, sd_bus_error *err) {
    (void)err;
    ush_tray *t = userdata;
    const char *id = NULL;
    const char *name = NULL;
    if (sd_bus_message_read(m, "s", &id) > 0 && sd_bus_get_unique_name(t->bus, &name) >= 0) {
        size_t len = strlen(name);
        if (strncmp(id, name, len) == 0 && (id[len] == '\0' || strcmp(id + len, "/StatusNotifierItem") == 0)) {
            t->registered = false;
        }
    }
    return 0;
}

static bool watch_tray(ush_tray *t) {
    const char *watcher = "org.kde.StatusNotifierWatcher";
    const char *path = "/StatusNotifierWatcher";
    return sd_bus_add_match(t->bus, &t->watcher_slot,
                            "type='signal',sender='org.freedesktop.DBus',interface='org.freedesktop.DBus',"
                            "member='NameOwnerChanged',arg0='org.kde.StatusNotifierWatcher'",
                            on_watcher_owner, t) >= 0 &&
           sd_bus_match_signal(t->bus, &t->host_reg_slot, watcher, path, watcher, "StatusNotifierHostRegistered",
                               on_host_reg, t) >= 0 &&
           sd_bus_match_signal(t->bus, &t->host_unreg_slot, watcher, path, watcher, "StatusNotifierHostUnregistered",
                               on_host_unreg, t) >= 0 &&
           sd_bus_match_signal(t->bus, &t->item_unreg_slot, watcher, path, watcher, "StatusNotifierItemUnregistered",
                               on_item_unreg, t) >= 0;
}

static void tray_disconnect_bus(ush_tray *t) {
    t->item_unreg_slot = sd_bus_slot_unref(t->item_unreg_slot);
    t->host_unreg_slot = sd_bus_slot_unref(t->host_unreg_slot);
    t->host_reg_slot = sd_bus_slot_unref(t->host_reg_slot);
    t->watcher_slot = sd_bus_slot_unref(t->watcher_slot);
    t->menu_slot = sd_bus_slot_unref(t->menu_slot);
    t->sni_slot = sd_bus_slot_unref(t->sni_slot);
    if (t->bus != NULL) {
        t->bus = sd_bus_flush_close_unref(t->bus);
    }
    t->watcher_owned = false;
    t->host_registered = false;
    t->registered = false;
    t->need_reregister = false;
    t->need_host_check = false;
}

ush_status ush_tray_open(const ush_tray_config *cfg, ush_tray **out) {
    if (cfg == NULL || out == NULL || cfg->app_id == NULL || cfg->app_id[0] == '\0') {
        return USH_ERR_INVALID_ARG;
    }
    if (cfg->items == NULL && cfg->item_count > 0U) {
        return USH_ERR_INVALID_ARG;
    }
    ush_tray *t = calloc(1U, sizeof *t);
    if (t == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    t->menu_revision = 1U;
    t->app_id = ush_plat_strdup(cfg->app_id);
    t->title = ush_plat_strdup(cfg->title != NULL ? cfg->title : cfg->app_id);
    t->category = ush_plat_strdup(cfg->category != NULL ? cfg->category : "ApplicationStatus");
    t->icon_name = ush_plat_strdup(cfg->icon_name != NULL ? cfg->icon_name : cfg->app_id);
    t->status = ush_plat_strdup("Active");
    t->tooltip_title = ush_plat_strdup(t->title != NULL ? t->title : "");
    t->tooltip_subtitle = ush_plat_strdup("");
    if (t->app_id == NULL || t->title == NULL || t->category == NULL || t->icon_name == NULL || t->status == NULL ||
        t->tooltip_title == NULL || t->tooltip_subtitle == NULL) {
        ush_tray_close(t);
        return USH_ERR_NO_MEMORY;
    }
    if (cfg->icon_argb != NULL && cfg->icon_width > 0 && cfg->icon_height > 0) {
        ush_status st = ush_tray_set_icon_argb(t, cfg->icon_width, cfg->icon_height, cfg->icon_argb);
        if (st != USH_OK) {
            ush_tray_close(t);
            return st;
        }
    }
    if (cfg->item_count > 0U) {
        ush_status st = ush_tray_set_menu(t, cfg->items, cfg->item_count);
        if (st != USH_OK) {
            ush_tray_close(t);
            return st;
        }
    }

    if (!cfg->disable_bus && sd_bus_open_user(&t->bus) >= 0 && t->bus != NULL) {
        if (sd_bus_add_object_vtable(t->bus, &t->sni_slot, "/StatusNotifierItem", "org.kde.StatusNotifierItem",
                                     SNI_VTABLE, t) < 0 ||
            sd_bus_add_object_vtable(t->bus, &t->menu_slot, "/MenuBar", "com.canonical.dbusmenu", DBUSMENU_VTABLE, t) <
                0 ||
            !watch_tray(t)) {
            tray_disconnect_bus(t);
        } else {
            tray_try_register(t);
        }
    }
    *out = t;
    return USH_OK;
}

void ush_tray_close(ush_tray *t) {
    if (t == NULL) {
        return;
    }
    tray_disconnect_bus(t);
    free(t->app_id);
    free(t->title);
    free(t->category);
    free(t->icon_name);
    free(t->status);
    free(t->tooltip_title);
    free(t->tooltip_subtitle);
    free(t->icon_argb);
    free_menu_items(t->items, t->item_count);
    free(t->events);
    free(t);
}

bool ush_tray_is_available(const ush_tray *t) {
    return t != NULL && t->bus != NULL && t->watcher_owned && t->host_registered && t->registered;
}

int ush_tray_fd(const ush_tray *t) {
    if (t == NULL || t->bus == NULL) {
        return -1;
    }
    int fd = sd_bus_get_fd(t->bus);
    return fd >= 0 ? fd : -1;
}

ush_status ush_tray_set_tooltip(ush_tray *t, const char *title, const char *subtitle) {
    if (t == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    const char *nt = title != NULL ? title : "";
    const char *ns = subtitle != NULL ? subtitle : "";
    bool changed = strcmp(t->tooltip_title, nt) != 0 || strcmp(t->tooltip_subtitle, ns) != 0;
    if (!changed) {
        return USH_OK;
    }
    char *ct = ush_plat_strdup(nt);
    char *cs = ush_plat_strdup(ns);
    if (ct == NULL || cs == NULL) {
        free(ct);
        free(cs);
        return USH_ERR_NO_MEMORY;
    }
    free(t->tooltip_title);
    free(t->tooltip_subtitle);
    t->tooltip_title = ct;
    t->tooltip_subtitle = cs;
    if (t->bus != NULL && t->registered) {
        (void)sd_bus_emit_signal(t->bus, "/StatusNotifierItem", "org.kde.StatusNotifierItem", "NewToolTip", "");
    }
    return USH_OK;
}

ush_status ush_tray_set_status(ush_tray *t, const char *status) {
    if (t == NULL || status == NULL || status[0] == '\0') {
        return USH_ERR_INVALID_ARG;
    }
    if (strcmp(t->status, status) == 0) {
        return USH_OK;
    }
    char *copy = ush_plat_strdup(status);
    if (copy == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    free(t->status);
    t->status = copy;
    if (t->bus != NULL && t->registered) {
        (void)sd_bus_emit_signal(t->bus, "/StatusNotifierItem", "org.kde.StatusNotifierItem", "NewStatus", "s",
                                 t->status);
    }
    return USH_OK;
}

ush_status ush_tray_set_menu(ush_tray *t, const ush_tray_menu_item *items, size_t item_count) {
    if (t == NULL || (items == NULL && item_count > 0U)) {
        return USH_ERR_INVALID_ARG;
    }
    for (size_t i = 0U; i < item_count; i++) {
        if (items[i].id <= 0) {
            return USH_ERR_INVALID_ARG;
        }
    }
    owned_menu_item *next = NULL;
    if (item_count > 0U) {
        if (item_count > SIZE_MAX / sizeof *next) {
            return USH_ERR_OVERFLOW;
        }
        next = calloc(item_count, sizeof *next);
        if (next == NULL) {
            return USH_ERR_NO_MEMORY;
        }
        for (size_t i = 0U; i < item_count; i++) {
            next[i].id = items[i].id;
            next[i].is_separator = items[i].is_separator;
            next[i].enabled = items[i].enabled;
            next[i].visible = items[i].visible;
            if (!items[i].is_separator) {
                next[i].label = ush_plat_strdup(items[i].label != NULL ? items[i].label : "");
                if (next[i].label == NULL) {
                    free_menu_items(next, item_count);
                    return USH_ERR_NO_MEMORY;
                }
            }
        }
    }
    free_menu_items(t->items, t->item_count);
    t->items = next;
    t->item_count = item_count;
    t->menu_revision++;
    if (t->bus != NULL && t->registered) {
        (void)sd_bus_emit_signal(t->bus, "/MenuBar", "com.canonical.dbusmenu", "LayoutUpdated", "ui", t->menu_revision,
                                 (int32_t)0);
    }
    return USH_OK;
}

ush_status ush_tray_set_icon_argb(ush_tray *t, int32_t width, int32_t height, const unsigned char *argb) {
    if (t == NULL || width <= 0 || height <= 0 || argb == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    if ((size_t)width > SIZE_MAX / 4U || (size_t)height > (SIZE_MAX / 4U) / (size_t)width) {
        return USH_ERR_OVERFLOW;
    }
    size_t bytes = (size_t)width * (size_t)height * 4U;
    unsigned char *copy = malloc(bytes);
    if (copy == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    memcpy(copy, argb, bytes);
    free(t->icon_argb);
    t->icon_argb = copy;
    t->icon_width = width;
    t->icon_height = height;
    if (t->bus != NULL && t->registered) {
        (void)sd_bus_emit_signal(t->bus, "/StatusNotifierItem", "org.kde.StatusNotifierItem", "NewIcon", "");
    }
    return USH_OK;
}

bool ush_tray_poll(ush_tray *t, ush_tray_event *out_event) {
    if (t == NULL) {
        return false;
    }
    if (t->bus != NULL) {
        int r = 0;
        for (int iter = 0; iter < TRAY_MAX_PUMP_ITERS; iter++) {
            r = sd_bus_process(t->bus, NULL);
            if (r <= 0) {
                break;
            }
        }
        if (r < 0) {
            tray_disconnect_bus(t);
        } else if (t->need_reregister) {
            t->need_reregister = false;
            t->need_host_check = false;
            tray_try_register(t);
        } else if (t->need_host_check) {
            t->need_host_check = false;
            t->watcher_owned = query_watcher_owned(t);
            t->host_registered = t->watcher_owned && query_host_registered(t);
        }
    }
    ush_tray_event ev = {.kind = USH_TRAY_EVENT_NONE};
    if (!dequeue_event(t, &ev)) {
        return false;
    }
    if (out_event != NULL) {
        *out_event = ev;
    }
    return true;
}

#else

struct ush_tray {
    int unused;
};

ush_status ush_tray_open(const ush_tray_config *cfg, ush_tray **out) {
    if (cfg == NULL || out == NULL || cfg->app_id == NULL || cfg->app_id[0] == '\0') {
        return USH_ERR_INVALID_ARG;
    }
    ush_tray *t = calloc(1U, sizeof *t);
    if (t == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    *out = t;
    return USH_OK;
}

void ush_tray_close(ush_tray *t) {
    free(t);
}

bool ush_tray_is_available(const ush_tray *t) {
    (void)t;
    return false;
}

int ush_tray_fd(const ush_tray *t) {
    (void)t;
    return -1;
}

ush_status ush_tray_set_tooltip(ush_tray *t, const char *title, const char *subtitle) {
    (void)title;
    (void)subtitle;
    return t == NULL ? USH_ERR_INVALID_ARG : USH_OK;
}

ush_status ush_tray_set_status(ush_tray *t, const char *status) {
    return (t == NULL || status == NULL || status[0] == '\0') ? USH_ERR_INVALID_ARG : USH_OK;
}

ush_status ush_tray_set_menu(ush_tray *t, const ush_tray_menu_item *items, size_t item_count) {
    return (t == NULL || (items == NULL && item_count > 0U)) ? USH_ERR_INVALID_ARG : USH_OK;
}

ush_status ush_tray_set_icon_argb(ush_tray *t, int32_t width, int32_t height, const unsigned char *argb) {
    return (t == NULL || width <= 0 || height <= 0 || argb == NULL) ? USH_ERR_INVALID_ARG : USH_OK;
}

bool ush_tray_poll(ush_tray *t, ush_tray_event *out_event) {
    (void)t;
    (void)out_event;
    return false;
}

#endif
