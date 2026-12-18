#define _GNU_SOURCE

#include "ush_layer_internal.h"

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

enum {
    USH_XKB_KEYMAP_FORMAT_TEXT_V1 = 1,
    USH_XKB_STATE_MODS_EFFECTIVE = 1 << 3,
    USH_CLIP_TIMEOUT_MS = 300,
    USH_CLIP_MAX_BYTES = 4 * 1024 * 1024,
    USH_REPEAT_DEFAULT_RATE = 25,
    USH_REPEAT_DEFAULT_DELAY_MS = 400,
};

static uint64_t monotonic_ms(void) {
    struct timespec ts = {0};
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0ULL;
    }
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
}

static bool load_xkb_sym(void *lib, const char *name, void *out_fn) {
    void *sym = dlsym(lib, name);
    if (sym == NULL) {
        return false;
    }
    memcpy(out_fn, &sym, sizeof sym);
    return true;
}

static bool load_xkb_api(ush_xkb_api *xkb) {
    xkb->lib = dlopen("libxkbcommon.so.0", RTLD_LAZY | RTLD_LOCAL);
    if (xkb->lib == NULL) {
        return false;
    }
    bool ok = load_xkb_sym(xkb->lib, "xkb_context_new", &xkb->context_new) &&
              load_xkb_sym(xkb->lib, "xkb_context_unref", &xkb->context_unref) &&
              load_xkb_sym(xkb->lib, "xkb_keymap_new_from_buffer", &xkb->keymap_new_from_buffer) &&
              load_xkb_sym(xkb->lib, "xkb_keymap_unref", &xkb->keymap_unref) &&
              load_xkb_sym(xkb->lib, "xkb_keymap_key_repeats", &xkb->keymap_key_repeats) &&
              load_xkb_sym(xkb->lib, "xkb_state_new", &xkb->state_new) &&
              load_xkb_sym(xkb->lib, "xkb_state_unref", &xkb->state_unref) &&
              load_xkb_sym(xkb->lib, "xkb_state_update_mask", &xkb->state_update_mask) &&
              load_xkb_sym(xkb->lib, "xkb_state_key_get_one_sym", &xkb->state_key_get_one_sym) &&
              load_xkb_sym(xkb->lib, "xkb_state_key_get_utf8", &xkb->state_key_get_utf8) &&
              load_xkb_sym(xkb->lib, "xkb_state_mod_name_is_active", &xkb->state_mod_name_is_active);
    if (!ok) {
        dlclose(xkb->lib);
        *xkb = (ush_xkb_api){0};
    }
    return ok;
}

static ush_key keysym_to_ush_key(uint32_t sym) {
    switch (sym) {
    case 0xFF08U:
        return USH_KEY_BACKSPACE;
    case 0xFFFFU:
        return USH_KEY_DELETE;
    case 0xFF51U:
        return USH_KEY_LEFT;
    case 0xFF53U:
        return USH_KEY_RIGHT;
    case 0xFF52U:
        return USH_KEY_UP;
    case 0xFF54U:
        return USH_KEY_DOWN;
    case 0xFF50U:
        return USH_KEY_HOME;
    case 0xFF57U:
        return USH_KEY_END;
    case 0xFF55U:
        return USH_KEY_PAGE_UP;
    case 0xFF56U:
        return USH_KEY_PAGE_DOWN;
    case 0xFF0DU:
    case 0xFF8DU:
        return USH_KEY_ENTER;
    case 0x0020U:
        return USH_KEY_SPACE;
    case 0xFF1BU:
        return USH_KEY_ESCAPE;
    case 0xFF09U:
    case 0xFE20U:
        return USH_KEY_TAB;
    case 'a':
    case 'A':
        return USH_KEY_A;
    case 'c':
    case 'C':
        return USH_KEY_C;
    case 'v':
    case 'V':
        return USH_KEY_V;
    case 'x':
    case 'X':
        return USH_KEY_X;
    case 'y':
    case 'Y':
        return USH_KEY_Y;
    case 'z':
    case 'Z':
        return USH_KEY_Z;
    case '+':
    case 0xFFABU:
        return USH_KEY_PLUS;
    case '-':
    case 0xFFADU:
        return USH_KEY_MINUS;
    default:
        return USH_KEY_NONE;
    }
}

