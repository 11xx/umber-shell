#define _POSIX_C_SOURCE 200809L

#include <umber-shell/plat.h>

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_MULTIPLE_MASTERS_H

#if USH_HAVE_FONTCONFIG
#include <fontconfig/fontconfig.h>
#endif

#if USH_HAVE_SDBUS
#include <pthread.h>
#include <stdatomic.h>
#include <systemd/sd-bus.h>
#endif

static void pause_briefly(void) {
    struct timespec duration = {.tv_nsec = 1000000L};
    (void)nanosleep(&duration, NULL);
}

static void test_zenity(void) {
    char dir[] = "./ush-test-zenity-XXXXXX";
    assert(mkdtemp(dir) != NULL);
    char *script = NULL;
    assert(ush_xdg_join_path(dir, "zenity", &script) == USH_OK);
    char *started = NULL;
    assert(ush_xdg_join_path(dir, "started", &started) == USH_OK);
    const char fixture[] = "#!/bin/sh\n"
                           "test \"$1\" = --file-selection || exit 5\n"
                           "if [ \"$4\" = wait ]; then\n"
                           "    : > \"$USH_TEST_ZENITY_STARTED\"\n"
                           "    exec /bin/sleep 30\n"
                           "fi\n"
                           "test \"$4\" = 'Choose a file' && test \"$5\" = --multiple && "
                           "test \"$6\" = --modal && test \"$7\" = --attach=0xba && "
                           "test \"$8\" = '--file-filter=Documents | *.txt' || exit 5\n"
                           "printf '/first path.txt\\037/second\\npath.txt\\n'\n";
    FILE *file = fopen(script, "w");
    assert(file != NULL && fwrite(fixture, 1U, sizeof fixture - 1U, file) == sizeof fixture - 1U);
    assert(fclose(file) == 0 && chmod(script, 0700) == 0);
    assert(setenv("USH_TEST_ZENITY_STARTED", started, 1) == 0);
    const char *original = getenv("PATH");
    char *old_path = original != NULL ? strdup(original) : NULL;
    assert(setenv("PATH", dir, 1) == 0);

    ush_portal *p = NULL;
    ush_portal_config config = {.disable_dbus = true};
    assert(ush_portal_open_with_config(&config, &p) == USH_OK && ush_portal_initial_read_done(p));
    ush_file_filter filter = {.name = "Documents", .pattern = "txt"};
    ush_file_dialog_request req = {.parent_window = "x11:ba", .filters = &filter, .filter_count = 1U, .multiple = true};
    assert(ush_portal_file_dialog_start(p, &req) == USH_ERR_UNAVAILABLE);
    req.allow_zenity_fallback = true;
    assert(ush_portal_file_dialog_start(p, &req) == USH_OK);
    ush_file_dialog_result result = {0};
    bool ready = false;
    for (unsigned i = 0U; i < 3000U && !ready; i++) {
        ready = ush_portal_file_dialog_poll(p, &result);
        pause_briefly();
    }
    assert(ready && result.status == USH_OK && !result.cancelled && result.path_count == 2U);
    assert(strcmp(result.paths[0], "/first path.txt") == 0 && strcmp(result.paths[1], "/second\npath.txt") == 0);
    assert(result.selected_filter == -1);
    ush_file_dialog_result_deinit(&result);

    req.title = "wait";
    assert(ush_portal_file_dialog_start(p, &req) == USH_OK);
    for (unsigned i = 0U; i < 3000U && access(started, F_OK) != 0; i++) {
        pause_briefly();
    }
    assert(access(started, F_OK) == 0);
    ush_portal_file_dialog_cancel(p);
    assert(ush_portal_file_dialog_poll(p, &result) && result.status == USH_OK && result.cancelled);
    ush_file_dialog_result_deinit(&result);
    ush_portal_close(p);

    if (old_path != NULL) {
        assert(setenv("PATH", old_path, 1) == 0);
        free(old_path);
    } else {
        assert(unsetenv("PATH") == 0);
    }
    assert(unsetenv("USH_TEST_ZENITY_STARTED") == 0);
    assert(unlink(script) == 0 && unlink(started) == 0 && rmdir(dir) == 0);
    free(script);
    free(started);
}

