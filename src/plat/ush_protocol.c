#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <umber-shell/protocol.h>

#include <errno.h>

#if defined(__linux__) && defined(USH_HAVE_JSON_C) && USH_HAVE_JSON_C

#include <fcntl.h>
#include <locale.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include <json-c/json.h>

enum {
    MAX_PEERS = 4,
    MAX_LINE = 65536,
    MAX_REPLY = 4 * 1024 * 1024,
    MAX_NODES = 4096,
    MAX_ID = 1024,
    EVENT_COUNT = 1024,
    IDLE_MS = 30000,
};

typedef struct peer {
    int fd;
    char input[MAX_LINE];
    size_t used;
    char *output;
    size_t offset, length;
    int64_t last_io, rest_until;
    json_object *rest_id;
    bool closing;
} peer;

struct ush_protocol {
    int listener, directory, socket_file;
    char name[sizeof(((struct sockaddr_un *)0)->sun_path)];
    locale_t numbers;
    ush_access_dispatch dispatch;
    void *app;
    peer clients[MAX_PEERS];
    size_t next;
    json_object *events[EVENT_COUNT];
    uint64_t latest;
    char *screen, *focus, *application;
    bool observed;
};

static int64_t now_ms(void) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return now.tv_sec * INT64_C(1000) + now.tv_nsec / 1000000;
}

static void disconnect_peer(peer *client) {
    if (client->fd >= 0) {
        close(client->fd);
    }
    free(client->output);
    json_object_put(client->rest_id);
    *client = (peer){.fd = -1};
}

void ush_protocol_close(ush_protocol *server) {
    if (!server) {
        return;
    }
    for (size_t i = 0; i < MAX_PEERS; ++i) {
        disconnect_peer(&server->clients[i]);
    }
    if (server->listener >= 0) {
        close(server->listener);
    }
    if (server->socket_file >= 0) {
        struct stat held, path;
        if (fstat(server->socket_file, &held) == 0 && S_ISSOCK(held.st_mode) &&
            fstatat(server->directory, server->name, &path, AT_SYMLINK_NOFOLLOW) == 0 && held.st_dev == path.st_dev &&
            held.st_ino == path.st_ino) {
            unlinkat(server->directory, server->name, 0);
        }
        close(server->socket_file);
    }
    if (server->directory >= 0) {
        close(server->directory);
    }
    if (server->numbers) {
        freelocale(server->numbers);
    }
    free(server->screen);
    free(server->focus);
    free(server->application);
    for (size_t i = 0; i < EVENT_COUNT; ++i) {
        json_object_put(server->events[i]);
    }
    free(server);
}

/* Bind relative to a pinned private directory. The socket is inaccessible to
 * other users even before chmod, without changing the process-wide umask. */
static bool bind_private(ush_protocol *server, const char *path) {
    struct sockaddr_un address = {.sun_family = AF_UNIX};
    if (!path || *path != '/' || !path[1] || strnlen(path, sizeof address.sun_path) >= sizeof address.sun_path) {
        errno = EINVAL;
        return false;
    }
    char parent[sizeof address.sun_path];
    memcpy(parent, path, strlen(path) + 1);
    char *name = strrchr(parent, '/');
    *name++ = '\0';
    if (!*name || !*parent || !strcmp(name, ".") || !strcmp(name, "..") || parent[strlen(parent) - 1] == '/') {
        errno = EINVAL;
        return false;
    }
    memcpy(server->name, name, strlen(name) + 1);
    server->directory = open(parent, O_PATH | O_NOFOLLOW | O_DIRECTORY | O_CLOEXEC);
    struct stat st;
    if (server->directory < 0 || fstat(server->directory, &st) < 0) {
        return false;
    }
    if (st.st_uid != geteuid() || (st.st_mode & 077) != 0) {
        errno = EACCES;
        return false;
    }
    int n = snprintf(address.sun_path, sizeof address.sun_path, "/proc/self/fd/%d/%s", server->directory, name);
    if (n < 0 || (size_t)n >= sizeof address.sun_path) {
        errno = ENAMETOOLONG;
        return false;
    }
    server->listener = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (server->listener < 0 || bind(server->listener, (struct sockaddr *)&address, sizeof address) < 0) {
        return false;
    }
    server->socket_file = openat(server->directory, name, O_PATH | O_CLOEXEC | O_NOFOLLOW);
    if (server->socket_file < 0 || fstat(server->socket_file, &st) < 0) {
        return false;
    }
    if (!S_ISSOCK(st.st_mode) || st.st_uid != geteuid()) {
        errno = EACCES;
        return false;
    }
    char file[64];
    n = snprintf(file, sizeof file, "/proc/self/fd/%d", server->socket_file);
    return n > 0 && (size_t)n < sizeof file && chmod(file, 0600) == 0 && listen(server->listener, MAX_PEERS) == 0;
}