static ush_key evdev_fallback_key(uint32_t code) {
    switch (code) {
    case 1U:
        return USH_KEY_ESCAPE;
    case 14U:
        return USH_KEY_BACKSPACE;
    case 15U:
        return USH_KEY_TAB;
    case 28U:
        return USH_KEY_ENTER;
    case 57U:
        return USH_KEY_SPACE;
    case 102U:
        return USH_KEY_HOME;
    case 103U:
        return USH_KEY_UP;
    case 104U:
        return USH_KEY_PAGE_UP;
    case 105U:
        return USH_KEY_LEFT;
    case 106U:
        return USH_KEY_RIGHT;
    case 107U:
        return USH_KEY_END;
    case 108U:
        return USH_KEY_DOWN;
    case 109U:
        return USH_KEY_PAGE_DOWN;
    case 111U:
        return USH_KEY_DELETE;
    default:
        return USH_KEY_NONE;
    }
}

static void emit_key(const ush_layer *layer, const ush_layer_key_event *ev) {
    if (layer->keyboard_fn != NULL && ev->surface != NULL) {
        layer->keyboard_fn(layer->keyboard_user_data, ev);
    }
}

void ush_layer_internal_cancel_repeat(ush_layer *layer) {
    if (layer == NULL) {
        return;
    }
    layer->repeat_active = false;
    layer->repeat_scheduled = false;
    layer->repeat_keycode = 0U;
    layer->repeat_next_ms = 0ULL;
    layer->repeat_press_mono_ms = 0ULL;
    layer->repeat_event = (ush_layer_key_event){0};
}

static void on_kbd_keymap(void *data, void *keyboard, uint32_t format, int32_t fd, uint32_t size) {
    (void)keyboard;
    ush_layer *layer = data;
    if (fd < 0) {
        return;
    }
    if (format != (uint32_t)USH_WL_KEYBOARD_KEYMAP_XKB_V1 || size == 0U || layer->xkb_ctx == NULL) {
        close(fd);
        return;
    }
    char *map = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (map == MAP_FAILED) {
        return;
    }
    size_t len = (size > 0U && map[size - 1U] == '\0') ? (size_t)(size - 1U) : (size_t)size;
    void *km = layer->xkb.keymap_new_from_buffer(layer->xkb_ctx, map, len, (uint32_t)USH_XKB_KEYMAP_FORMAT_TEXT_V1, 0U);
    (void)munmap(map, size);
    if (km == NULL) {
        return;
    }
    void *st = layer->xkb.state_new(km);
    if (st == NULL) {
        layer->xkb.keymap_unref(km);
        return;
    }
    if (layer->xkb_state != NULL) {
        layer->xkb.state_unref(layer->xkb_state);
    }
    if (layer->xkb_keymap != NULL) {
        layer->xkb.keymap_unref(layer->xkb_keymap);
    }
    layer->xkb_keymap = km;
    layer->xkb_state = st;
    layer->kbd_mods = USH_MOD_NONE;
}

static void on_kbd_enter(void *data, void *keyboard, uint32_t serial, void *surface, void *keys) {
    (void)keyboard;
    (void)keys;
    ush_layer *layer = data;
    ush_layer_internal_cancel_repeat(layer);
    ush_layer_surface *surf = ush_layer_internal_find_surface_by_wl(layer, surface);
    layer->keyboard_focus = surf;
    ush_layer_key_event ev = {
        .kind = USH_LAYER_KEY_ENTER,
        .surface = surf,
        .mods = layer->kbd_mods,
        .serial = serial,
    };
    emit_key(layer, &ev);
}

static void on_kbd_leave(void *data, void *keyboard, uint32_t serial, void *surface) {
    (void)keyboard;
    ush_layer *layer = data;
    ush_layer_internal_cancel_repeat(layer);
    ush_layer_surface *surf = ush_layer_internal_find_surface_by_wl(layer, surface);
    if (layer->keyboard_focus == surf) {
        layer->keyboard_focus = NULL;
    }
    ush_layer_key_event ev = {
        .kind = USH_LAYER_KEY_LEAVE,
        .surface = surf,
        .mods = layer->kbd_mods,
        .serial = serial,
    };
    emit_key(layer, &ev);
}

