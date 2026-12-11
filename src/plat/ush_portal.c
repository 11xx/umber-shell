#define _GNU_SOURCE

#include "ush_plat_internal.h"

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

typedef struct dbus_conn dbus_conn;
typedef struct dbus_msg dbus_msg;
typedef struct dbus_err dbus_err;
typedef uint32_t dbus_u32;
typedef uint32_t dbus_bool;

typedef struct dbus_iter {
    void *dummy1;
    void *dummy2;
    uint32_t dummy3;
    int dummy4;
    int dummy5;
    int dummy6;
    int dummy7;
    int dummy8;
    int dummy9;
    int dummy10;
    int dummy11;
    int pad1;
    void *pad2;
    void *pad3;
} dbus_iter;

enum {
    DBUS_MSG_RETURN = 2,
    DBUS_T_OBJ_PATH = 'o',
    DBUS_T_STRING = 's',
    DBUS_T_UINT32 = 'u',
    DBUS_T_DOUBLE = 'd',
    DBUS_T_VARIANT = 'v',
    DBUS_T_STRUCT = 'r',
    DBUS_T_ARRAY = 'a',
    DBUS_T_DICT_ENTRY = 'e',
    DBUS_T_BOOLEAN = 'b',
    PORTAL_CALL_MS = 250,
};

#define PORTAL_SVC "org.freedesktop.portal.Desktop"
#define PORTAL_OBJ "/org/freedesktop/portal/desktop"
#define PORTAL_SETTINGS "org.freedesktop.portal.Settings"
#define PORTAL_APPEARANCE "org.freedesktop.appearance"
#define PORTAL_GNOME "org.gnome.desktop.interface"
#define PORTAL_KDE "org.kde.kdeglobals.KDE"
#define PORTAL_CHOOSER "org.freedesktop.portal.FileChooser"
#define PORTAL_REQUEST "org.freedesktop.portal.Request"
#define DBUS_SVC "org.freedesktop.DBus"
#define DBUS_OBJ "/org/freedesktop/DBus"
#define DBUS_IFACE "org.freedesktop.DBus"

typedef struct dbus_api {
    void *lib;
    dbus_bool (*threads_init_default)(void);
    dbus_conn *(*connection_open_private)(const char *, dbus_err *);
    void (*connection_close)(dbus_conn *);
    void (*connection_unref)(dbus_conn *);
    void (*connection_set_exit_on_disconnect)(dbus_conn *, dbus_bool);
    dbus_msg *(*connection_send_with_reply_and_block)(dbus_conn *, dbus_msg *, int, dbus_err *);
    dbus_bool (*connection_read_write)(dbus_conn *, int);
    dbus_msg *(*connection_pop_message)(dbus_conn *);
    dbus_bool (*connection_get_is_connected)(dbus_conn *);
    dbus_msg *(*message_new_method_call)(const char *, const char *, const char *, const char *);
    void (*message_unref)(dbus_msg *);
    const char *(*message_get_path)(dbus_msg *);
    int (*message_get_type)(dbus_msg *);
    dbus_bool (*message_is_signal)(dbus_msg *, const char *, const char *);
    dbus_bool (*message_iter_init)(dbus_msg *, dbus_iter *);
    int (*message_iter_get_arg_type)(dbus_iter *);
    void (*message_iter_get_basic)(dbus_iter *, void *);
    dbus_bool (*message_iter_next)(dbus_iter *);
    void (*message_iter_recurse)(dbus_iter *, dbus_iter *);
    void (*message_iter_init_append)(dbus_msg *, dbus_iter *);
    dbus_bool (*message_iter_append_basic)(dbus_iter *, int, const void *);
    dbus_bool (*message_iter_open_container)(dbus_iter *, int, const char *, dbus_iter *);
    dbus_bool (*message_iter_close_container)(dbus_iter *, dbus_iter *);
} dbus_api;

typedef struct owned_filter {
    char *name;
    char *pattern;
} owned_filter;

typedef struct dialog_job {
    ush_portal *owner;
    ush_file_dialog_kind kind;
    char *title;
    char *parent;
    owned_filter *filters;
    size_t filter_count;
    bool multiple;
    bool allow_zenity_fallback;
} dialog_job;

struct ush_portal {
    pthread_mutex_t mu;
    bool mu_ready;
    char *bus_override;
    bool disable_dbus;
    bool disable_settings;

    pthread_t settings_thread;
    bool settings_started;
    bool stop_requested;
    atomic_bool available;
    atomic_bool initial_read_done;
    bool has_appearance;
    bool appearance_dirty;
    ush_portal_appearance appearance;

    pthread_t dialog_thread;
    bool dialog_active;
    bool dialog_cancel;
    bool dialog_result_ready;
    ush_file_dialog_result dialog_result;
};

static bool load_sym(void *lib, const char *name, void *dst_fn_ptr, size_t fn_size) {
    void *sym = dlsym(lib, name);
    if (sym == NULL) {
        return false;
    }
    memcpy(dst_fn_ptr, &sym, fn_size);
    return true;
}