ush_protocol *ush_protocol_open(const char *path, ush_access_dispatch dispatch, void *app) {
    ush_protocol *server = calloc(1, sizeof *server);
    if (!server) {
        return NULL;
    }
    server->listener = -1;
    server->directory = -1;
    server->socket_file = -1;
    server->dispatch = dispatch;
    server->app = app;
    for (size_t i = 0; i < MAX_PEERS; ++i) {
        server->clients[i].fd = -1;
    }
    server->numbers = newlocale(LC_NUMERIC_MASK, "C", NULL);
    if (!server->numbers || !bind_private(server, path)) {
        int saved = errno;
        ush_protocol_close(server);
        errno = saved;
        return NULL;
    }
    return server;
}

static void accept_peer(ush_protocol *server, int64_t now) {
    for (size_t i = 0; i < MAX_PEERS; ++i) {
        peer *client = &server->clients[i];
        if (client->fd >= 0) {
            continue;
        }
        int fd = accept4(server->listener, NULL, NULL, SOCK_NONBLOCK | SOCK_CLOEXEC);
        if (fd < 0) {
            return;
        }
        struct ucred creds;
        socklen_t size = sizeof creds;
        if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &creds, &size) < 0 || size != sizeof creds ||
            creds.uid != geteuid()) {
            close(fd);
            return;
        }
        client->fd = fd;
        client->last_io = now;
        return;
    }
}

static bool equal(const char *a, const char *b) {
    return a == b || (a && b && !strcmp(a, b));
}

static void put(json_object *obj, const char *key, json_object *value) {
    json_object_object_add(obj, key, value);
}

static void string(json_object *obj, const char *key, const char *value) {
    put(obj, key, value ? json_object_new_string(value) : NULL);
}

static void integer(json_object *obj, const char *key, int value) {
    put(obj, key, json_object_new_int(value));
}

static void record(ush_protocol *server, const char *kind, const char *field, const char *value) {
    size_t slot = server->latest++ % EVENT_COUNT;
    json_object_put(server->events[slot]);
    json_object *event = json_object_new_object();
    put(event, "n", json_object_new_uint64(server->latest));
    string(event, "kind", kind);
    string(event, field, value);
    server->events[slot] = event;
}

static void observe(ush_protocol *server, const ush_access_tree *tree) {
    const char *focus = NULL;
    for (size_t i = 0; i < tree->count; ++i) {
        if (tree->nodes[i].flags & USH_ACCESS_FOCUSED) {
            focus = tree->nodes[i].id;
            break;
        }
    }
    if (!server->observed || !equal(tree->screen, server->screen)) {
        free(server->screen);
        server->screen = tree->screen ? strdup(tree->screen) : NULL;
        record(server, "navigation", "location", tree->screen);
    }
    if (!server->observed || !equal(focus, server->focus)) {
        free(server->focus);
        server->focus = focus ? strdup(focus) : NULL;
        record(server, "focus", "node", focus);
    }
    server->observed = true;
}

static json_object *events_result(ush_protocol *server, uint64_t after) {
    json_object *result = json_object_new_object();
    json_object *events = json_object_new_array();
    uint64_t dropped = server->latest > EVENT_COUNT ? server->latest - EVENT_COUNT : 0;
    for (uint64_t i = after > dropped ? after : dropped; i < server->latest; ++i) {
        json_object_array_add(events, json_object_get(server->events[i % EVENT_COUNT]));
    }
    put(result, "events", events);
    put(result, "next", json_object_new_uint64(server->latest));
    put(result, "missed", json_object_new_uint64(after < dropped ? dropped - after : 0));
    return result;
}

static const char *const operations[] = {
    "hello", "inspect.tree", "inspect.node", "inspect.layout", "observe.events", "observe.rest", NULL,
};

static const char *const actions[] = {
    "act.activate", "act.focus", "act.text", "act.key", "act.pointer", "act.scroll", NULL,
};

static const char *const unsupported[] = {
    "inspect.commands",
    "inspect.frame",
    "inspect.annotated",
    "environment.cases",
    "environment.case",
    "environment.skin",
    "environment.size",
    "environment.text-scale",
    "environment.motion",
    "environment.transparency",
    "environment.density",
    "environment.locale",
    "environment.pseudo-locale",
    "scenario.save",
    "scenario.load",
    NULL,
};

static bool member(const char *value, const char *const *names) {
    for (; *names; ++names) {
        if (equal(value, *names)) {
            return true;
        }
    }
    return false;
}

static void append_names(json_object *array, const char *const *names) {
    for (; *names; ++names) {
        json_object_array_add(array, json_object_new_string(*names));
    }
}