static void decode_key_event(const ush_layer *layer, uint32_t keycode, bool pressed, ush_layer_key_event *ev) {
    if (layer->xkb_state != NULL) {
        uint32_t xkb_code = keycode + 8U;
        uint32_t sym = layer->xkb.state_key_get_one_sym(layer->xkb_state, xkb_code);
        ev->key = keysym_to_ush_key(sym);
        if (pressed && (ev->mods & (USH_MOD_CTRL | USH_MOD_ALT | USH_MOD_SUPER)) == 0U) {
            char buf[32] = {0};
            int n = layer->xkb.state_key_get_utf8(layer->xkb_state, xkb_code, buf, sizeof buf);
            if (n > 0 && (size_t)n < sizeof ev->utf8) {
                bool ctrl_ch = (n == 1 && ((unsigned char)buf[0] < 0x20U || (unsigned char)buf[0] == 0x7FU));
                if (!ctrl_ch) {
                    memcpy(ev->utf8, buf, (size_t)n);
                    ev->utf8[n] = '\0';
                    ev->utf8_len = (uint32_t)n;
                }
            }
        }
    } else {
        ev->key = evdev_fallback_key(keycode);
    }
}

static void schedule_repeat_on_press(ush_layer *layer, uint32_t keycode, const ush_layer_key_event *ev) {
    if (layer->repeat_rate <= 0 || layer->keyboard_focus == NULL) {
        ush_layer_internal_cancel_repeat(layer);
        return;
    }
    bool repeats = true;
    if (layer->xkb_keymap != NULL) {
        repeats = layer->xkb.keymap_key_repeats(layer->xkb_keymap, keycode + 8U) != 0;
    }
    if (!repeats) {
        ush_layer_internal_cancel_repeat(layer);
        return;
    }
    uint64_t mono_now = monotonic_ms();
    layer->repeat_active = true;
    layer->repeat_keycode = keycode;
    layer->repeat_event = *ev;
    layer->repeat_event.repeat = true;
    layer->repeat_press_mono_ms = mono_now;
    if (layer->has_last_now_ms) {
        uint64_t elapsed = mono_now >= layer->last_mono_ms ? (mono_now - layer->last_mono_ms) : 0ULL;
        layer->repeat_next_ms = layer->last_now_ms + elapsed + (uint64_t)layer->repeat_delay_ms;
        layer->repeat_scheduled = true;
    } else {
        layer->repeat_scheduled = false;
        layer->repeat_next_ms = 0ULL;
    }
}

static void on_kbd_key(void *data, void *keyboard, uint32_t serial, uint32_t time_ms, uint32_t key, uint32_t state) {
    (void)keyboard;
    ush_layer *layer = data;
    bool pressed =
        (state == (uint32_t)USH_WL_KEYBOARD_STATE_PRESSED || state == (uint32_t)USH_WL_KEYBOARD_STATE_REPEATED);
    bool is_repeat = (state == (uint32_t)USH_WL_KEYBOARD_STATE_REPEATED);

    ush_layer_key_event ev = {
        .kind = USH_LAYER_KEY_KEY,
        .surface = layer->keyboard_focus,
        .mods = layer->kbd_mods,
        .pressed = pressed,
        .repeat = is_repeat,
        .serial = serial,
        .time_ms = time_ms,
    };
    decode_key_event(layer, key, pressed, &ev);

    if (state == (uint32_t)USH_WL_KEYBOARD_STATE_PRESSED) {
        schedule_repeat_on_press(layer, key, &ev);
    } else if (state == (uint32_t)USH_WL_KEYBOARD_STATE_RELEASED && layer->repeat_active &&
               layer->repeat_keycode == key) {
        ush_layer_internal_cancel_repeat(layer);
    }
    emit_key(layer, &ev);
}