static const struct glyph_set {
    uint32_t script;
    FT_ULong glyphs[3];
} samples[] = {
    {USH_SCRIPT_CJK, {0x4e00, 0x3042, 0xac00}},    {USH_SCRIPT_THAI, {0x0e01, 0x0e34, 0x0e48}},
    {USH_SCRIPT_ARABIC, {0x0628, 0x064e, 0x064a}}, {USH_SCRIPT_DEVANAGARI, {0x0915, 0x094d, 0x093f}},
    {USH_SCRIPT_HEBREW, {0x05d0, 0x05b0, 0x05ea}}, {USH_SCRIPT_EMOJI, {0x1f600, 0x1f680}},
};

static uint32_t check_glyph_coverage(const ush_font_set *set, FT_Library ft) {
    uint32_t covered = 0U;
    for (size_t i = 0U; i < set->count; i++) {
        const umber_face *candidate = &set->faces[i];
        FT_Face face = NULL;
        assert(FT_New_Face(ft, candidate->path, candidate->index, &face) == 0);
        assert(FT_Select_Charmap(face, FT_ENCODING_UNICODE) == 0);
        uint32_t mask = set->script_masks[i];
        for (size_t k = 0U; k < sizeof samples / sizeof samples[0]; k++) {
            if ((mask & samples[k].script) != 0U) {
                for (size_t g = 0U; g < 3U && samples[k].glyphs[g] != 0U; g++) {
                    assert(FT_Get_Char_Index(face, samples[k].glyphs[g]) != 0U);
                }
            }
        }
        if ((mask & USH_SCRIPT_EMOJI) != 0U) {
            assert(FT_HAS_COLOR(face));
        }
        covered |= mask;
        assert(FT_Done_Face(face) == 0);
    }
    assert(set->covered_scripts == covered);
    return covered;
}

#if USH_HAVE_FONTCONFIG
static bool installed_family(const char *family) {
    FcConfig *config = FcInitLoadConfigAndFonts();
    assert(config != NULL);
    FcPattern *pattern = FcPatternCreate();
    assert(pattern != NULL && FcPatternAddString(pattern, FC_FAMILY, (const FcChar8 *)family));
    assert(FcConfigSubstitute(config, pattern, FcMatchPattern));
    FcDefaultSubstitute(pattern);
    FcResult status;
    FcPattern *match = FcFontMatch(config, pattern, &status);
    FcChar8 *name = NULL;
    bool found = match != NULL && FcPatternGetString(match, FC_FAMILY, 0, &name) == FcResultMatch &&
                 FcStrCmpIgnoreCase(name, (const FcChar8 *)family) == 0;
    if (match != NULL) {
        FcPatternDestroy(match);
    }
    FcPatternDestroy(pattern);
    FcConfigDestroy(config);
    return found;
}

static void test_fontconfig_weight_precedence(FT_Library ft) {
    if (!installed_family("Adwaita Sans")) {
        puts("SKIP: P2 six named weights (Adwaita Sans unavailable)");
        return;
    }
    ush_font_discover_config cfg = {.sans_family = "Adwaita Sans", .group = 12};
    ush_font_set set = {0};
    assert(ush_fonts_discover(&cfg, &set) == USH_OK);
    unsigned weights = 0U;
    for (size_t i = 0U; i < set.count; i++) {
        const umber_face *candidate = &set.faces[i];
        assert(candidate->group == cfg.group);
        if (candidate->family != USH_FONT_FAMILY_SANS) {
            continue;
        }
        FT_Face face = NULL;
        assert(FT_New_Face(ft, candidate->path, candidate->index, &face) == 0);
        assert(strcmp(face->family_name, cfg.sans_family) == 0);
        int weight = candidate->weight;
        assert(weight >= 300 && weight <= 800 && weight % 100 == 0);
        weights |= 1U << (unsigned)((weight - 300) / 100);
        if (weight != 400) {
            assert(candidate->index >> 16 != 0);
            FT_MM_Var *axes = NULL;
            assert(FT_Get_MM_Var(face, &axes) == 0);
            FT_Fixed *coords = calloc(axes->num_axis, sizeof *coords);
            assert(coords != NULL && FT_Get_Var_Design_Coordinates(face, axes->num_axis, coords) == 0);
            bool found = false;
            for (FT_UInt a = 0U; a < axes->num_axis; a++) {
                if (axes->axis[a].tag == FT_MAKE_TAG('w', 'g', 'h', 't')) {
                    found = (int)(coords[a] / 65536L) == weight;
                }
            }
            assert(found);
            free(coords);
            assert(FT_Done_MM_Var(ft, axes) == 0);
        }
        assert(FT_Done_Face(face) == 0);
    }
    assert(weights == 0x3fU);
    ush_font_set_deinit(&set);
    puts("OK: P2 Fontconfig precedence and all six FreeType named weights passed");
}
#endif