static json_object *hello(const char *application, bool interactive) {
    json_object *result = json_object_new_object();
    json_object *served = json_object_new_array();
    json_object *lacks = json_object_new_array();
    json_object *formats = json_object_new_object();
    append_names(served, operations);
    append_names(interactive ? served : lacks, actions);
    append_names(lacks, unsupported);
    string(result, "protocol", "mahaf-protocol/1");
    string(result, "host", "desktop");
    string(result, "application", application);
    put(result, "capabilities", served);
    put(result, "lacks", lacks);
    string(formats, "inspect", "mahaf-inspect/1");
    put(result, "formats", formats);
    return result;
}

static bool utf8(const char *s, size_t length) {
    const unsigned char *p = (const unsigned char *)s;
    const unsigned char *end = p + length;
    while (p < end) {
        unsigned char lead = *p++;
        if (lead == 0 || (lead >= 0x80 && lead < 0xc2) || lead > 0xf4) {
            return false;
        }
        if (lead < 0x80) {
            continue;
        }
        int count = lead < 0xe0 ? 1 : lead < 0xf0 ? 2 : 3;
        if (end - p < count || (lead == 0xe0 && *p < 0xa0) || (lead == 0xed && *p >= 0xa0) ||
            (lead == 0xf0 && *p < 0x90) || (lead == 0xf4 && *p >= 0x90)) {
            return false;
        }
        for (int i = 0; i < count; ++i) {
            if ((*p++ & 0xc0) != 0x80) {
                return false;
            }
        }
    }
    return true;
}

static bool bounded(const char *text, size_t limit) {
    if (!text) {
        return true;
    }
    size_t len = strnlen(text, limit + 1);
    return len <= limit && utf8(text, len);
}

static bool available(const ush_access_tree *tree) {
    if (!tree || tree->count > MAX_NODES || (tree->count && !tree->nodes) || !bounded(tree->screen, MAX_ID) ||
        !bounded(tree->application, MAX_ID)) {
        return false;
    }
    size_t bytes = 0;
    for (size_t i = 0; i < tree->count; ++i) {
        const ush_access_node *node = &tree->nodes[i];
        const char *value = node->flags & USH_ACCESS_PROTECTED ? NULL : node->value;
        if (!node->id || !node->role || !bounded(node->id, MAX_ID) || !bounded(node->parent_id, MAX_ID) ||
            !bounded(node->role, 64) || !bounded(node->name, MAX_LINE) || !bounded(node->description, MAX_LINE) ||
            !bounded(value, MAX_LINE)) {
            return false;
        }
        bytes += strlen(node->id) + (node->parent_id ? strlen(node->parent_id) : 0) +
                 (node->name ? strlen(node->name) : 0) + (node->description ? strlen(node->description) : 0) +
                 (value ? strlen(value) : 0);
        if (bytes > MAX_REPLY / 4) {
            return false;
        }
    }
    return true;
}

static const char *kind(const char *role) {
    static const char *const kinds[][2] = {
        {"button", "Button"},    {"link", "Link"},   {"entry", "Field"},     {"checkbox", "Checkbox"},
        {"combobox", "Choices"}, {"list", "List"},   {"heading", "Heading"}, {"dialog", "Dialog"},
        {"label", "Text"},       {"status", "Text"}, {"tab", "Navigation"},  {"menuitem", "Button"},
        {"panel", "Region"},     {"row", "Button"},  {"slider", "Choices"},
    };
    for (size_t i = 0; i < sizeof kinds / sizeof *kinds; ++i) {
        if (equal(role, kinds[i][0])) {
            return kinds[i][1];
        }
    }
    return "Group";
}

static void geometry(json_object *box, const ush_access_node *node) {
    integer(box, "x", node->x);
    integer(box, "y", node->y);
    integer(box, "width", node->width);
    integer(box, "height", node->height);
}

static json_object *described(const ush_access_node *node, int tag, int parent) {
    json_object *result = json_object_new_object();
    json_object *flags = json_object_new_array();
    if (!(node->flags & USH_ACCESS_ENABLED)) {
        json_object_array_add(flags, json_object_new_string("Disabled"));
    }
    static const struct {
        uint32_t bit;
        const char *name;
    } states[] = {
        {USH_ACCESS_SELECTED, "Selected"},   {USH_ACCESS_CHECKED, "Checked"},     {USH_ACCESS_FOCUSED, "Focused"},
        {USH_ACCESS_CHECKABLE, "Checkable"}, {USH_ACCESS_PROTECTED, "Protected"}, {USH_ACCESS_EXPANDED, "Expanded"},
        {USH_ACCESS_MODAL, "Modal"},
    };
    for (size_t i = 0; i < sizeof states / sizeof *states; ++i) {
        if (node->flags & states[i].bit) {
            json_object_array_add(flags, json_object_new_string(states[i].name));
        }
    }
    json_object *box = json_object_new_array();
    json_object_array_add(box, json_object_new_int(node->x));
    json_object_array_add(box, json_object_new_int(node->y));
    json_object_array_add(box, json_object_new_int(node->width));
    json_object_array_add(box, json_object_new_int(node->height));
    integer(result, "tag", tag);
    string(result, "kind", kind(node->role));
    string(result, "label", node->name ? node->name : "");
    string(result, "note", node->description ? node->description : "");
    string(result, "value", (node->flags & USH_ACCESS_PROTECTED) || !node->value ? "" : node->value);
    put(result, "flags", flags);
    put(result, "box", box);
    integer(result, "parent", parent);
    return result;
}

