#ifndef UMBER_SHELL_PLAT_H
#define UMBER_SHELL_PLAT_H

/*
 * umber-shell desktop platform integration C11/C++26 interface (`libush_plat.a`).
 *
 * Standing defaults (in addition to `common.h`):
 * - Zero mutable globals: every subsystem holds all runtime state inside its
 *   explicit opaque context (`ush_portal`, `ush_tray`) or caller-owned struct
 *   (`ush_xdg_dirs`, `ush_state_snapshot`, `ush_font_set`).
 * - Graceful unavailability: `ush_portal` and `ush_tray` open cleanly even on
 *   headless systems without D-Bus, reporting availability via `*_is_available`.
 * - Threading: `ush_portal` queries and polls are internally synchronized with
 *   its background D-Bus worker thread. `ush_tray` is single-threaded and
 *   exposes a pollable file descriptor (`ush_tray_fd`).
 * - Ownership: heap strings returned via `char **` out-parameters must be freed
 *   by the caller with `free()`. Struct collections have matching `*_deinit`
 *   cleanups.
 */

#include <umber-shell/common.h>
#include <umber.h>

#ifdef __cplusplus
extern "C" {
#endif

#define USH_SCRIPT_BASE UINT32_C(0)
#define USH_SCRIPT_CJK (UINT32_C(1) << 0)
#define USH_SCRIPT_THAI (UINT32_C(1) << 1)
#define USH_SCRIPT_ARABIC (UINT32_C(1) << 2)
#define USH_SCRIPT_DEVANAGARI (UINT32_C(1) << 3)
#define USH_SCRIPT_HEBREW (UINT32_C(1) << 4)
#define USH_SCRIPT_SYMBOLS (UINT32_C(1) << 5)
#define USH_SCRIPT_EMOJI (UINT32_C(1) << 6)

typedef struct ush_portal ush_portal;
typedef struct ush_tray ush_tray;

/* XDG Desktop Portal Appearance & async FileChooser. */
typedef enum ush_color_scheme {
    USH_COLOR_SCHEME_UNKNOWN = 0,
    USH_COLOR_SCHEME_NO_PREFERENCE,
    USH_COLOR_SCHEME_DARK,
    USH_COLOR_SCHEME_LIGHT,
} ush_color_scheme;

typedef struct ush_portal_config {
    const char *bus_address; /* nullable: overrides DBUS_SESSION_BUS_ADDRESS */
    bool disable_dbus; /* true forces graceful unavailable mode without dlopen */
    bool disable_settings; /* true skips background appearance polling (dialog-only callers) */
} ush_portal_config;

typedef struct ush_portal_appearance {
    ush_color_scheme color_scheme;
    bool has_accent;
    uint32_t accent_rgba;
    bool has_wheel_scroll_lines;
    int32_t wheel_scroll_lines;
    bool initial_read_done;
    bool has_reduced_motion;
    bool reduced_motion;
    bool has_reduced_transparency;
    bool reduced_transparency;
} ush_portal_appearance;

typedef enum ush_file_dialog_kind {
    USH_FILE_DIALOG_OPEN_FILE = 0,
    USH_FILE_DIALOG_OPEN_FOLDER,
    USH_FILE_DIALOG_SAVE_FILE,
} ush_file_dialog_kind;

typedef struct ush_file_filter {
    const char *name;
    const char *pattern;
} ush_file_filter;

typedef struct ush_file_dialog_request {
    ush_file_dialog_kind kind;
    const char *title;
    const char *parent_window;
    const ush_file_filter *filters;
    size_t filter_count;
    bool multiple;
    bool allow_zenity_fallback; /* try Zenity if the portal cannot start this request */
} ush_file_dialog_request;

typedef struct ush_file_dialog_result {
    ush_status status;
    bool cancelled;
    char **paths;
    size_t path_count;
    int32_t selected_filter;
} ush_file_dialog_result;

ush_status ush_portal_open(ush_portal **out);
ush_status ush_portal_open_with_config(const ush_portal_config *cfg, ush_portal **out);
void ush_portal_close(ush_portal *p);
bool ush_portal_is_available(const ush_portal *p);
/* True once initial settings discovery finishes, including on a partial or unavailable portal.
 * Settings disabled in the config are considered complete at open. */
bool ush_portal_initial_read_done(const ush_portal *p);

/* Struct-bearing entry points select the ABI for this header's struct layouts. */
bool ush_portal_appearance_get_v2(ush_portal *p, ush_portal_appearance *out);
bool ush_portal_poll_appearance_v2(ush_portal *p, ush_portal_appearance *out);
#define ush_portal_appearance_get ush_portal_appearance_get_v2
#define ush_portal_poll_appearance ush_portal_poll_appearance_v2

ush_status ush_portal_file_dialog_start_v2(ush_portal *p, const ush_file_dialog_request *req);
#define ush_portal_file_dialog_start ush_portal_file_dialog_start_v2
void ush_portal_file_dialog_cancel(ush_portal *p);
bool ush_portal_file_dialog_poll(ush_portal *p, ush_file_dialog_result *out);
void ush_file_dialog_result_deinit(ush_file_dialog_result *res);

/* Decodes RFC 8089 file:/// and file://localhost/ URIs; caller frees *out_path. */
ush_status ush_portal_decode_file_uri(const char *uri, char **out_path);

/* StatusNotifierItem + DBusMenu system tray host. */
typedef struct ush_tray_menu_item {
    int32_t id;
    const char *label;
    bool is_separator;
    bool enabled;
    bool visible;
} ush_tray_menu_item;

typedef struct ush_tray_config {
    const char *app_id;
    const char *title;
    const char *category;
    const char *icon_name;
    const unsigned char *icon_argb;
    int32_t icon_width;
    int32_t icon_height;
    const ush_tray_menu_item *items;
    size_t item_count;
    bool disable_bus; /* true keeps tray inactive without touching session D-Bus */
} ush_tray_config;

typedef enum ush_tray_event_kind {
    USH_TRAY_EVENT_NONE = 0,
    USH_TRAY_EVENT_ACTIVATE,
    USH_TRAY_EVENT_SECONDARY_ACTIVATE,
    USH_TRAY_EVENT_MENU_CLICK,
    USH_TRAY_EVENT_SCROLL,
} ush_tray_event_kind;

typedef struct ush_tray_event {
    ush_tray_event_kind kind;
    int32_t menu_item_id;
    int32_t scroll_delta;
    bool scroll_horizontal;
} ush_tray_event;

ush_status ush_tray_open(const ush_tray_config *cfg, ush_tray **out);
void ush_tray_close(ush_tray *t);
/* Requires a watcher, registered item and live host. Pump ush_tray_poll before checking,
 * including when it returns no action. */
bool ush_tray_is_available(const ush_tray *t);
int ush_tray_fd(const ush_tray *t);

ush_status ush_tray_set_tooltip(ush_tray *t, const char *title, const char *subtitle);
ush_status ush_tray_set_status(ush_tray *t, const char *status);
ush_status ush_tray_set_menu(ush_tray *t, const ush_tray_menu_item *items, size_t item_count);
ush_status ush_tray_set_icon_argb(ush_tray *t, int32_t width, int32_t height, const unsigned char *argb);
bool ush_tray_poll(ush_tray *t, ush_tray_event *out_event);

/* XDG directory resolution, atomic files, and SHA-256 base-hash delta state. */
typedef struct ush_xdg_overrides {
    const char *config_dir;
    const char *data_dir;
    const char *state_dir;
    const char *cache_dir;
    const char *runtime_dir;
    const char *combined_root;
} ush_xdg_overrides;

typedef struct ush_xdg_dirs {
    char *config_dir;
    char *data_dir;
    char *state_dir;
    char *cache_dir;
    char *runtime_dir;
} ush_xdg_dirs;

ush_status ush_xdg_resolve(const char *app_name, const ush_xdg_overrides *overrides, ush_xdg_dirs *out);
void ush_xdg_dirs_deinit(ush_xdg_dirs *dirs);
ush_status ush_xdg_mkdir_p(const char *path, uint32_t mode);
ush_status ush_xdg_join_path(const char *base, const char *sub, char **out_path);

void ush_sha256_hex(const unsigned char *data, size_t len, char out_hex[65]);
ush_status ush_sha256_file_hex(const char *path, char out_hex[65]);
ush_status ush_file_write_atomic(const char *path, const void *data, size_t len);
ush_status ush_file_read_all(const char *path, size_t max_bytes, unsigned char **out_data, size_t *out_len);

typedef enum ush_state_load_kind {
    USH_STATE_BASE_ONLY = 0,
    USH_STATE_DELTA_APPLIED,
    USH_STATE_BASE_HASH_CHANGED,
} ush_state_load_kind;

typedef struct ush_state_snapshot {
    ush_state_load_kind kind;
    char base_sha256[65];
    char *delta_data;
    size_t delta_len;
} ush_state_snapshot;

ush_status ush_state_file_load(const char *base_path, ush_byte_view fallback_base, const char *state_path,
                               ush_state_snapshot *out);
ush_status ush_state_file_save_delta(const char *state_path, const char *base_path, const char base_sha256[65],
                                     const void *delta_data, size_t delta_len);
ush_status ush_state_file_save_base(const char *base_path, const char *state_path, const void *base_data,
                                    size_t base_len, char out_new_sha256[65]);
ush_status ush_state_file_reset(const char *state_path);
void ush_state_snapshot_deinit(ush_state_snapshot *snap);

/* Fontconfig multi-script face discovery for umber. */
typedef enum ush_font_family {
    USH_FONT_FAMILY_SANS = 0,
    USH_FONT_FAMILY_MONO = 1,
    USH_FONT_FAMILY_CJK = 4,
    USH_FONT_FAMILY_THAI = 7,
    USH_FONT_FAMILY_ARABIC = 8,
    USH_FONT_FAMILY_DEVANAGARI = 9,
    USH_FONT_FAMILY_HEBREW = 10,
    USH_FONT_FAMILY_SYMBOLS = 11,
    USH_FONT_FAMILY_SYMBOLS2 = 12,
    USH_FONT_FAMILY_EMOJI = 13,
} ush_font_family;

typedef struct ush_font_discover_config {
    const char *sans_override_path;
    const char *sans_family;
    const char *mono_family;
    int group;
    bool skip_fontconfig;
} ush_font_discover_config;

typedef struct ush_font_set {
    umber_face *faces;
    uint32_t *script_masks;
    char **owned_paths;
    size_t count;
    uint32_t covered_scripts;
} ush_font_set;

ush_status ush_fonts_discover(const ush_font_discover_config *cfg, ush_font_set *out);
void ush_font_set_deinit(ush_font_set *set);

#ifdef __cplusplus
}
#endif

#endif