static void test_font_coverage(void) {
    FT_Library ft = NULL;
    assert(FT_Init_FreeType(&ft) == 0);
    ush_font_set set = {0};
    assert(ush_fonts_discover(NULL, &set) == USH_OK);
    uint32_t covered = check_glyph_coverage(&set, ft);
#if USH_HAVE_FONTCONFIG
    if (installed_family("Noto Sans CJK JP")) {
        assert((covered & USH_SCRIPT_CJK) != 0U);
    }
    if (installed_family("Noto Color Emoji")) {
        assert((covered & USH_SCRIPT_EMOJI) != 0U);
    }
    test_fontconfig_weight_precedence(ft);
#endif
    printf("OK: P2 FreeType verified discovered script coverage (mask 0x%02x)\n", (unsigned)covered);
    ush_font_set_deinit(&set);
    ush_font_discover_config cfg = {.skip_fontconfig = true};
    assert(ush_fonts_discover(&cfg, &set) == USH_OK);
    (void)check_glyph_coverage(&set, ft);
    ush_font_set_deinit(&set);
    assert(FT_Done_FreeType(ft) == 0);
}

#if USH_HAVE_SDBUS
#define SERVICE "org.freedesktop.portal.Desktop"
#define OBJECT "/org/freedesktop/portal/desktop"
#define SETTINGS "org.freedesktop.portal.Settings"
#define APPEARANCE "org.freedesktop.appearance"
#define GNOME "org.gnome.desktop.interface"
#define KDE "org.kde.kdeglobals.KDE"

static int settings_read(sd_bus_message *msg, void *data, sd_bus_error *error) {
    (void)error;
    const char *space = NULL;
    const char *key = NULL;
    assert(sd_bus_message_read(msg, "ss", &space, &key) > 0);
    int state = *(const int *)data;
    if (state == 1 && strcmp(sd_bus_message_get_member(msg), "Read") == 0) {
        if (strcmp(space, APPEARANCE) == 0 && strcmp(key, "reduced-motion") == 0) {
            return sd_bus_reply_method_return(msg, "v", "v", "u", 0U);
        }
        if (strcmp(space, GNOME) == 0 && strcmp(key, "enable-animations") == 0) {
            return sd_bus_reply_method_return(msg, "v", "v", "b", 0);
        }
        if (strcmp(space, KDE) == 0 && strcmp(key, "ReducedTransparency") == 0) {
            return sd_bus_reply_method_return(msg, "v", "v", "s", "true");
        }
    }
    if (state == 2 && strcmp(sd_bus_message_get_member(msg), "ReadOne") == 0) {
        if (strcmp(space, GNOME) == 0 && strcmp(key, "enable-animations") == 0) {
            return sd_bus_reply_method_return(msg, "v", "b", 0);
        }
        if (strcmp(space, APPEARANCE) == 0 && strcmp(key, "reduced-transparency") == 0) {
            return sd_bus_reply_method_return(msg, "v", "u", 0U);
        }
    }
    return sd_bus_reply_method_errorf(msg, "org.freedesktop.portal.Error.NotFound", "Absent setting");
}

static ush_portal_appearance wait_settings(sd_bus *bus, ush_portal *p) {
    ush_portal_appearance out = {0};
    for (unsigned i = 0U; i < 3000U; i++) {
        assert(sd_bus_process(bus, NULL) >= 0);
        if (ush_portal_poll_appearance(p, &out)) {
            assert(ush_portal_initial_read_done(p) && out.initial_read_done);
            return out;
        }
        pause_briefly();
    }
    assert(false && "portal settings timed out");
    return out;
}