static bool dbus_api_load(dbus_api *api) {
    *api = (dbus_api){0};
    int dl_flags = RTLD_LAZY | RTLD_LOCAL;
#ifdef RTLD_NODELETE
    /* Keep libdbus mapped because dbus_threads_init_default owns process-lifetime mutexes. */
    dl_flags |= RTLD_NODELETE;
#endif
    api->lib = dlopen("libdbus-1.so.3", dl_flags);
    if (api->lib == NULL) {
        return false;
    }
    bool ok = true;
    ok = ok &&
         load_sym(api->lib, "dbus_threads_init_default", &api->threads_init_default, sizeof api->threads_init_default);
    ok = ok && load_sym(api->lib, "dbus_connection_open_private", &api->connection_open_private,
                        sizeof api->connection_open_private);
    ok = ok && load_sym(api->lib, "dbus_connection_close", &api->connection_close, sizeof api->connection_close);
    ok = ok && load_sym(api->lib, "dbus_connection_unref", &api->connection_unref, sizeof api->connection_unref);
    ok = ok && load_sym(api->lib, "dbus_connection_set_exit_on_disconnect", &api->connection_set_exit_on_disconnect,
                        sizeof api->connection_set_exit_on_disconnect);
    ok = ok && load_sym(api->lib, "dbus_connection_send_with_reply_and_block",
                        &api->connection_send_with_reply_and_block, sizeof api->connection_send_with_reply_and_block);
    ok = ok && load_sym(api->lib, "dbus_connection_read_write", &api->connection_read_write,
                        sizeof api->connection_read_write);
    ok = ok && load_sym(api->lib, "dbus_connection_pop_message", &api->connection_pop_message,
                        sizeof api->connection_pop_message);
    ok = ok && load_sym(api->lib, "dbus_connection_get_is_connected", &api->connection_get_is_connected,
                        sizeof api->connection_get_is_connected);
    ok = ok && load_sym(api->lib, "dbus_message_new_method_call", &api->message_new_method_call,
                        sizeof api->message_new_method_call);
    ok = ok && load_sym(api->lib, "dbus_message_unref", &api->message_unref, sizeof api->message_unref);
    ok = ok && load_sym(api->lib, "dbus_message_get_path", &api->message_get_path, sizeof api->message_get_path);
    ok = ok && load_sym(api->lib, "dbus_message_get_type", &api->message_get_type, sizeof api->message_get_type);
    ok = ok && load_sym(api->lib, "dbus_message_is_signal", &api->message_is_signal, sizeof api->message_is_signal);
    ok = ok && load_sym(api->lib, "dbus_message_iter_init", &api->message_iter_init, sizeof api->message_iter_init);
    ok = ok && load_sym(api->lib, "dbus_message_iter_get_arg_type", &api->message_iter_get_arg_type,
                        sizeof api->message_iter_get_arg_type);
    ok = ok && load_sym(api->lib, "dbus_message_iter_get_basic", &api->message_iter_get_basic,
                        sizeof api->message_iter_get_basic);
    ok = ok && load_sym(api->lib, "dbus_message_iter_next", &api->message_iter_next, sizeof api->message_iter_next);
    ok = ok &&
         load_sym(api->lib, "dbus_message_iter_recurse", &api->message_iter_recurse, sizeof api->message_iter_recurse);
    ok = ok && load_sym(api->lib, "dbus_message_iter_init_append", &api->message_iter_init_append,
                        sizeof api->message_iter_init_append);
    ok = ok && load_sym(api->lib, "dbus_message_iter_append_basic", &api->message_iter_append_basic,
                        sizeof api->message_iter_append_basic);
    ok = ok && load_sym(api->lib, "dbus_message_iter_open_container", &api->message_iter_open_container,
                        sizeof api->message_iter_open_container);
    ok = ok && load_sym(api->lib, "dbus_message_iter_close_container", &api->message_iter_close_container,
                        sizeof api->message_iter_close_container);
    if (!ok) {
        (void)dlclose(api->lib);
        *api = (dbus_api){0};
        return false;
    }
    return true;
}

static void dbus_api_unload(dbus_api *api, dbus_conn *bus) {
    if (bus != NULL && api->connection_close != NULL) {
        api->connection_close(bus);
        api->connection_unref(bus);
    }
    if (api->lib != NULL) {
        (void)dlclose(api->lib);
    }
    *api = (dbus_api){0};
}

static dbus_msg *dbus_call(const dbus_api *api, dbus_conn *bus, dbus_msg *req) {
    if (req == NULL) {
        return NULL;
    }
    dbus_msg *reply = api->connection_send_with_reply_and_block(bus, req, PORTAL_CALL_MS, NULL);
    api->message_unref(req);
    return reply;
}

static dbus_conn *dbus_connect_private(const dbus_api *api, const char *override_addr) {
    char *address = ush_plat_session_bus_address(override_addr);
    if (address == NULL) {
        return NULL;
    }
    if (!api->threads_init_default()) {
        free(address);
        return NULL;
    }
    dbus_conn *bus = api->connection_open_private(address, NULL);
    free(address);
    if (bus == NULL) {
        return NULL;
    }
    api->connection_set_exit_on_disconnect(bus, 0U);
    dbus_msg *reply = dbus_call(api, bus, api->message_new_method_call(DBUS_SVC, DBUS_OBJ, DBUS_IFACE, "Hello"));
    if (reply == NULL) {
        api->connection_close(bus);
        api->connection_unref(bus);
        return NULL;
    }
    bool ok = api->message_get_type(reply) == DBUS_MSG_RETURN;
    api->message_unref(reply);
    if (!ok) {
        api->connection_close(bus);
        api->connection_unref(bus);
        return NULL;
    }
    return bus;
}

static bool dbus_add_match(const dbus_api *api, dbus_conn *bus, const char *rule) {
    dbus_msg *req = api->message_new_method_call(DBUS_SVC, DBUS_OBJ, DBUS_IFACE, "AddMatch");
    if (req == NULL) {
        return false;
    }
    dbus_iter args;
    api->message_iter_init_append(req, &args);
    if (!api->message_iter_append_basic(&args, DBUS_T_STRING, &rule)) {
        api->message_unref(req);
        return false;
    }
    dbus_msg *reply = dbus_call(api, bus, req);
    if (reply == NULL) {
        return false;
    }
    bool ok = api->message_get_type(reply) == DBUS_MSG_RETURN;
    api->message_unref(reply);
    return ok;
}

static bool iter_equals_str(const dbus_api *api, dbus_iter *args, const char *expected) {
    const char *val = NULL;
    if (api->message_iter_get_arg_type(args) != DBUS_T_STRING) {
        return false;
    }
    api->message_iter_get_basic(args, &val);
    return val != NULL && strcmp(val, expected) == 0;
}

static int32_t parse_wheel_lines(const dbus_api *api, dbus_iter *args) {
    if (api->message_iter_get_arg_type(args) != DBUS_T_STRING) {
        return -1;
    }
    const char *said = NULL;
    api->message_iter_get_basic(args, &said);
    if (said == NULL) {
        return -1;
    }
    char *end = NULL;
    long lines = strtol(said, &end, 10);
    if (end == said || *end != '\0' || lines < 1L || lines > 100L) {
        return -1;
    }
    return (int32_t)lines;
}

typedef enum setting_id {
    SETTING_SCHEME,
    SETTING_ACCENT,
    SETTING_WHEEL_LINES,
    SETTING_MOTION,
    SETTING_TRANSPARENCY,
    SETTING_GNOME_ANIMATIONS,
    SETTING_GNOME_TRANSPARENCY,
    SETTING_KDE_ANIMATION_FACTOR,
    SETTING_KDE_TRANSPARENCY,
    SETTING_COUNT,
} setting_id;

static const struct setting_key {
    const char *space;
    const char *key;
} setting_keys[SETTING_COUNT] = {
    [SETTING_SCHEME] = {PORTAL_APPEARANCE, "color-scheme"},
    [SETTING_ACCENT] = {PORTAL_APPEARANCE, "accent-color"},
    [SETTING_WHEEL_LINES] = {PORTAL_KDE, "WheelScrollLines"},
    [SETTING_MOTION] = {PORTAL_APPEARANCE, "reduced-motion"},
    [SETTING_TRANSPARENCY] = {PORTAL_APPEARANCE, "reduced-transparency"},
    [SETTING_GNOME_ANIMATIONS] = {PORTAL_GNOME, "enable-animations"},
    [SETTING_GNOME_TRANSPARENCY] = {PORTAL_GNOME, "reduced-transparency"},
    [SETTING_KDE_ANIMATION_FACTOR] = {PORTAL_KDE, "AnimationDurationFactor"},
    [SETTING_KDE_TRANSPARENCY] = {PORTAL_KDE, "ReducedTransparency"},
};

