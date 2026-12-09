#define _POSIX_C_SOURCE 200809L

#include <umber-shell/plat.h>

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void test_sha256_and_state_file(void) {
    /* FIPS 180-4 SHA-256 test vector for "abc". */
    char hex[65];
    ush_sha256_hex((const unsigned char *)"abc", 3U, hex);
    assert(strcmp(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") == 0);

    char dir_tmpl[] = "/tmp/ush-plat-test-XXXXXX";
    char *tmp_dir = mkdtemp(dir_tmpl);
    assert(tmp_dir != NULL);

    char *base_path = NULL;
    char *state_path = NULL;
    assert(ush_xdg_join_path(tmp_dir, "config/layout.dsl", &base_path) == USH_OK);
    assert(ush_xdg_join_path(tmp_dir, "state/workspace.state", &state_path) == USH_OK);

    const char *base_v1 = "layout classic\n  sidebar 240\n";
    assert(ush_file_write_atomic(base_path, base_v1, strlen(base_v1)) == USH_OK);

    ush_state_snapshot snap = {0};
    assert(ush_state_file_load(base_path, ush_byte_view_make(NULL, 0U), state_path, &snap) == USH_OK);
    assert(snap.kind == USH_STATE_BASE_ONLY);
    char base_sha[65];
    memcpy(base_sha, snap.base_sha256, 65U);
    ush_state_snapshot_deinit(&snap);

    /* Save runtime drag delta strictly under state_path (never clobbering base_path). */
    const char *delta = "sidebar 310\n";
    assert(ush_state_file_save_delta(state_path, base_path, base_sha, delta, strlen(delta)) == USH_OK);
    assert(ush_state_file_load(base_path, ush_byte_view_make(NULL, 0U), state_path, &snap) == USH_OK);
    assert(snap.kind == USH_STATE_DELTA_APPLIED);
    assert(snap.delta_data != NULL && strcmp(snap.delta_data, delta) == 0);
    ush_state_snapshot_deinit(&snap);

    /* Hand-editing base_path changes SHA-256 and overrides stale runtime delta immediately. */
    const char *base_v2 = "layout classic\n  sidebar 280\n";
    assert(ush_file_write_atomic(base_path, base_v2, strlen(base_v2)) == USH_OK);
    assert(ush_state_file_load(base_path, ush_byte_view_make(NULL, 0U), state_path, &snap) == USH_OK);
    assert(snap.kind == USH_STATE_BASE_HASH_CHANGED);
    assert(snap.delta_data == NULL);
    ush_state_snapshot_deinit(&snap);

    /* Explicit save-to-config updates base hash and resets delta cleanly. */
    char new_sha[65] = "";
    assert(ush_state_file_save_base(base_path, state_path, base_v2, strlen(base_v2), new_sha) == USH_OK);
    assert(strlen(new_sha) == 64U && strcmp(new_sha, base_sha) != 0);
    assert(ush_state_file_reset(state_path) == USH_OK);
    assert(ush_state_file_reset(state_path) == USH_OK);

    (void)unlink(base_path);
    char *cfg_dir = NULL;
    char *st_dir = NULL;
    if (ush_xdg_join_path(tmp_dir, "config", &cfg_dir) == USH_OK) {
        (void)rmdir(cfg_dir);
        free(cfg_dir);
    }
    if (ush_xdg_join_path(tmp_dir, "state", &st_dir) == USH_OK) {
        (void)rmdir(st_dir);
        free(st_dir);
    }
    (void)rmdir(tmp_dir);
    free(base_path);
    free(state_path);
}

static void test_xdg_dirs(void) {
    ush_xdg_overrides ov = {.combined_root = "/tmp/ush-root//sub/../profile/"};
    ush_xdg_dirs dirs = {0};
    assert(ush_xdg_resolve("demo-app", &ov, &dirs) == USH_OK);
    assert(strcmp(dirs.config_dir, "/tmp/ush-root/profile/config") == 0);
    assert(strcmp(dirs.data_dir, "/tmp/ush-root/profile/data") == 0);
    assert(strcmp(dirs.state_dir, "/tmp/ush-root/profile/state") == 0);
    assert(strcmp(dirs.cache_dir, "/tmp/ush-root/profile/cache") == 0);
    assert(strcmp(dirs.runtime_dir, "/tmp/ush-root/profile/runtime") == 0);
    ush_xdg_dirs_deinit(&dirs);
}

static void test_portal_and_tray_fallbacks(void) {
    char *decoded = NULL;
    assert(ush_portal_decode_file_uri("file:///home/user/My%20Music/track%231.flac", &decoded) == USH_OK);
    assert(strcmp(decoded, "/home/user/My Music/track#1.flac") == 0);
    free(decoded);
    decoded = NULL;
    assert(ush_portal_decode_file_uri("file://localhost/tmp/ok.txt", &decoded) == USH_OK);
    assert(strcmp(decoded, "/tmp/ok.txt") == 0);
    free(decoded);
    assert(ush_portal_decode_file_uri("file:///bad%00null", &decoded) == USH_ERR_SYNTAX);
    assert(ush_portal_decode_file_uri("http://example.com/a", &decoded) == USH_ERR_SYNTAX);

    /* Graceful unavailable fallback when D-Bus disabled. */
    ush_portal_config pcfg = {.disable_dbus = true};
    ush_portal *portal = NULL;
    assert(ush_portal_open_with_config(&pcfg, &portal) == USH_OK);
    assert(!ush_portal_is_available(portal));
    ush_portal_appearance app = {0};
    assert(!ush_portal_appearance_get(portal, &app));
    assert(!ush_portal_poll_appearance(portal, &app));
    ush_file_dialog_request req = {.kind = USH_FILE_DIALOG_OPEN_FILE, .title = "Open"};
    assert(ush_portal_file_dialog_start(portal, &req) == USH_ERR_UNAVAILABLE);
    ush_portal_close(portal);

    /* Real dlopen("libdbus-1.so.3") worker thread with unreachable bus degrades cleanly. */
    ush_portal_config bad_bus = {.bus_address = "unix:path=/tmp/ush-nonexistent-dbus.sock", .disable_dbus = false};
    ush_portal *portal2 = NULL;
    assert(ush_portal_open_with_config(&bad_bus, &portal2) == USH_OK);
    ush_portal_close(portal2);

    /* Tray opens cleanly in disabled-bus mode with configurable menu & ARGB icon. */
    ush_tray_menu_item items[] = {
        {.id = 1, .label = "Show", .enabled = true, .visible = true},
        {.id = 2, .is_separator = true, .visible = true},
        {.id = 3, .label = "Quit", .enabled = true, .visible = true},
    };
    unsigned char icon[4 * 4 * 4];
    memset(icon, 0xAA, sizeof icon);
    ush_tray_config tcfg = {
        .app_id = "org.example.ush_test",
        .title = "USH Test",
        .icon_argb = icon,
        .icon_width = 4,
        .icon_height = 4,
        .items = items,
        .item_count = 3U,
        .disable_bus = true,
    };
    ush_tray *tray = NULL;
    assert(ush_tray_open(&tcfg, &tray) == USH_OK);
    assert(!ush_tray_is_available(tray));
    assert(ush_tray_fd(tray) == -1);
    assert(ush_tray_set_tooltip(tray, "Title", "Sub") == USH_OK);
    assert(ush_tray_set_status(tray, "Passive") == USH_OK);
    ush_tray_event ev = {0};
    assert(!ush_tray_poll(tray, &ev));
    ush_tray_close(tray);
}

static void test_fonts_discovery(void) {
    ush_font_set set = {0};
    ush_font_discover_config cfg = {.group = 0};
    assert(ush_fonts_discover(&cfg, &set) == USH_OK);
    assert(set.count >= 1U);
    for (size_t i = 0U; i < set.count; i++) {
        assert(set.faces[i].path != NULL && set.faces[i].path[0] != '\0');
        assert(access(set.faces[i].path, R_OK) == 0);
    }
    ush_font_set_deinit(&set);
}

int main(void) {
    test_sha256_and_state_file();
    test_xdg_dirs();
    test_portal_and_tray_fallbacks();
    test_fonts_discovery();
    printf("OK: test_plat passed\n");
    return 0;
}