static json_object *inspect_node(const ush_access_node *node, int tag, int parent, int focus, bool layout) {
    json_object *result = json_object_new_object();
    string(result, "id", node->id);
    integer(result, "tag", tag);
    integer(result, "layer", 0);
    if (layout) {
        geometry(result, node);
        return result;
    }
    string(result, "parent", node->parent_id);
    string(result, "role", node->role);
    json_object *source = json_object_new_object();
    string(source, "module", "umber-shell");
    string(source, "role", node->role);
    put(result, "source", source);
    put(result, "described", described(node, tag, parent));
    put(result, "drawing", NULL);
    json_object *box = NULL;
    if (node->width > 0 && node->height > 0) {
        box = json_object_new_object();
        geometry(box, node);
    }
    put(result, "box", box);
    put(result, "clip", NULL);
    put(result, "region", NULL);
    put(result, "focus", focus ? json_object_new_int(focus) : NULL);
    put(result, "texts", json_object_new_array());
    return result;
}

static json_object *inspect(const ush_access_tree *tree, const ush_access_node *only, bool layout) {
    json_object *result = json_object_new_object();
    string(result, "format", "mahaf-inspect/1");
    string(result, "kind", layout ? "layout" : "tree");
    put(result, "case", NULL);
    string(result, "skin", "umber");
    string(result, "device", "desktop");
    json_object *size = json_object_new_object();
    integer(size, "width", tree->width);
    integer(size, "height", tree->height);
    put(result, "size", size);
    json_object *access = json_object_new_object();
    put(access, "textScale", NULL);
    put(access, "reducedMotion", NULL);
    put(access, "reducedTransparency", NULL);
    put(result, "access", access);
    put(result, "revision", json_object_new_uint64(tree->revision));
    string(result, "screen", tree->screen);
    json_object *nodes = json_object_new_array();
    json_object *tags = json_object_new_object();
    int focus = 0;
    for (size_t i = 0; i < tree->count; ++i) {
        const ush_access_node *node = &tree->nodes[i];
        int tag = (int)i + 1;
        integer(tags, node->id, tag);
        bool focusable = (node->flags & USH_ACCESS_FOCUSABLE) != 0;
        if (focusable) {
            ++focus;
        }
        if ((!only || only == node) && (!layout || (node->width > 0 && node->height > 0))) {
            int parent = node->parent_id ? json_object_get_int(json_object_object_get(tags, node->parent_id)) : 0;
            json_object_array_add(nodes, inspect_node(node, tag, parent, focusable ? focus : 0, layout));
        }
    }
    json_object_put(tags);
    put(result, layout ? "boxes" : "nodes", nodes);
    if (layout) {
        put(result, "reach", json_object_new_array());
    }
    return result;
}

static bool digit(char c) {
    return c >= '0' && c <= '9';
}

/* Strict tokener mode still accepts some invalid JSON numbers and replaces
 * unpaired UTF-16 surrogates. Neither is safe to echo as a request id. */
static const char *decimal_end(const char *p, const char *end, bool quoted) {
    if (p < end && (*p == '-' || (quoted && *p == '+'))) {
        ++p;
    }
    if (p == end || !digit(*p) || (!quoted && *p == '0' && end - p >= 2 && digit(p[1]))) {
        return NULL;
    }
    while (p < end && digit(*p)) {
        ++p;
    }
    if (p < end && *p == '.') {
        ++p;
        if (p == end || !digit(*p)) {
            return NULL;
        }
        while (p < end && digit(*p)) {
            ++p;
        }
    }
    if (p < end && (*p == 'e' || *p == 'E')) {
        ++p;
        if (p < end && (*p == '+' || *p == '-')) {
            ++p;
        }
        if (p == end || !digit(*p)) {
            return NULL;
        }
        while (p < end && digit(*p)) {
            ++p;
        }
    }
    return p;
}

static int hex_quad(const char *p) {
    int code = 0;
    for (int i = 0; i < 4; ++i) {
        const char *digits = "0123456789abcdefABCDEF";
        const char *pos = strchr(digits, p[i]);
        if (!pos || !p[i]) {
            return -1;
        }
        int value = (int)(pos - digits);
        code = code * 16 + (value >= 16 ? value - 6 : value);
    }
    return code;
}