typedef enum portal_preference {
    PREF_UNAVAILABLE,
    PREF_OFF,
    PREF_ON,
} portal_preference;

typedef struct portal_settings {
    ush_portal_appearance appearance;
    portal_preference prefs[SETTING_COUNT];
} portal_settings;

static uint32_t parse_accent(const dbus_api *api, dbus_iter *args) {
    dbus_iter rgb;
    api->message_iter_recurse(args, &rgb);
    uint8_t ch[3];
    for (size_t i = 0U; i < sizeof ch; i++) {
        if (api->message_iter_get_arg_type(&rgb) != DBUS_T_DOUBLE) {
            return 0U;
        }
        double share = -1.0;
        api->message_iter_get_basic(&rgb, &share);
        if (!isfinite(share) || share < 0.0 || share > 1.0) {
            return 0U;
        }
        ch[i] = (uint8_t)lround(share * 255.0);
        (void)api->message_iter_next(&rgb);
    }
    return ush_rgba_pack(ch[0], ch[1], ch[2], 255U);
}

static portal_preference parse_preference(const dbus_api *api, dbus_iter *args, setting_id id, int type) {
    if (id == SETTING_KDE_ANIMATION_FACTOR) {
        double factor = -1.0;
        if (type == DBUS_T_DOUBLE) {
            api->message_iter_get_basic(args, &factor);
        } else if (type == DBUS_T_STRING) {
            const char *value = NULL;
            api->message_iter_get_basic(args, &value);
            char *end = NULL;
            if (value != NULL) {
                double parsed = strtod(value, &end);
                if (end != value && *end == '\0') {
                    factor = parsed;
                }
            }
        }
        return isfinite(factor) && factor >= 0.0 ? (factor == 0.0 ? PREF_ON : PREF_OFF) : PREF_UNAVAILABLE;
    }

    bool value;
    if (type == DBUS_T_BOOLEAN) {
        dbus_bool raw = 0U;
        api->message_iter_get_basic(args, &raw);
        value = raw != 0U;
    } else if (type == DBUS_T_UINT32 && (id == SETTING_MOTION || id == SETTING_TRANSPARENCY)) {
        dbus_u32 raw = 0U;
        api->message_iter_get_basic(args, &raw);
        value = raw == 1U;
    } else if (type == DBUS_T_STRING && id == SETTING_KDE_TRANSPARENCY) {
        if (iter_equals_str(api, args, "true") || iter_equals_str(api, args, "1")) {
            value = true;
        } else if (iter_equals_str(api, args, "false") || iter_equals_str(api, args, "0")) {
            value = false;
        } else {
            return PREF_UNAVAILABLE;
        }
    } else {
        return PREF_UNAVAILABLE;
    }
    return (id == SETTING_GNOME_ANIMATIONS ? !value : value) ? PREF_ON : PREF_OFF;
}

static void apply_setting(portal_settings *settings, const dbus_api *api, setting_id id, dbus_iter args) {
    for (int depth = 0; depth < 4 && api->message_iter_get_arg_type(&args) == DBUS_T_VARIANT; depth++) {
        dbus_iter inner;
        api->message_iter_recurse(&args, &inner);
        args = inner;
    }
    int type = api->message_iter_get_arg_type(&args);
    ush_portal_appearance *appearance = &settings->appearance;
    switch (id) {
    case SETTING_SCHEME:
        if (type == DBUS_T_UINT32) {
            dbus_u32 scheme = 0U;
            api->message_iter_get_basic(&args, &scheme);
            appearance->color_scheme = scheme == 1U   ? USH_COLOR_SCHEME_DARK
                                       : scheme == 2U ? USH_COLOR_SCHEME_LIGHT
                                                      : USH_COLOR_SCHEME_NO_PREFERENCE;
        }
        break;
    case SETTING_ACCENT:
        if (type == DBUS_T_STRUCT) {
            appearance->accent_rgba = parse_accent(api, &args);
            appearance->has_accent = appearance->accent_rgba != 0U;
        }
        break;
    case SETTING_WHEEL_LINES: {
        int32_t lines = parse_wheel_lines(api, &args);
        appearance->has_wheel_scroll_lines = lines > 0;
        appearance->wheel_scroll_lines = lines > 0 ? lines : 0;
        break;
    }
    default:
        settings->prefs[id] = parse_preference(api, &args, id, type);
        break;
    }
}

static void publish_settings(ush_portal *p, portal_settings *settings) {
    portal_preference motion = settings->prefs[SETTING_MOTION];
    if (motion == PREF_UNAVAILABLE) {
        motion = settings->prefs[SETTING_GNOME_ANIMATIONS];
    }
    if (motion == PREF_UNAVAILABLE) {
        motion = settings->prefs[SETTING_KDE_ANIMATION_FACTOR];
    }
    portal_preference transparency = settings->prefs[SETTING_TRANSPARENCY];
    if (transparency == PREF_UNAVAILABLE) {
        transparency = settings->prefs[SETTING_GNOME_TRANSPARENCY];
    }
    if (transparency == PREF_UNAVAILABLE) {
        transparency = settings->prefs[SETTING_KDE_TRANSPARENCY];
    }

    settings->appearance.initial_read_done = true;
    settings->appearance.has_reduced_motion = motion != PREF_UNAVAILABLE;
    settings->appearance.reduced_motion = motion == PREF_ON;
    settings->appearance.has_reduced_transparency = transparency != PREF_UNAVAILABLE;
    settings->appearance.reduced_transparency = transparency == PREF_ON;
    pthread_mutex_lock(&p->mu);
    p->appearance = settings->appearance;
    p->has_appearance = true;
    p->appearance_dirty = true;
    atomic_store(&p->initial_read_done, true);
    pthread_mutex_unlock(&p->mu);
}

static bool read_portal_setting(portal_settings *settings, const dbus_api *api, dbus_conn *bus, setting_id id,
                                const char *method) {
    dbus_msg *req = api->message_new_method_call(PORTAL_SVC, PORTAL_OBJ, PORTAL_SETTINGS, method);
    if (req == NULL) {
        return false;
    }
    dbus_iter args;
    api->message_iter_init_append(req, &args);
    (void)api->message_iter_append_basic(&args, DBUS_T_STRING, &setting_keys[id].space);
    (void)api->message_iter_append_basic(&args, DBUS_T_STRING, &setting_keys[id].key);
    dbus_msg *reply = dbus_call(api, bus, req);
    if (reply == NULL) {
        return false;
    }
    bool ok = api->message_get_type(reply) == DBUS_MSG_RETURN && api->message_iter_init(reply, &args);
    if (ok) {
        apply_setting(settings, api, id, args);
    }
    api->message_unref(reply);
    return ok;
}