static void on_kbd_modifiers(void *data, void *keyboard, uint32_t serial, uint32_t depressed, uint32_t latched,
                             uint32_t locked, uint32_t group) {
    (void)keyboard;
    (void)serial;
    ush_layer *layer = data;
    if (layer->xkb_state == NULL) {
        return;
    }
    (void)layer->xkb.state_update_mask(layer->xkb_state, depressed, latched, locked, 0U, 0U, group);
    uint32_t mods = USH_MOD_NONE;
    if (layer->xkb.state_mod_name_is_active(layer->xkb_state, "Shift", (uint32_t)USH_XKB_STATE_MODS_EFFECTIVE) > 0) {
        mods |= USH_MOD_SHIFT;
    }
    if (layer->xkb.state_mod_name_is_active(layer->xkb_state, "Control", (uint32_t)USH_XKB_STATE_MODS_EFFECTIVE) > 0) {
        mods |= USH_MOD_CTRL;
    }
    if (layer->xkb.state_mod_name_is_active(layer->xkb_state, "Mod1", (uint32_t)USH_XKB_STATE_MODS_EFFECTIVE) > 0) {
        mods |= USH_MOD_ALT;
    }
    if (layer->xkb.state_mod_name_is_active(layer->xkb_state, "Mod4", (uint32_t)USH_XKB_STATE_MODS_EFFECTIVE) > 0) {
        mods |= USH_MOD_SUPER;
    }
    layer->kbd_mods = mods;
}

static void on_kbd_repeat_info(void *data, void *keyboard, int32_t rate, int32_t delay) {
    (void)keyboard;
    ush_layer *layer = data;
    layer->repeat_rate = rate > 0 ? rate : 0;
    layer->repeat_delay_ms = delay > 0 ? (uint32_t)delay : 0U;
    if (layer->repeat_rate <= 0) {
        ush_layer_internal_cancel_repeat(layer);
    }
}

void ush_layer_internal_init_keyboard(ush_layer *layer) {
    layer->repeat_rate = USH_REPEAT_DEFAULT_RATE;
    layer->repeat_delay_ms = USH_REPEAT_DEFAULT_DELAY_MS;
    layer->keyboard_cb.keymap = on_kbd_keymap;
    layer->keyboard_cb.enter = on_kbd_enter;
    layer->keyboard_cb.leave = on_kbd_leave;
    layer->keyboard_cb.key = on_kbd_key;
    layer->keyboard_cb.modifiers = on_kbd_modifiers;
    layer->keyboard_cb.repeat_info = on_kbd_repeat_info;
    if (load_xkb_api(&layer->xkb)) {
        layer->xkb_ctx = layer->xkb.context_new(0U);
    }
}

void ush_layer_internal_destroy_keyboard(ush_layer *layer) {
    ush_layer_internal_cancel_repeat(layer);
    if (layer->xkb_state != NULL && layer->xkb.state_unref != NULL) {
        layer->xkb.state_unref(layer->xkb_state);
        layer->xkb_state = NULL;
    }
    if (layer->xkb_keymap != NULL && layer->xkb.keymap_unref != NULL) {
        layer->xkb.keymap_unref(layer->xkb_keymap);
        layer->xkb_keymap = NULL;
    }
    if (layer->xkb_ctx != NULL && layer->xkb.context_unref != NULL) {
        layer->xkb.context_unref(layer->xkb_ctx);
        layer->xkb_ctx = NULL;
    }
    if (layer->xkb.lib != NULL) {
        dlclose(layer->xkb.lib);
        layer->xkb = (ush_xkb_api){0};
    }
}

void ush_layer_set_keyboard_callback(ush_layer *layer, ush_layer_key_fn fn, void *user_data) {
    if (layer == NULL) {
        return;
    }
    layer->keyboard_fn = fn;
    layer->keyboard_user_data = user_data;
}