static void test_settings(void) {
    if (getenv("USH_TEST_PRIVATE_PORTAL_BUS") == NULL) {
        puts("SKIP: P2 settings fixture requires a private D-Bus session");
        return;
    }
    static const sd_bus_vtable vtable[] = {
        SD_BUS_VTABLE_START(0),
        SD_BUS_METHOD("ReadOne", "ss", "v", settings_read, SD_BUS_VTABLE_UNPRIVILEGED),
        SD_BUS_METHOD("Read", "ss", "v", settings_read, SD_BUS_VTABLE_UNPRIVILEGED),
        SD_BUS_SIGNAL("SettingChanged", "ssv", 0),
        SD_BUS_VTABLE_END,
    };
    sd_bus *bus = NULL;
    assert(sd_bus_open_user(&bus) >= 0);
    int state = 0;
    assert(sd_bus_add_object_vtable(bus, NULL, OBJECT, SETTINGS, vtable, &state) >= 0);
    assert(sd_bus_request_name(bus, SERVICE, 0U) >= 0);

    ush_portal *p = NULL;
    assert(ush_portal_open(&p) == USH_OK);
    ush_portal_appearance out = wait_settings(bus, p);
    assert(!out.has_reduced_motion && !out.has_reduced_transparency && out.color_scheme == USH_COLOR_SCHEME_UNKNOWN);
    assert(ush_portal_appearance_get(p, &out) && out.initial_read_done);
    assert(!ush_portal_poll_appearance(p, &out));
    ush_portal_close(p);

    state = 1;
    assert(ush_portal_open(&p) == USH_OK);
    out = wait_settings(bus, p);
    assert(out.has_reduced_motion && !out.reduced_motion);
    assert(out.has_reduced_transparency && out.reduced_transparency);
    assert(sd_bus_emit_signal(bus, OBJECT, SETTINGS, "SettingChanged", "ssv", APPEARANCE, "reduced-transparency", "b",
                              0) >= 0);
    out = wait_settings(bus, p);
    assert(out.has_reduced_transparency && !out.reduced_transparency);
    ush_portal_close(p);

    state = 2;
    assert(ush_portal_open(&p) == USH_OK);
    out = wait_settings(bus, p);
    assert(out.has_reduced_motion && out.reduced_motion);
    assert(out.has_reduced_transparency && !out.reduced_transparency);
    ush_portal_close(p);
    (void)sd_bus_flush_close_unref(bus);
    puts("OK: P2 private partial portal, Read/ReadOne, accessibility precedence, and live settings passed");
}

#define WATCHER "org.kde.StatusNotifierWatcher"
#define WATCHER_PATH "/StatusNotifierWatcher"

typedef struct watcher_fixture {
    sd_bus *bus;
    bool host;
    bool accept;
    char item[128];
    unsigned attempts;
    atomic_bool stop;
} watcher_fixture;

static int watcher_host(sd_bus *bus, const char *path, const char *interface, const char *property,
                        sd_bus_message *reply, void *userdata, sd_bus_error *error) {
    (void)bus;
    (void)path;
    (void)interface;
    (void)property;
    (void)error;
    watcher_fixture *w = userdata;
    return sd_bus_message_append(reply, "b", (int)w->host);
}

static int watcher_register(sd_bus_message *msg, void *userdata, sd_bus_error *error) {
    (void)error;
    watcher_fixture *w = userdata;
    const char *item = NULL;
    assert(sd_bus_message_read(msg, "s", &item) > 0);
    assert(strcmp(item, sd_bus_message_get_sender(msg)) == 0);
    assert(strlen(item) + sizeof "/StatusNotifierItem" <= sizeof w->item);
    snprintf(w->item, sizeof w->item, "%s/StatusNotifierItem", item);
    w->attempts++;
    if (!w->accept) {
        return sd_bus_reply_method_errorf(msg, SD_BUS_ERROR_FAILED, "Registration refused");
    }
    return sd_bus_reply_method_return(msg, "");
}