/* A JSON key cannot contain a NUL in json-c. Check escapes before decoding,
 * and count outer members to reject duplicate arguments after unescaping. */
static int members(const char *line, size_t length) {
    int depth = 0, count = 0;
    bool quoted = false;
    for (size_t i = 0; i < length; ++i) {
        unsigned char c = (unsigned char)line[i];
        if (c == '"') {
            quoted = !quoted;
        } else if (quoted) {
            if (c < 0x20) {
                return -1;
            }
            if (c == '\\' && ++i < length && line[i] == 'u') {
                int code = length - i >= 5 ? hex_quad(line + i + 1) : -1;
                if (code <= 0 || (code >= 0xdc00 && code <= 0xdfff)) {
                    return -1;
                }
                i += 4;
                if (code >= 0xd800 && code <= 0xdbff) {
                    int low =
                        length - i >= 7 && line[i + 1] == '\\' && line[i + 2] == 'u' ? hex_quad(line + i + 3) : -1;
                    if (low < 0xdc00 || low > 0xdfff) {
                        return -1;
                    }
                    i += 6;
                }
            }
        } else if (c == '{' || c == '[') {
            ++depth;
        } else if (c == '}' || c == ']') {
            --depth;
        } else if (c == ':' && depth == 1) {
            ++count;
        } else if (c == '-' || digit(line[i])) {
            const char *end = decimal_end(line + i, line + length, false);
            if (!end) {
                return -1;
            }
            i = (size_t)(end - line) - 1;
        } else if (c == 'N' || c == 'I' || c == '.') {
            return -1;
        }
    }
    return count;
}

static json_object *parse(const char *line, size_t length) {
    int count = members(line, length);
    if (count < 0 || !utf8(line, length)) {
        return NULL;
    }
    json_tokener *tokener = json_tokener_new_ex(32);
    if (!tokener) {
        return NULL;
    }
    json_tokener_set_flags(tokener, JSON_TOKENER_STRICT | JSON_TOKENER_VALIDATE_UTF8);
    json_object *obj = json_tokener_parse_ex(tokener, line, (int)length);
    if (json_tokener_get_error(tokener) != json_tokener_success || json_tokener_get_parse_end(tokener) != length ||
        !json_object_is_type(obj, json_type_object) || json_object_object_length(obj) != count) {
        json_object_put(obj);
        obj = NULL;
    }
    json_tokener_free(tokener);
    return obj;
}

typedef struct command {
    json_object *fields;
    locale_t numbers;
    const char *error;
} command;

static bool has(const command *cmd, const char *key) {
    return json_object_object_get_ex(cmd->fields, key, NULL);
}

static const char *argument(command *cmd, const char *key, const char *fallback) {
    json_object *value = NULL;
    if (cmd->error) {
        return NULL;
    }
    if (!json_object_object_get_ex(cmd->fields, key, &value)) {
        if (!fallback) {
            cmd->error = "missing";
        }
        return fallback;
    }
    switch (json_object_get_type(value)) {
    case json_type_string:
    case json_type_double:
    case json_type_int:
        return json_object_get_string(value);
    case json_type_boolean:
        return json_object_get_boolean(value) ? "on" : "off";
    default:
        cmd->error = "bad-argument";
        return NULL;
    }
}

static double number(command *cmd, const char *key, const char *fallback, double low, double high) {
    const char *text = argument(cmd, key, fallback);
    if (!text) {
        return 0;
    }
    char *end;
    double value = strtod_l(text, &end, cmd->numbers);
    if (end == text || *end || !isfinite(value) || value < low || value > high || decimal_end(text, end, true) != end) {
        cmd->error = "bad-argument";
        return 0;
    }
    return value;
}

static bool flag(command *cmd, const char *key) {
    static const char *const yes[] = {"on", "true", "yes", "1", NULL};
    static const char *const no[] = {"off", "false", "no", "0", NULL};
    const char *value = argument(cmd, key, "off");
    if (member(value, yes)) {
        return true;
    }
    if (value && !member(value, no)) {
        cmd->error = "bad-argument";
    }
    return false;
}

static bool valid_key(const char *key) {
    static const char *const names[] = {
        "Escape", "Backspace", "Tab", "Enter", "Space", "Delete", "Left", "Right",  "Up",       "Down", "Home",
        "End",    "a",         "c",   "x",     "v",     "Menu",   "F10",  "PageUp", "PageDown", NULL,
    };
    while (!strncmp(key, "Shift+", 6) || !strncmp(key, "Control+", 8)) {
        key += *key == 'S' ? 6 : 8;
    }
    return member(key, names);
}