int ush_layer_repeat_timeout_ms(const ush_layer *layer, uint64_t now_ms) {
    if (layer == NULL || !layer->repeat_active || layer->repeat_rate <= 0 || layer->keyboard_focus == NULL) {
        return -1;
    }
    if (!layer->repeat_scheduled) {
        uint64_t mono_now = monotonic_ms();
        uint64_t elapsed = mono_now >= layer->repeat_press_mono_ms ? (mono_now - layer->repeat_press_mono_ms) : 0ULL;
        if (elapsed >= (uint64_t)layer->repeat_delay_ms) {
            return 0;
        }
        uint64_t rem = (uint64_t)layer->repeat_delay_ms - elapsed;
        return rem > (uint64_t)INT32_MAX ? INT32_MAX : (int)rem;
    }
    if (now_ms >= layer->repeat_next_ms) {
        return 0;
    }
    uint64_t diff = layer->repeat_next_ms - now_ms;
    return diff > (uint64_t)INT32_MAX ? INT32_MAX : (int)diff;
}

void ush_layer_dispatch_repeat(ush_layer *layer, uint64_t now_ms) {
    if (layer == NULL) {
        return;
    }
    uint64_t mono_now = monotonic_ms();
    layer->has_last_now_ms = true;
    layer->last_now_ms = now_ms;
    layer->last_mono_ms = mono_now;

    if (!layer->repeat_active || layer->repeat_rate <= 0 || layer->keyboard_focus == NULL) {
        return;
    }
    if (!layer->repeat_scheduled) {
        uint64_t elapsed = mono_now >= layer->repeat_press_mono_ms ? (mono_now - layer->repeat_press_mono_ms) : 0ULL;
        if (elapsed >= (uint64_t)layer->repeat_delay_ms) {
            layer->repeat_next_ms = now_ms;
        } else {
            layer->repeat_next_ms = now_ms + ((uint64_t)layer->repeat_delay_ms - elapsed);
        }
        layer->repeat_scheduled = true;
    }
    if (now_ms < layer->repeat_next_ms) {
        return;
    }
    uint64_t interval_ms = (uint64_t)(1000 / layer->repeat_rate);
    if (interval_ms == 0ULL) {
        interval_ms = 1ULL;
    }
    ush_layer_key_event ev = layer->repeat_event;
    ev.surface = layer->keyboard_focus;
    ev.mods = layer->kbd_mods;
    ev.repeat = true;
    ev.time_ms = (uint32_t)now_ms;
    layer->repeat_next_ms = now_ms + interval_ms;
    emit_key(layer, &ev);
}

void ush_layer_internal_destroy_cursor_dev(ush_layer *layer) {
    if (layer != NULL && layer->cursor_shape_dev != NULL) {
        (void)layer->wl.proxy_marshal_flags(layer->cursor_shape_dev, USH_WP_CURSOR_DEV_DESTROY, NULL, 1U,
                                            USH_WL_MARSHAL_FLAG_DESTROY);
        layer->cursor_shape_dev = NULL;
    }
}

static uint32_t cursor_to_wp_shape(ush_layer_cursor shape) {
    switch (shape) {
    case USH_LAYER_CURSOR_DEFAULT:
        return 1U;
    case USH_LAYER_CURSOR_POINTER:
        return 4U;
    case USH_LAYER_CURSOR_TEXT:
        return 9U;
    case USH_LAYER_CURSOR_GRAB:
        return 16U;
    case USH_LAYER_CURSOR_GRABBING:
        return 17U;
    case USH_LAYER_CURSOR_EW_RESIZE:
        return 26U;
    case USH_LAYER_CURSOR_NS_RESIZE:
        return 27U;
    case USH_LAYER_CURSOR_NESW_RESIZE:
        return 28U;
    case USH_LAYER_CURSOR_NWSE_RESIZE:
        return 29U;
    }
    return 1U;
}