static bool portal_stop_requested(ush_portal *p) {
    pthread_mutex_lock(&p->mu);
    bool stop = p->stop_requested;
    pthread_mutex_unlock(&p->mu);
    return stop;
}

static void read_initial_settings(ush_portal *p, portal_settings *settings, const dbus_api *api, dbus_conn *bus) {
    *settings = (portal_settings){0};
    for (setting_id id = SETTING_SCHEME; id < SETTING_COUNT && !portal_stop_requested(p); id++) {
        if (!read_portal_setting(settings, api, bus, id, "ReadOne") && !portal_stop_requested(p)) {
            (void)read_portal_setting(settings, api, bus, id, "Read");
        }
    }
    publish_settings(p, settings);
}

static void change_setting(ush_portal *p, portal_settings *settings, const dbus_api *api, const char *space,
                           const char *key, dbus_iter args) {
    for (setting_id id = SETTING_SCHEME; id < SETTING_COUNT; id++) {
        if (strcmp(space, setting_keys[id].space) == 0 && strcmp(key, setting_keys[id].key) == 0) {
            apply_setting(settings, api, id, args);
            publish_settings(p, settings);
            return;
        }
    }
}

static void *settings_worker(void *arg) {
    ush_portal *p = arg;
    dbus_api api;
    if (!dbus_api_load(&api)) {
        atomic_store(&p->initial_read_done, true);
        return NULL;
    }
    dbus_conn *bus = dbus_connect_private(&api, p->bus_override);
    if (bus == NULL) {
        dbus_api_unload(&api, NULL);
        atomic_store(&p->initial_read_done, true);
        return NULL;
    }
    const char *m_set = "type='signal',sender='" PORTAL_SVC "',path='" PORTAL_OBJ "',interface='" PORTAL_SETTINGS
                        "',member='SettingChanged'";
    const char *m_own = "type='signal',sender='" DBUS_SVC "',interface='" DBUS_IFACE
                        "',member='NameOwnerChanged',arg0='" PORTAL_SVC "'";
    if (!dbus_add_match(&api, bus, m_set) || !dbus_add_match(&api, bus, m_own)) {
        dbus_api_unload(&api, bus);
        atomic_store(&p->initial_read_done, true);
        return NULL;
    }

    atomic_store(&p->available, true);
    portal_settings settings;
    read_initial_settings(p, &settings, &api, bus);

    while (!portal_stop_requested(p) && api.connection_get_is_connected(bus)) {
        (void)api.connection_read_write(bus, 50);
        dbus_msg *msg = NULL;
        while ((msg = api.connection_pop_message(bus)) != NULL) {
            dbus_iter args;
            if (api.message_iter_init(msg, &args)) {
                if (api.message_is_signal(msg, PORTAL_SETTINGS, "SettingChanged") &&
                    api.message_iter_get_arg_type(&args) == DBUS_T_STRING) {
                    const char *space = NULL;
                    const char *key = NULL;
                    api.message_iter_get_basic(&args, &space);
                    if (space != NULL && api.message_iter_next(&args) &&
                        api.message_iter_get_arg_type(&args) == DBUS_T_STRING) {
                        api.message_iter_get_basic(&args, &key);
                        if (key != NULL && api.message_iter_next(&args)) {
                            change_setting(p, &settings, &api, space, key, args);
                        }
                    }
                } else if (api.message_is_signal(msg, DBUS_IFACE, "NameOwnerChanged") &&
                           iter_equals_str(&api, &args, PORTAL_SVC)) {
                    read_initial_settings(p, &settings, &api, bus);
                }
            }
            api.message_unref(msg);
        }
    }

    atomic_store(&p->available, false);
    dbus_api_unload(&api, bus);
    return NULL;
}