static bool valid_id(const char *id) {
    const char *letters = "abcdefghijklmnopqrstuvwxyz0123456789-";
    const char *role = id + strspn(id, letters);
    if (role == id || *role++ != '/') {
        return false;
    }
    const char *p = role + strspn(role, letters);
    if (p == role) {
        return false;
    }
    if (*p == '[') {
        do {
            ++p;
            if (*p == '"') {
                ++p;
                while (*p && *p != '"') {
                    if (*p == '\\' && p[1]) {
                        ++p;
                    }
                    ++p;
                }
                if (*p++ != '"') {
                    return false;
                }
            } else {
                size_t len = strspn(p, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._:-");
                if (!len) {
                    return false;
                }
                p += len;
            }
        } while (*p == ',');
        if (*p++ != ']') {
            return false;
        }
    }
    if (!strncmp(p, "~scrim", 6)) {
        p += 6;
    }
    if (*p == '#') {
        ++p;
        return p[strspn(p, "0123456789")] == '\0' && strtoul(p, NULL, 10) > 1;
    }
    return !*p;
}

static const ush_access_node *lookup_node(command *cmd, const ush_access_tree *tree) {
    const char *id = argument(cmd, "node", NULL);
    if (!id) {
        return NULL;
    }
    for (size_t i = 0; i < tree->count; ++i) {
        if (equal(id, tree->nodes[i].id)) {
            return &tree->nodes[i];
        }
    }
    cmd->error = valid_id(id) ? "unknown-node" : "bad-argument";
    return NULL;
}

static double pixels(command *cmd, const char *key) {
    return number(cmd, key, NULL, -16777216, 16777216);
}

static void pointer_arguments(command *cmd, ush_access_request *request) {
    static const char *const simple[] = {"move", "secondary", "long-press", "leave", NULL};
    request->physical = true;
    const char *action = argument(cmd, "action", "click");
    request->action = action;
    if (!action || member(action, simple)) {
        request->secondary = equal(action, "secondary");
        return;
    }
    if (equal(action, "click")) {
        double clicks = number(cmd, "clicks", "1", 1, 3);
        request->clicks = (int)clicks;
        if (request->clicks != clicks) {
            cmd->error = "bad-argument";
        }
        return;
    }
    if (equal(action, "drag")) {
        request->dy = pixels(cmd, "dy");
        if (has(cmd, "dx")) {
            request->dx = pixels(cmd, "dx");
        }
        double moves = number(cmd, "moves", NULL, 1, 200);
        request->moves = (int)moves;
        if (request->moves != moves) {
            cmd->error = "bad-argument";
        }
        request->lose_focus = flag(cmd, "loseFocus");
    } else if (!equal(action, "down") && !equal(action, "up")) {
        cmd->error = "bad-argument";
        return;
    }
    const char *button = argument(cmd, "button", "primary");
    request->secondary = equal(button, "secondary");
    if (button && !request->secondary && !equal(button, "primary")) {
        cmd->error = "bad-argument";
    }
}

static void read_action(command *cmd, const ush_access_tree *tree, ush_access_request *request) {
    const char *op = request->op;
    bool text = equal(op, "act.text");
    bool focus = equal(op, "act.focus");
    bool pointer = equal(op, "act.pointer");
    if (has(cmd, "revision")) {
        json_object *revision = json_object_object_get(cmd->fields, "revision");
        if (!json_object_is_type(revision, json_type_int) || json_object_get_int64(revision) < 0) {
            cmd->error = "bad-argument";
            return;
        }
        if (json_object_get_uint64(revision) != tree->revision) {
            cmd->error = "unavailable";
            return;
        }
    }
    if (equal(op, "act.key")) {
        request->key = argument(cmd, "key", NULL);
        if (request->key && !valid_key(request->key)) {
            cmd->error = "bad-argument";
        }
        request->physical = flag(cmd, "physical");
        return;
    }
    if (pointer) {
        pointer_arguments(cmd, request);
        if (cmd->error || equal(request->action, "leave")) {
            return;
        }
    }
    const ush_access_node *node = NULL;
    if (focus || has(cmd, "node")) {
        node = lookup_node(cmd, tree);
        if (!node) {
            return;
        }
        request->node = node->id;
    } else if (!text) {
        request->x = pixels(cmd, "x");
        request->y = pixels(cmd, "y");
        request->has_point = true;
    }
    if (text) {
        request->text = argument(cmd, "text", NULL);
    } else if (equal(op, "act.scroll")) {
        request->dy = pixels(cmd, "dy");
        if (has(cmd, "dx")) {
            request->dx = pixels(cmd, "dx");
        }
    }
    if (!pointer && !focus) {
        request->physical = flag(cmd, "physical");
    }
    if (!node || cmd->error) {
        return;
    }
    if (!focus && (!text || request->physical)) {
        if (node->width <= 0 || node->height <= 0) {
            cmd->error = "unplaced";
            return;
        }
        request->x = node->x + node->width / 2.0;
        request->y = node->y + node->height / 2.0;
        request->has_point = true;
    }
    if (!request->physical && !equal(op, "act.scroll")) {
        uint32_t needed = focus ? USH_ACCESS_FOCUS : text ? USH_ACCESS_TEXT : USH_ACCESS_ACTIVATE;
        if (!(node->flags & USH_ACCESS_ENABLED) || !(node->actions & needed)) {
            cmd->error = "inactive";
        }
    }
}

static const char *message(const char *error) {
    static const char *const messages[][2] = {
        {"malformed", "Expected a UTF-8 JSON object with a string op."},
        {"unsupported-protocol", "This host speaks mahaf-protocol/1."},
        {"unknown-op", "The protocol has no such operation."},
        {"unsupported", "This host does not serve that operation."},
        {"missing", "A required argument is missing."},
        {"bad-argument", "An argument has an invalid type, format or range."},
        {"unknown-node", "The current frame has no such node."},
        {"unplaced", "The target has no placed box."},
        {"inactive", "The target does not support this action."},
        {"unavailable", "The requested state is unavailable."},
    };
    for (size_t i = 0; i < sizeof messages / sizeof *messages; ++i) {
        if (equal(messages[i][0], error)) {
            return messages[i][1];
        }
    }
    return NULL;
}

static void reply(ush_protocol *server, peer *client, json_object *id, json_object *result, const char *error) {
    json_object *envelope = json_object_new_object();
    put(envelope, "id", json_object_get(id));
    put(envelope, "ok", json_object_new_boolean(!error));
    if (error) {
        if (!message(error)) {
            error = "unavailable";
        }
        record(server, "log", "line", error);
        json_object *problem = json_object_new_object();
        string(problem, "name", error);
        string(problem, "message", message(error));
        put(envelope, "error", problem);
        json_object_put(result);
    } else {
        put(envelope, "result", result);
    }
    size_t length = 0;
    const char *line =
        json_object_to_json_string_length(envelope, JSON_C_TO_STRING_PLAIN | JSON_C_TO_STRING_NOSLASHESCAPE, &length);
    if (length > MAX_REPLY && !error) {
        json_object_put(envelope);
        reply(server, client, id, NULL, "unavailable");
        return;
    }
    if (!line || length > MAX_REPLY || !(client->output = malloc(length + 1))) {
        disconnect_peer(client);
    } else {
        memcpy(client->output, line, length);
        client->output[length] = '\n';
        client->length = length + 1;
    }
    json_object_put(envelope);
}

static json_object *rest_result(bool at_rest) {
    json_object *result = json_object_new_object();
    put(result, "rest", json_object_new_boolean(at_rest));
    return result;
}

static const char *as_string(json_object *value) {
    return json_object_is_type(value, json_type_string) ? json_object_get_string(value) : NULL;
}

static bool serve(ush_protocol *server, peer *client, const ush_access_tree *tree, json_object *fields, int64_t now) {
    command cmd = {.fields = fields, .numbers = server->numbers};
    json_object *id = fields ? json_object_object_get(fields, "id") : NULL;
    const char *op = fields ? as_string(json_object_object_get(fields, "op")) : NULL;
    json_object *result = NULL;
    bool dispatched = false;
    if (fields && has(&cmd, "protocol") &&
        !equal(as_string(json_object_object_get(fields, "protocol")), "mahaf-protocol/1")) {
        cmd.error = "unsupported-protocol";
    } else if (!op) {
        cmd.error = "malformed";
    } else if (member(op, unsupported) || (!server->dispatch && member(op, actions))) {
        cmd.error = "unsupported";
    } else if (!member(op, operations) && !member(op, actions)) {
        cmd.error = "unknown-op";
    } else if (equal(op, "hello")) {
        result = hello(server->application, server->dispatch != NULL);
    } else if (equal(op, "observe.events")) {
        double since = number(&cmd, "since", "0", 0, 9007199254740991.0);
        if (!cmd.error) {
            result = events_result(server, (uint64_t)nearbyint(since));
        }
    } else if (!tree) {
        cmd.error = "unavailable";
    } else if (equal(op, "observe.rest")) {
        double within = number(&cmd, "within", "10", 0, 60);
        if (!cmd.error && !tree->at_rest && within > 0) {
            client->rest_id = json_object_get(id);
            client->rest_until = now + (int64_t)ceil(within * 1000);
            return false;
        }
        result = rest_result(tree->at_rest);
    } else if (member(op, actions)) {
        ush_access_request request = {.op = op, .revision = tree->revision};
        read_action(&cmd, tree, &request);
        if (!cmd.error) {
            cmd.error = server->dispatch(server->app, &request);
            dispatched = !cmd.error;
            if (dispatched) {
                result = json_object_new_object();
            }
        }
    } else {
        const ush_access_node *only = equal(op, "inspect.node") ? lookup_node(&cmd, tree) : NULL;
        if (!cmd.error) {
            result = inspect(tree, only, equal(op, "inspect.layout"));
        }
    }
    reply(server, client, id, result, cmd.error);
    return dispatched;
}

static bool retry_io(void) {
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
}

static void flush_peer(peer *client, int64_t now) {
    ssize_t sent = send(client->fd, client->output + client->offset, client->length - client->offset, MSG_NOSIGNAL);
    if (sent < 0 && retry_io()) {
        return;
    }
    if (sent <= 0) {
        disconnect_peer(client);
        return;
    }
    client->last_io = now;
    client->offset += (size_t)sent;
    if (client->offset == client->length) {
        free(client->output);
        client->output = NULL;
        client->offset = 0;
        if (client->closing) {
            disconnect_peer(client);
        }
    }
}

static bool ready(peer *client, const ush_access_tree *tree, ush_protocol *server, int64_t now) {
    if (client->fd < 0) {
        return false;
    }
    if (client->rest_until) {
        if (tree && !tree->at_rest && now < client->rest_until) {
            return false;
        }
        reply(server, client, client->rest_id, tree ? rest_result(tree->at_rest) : NULL, tree ? NULL : "unavailable");
        json_object_put(client->rest_id);
        client->rest_id = NULL;
        client->rest_until = 0;
        client->last_io = now;
    }
    if (client->output) {
        flush_peer(client, now);
    }
    if (client->fd >= 0 && now - client->last_io >= IDLE_MS) {
        disconnect_peer(client);
    }
    return client->fd >= 0 && !client->output;
}

static bool read_line(ush_protocol *server, peer *client, const ush_access_tree *tree, int64_t now, bool *dispatched) {
    const char *end = memchr(client->input, '\n', client->used);
    if (!end) {
        ssize_t received = recv(client->fd, client->input + client->used, MAX_LINE - client->used, 0);
        if (received <= 0) {
            if (!received || !retry_io()) {
                disconnect_peer(client);
            }
            return false;
        }
        client->last_io = now;
        end = memchr(client->input + client->used, '\n', (size_t)received);
        client->used += (size_t)received;
        if (!end) {
            if (client->used == MAX_LINE) {
                client->closing = true;
                reply(server, client, NULL, NULL, "malformed");
                return true;
            }
            return false;
        }
    }
    size_t length = (size_t)(end - client->input);
    json_object *fields = parse(client->input, length);
    client->used -= length + 1;
    memmove(client->input, end + 1, client->used);
    *dispatched = serve(server, client, tree, fields, now);
    json_object_put(fields);
    return true;
}

bool ush_protocol_pump(ush_protocol *server, const ush_access_tree *tree) {
    if (!server) {
        return false;
    }
    if (tree && tree->application && bounded(tree->application, MAX_ID) &&
        !equal(server->application, tree->application)) {
        free(server->application);
        server->application = strdup(tree->application);
    }
    if (tree && tree->count && available(tree)) {
        observe(server, tree);
    } else {
        tree = NULL;
    }
    int64_t now = now_ms();
    accept_peer(server, now);
    for (size_t i = 0; i < MAX_PEERS; ++i) {
        size_t slot = (server->next + i) % MAX_PEERS;
        peer *client = &server->clients[slot];
        bool dispatched = false;
        if (ready(client, tree, server, now) && read_line(server, client, tree, now, &dispatched)) {
            server->next = (slot + 1) % MAX_PEERS;
            if (!dispatched && client->output) {
                flush_peer(client, now);
            }
            return dispatched;
        }
    }
    return false;
}

int ush_protocol_timeout_ms(const ush_protocol *server) {
    if (!server) {
        return -1;
    }
    int timeout = 50;
    int64_t now = now_ms();
    for (size_t i = 0; i < MAX_PEERS; ++i) {
        const peer *client = &server->clients[i];
        if (client->fd >= 0) {
            int64_t wait = client->rest_until ? client->rest_until - now : 10;
            if (wait < timeout) {
                timeout = wait > 0 ? (int)wait : 1;
            }
        }
    }
    return timeout;
}

#else

ush_protocol *ush_protocol_open(const char *path, ush_access_dispatch dispatch, void *app) {
    (void)path;
    (void)dispatch;
    (void)app;
    errno = ENOSYS;
    return NULL;
}

bool ush_protocol_pump(ush_protocol *server, const ush_access_tree *tree) {
    (void)server;
    (void)tree;
    return false;
}

int ush_protocol_timeout_ms(const ush_protocol *server) {
    (void)server;
    return -1;
}

void ush_protocol_close(ush_protocol *server) {
    (void)server;
}

#endif