ush_status ush_layer_set_cursor_shape(ush_layer *layer, uint32_t pointer_enter_serial, ush_layer_cursor shape) {
    if (layer == NULL || (uint32_t)shape >= (uint32_t)USH_LAYER_CURSOR_COUNT) {
        return USH_ERR_INVALID_ARG;
    }
    if (layer->cursor_shape_mgr == NULL || layer->pointer == NULL) {
        return USH_ERR_UNAVAILABLE;
    }
    const ush_wl_api *wl = &layer->wl;
    if (layer->cursor_shape_dev == NULL) {
        layer->cursor_shape_dev = wl->proxy_marshal_flags(layer->cursor_shape_mgr, USH_WP_CURSOR_MGR_GET_POINTER,
                                                          &layer->proto.cursor_dev_iface, 1U, 0U, NULL, layer->pointer);
        if (layer->cursor_shape_dev == NULL) {
            return USH_ERR_NO_MEMORY;
        }
    }
    (void)wl->proxy_marshal_flags(layer->cursor_shape_dev, USH_WP_CURSOR_DEV_SET_SHAPE, NULL, 1U, 0U,
                                  pointer_enter_serial, cursor_to_wp_shape(shape));
    return USH_OK;
}

static ush_status wait_child_bounded(pid_t child, uint64_t deadline_ms, int *out_status) {
    for (;;) {
        int status = 0;
        pid_t r = waitpid(child, &status, WNOHANG);
        if (r == child) {
            if (out_status != NULL) {
                *out_status = status;
            }
            return USH_OK;
        }
        if (r < 0) {
            if (errno == EINTR) {
                continue;
            }
            return USH_ERR_IO;
        }
        if (monotonic_ms() >= deadline_ms) {
            (void)kill(child, SIGKILL);
            while (waitpid(child, &status, 0) < 0 && errno == EINTR) {
            }
            return USH_ERR_TIMEOUT;
        }
        struct timespec req = {.tv_sec = 0, .tv_nsec = 5000000L};
        (void)nanosleep(&req, NULL);
    }
}