static void *watcher_serve(void *userdata) {
    watcher_fixture *w = userdata;
    while (!atomic_load(&w->stop)) {
        int result = sd_bus_process(w->bus, NULL);
        assert(result >= 0);
        if (result == 0) {
            assert(sd_bus_wait(w->bus, 10000U) >= 0);
        }
    }
    return NULL;
}

static void expect_tray(watcher_fixture *w, ush_tray **tray, bool available) {
    pthread_t worker;
    atomic_store(&w->stop, false);
    if (w->bus != NULL) {
        assert(pthread_create(&worker, NULL, watcher_serve, w) == 0);
    }
    if (*tray == NULL) {
        ush_tray_config cfg = {.app_id = "org.example.Fixture"};
        assert(ush_tray_open(&cfg, tray) == USH_OK);
    }
    for (unsigned i = 0U; i < 2000U && ush_tray_is_available(*tray) != available; i++) {
        assert(!ush_tray_poll(*tray, NULL));
        pause_briefly();
    }
    assert(ush_tray_is_available(*tray) == available);
    atomic_store(&w->stop, true);
    if (w->bus != NULL) {
        assert(pthread_join(worker, NULL) == 0);
    }
}

static void test_tray_availability(void) {
    if (getenv("USH_TEST_PRIVATE_PORTAL_BUS") == NULL) {
        puts("SKIP: tray fixture requires a private D-Bus session");
        return;
    }
    static const sd_bus_vtable vtable[] = {
        SD_BUS_VTABLE_START(0),
        SD_BUS_METHOD("RegisterStatusNotifierItem", "s", "", watcher_register, SD_BUS_VTABLE_UNPRIVILEGED),
        SD_BUS_PROPERTY("IsStatusNotifierHostRegistered", "b", watcher_host, 0, 0),
        SD_BUS_VTABLE_END,
    };
    watcher_fixture w = {.host = true};
    assert(sd_bus_open_user(&w.bus) >= 0);
    assert(sd_bus_add_object_vtable(w.bus, NULL, WATCHER_PATH, WATCHER, vtable, &w) >= 0);
    assert(sd_bus_request_name(w.bus, WATCHER, 0U) >= 0);
    ush_tray *tray = NULL;
    expect_tray(&w, &tray, false);
    assert(w.attempts == 1U);
    w.accept = true;
    assert(sd_bus_emit_signal(w.bus, WATCHER_PATH, WATCHER, "StatusNotifierHostRegistered", "") >= 0);
    expect_tray(&w, &tray, true);
    w.host = false;
    assert(sd_bus_emit_signal(w.bus, WATCHER_PATH, WATCHER, "StatusNotifierHostUnregistered", "") >= 0);
    expect_tray(&w, &tray, false);
    w.host = true;
    assert(sd_bus_emit_signal(w.bus, WATCHER_PATH, WATCHER, "StatusNotifierHostRegistered", "") >= 0);
    expect_tray(&w, &tray, true);
    assert(sd_bus_emit_signal(w.bus, WATCHER_PATH, WATCHER, "StatusNotifierItemUnregistered", "s", w.item) >= 0);
    expect_tray(&w, &tray, false);
    assert(sd_bus_emit_signal(w.bus, WATCHER_PATH, WATCHER, "StatusNotifierHostRegistered", "") >= 0);
    expect_tray(&w, &tray, true);
    w.bus = sd_bus_flush_close_unref(w.bus);
    expect_tray(&w, &tray, false);
    assert(sd_bus_open_user(&w.bus) >= 0);
    assert(sd_bus_add_object_vtable(w.bus, NULL, WATCHER_PATH, WATCHER, vtable, &w) >= 0);
    assert(sd_bus_request_name(w.bus, WATCHER, 0U) >= 0);
    expect_tray(&w, &tray, true);
    ush_tray_close(tray);
    (void)sd_bus_flush_close_unref(w.bus);
    puts("OK: private tray refusal, host and item loss, watcher replacement and recovery passed");
}
#endif

int main(void) {
    test_zenity();
    puts("OK: P2 Zenity opt-in, argv, multiple paths, and cancellation passed");
    test_font_coverage();
#if USH_HAVE_SDBUS
    test_settings();
    test_tray_availability();
#endif
    return 0;
}