static int hex_digit(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

ush_status ush_portal_decode_file_uri(const char *uri, char **out_path) {
    if (uri == NULL || out_path == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    const char *path = NULL;
    if (strncmp(uri, "file:///", 8U) == 0) {
        path = uri + 7U;
    } else if (strncmp(uri, "file://localhost/", 17U) == 0) {
        path = uri + 16U;
    } else {
        return USH_ERR_SYNTAX;
    }
    size_t plen = strlen(path);
    char *decoded = malloc(plen + 1U);
    if (decoded == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    size_t out = 0U;
    for (size_t i = 0U; i < plen; i++) {
        unsigned char c = (unsigned char)path[i];
        if (c == '%') {
            if (i + 2U >= plen) {
                free(decoded);
                return USH_ERR_SYNTAX;
            }
            int hi = hex_digit(path[i + 1U]);
            int lo = hex_digit(path[i + 2U]);
            if (hi < 0 || lo < 0) {
                free(decoded);
                return USH_ERR_SYNTAX;
            }
            c = (unsigned char)((hi << 4) | lo);
            if (c == 0U) {
                free(decoded);
                return USH_ERR_SYNTAX;
            }
            i += 2U;
        }
        decoded[out++] = (char)c;
    }
    decoded[out] = '\0';
    *out_path = decoded;
    return USH_OK;
}

static void free_dialog_job(dialog_job *job) {
    if (job == NULL) {
        return;
    }
    free(job->title);
    free(job->parent);
    if (job->filters != NULL) {
        for (size_t i = 0U; i < job->filter_count; i++) {
            free(job->filters[i].name);
            free(job->filters[i].pattern);
        }
        free(job->filters);
    }
    free(job);
}

static void append_bool_opt(const dbus_api *api, dbus_iter *opts, const char *key, dbus_bool val) {
    dbus_iter entry;
    dbus_iter var;
    (void)api->message_iter_open_container(opts, DBUS_T_DICT_ENTRY, NULL, &entry);
    (void)api->message_iter_append_basic(&entry, DBUS_T_STRING, &key);
    (void)api->message_iter_open_container(&entry, DBUS_T_VARIANT, "b", &var);
    (void)api->message_iter_append_basic(&var, DBUS_T_BOOLEAN, &val);
    (void)api->message_iter_close_container(&entry, &var);
    (void)api->message_iter_close_container(opts, &entry);
}

static void append_filter_item(const dbus_api *api, dbus_iter *filters, const owned_filter *f) {
    dbus_iter entry;
    dbus_iter pats;
    dbus_iter pat;
    char glob[128];
    const char *pat_str = f->pattern != NULL ? f->pattern : "*";
    const char *written = pat_str;
    if (strchr(pat_str, '*') == NULL && strchr(pat_str, '?') == NULL) {
        (void)snprintf(glob, sizeof glob, "*.%s", pat_str);
        written = glob;
    }
    const char *name = f->name != NULL ? f->name : written;
    dbus_u32 kind = 0U;
    (void)api->message_iter_open_container(filters, DBUS_T_STRUCT, NULL, &entry);
    (void)api->message_iter_append_basic(&entry, DBUS_T_STRING, &name);
    (void)api->message_iter_open_container(&entry, DBUS_T_ARRAY, "(us)", &pats);
    (void)api->message_iter_open_container(&pats, DBUS_T_STRUCT, NULL, &pat);
    (void)api->message_iter_append_basic(&pat, DBUS_T_UINT32, &kind);
    (void)api->message_iter_append_basic(&pat, DBUS_T_STRING, &written);
    (void)api->message_iter_close_container(&pats, &pat);
    (void)api->message_iter_close_container(&entry, &pats);
    (void)api->message_iter_close_container(filters, &entry);
}

static char *send_chooser_request(const dbus_api *api, dbus_conn *bus, const dialog_job *job) {
    const char *m_resp = "type='signal',sender='" PORTAL_SVC "',interface='" PORTAL_REQUEST "',member='Response'";
    const char *m_own = "type='signal',sender='" DBUS_SVC "',interface='" DBUS_IFACE
                        "',member='NameOwnerChanged',arg0='" PORTAL_SVC "'";
    if (!dbus_add_match(api, bus, m_resp) || !dbus_add_match(api, bus, m_own)) {
        return NULL;
    }
    const char *method = (job->kind == USH_FILE_DIALOG_SAVE_FILE) ? "SaveFile" : "OpenFile";
    dbus_msg *req = api->message_new_method_call(PORTAL_SVC, PORTAL_OBJ, PORTAL_CHOOSER, method);
    if (req == NULL) {
        return NULL;
    }
    dbus_iter args;
    dbus_iter opts;
    const char *parent = job->parent != NULL ? job->parent : "";
    const char *title = (job->title != NULL && job->title[0] != '\0') ? job->title : "Choose a file";
    api->message_iter_init_append(req, &args);
    (void)api->message_iter_append_basic(&args, DBUS_T_STRING, &parent);
    (void)api->message_iter_append_basic(&args, DBUS_T_STRING, &title);
    (void)api->message_iter_open_container(&args, DBUS_T_ARRAY, "{sv}", &opts);
    append_bool_opt(api, &opts, "modal", parent[0] != '\0' ? 1U : 0U);
    append_bool_opt(api, &opts, "multiple", job->multiple ? 1U : 0U);
    append_bool_opt(api, &opts, "directory", job->kind == USH_FILE_DIALOG_OPEN_FOLDER ? 1U : 0U);
    if (job->filter_count > 0U) {
        dbus_iter entry;
        dbus_iter var;
        dbus_iter filters;
        const char *fkey = "filters";
        (void)api->message_iter_open_container(&opts, DBUS_T_DICT_ENTRY, NULL, &entry);
        (void)api->message_iter_append_basic(&entry, DBUS_T_STRING, &fkey);
        (void)api->message_iter_open_container(&entry, DBUS_T_VARIANT, "a(sa(us))", &var);
        (void)api->message_iter_open_container(&var, DBUS_T_ARRAY, "(sa(us))", &filters);
        for (size_t i = 0U; i < job->filter_count; i++) {
            append_filter_item(api, &filters, &job->filters[i]);
        }
        (void)api->message_iter_close_container(&var, &filters);
        (void)api->message_iter_close_container(&entry, &var);
        (void)api->message_iter_close_container(&opts, &entry);
    }
    (void)api->message_iter_close_container(&args, &opts);
    dbus_msg *reply = dbus_call(api, bus, req);
    if (reply == NULL) {
        return NULL;
    }
    const char *path = NULL;
    if (api->message_iter_init(reply, &args) && api->message_iter_get_arg_type(&args) == DBUS_T_OBJ_PATH) {
        api->message_iter_get_basic(&args, &path);
    }
    char *owned = (path != NULL && strncmp(path, PORTAL_OBJ "/request/", sizeof PORTAL_OBJ "/request/" - 1U) == 0)
                      ? ush_plat_strdup(path)
                      : NULL;
    api->message_unref(reply);
    return owned;
}

static ush_file_dialog_result parse_chooser_response(const dbus_api *api, const dialog_job *job, dbus_msg *msg) {
    ush_file_dialog_result res = {
        .status = USH_ERR_IO,
        .cancelled = false,
        .paths = NULL,
        .path_count = 0U,
        .selected_filter = -1,
    };
    dbus_iter args;
    if (!api->message_iter_init(msg, &args) || api->message_iter_get_arg_type(&args) != DBUS_T_UINT32) {
        return res;
    }
    dbus_u32 code = 2U;
    api->message_iter_get_basic(&args, &code);
    if (code == 1U) {
        res.status = USH_OK;
        res.cancelled = true;
        return res;
    }
    if (code != 0U || !api->message_iter_next(&args) || api->message_iter_get_arg_type(&args) != DBUS_T_ARRAY) {
        return res;
    }
    dbus_iter entries;
    api->message_iter_recurse(&args, &entries);
    while (api->message_iter_get_arg_type(&entries) == DBUS_T_DICT_ENTRY) {
        dbus_iter entry;
        dbus_iter val;
        const char *key = NULL;
        api->message_iter_recurse(&entries, &entry);
        if (api->message_iter_get_arg_type(&entry) == DBUS_T_STRING) {
            api->message_iter_get_basic(&entry, &key);
        }
        if (key != NULL && api->message_iter_next(&entry) && api->message_iter_get_arg_type(&entry) == DBUS_T_VARIANT) {
            api->message_iter_recurse(&entry, &val);
            if (strcmp(key, "uris") == 0 && api->message_iter_get_arg_type(&val) == DBUS_T_ARRAY) {
                dbus_iter uris;
                api->message_iter_recurse(&val, &uris);
                while (api->message_iter_get_arg_type(&uris) == DBUS_T_STRING) {
                    const char *uri = NULL;
                    api->message_iter_get_basic(&uris, &uri);
                    char *decoded = NULL;
                    if (uri != NULL && ush_portal_decode_file_uri(uri, &decoded) == USH_OK) {
                        char **grown = realloc(res.paths, (res.path_count + 1U) * sizeof *grown);
                        if (grown != NULL) {
                            res.paths = grown;
                            res.paths[res.path_count++] = decoded;
                        } else {
                            free(decoded);
                        }
                    }
                    (void)api->message_iter_next(&uris);
                }
            } else if (strcmp(key, "current_filter") == 0 && api->message_iter_get_arg_type(&val) == DBUS_T_STRUCT) {
                dbus_iter chosen;
                api->message_iter_recurse(&val, &chosen);
                for (size_t i = 0U; i < job->filter_count; i++) {
                    if (job->filters[i].name != NULL && iter_equals_str(api, &chosen, job->filters[i].name)) {
                        res.selected_filter = (int32_t)i;
                    }
                }
            }
        }
        (void)api->message_iter_next(&entries);
    }
    res.status = res.path_count > 0U ? USH_OK : USH_ERR_IO;
    return res;
}

static bool dialog_cancel_requested(ush_portal *p) {
    pthread_mutex_lock(&p->mu);
    bool cancel = p->dialog_cancel || p->stop_requested;
    pthread_mutex_unlock(&p->mu);
    return cancel;
}

enum { ZENITY_MAX_OUTPUT = 1024 * 1024, ZENITY_SEPARATOR = 31 };

static size_t fill_zenity_args(const dialog_job *job, const char **args, char **options) {
    size_t n = 0U;
    args[n++] = "zenity";
    args[n++] = "--file-selection";
    args[n++] = "--separator=\x1f";
    args[n++] = "--title";
    args[n++] = job->title != NULL && job->title[0] != '\0' ? job->title : "Choose a file";
    if (job->kind == USH_FILE_DIALOG_SAVE_FILE) {
        args[n++] = "--save";
        args[n++] = "--confirm-overwrite";
    } else if (job->kind == USH_FILE_DIALOG_OPEN_FOLDER) {
        args[n++] = "--directory";
    }
    if (job->multiple) {
        args[n++] = "--multiple";
    }
    if (job->parent != NULL && strncmp(job->parent, "x11:", 4U) == 0 && job->parent[4] != '\0' &&
        strspn(job->parent + 4, "0123456789abcdefABCDEF") == strlen(job->parent + 4)) {
        char *attach;
        if (asprintf(&attach, "--attach=0x%s", job->parent + 4) < 0) {
            return 0U;
        }
        options[0] = attach;
        args[n++] = "--modal";
        args[n++] = options[0];
    }
    for (size_t i = 0U; i < job->filter_count; i++) {
        const owned_filter *f = &job->filters[i];
        const char *pattern = f->pattern != NULL ? f->pattern : "*";
        const char *prefix = strpbrk(pattern, "*?[") != NULL ? "" : "*.";
        const char *name = f->name != NULL ? f->name : pattern;
        char *filter;
        if (asprintf(&filter, "--file-filter=%s | %s%s", name, prefix, pattern) < 0) {
            return 0U;
        }
        options[i + 1U] = filter;
        args[n++] = options[i + 1U];
    }
    return n;
}

static int spawn_zenity(const dialog_job *job, int read_end, int write_end, pid_t *pid) {
    if (job->filter_count > SIZE_MAX / sizeof(char *) - 12U) {
        return ENOMEM;
    }
    const char **args = calloc(job->filter_count + 12U, sizeof *args);
    char **options = calloc(job->filter_count + 1U, sizeof *options);
    int error = ENOMEM;
    if (args != NULL && options != NULL && fill_zenity_args(job, args, options) > 0U) {
        posix_spawn_file_actions_t actions;
        error = posix_spawn_file_actions_init(&actions);
        if (error == 0) {
            error = posix_spawn_file_actions_addclose(&actions, read_end);
            if (error == 0) {
                error = posix_spawn_file_actions_adddup2(&actions, write_end, STDOUT_FILENO);
            }
            if (error == 0 && write_end != STDOUT_FILENO) {
                error = posix_spawn_file_actions_addclose(&actions, write_end);
            }
            if (error == 0) {
                /* posix_spawnp borrows argv strings for the duration of the call. */
                char **argv = (void *)args;
                error = posix_spawnp(pid, argv[0], &actions, NULL, argv, environ);
            }
            (void)posix_spawn_file_actions_destroy(&actions);
        }
    }
    if (options != NULL) {
        for (size_t i = 0U; i <= job->filter_count; i++) {
            free(options[i]);
        }
    }
    free(options);
    free(args);
    return error;
}

static pid_t wait_zenity(pid_t child, int *status, int flags) {
    pid_t exited;
    do {
        exited = waitpid(child, status, flags);
    } while (exited < 0 && errno == EINTR);
    return exited;
}

static void stop_zenity(pid_t child) {
    (void)kill(child, SIGKILL);
    int status;
    (void)wait_zenity(child, &status, 0);
}

static bool read_zenity_output(ush_portal *p, pid_t child, int fd, char *output, size_t *length, int *status) {
    struct pollfd poll_out = {.fd = fd, .events = POLLIN};
    bool eof = false;
    while (!dialog_cancel_requested(p)) {
        pid_t exited = wait_zenity(child, status, WNOHANG);
        if (exited < 0) {
            return false;
        }
        if (!eof) {
            ssize_t n;
            do {
                n = read(fd, output + *length, ZENITY_MAX_OUTPUT + 1U - *length);
                if (n > 0) {
                    *length += (size_t)n;
                    if (*length > ZENITY_MAX_OUTPUT) {
                        break;
                    }
                }
            } while (n > 0);
            eof = n == 0;
            if (*length > ZENITY_MAX_OUTPUT || (n < 0 && errno != EAGAIN && errno != EINTR)) {
                if (exited == 0) {
                    stop_zenity(child);
                }
                return false;
            }
        }
        if (exited == child) {
            return true;
        }
        (void)poll(eof ? NULL : &poll_out, eof ? 0U : 1U, 50);
    }
    stop_zenity(child);
    return false;
}

static void decode_zenity_paths(ush_file_dialog_result *res, char *output, size_t length, bool multiple) {
    if (length == 0U || memchr(output, '\0', length) != NULL) {
        res->status = USH_ERR_IO;
        return;
    }
    if (output[length - 1U] == '\n') {
        output[--length] = '\0';
    }
    output[length] = '\0';
    size_t count = 1U;
    if (multiple) {
        for (size_t i = 0U; i < length; i++) {
            if (output[i] == ZENITY_SEPARATOR) {
                count++;
            }
        }
    }
    res->paths = calloc(count, sizeof *res->paths);
    if (res->paths == NULL) {
        res->status = USH_ERR_NO_MEMORY;
        return;
    }
    char *path = output;
    for (size_t i = 0U; i < count; i++) {
        char *next = multiple ? strchr(path, ZENITY_SEPARATOR) : NULL;
        if (next != NULL) {
            *next++ = '\0';
        }
        if (path[0] != '/') {
            res->status = USH_ERR_IO;
            break;
        }
        res->paths[i] = ush_plat_strdup(path);
        if (res->paths[i] == NULL) {
            res->status = USH_ERR_NO_MEMORY;
            break;
        }
        res->path_count++;
        path = next;
    }
    if (res->path_count == count) {
        res->status = USH_OK;
    } else {
        ush_status failure = res->status;
        ush_file_dialog_result_deinit(res);
        res->status = failure;
    }
}

static ush_file_dialog_result run_zenity(const dialog_job *job) {
    ush_file_dialog_result res = {.status = USH_ERR_IO, .selected_filter = -1};
    char *output = malloc(ZENITY_MAX_OUTPUT + 1U);
    if (output == NULL) {
        res.status = USH_ERR_NO_MEMORY;
        return res;
    }
    int ends[2];
    if (pipe2(ends, O_CLOEXEC) != 0) {
        free(output);
        return res;
    }
    pid_t child = 0;
    int error = fcntl(ends[0], F_SETFL, O_NONBLOCK) == 0 ? spawn_zenity(job, ends[0], ends[1], &child) : errno;
    (void)close(ends[1]);
    if (error == 0) {
        size_t length = 0U;
        int status = 0;
        if (read_zenity_output(job->owner, child, ends[0], output, &length, &status) && WIFEXITED(status)) {
            int code = WEXITSTATUS(status);
            if (code == 0) {
                decode_zenity_paths(&res, output, length, job->multiple);
            } else if (code == 1) {
                res.status = USH_OK;
                res.cancelled = true;
            }
        }
    } else if (error == ENOENT) {
        res.status = USH_ERR_UNAVAILABLE;
    } else if (error == ENOMEM) {
        res.status = USH_ERR_NO_MEMORY;
    }
    (void)close(ends[0]);
    free(output);
    return res;
}

static void *dialog_worker(void *arg) {
    dialog_job *job = arg;
    ush_portal *p = job->owner;
    ush_file_dialog_result res = {
        .status = USH_ERR_UNAVAILABLE,
        .cancelled = false,
        .paths = NULL,
        .path_count = 0U,
        .selected_filter = -1,
    };

    dbus_api api = {0};
    dbus_conn *bus = NULL;
    char *req_path = NULL;
    if (!p->disable_dbus && dbus_api_load(&api)) {
        bus = dbus_connect_private(&api, p->bus_override);
        if (bus != NULL) {
            req_path = send_chooser_request(&api, bus, job);
        }
    }
    if (req_path != NULL) {
        while (!dialog_cancel_requested(p) && api.connection_read_write(bus, 50)) {
            dbus_msg *msg = NULL;
            bool done = false;
            while ((msg = api.connection_pop_message(bus)) != NULL) {
                const char *at = api.message_get_path(msg);
                if (api.message_is_signal(msg, PORTAL_REQUEST, "Response") && at != NULL && strcmp(at, req_path) == 0) {
                    res = parse_chooser_response(&api, job, msg);
                    api.message_unref(msg);
                    done = true;
                    break;
                }
                if (api.message_is_signal(msg, DBUS_IFACE, "NameOwnerChanged")) {
                    api.message_unref(msg);
                    done = true;
                    break;
                }
                api.message_unref(msg);
            }
            if (done) {
                break;
            }
        }
        if (dialog_cancel_requested(p)) {
            dbus_msg *reply =
                dbus_call(&api, bus, api.message_new_method_call(PORTAL_SVC, req_path, PORTAL_REQUEST, "Close"));
            if (reply != NULL) {
                api.message_unref(reply);
            }
            ush_file_dialog_result_deinit(&res);
            res.status = USH_OK;
            res.cancelled = true;
            res.selected_filter = -1;
        }
    }

    bool fallback = req_path == NULL && job->allow_zenity_fallback;
    free(req_path);
    dbus_api_unload(&api, bus);
    if (fallback && !dialog_cancel_requested(p)) {
        res = run_zenity(job);
    }
    if (job->allow_zenity_fallback && dialog_cancel_requested(p)) {
        ush_file_dialog_result_deinit(&res);
        res.status = USH_OK;
        res.cancelled = true;
    }
    free_dialog_job(job);

    pthread_mutex_lock(&p->mu);
    ush_file_dialog_result_deinit(&p->dialog_result);
    p->dialog_result = res;
    p->dialog_result_ready = true;
    pthread_mutex_unlock(&p->mu);
    return NULL;
}

ush_status ush_portal_open_with_config(const ush_portal_config *cfg, ush_portal **out) {
    if (out == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    ush_portal *p = calloc(1U, sizeof *p);
    if (p == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    atomic_init(&p->available, false);
    atomic_init(&p->initial_read_done, false);
    p->dialog_result.selected_filter = -1;
    if (pthread_mutex_init(&p->mu, NULL) != 0) {
        free(p);
        return USH_ERR_IO;
    }
    p->mu_ready = true;
    if (cfg != NULL) {
        p->disable_dbus = cfg->disable_dbus;
        p->disable_settings = cfg->disable_settings;
        if (cfg->bus_address != NULL) {
            p->bus_override = ush_plat_strdup(cfg->bus_address);
            if (p->bus_override == NULL) {
                ush_portal_close(p);
                return USH_ERR_NO_MEMORY;
            }
        }
    }
    if (!p->disable_dbus) {
        if (p->disable_settings) {
            atomic_store(&p->available, true);
        } else if (pthread_create(&p->settings_thread, NULL, settings_worker, p) == 0) {
            p->settings_started = true;
        }
    }
    if (!p->settings_started) {
        atomic_store(&p->initial_read_done, true);
    }
    *out = p;
    return USH_OK;
}

ush_status ush_portal_open(ush_portal **out) {
    return ush_portal_open_with_config(NULL, out);
}

void ush_portal_close(ush_portal *p) {
    if (p == NULL) {
        return;
    }
    if (p->mu_ready) {
        pthread_mutex_lock(&p->mu);
        p->stop_requested = true;
        p->dialog_cancel = true;
        bool join_settings = p->settings_started;
        bool join_dialog = p->dialog_active;
        pthread_mutex_unlock(&p->mu);
        if (join_dialog) {
            (void)pthread_join(p->dialog_thread, NULL);
        }
        if (join_settings) {
            (void)pthread_join(p->settings_thread, NULL);
        }
        ush_file_dialog_result_deinit(&p->dialog_result);
        (void)pthread_mutex_destroy(&p->mu);
    }
    free(p->bus_override);
    free(p);
}

bool ush_portal_is_available(const ush_portal *p) {
    return p != NULL && atomic_load(&p->available);
}

bool ush_portal_initial_read_done(const ush_portal *p) {
    return p != NULL && atomic_load(&p->initial_read_done);
}

bool ush_portal_appearance_get_v2(ush_portal *p, ush_portal_appearance *out) {
    if (p == NULL || out == NULL || !p->mu_ready) {
        return false;
    }
    pthread_mutex_lock(&p->mu);
    bool has = p->has_appearance;
    if (has) {
        *out = p->appearance;
    }
    pthread_mutex_unlock(&p->mu);
    return has;
}

bool ush_portal_poll_appearance_v2(ush_portal *p, ush_portal_appearance *out) {
    if (p == NULL || out == NULL || !p->mu_ready) {
        return false;
    }
    pthread_mutex_lock(&p->mu);
    bool dirty = p->appearance_dirty;
    if (dirty) {
        *out = p->appearance;
        p->appearance_dirty = false;
    }
    pthread_mutex_unlock(&p->mu);
    return dirty;
}

ush_status ush_portal_file_dialog_start_v2(ush_portal *p, const ush_file_dialog_request *req) {
    if (p == NULL || req == NULL || (req->filters == NULL && req->filter_count > 0U)) {
        return USH_ERR_INVALID_ARG;
    }
    if (!req->allow_zenity_fallback && (p->disable_dbus || !ush_portal_is_available(p))) {
        return USH_ERR_UNAVAILABLE;
    }
    ush_portal_file_dialog_cancel(p);

    dialog_job *job = calloc(1U, sizeof *job);
    if (job == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    job->owner = p;
    job->kind = req->kind;
    job->multiple = req->multiple;
    job->allow_zenity_fallback = req->allow_zenity_fallback;
    if (req->title != NULL) {
        job->title = ush_plat_strdup(req->title);
        if (job->title == NULL) {
            free_dialog_job(job);
            return USH_ERR_NO_MEMORY;
        }
    }
    if (req->parent_window != NULL) {
        job->parent = ush_plat_strdup(req->parent_window);
        if (job->parent == NULL) {
            free_dialog_job(job);
            return USH_ERR_NO_MEMORY;
        }
    }
    if (req->filter_count > 0U) {
        if (req->filter_count > SIZE_MAX / sizeof *job->filters) {
            free_dialog_job(job);
            return USH_ERR_OVERFLOW;
        }
        job->filters = calloc(req->filter_count, sizeof *job->filters);
        if (job->filters == NULL) {
            free_dialog_job(job);
            return USH_ERR_NO_MEMORY;
        }
        job->filter_count = req->filter_count;
        for (size_t i = 0U; i < req->filter_count; i++) {
            if (req->filters[i].name != NULL) {
                job->filters[i].name = ush_plat_strdup(req->filters[i].name);
                if (job->filters[i].name == NULL) {
                    free_dialog_job(job);
                    return USH_ERR_NO_MEMORY;
                }
            }
            if (req->filters[i].pattern != NULL) {
                job->filters[i].pattern = ush_plat_strdup(req->filters[i].pattern);
                if (job->filters[i].pattern == NULL) {
                    free_dialog_job(job);
                    return USH_ERR_NO_MEMORY;
                }
            }
        }
    }

    pthread_mutex_lock(&p->mu);
    p->dialog_cancel = false;
    p->dialog_result_ready = false;
    ush_file_dialog_result_deinit(&p->dialog_result);
    int rc = pthread_create(&p->dialog_thread, NULL, dialog_worker, job);
    if (rc == 0) {
        p->dialog_active = true;
    }
    pthread_mutex_unlock(&p->mu);
    if (rc != 0) {
        free_dialog_job(job);
        return USH_ERR_IO;
    }
    return USH_OK;
}

void ush_portal_file_dialog_cancel(ush_portal *p) {
    if (p == NULL || !p->mu_ready) {
        return;
    }
    pthread_mutex_lock(&p->mu);
    p->dialog_cancel = true;
    bool active = p->dialog_active;
    p->dialog_active = false;
    pthread_mutex_unlock(&p->mu);
    if (active) {
        (void)pthread_join(p->dialog_thread, NULL);
    }
}

bool ush_portal_file_dialog_poll(ush_portal *p, ush_file_dialog_result *out) {
    if (p == NULL || out == NULL || !p->mu_ready) {
        return false;
    }
    pthread_mutex_lock(&p->mu);
    bool ready = p->dialog_result_ready;
    bool need_join = false;
    if (ready) {
        *out = p->dialog_result;
        p->dialog_result = (ush_file_dialog_result){.selected_filter = -1};
        p->dialog_result_ready = false;
        if (p->dialog_active) {
            p->dialog_active = false;
            need_join = true;
        }
    }
    pthread_mutex_unlock(&p->mu);
    if (need_join) {
        (void)pthread_join(p->dialog_thread, NULL);
    }
    return ready;
}

void ush_file_dialog_result_deinit(ush_file_dialog_result *res) {
    if (res == NULL) {
        return;
    }
    if (res->paths != NULL) {
        for (size_t i = 0U; i < res->path_count; i++) {
            free(res->paths[i]);
        }
        free(res->paths);
    }
    *res = (ush_file_dialog_result){.selected_filter = -1};
}

#undef ush_portal_appearance_get
#undef ush_portal_poll_appearance
#undef ush_portal_file_dialog_start

typedef struct portal_appearance_v1 {
    ush_color_scheme color_scheme;
    bool has_accent;
    uint32_t accent_rgba;
    bool has_wheel_scroll_lines;
    int32_t wheel_scroll_lines;
} portal_appearance_v1;

typedef struct file_dialog_request_v1 {
    ush_file_dialog_kind kind;
    const char *title;
    const char *parent_window;
    const ush_file_filter *filters;
    size_t filter_count;
    bool multiple;
} file_dialog_request_v1;

static_assert(sizeof(portal_appearance_v1) == offsetof(ush_portal_appearance, initial_read_done),
              "portal appearance ABI prefix");
static_assert(offsetof(file_dialog_request_v1, multiple) == offsetof(ush_file_dialog_request, multiple),
              "file dialog request ABI prefix");

bool ush_portal_appearance_get(ush_portal *p, portal_appearance_v1 *out);
bool ush_portal_poll_appearance(ush_portal *p, portal_appearance_v1 *out);
ush_status ush_portal_file_dialog_start(ush_portal *p, const file_dialog_request_v1 *req);

bool ush_portal_appearance_get(ush_portal *p, portal_appearance_v1 *out) {
    ush_portal_appearance snapshot;
    if (out == NULL || !ush_portal_appearance_get_v2(p, &snapshot)) {
        return false;
    }
    memcpy(out, &snapshot, sizeof *out);
    return true;
}

bool ush_portal_poll_appearance(ush_portal *p, portal_appearance_v1 *out) {
    ush_portal_appearance snapshot;
    if (out == NULL || !ush_portal_poll_appearance_v2(p, &snapshot)) {
        return false;
    }
    memcpy(out, &snapshot, sizeof *out);
    return true;
}

ush_status ush_portal_file_dialog_start(ush_portal *p, const file_dialog_request_v1 *req) {
    if (req == NULL) {
        return ush_portal_file_dialog_start_v2(p, NULL);
    }
    ush_file_dialog_request expanded = {0};
    memcpy(&expanded, req, offsetof(file_dialog_request_v1, multiple) + sizeof req->multiple);
    return ush_portal_file_dialog_start_v2(p, &expanded);
}