static ush_status read_pipe_bounded(int fd, uint64_t deadline_ms, char **out_buf, size_t *out_len) {
    size_t cap = 256U;
    size_t len = 0U;
    char *buf = malloc(cap);
    if (buf == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    for (;;) {
        uint64_t now = monotonic_ms();
        if (now >= deadline_ms) {
            free(buf);
            return USH_ERR_TIMEOUT;
        }
        struct pollfd pfd = {.fd = fd, .events = POLLIN};
        int timeout = (int)(deadline_ms - now);
        int pr = poll(&pfd, 1U, timeout);
        if (pr < 0) {
            if (errno == EINTR) {
                continue;
            }
            free(buf);
            return USH_ERR_IO;
        }
        if (pr == 0) {
            free(buf);
            return USH_ERR_TIMEOUT;
        }
        if (len + 1U >= cap) {
            if (cap >= (size_t)USH_CLIP_MAX_BYTES) {
                break;
            }
            size_t ncap = cap * 2U;
            if (ncap > (size_t)USH_CLIP_MAX_BYTES + 1U) {
                ncap = (size_t)USH_CLIP_MAX_BYTES + 1U;
            }
            char *nb = realloc(buf, ncap);
            if (nb == NULL) {
                free(buf);
                return USH_ERR_NO_MEMORY;
            }
            buf = nb;
            cap = ncap;
        }
        ssize_t n = read(fd, buf + len, cap - 1U - len);
        if (n > 0) {
            len += (size_t)n;
        } else if (n == 0) {
            break;
        } else if (errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK) {
            free(buf);
            return USH_ERR_IO;
        }
    }
    buf[len] = '\0';
    *out_buf = buf;
    *out_len = len;
    return USH_OK;
}

static ush_status wl_clip_get_text(void *userdata, char **out_utf8, size_t *out_len) {
    (void)userdata;
    if (out_utf8 == NULL || out_len == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    const char *wl = getenv("WAYLAND_DISPLAY");
    if (wl == NULL || wl[0] == '\0') {
        return USH_ERR_UNAVAILABLE;
    }
    int ends[2] = {-1, -1};
    if (pipe2(ends, O_CLOEXEC) != 0) {
        return USH_ERR_IO;
    }
    if (fcntl(ends[0], F_SETFL, O_NONBLOCK) != 0) {
        close(ends[0]);
        close(ends[1]);
        return USH_ERR_IO;
    }
    posix_spawn_file_actions_t actions;
    if (posix_spawn_file_actions_init(&actions) != 0) {
        close(ends[0]);
        close(ends[1]);
        return USH_ERR_NO_MEMORY;
    }
    (void)posix_spawn_file_actions_addclose(&actions, ends[0]);
    (void)posix_spawn_file_actions_adddup2(&actions, ends[1], STDOUT_FILENO);
    (void)posix_spawn_file_actions_addclose(&actions, ends[1]);
    (void)posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
    (void)posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);

    char a0[] = "wl-paste";
    char a1[] = "--no-newline";
    char *argv[] = {a0, a1, NULL};
    pid_t child = -1;
    int sp = posix_spawnp(&child, a0, &actions, NULL, argv, environ);
    (void)posix_spawn_file_actions_destroy(&actions);
    close(ends[1]);
    if (sp != 0) {
        close(ends[0]);
        return sp == ENOENT ? USH_ERR_UNAVAILABLE : USH_ERR_IO;
    }
    uint64_t deadline = monotonic_ms() + (uint64_t)USH_CLIP_TIMEOUT_MS;
    char *buf = NULL;
    size_t len = 0U;
    ush_status st = read_pipe_bounded(ends[0], deadline, &buf, &len);
    close(ends[0]);
    int status = 0;
    if (st != USH_OK) {
        (void)kill(child, SIGKILL);
        while (waitpid(child, &status, 0) < 0 && errno == EINTR) {
        }
        return st;
    }
    st = wait_child_bounded(child, deadline, &status);
    if (st != USH_OK) {
        free(buf);
        return st;
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        free(buf);
        *out_utf8 = NULL;
        *out_len = 0U;
        return USH_OK;
    }
    *out_utf8 = buf;
    *out_len = len;
    return USH_OK;
}

static ush_status wl_clip_set_text(void *userdata, const char *utf8, size_t len) {
    (void)userdata;
    if (utf8 == NULL && len > 0U) {
        return USH_ERR_INVALID_ARG;
    }
    const char *wl = getenv("WAYLAND_DISPLAY");
    if (wl == NULL || wl[0] == '\0') {
        return USH_ERR_UNAVAILABLE;
    }
    int fd = memfd_create("ush-clip", MFD_CLOEXEC);
    if (fd < 0) {
        return USH_ERR_IO;
    }
    size_t written = 0U;
    while (written < len) {
        ssize_t n = write(fd, utf8 + written, len - written);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            close(fd);
            return USH_ERR_IO;
        }
        written += (size_t)n;
    }
    if (lseek(fd, 0, SEEK_SET) < 0) {
        close(fd);
        return USH_ERR_IO;
    }
    posix_spawn_file_actions_t actions;
    if (posix_spawn_file_actions_init(&actions) != 0) {
        close(fd);
        return USH_ERR_NO_MEMORY;
    }
    (void)posix_spawn_file_actions_adddup2(&actions, fd, STDIN_FILENO);
    (void)posix_spawn_file_actions_addclose(&actions, fd);
    (void)posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
    (void)posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);

    char a0[] = "wl-copy";
    char a1[] = "--type";
    char a2[] = "text/plain;charset=utf-8";
    char *argv[] = {a0, a1, a2, NULL};
    pid_t child = -1;
    int sp = posix_spawnp(&child, a0, &actions, NULL, argv, environ);
    (void)posix_spawn_file_actions_destroy(&actions);
    close(fd);
    if (sp != 0) {
        return sp == ENOENT ? USH_ERR_UNAVAILABLE : USH_ERR_IO;
    }
    uint64_t deadline = monotonic_ms() + (uint64_t)USH_CLIP_TIMEOUT_MS;
    int status = 0;
    ush_status st = wait_child_bounded(child, deadline, &status);
    if (st != USH_OK) {
        return st;
    }
    return (WIFEXITED(status) && WEXITSTATUS(status) == 0) ? USH_OK : USH_ERR_IO;
}

static void wl_clip_free_text(void *userdata, char *utf8) {
    (void)userdata;
    free(utf8);
}

ush_clipboard_ops ush_layer_clipboard_ops(void) {
    return (ush_clipboard_ops){
        .get_text = wl_clip_get_text,
        .set_text = wl_clip_set_text,
        .free_text = wl_clip_free_text,
        .userdata = NULL,
    };
}
