#define _POSIX_C_SOURCE 200809L
#include <umber-shell/protocol.h>

#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#if defined(__linux__) && defined(USH_HAVE_JSON_C) && USH_HAVE_JSON_C

#include <json-c/json.h>

typedef struct fixture {
    ush_protocol *server;
    ush_access_tree tree;
    ush_access_node nodes[4];
    int fd;
    unsigned calls;
} fixture;

static const char *dispatch(void *app, const ush_access_request *request) {
    fixture *f = app;
    assert(request->revision == f->tree.revision);
    ++f->calls;
    if (!strcmp(request->op, "act.activate")) {
        assert(request->x == 60 && request->y == 40 && request->has_point);
        if (!request->physical) {
            assert(!strcmp(request->node, "library/tile[late-trains]"));
        }
        f->nodes[1].flags |= USH_ACCESS_SELECTED;
    } else if (!strcmp(request->op, "act.focus")) {
        assert(!strcmp(request->node, "library/entry"));
        f->nodes[2].flags |= USH_ACCESS_FOCUSED;
    } else if (!strcmp(request->op, "act.text")) {
        assert(request->physical && request->has_point && !strcmp(request->text, "PRIVATE-🕊"));
    } else if (!strcmp(request->op, "act.key")) {
        if (!strcmp(request->key, "Space")) {
            return "inactive";
        }
        assert(!strcmp(request->key, "Shift+Tab"));
    } else if (!strcmp(request->op, "act.scroll")) {
        assert(request->physical && request->dy == -5.5 && request->has_point);
    } else {
        assert(!strcmp(request->op, "act.pointer") && request->physical);
        if (!strcmp(request->action, "drag")) {
            assert(request->dy == 53 && request->moves == 200 && request->secondary && request->lose_focus);
        } else if (!strcmp(request->action, "leave")) {
            assert(!request->has_point);
        } else {
            assert(request->clicks == 2 && request->x == 60 && request->y == 40);
        }
    }
    ++f->tree.revision;
    return NULL;
}

static int connect_peer(const char *path) {
    struct sockaddr_un addr = {.sun_family = AF_UNIX};
    assert(strlen(path) < sizeof addr.sun_path);
    memcpy(addr.sun_path, path, strlen(path) + 1);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    assert(fd >= 0 && connect(fd, (struct sockaddr *)&addr, sizeof addr) == 0);
    return fd;
}

static void send_text(int fd, const char *text) {
    assert(send(fd, text, strlen(text), MSG_NOSIGNAL) == (ssize_t)strlen(text));
}

static void silent(int fd) {
    char byte;
    assert(recv(fd, &byte, 1, 0) < 0 && errno == EAGAIN);
}

static void receive_line(int fd, const char *expected) {
    char *line = malloc(131072);
    assert(line);
    ssize_t len = recv(fd, line, 131071, 0);
    if (len <= 0 || line[len - 1] != '\n') {
        fprintf(stderr, "waiting for %s got %zd, errno=%d\n", expected, len, errno);
    }
    assert(len > 0 && line[len - 1] == '\n');
    line[len] = '\0';
    assert(!strstr(line, "PRIVATE"));
    assert(strstr(line, expected));
    if (strstr(line, "\"missed\":")) {
        json_object *response = json_tokener_parse(line);
        json_object *result = json_object_object_get(response, "result");
        int next = json_object_get_int(json_object_object_get(result, "next"));
        if (next > 1024) {
            json_object *events = json_object_object_get(result, "events");
            assert(json_object_array_length(events) == 1024);
            assert(json_object_get_int(json_object_object_get(result, "missed")) == next - 1024);
            assert(json_object_get_int(json_object_object_get(json_object_array_get_idx(events, 0), "n")) ==
                   next - 1023);
        }
        json_object_put(response);
    }
    free(line);
}

static void check(fixture *f, const char *line, const char *expected) {
    send_text(f->fd, line);
    send_text(f->fd, "\n");
    if (ush_protocol_pump(f->server, &f->tree)) {
        silent(f->fd);
        assert(!ush_protocol_pump(f->server, &f->tree));
    }
    receive_line(f->fd, expected);
}

static void inspect(fixture *f) {
    send_text(f->fd, "{\"id\":{\"index\":[1,true]},\"op\":\"hel");
    assert(!ush_protocol_pump(f->server, &f->tree));
    silent(f->fd);
    check(f, "lo\"}", "\"id\":{\"index\":[1,true]},\"ok\":true,\"result\":{\"protocol\":\"mahaf-protocol/1\"");
    check(f, "{\"op\":\"hello\"}", "\"lacks\":[\"inspect.commands\",\"inspect.frame\"");
    check(f, "{\"op\":\"hello\"}", "\"application\":\"Fixture\"");
    check(f, "{\"op\":\"inspect.tree\"}", "\"format\":\"mahaf-inspect/1\",\"kind\":\"tree\"");
    check(f, "{\"op\":\"inspect.tree\"}", "\"value\":\"\",\"flags\":[\"Protected\"]");
    check(f, "{\"op\":\"inspect.node\",\"node\":\"library/entry\"}", "\"nodes\":[{\"id\":\"library/entry\",\"tag\":3");
    check(f, "{\"op\":\"inspect.layout\"}", "\"boxes\":[{\"id\":\"frame/window\",\"tag\":1");
    check(f, "{\"op\":\"observe.events\"}", "\"next\":2,\"missed\":0");
    check(f, "{\"op\":\"observe.events\",\"since\":2}", "\"events\":[]");
}

static void reject(fixture *f) {
    check(f, "[]", "\"id\":null,\"ok\":false,\"error\":{\"name\":\"malformed\"");
    check(f, "not json", "\"malformed\"");
    check(f, "{\"op\":7,\"id\":42}", "\"id\":42,\"ok\":false");
    check(f, "{\"op\":\"hello\"}{}", "\"malformed\"");
    check(f, "{\"op\":\"hello\",\"op\":\"act.key\",\"key\":\"Shift+Tab\"}", "\"malformed\"");
    check(f, "{\"op\":\"hello\\u0000\"}", "\"malformed\"");
    check(f, "{\"op\":\"hello\",\"id\":1.}", "\"malformed\"");
    check(f, "{\"op\":\"hello\",\"id\":-01.3}", "\"malformed\"");
    check(f, "{\"op\":\"hello\",\"id\":\"\\uD800\"}", "\"malformed\"");
    check(f, "{\"op\":\"hello\",\"id\":\"\\uD83D\\uDE00\"}", "\"id\":\"😀\"");
    check(f, "{\"op\":\"hello\",\"id\":\"\xc0\x80\"}", "\"malformed\"");
    check(f, "{\"protocol\":\"mahaf-protocol/2\",\"op\":\"hello\"}", "\"unsupported-protocol\"");
    check(f, "{\"op\":\"scenario.run\"}", "\"unknown-op\"");
    check(f, "{\"op\":\"inspect.annotated\"}", "\"unsupported\"");
    check(f, "{\"op\":\"act.focus\"}", "\"missing\"");
    check(f, "{\"op\":\"act.focus\",\"node\":\"library/tile[gone]\"}", "\"unknown-node\"");
    check(f, "{\"op\":\"act.activate\",\"node\":\"library/empty\"}", "\"unplaced\"");
    check(f, "{\"op\":\"act.activate\",\"node\":\"frame/window\"}", "\"inactive\"");
    check(f, "{\"op\":\"act.activate\",\"node\":\"not valid\"}", "\"bad-argument\"");
    check(f, "{\"op\":\"act.key\",\"key\":\"Shift+Tab\",\"revision\":3}", "\"unavailable\"");
    check(f, "{\"op\":\"act.key\",\"key\":\"PRIVATE\"}", "\"bad-argument\"");
    check(f, "{\"op\":\"act.pointer\",\"x\":1,\"y\":0,\"clicks\":1.5}", "\"bad-argument\"");
    check(f, "{\"op\":\"act.pointer\",\"action\":\"drag\",\"dy\":1,\"moves\":201}", "\"bad-argument\"");
    check(f, "{\"op\":\"act.pointer\",\"action\":\"up\",\"button\":\"side\"}", "\"bad-argument\"");
    check(f, "{\"op\":\"act.text\",\"text\":\"PRIVATE\",\"physical\":null}", "\"bad-argument\"");
    check(f, "{\"op\":\"act.scroll\",\"x\":\"NaN\",\"y\":1,\"dy\":20}", "\"bad-argument\"");
    check(f, "{\"op\":\"observe.rest\",\"within\":61}", "\"bad-argument\"");
    check(f, "{\"op\":\"observe.events\"}", "\"kind\":\"log\"");
    assert(f->calls == 0);
}

static void act(fixture *f) {
    const char *activate = "{\"op\":\"act.activate\",\"node\":\"library/tile[late-trains]\",\"revision\":7}\n";
    send_text(f->fd, activate);
    send_text(f->fd, "{\"op\":\"inspect.tree\"}\n");
    assert(ush_protocol_pump(f->server, &f->tree));
    silent(f->fd);
    assert(!ush_protocol_pump(f->server, &f->tree));
    receive_line(f->fd, "\"result\":{}}\n{\"id\":null,\"ok\":true,\"result\":{\"format\":\"mahaf-inspect/1\"");
    check(f, "{\"op\":\"inspect.tree\"}", "\"revision\":8");
    check(f, "{\"op\":\"inspect.tree\"}", "\"flags\":[\"Selected\"]");
    check(f, "{\"op\":\"act.activate\",\"physical\":\"yes\",\"x\":60,\"y\":40}", "\"ok\":true");
    check(f, "{\"op\":\"act.focus\",\"node\":\"library/entry\"}", "\"ok\":true");
    check(f, "{\"op\":\"act.text\",\"node\":\"library/entry\",\"text\":\"PRIVATE-🕊\",\"physical\":true}",
          "\"ok\":true");
    check(f, "{\"op\":\"act.key\",\"key\":\"Shift+Tab\"}", "\"ok\":true");
    check(f, "{\"op\":\"act.key\",\"key\":\"Space\"}", "\"inactive\"");
    check(f, "{\"op\":\"act.pointer\",\"action\":\"leave\"}", "\"ok\":true");
    check(f, "{\"op\":\"act.pointer\",\"node\":\"library/tile[late-trains]\",\"clicks\":\"2\"}", "\"ok\":true");
    check(f,
          "{\"op\":\"act.pointer\",\"action\":\"drag\",\"x\":4,\"y\":5,\"dy\":53,\"moves\":200,"
          "\"loseFocus\":true,\"button\":\"secondary\"}",
          "\"ok\":true");
    check(f, "{\"op\":\"act.scroll\",\"node\":\"library/entry\",\"dy\":\"-5.5\",\"physical\":1}", "\"ok\":true");
    check(f, "{\"op\":\"observe.events\"}", "\"kind\":\"focus\",\"node\":\"library/entry\"");
    check(f, "{\"op\":\"inspect.tree\"}", "\"flags\":[\"Focused\",\"Protected\"]");
    assert(f->calls == 10);
}

static void waiting(fixture *f, const char *path) {
    f->tree.at_rest = false;
    send_text(f->fd, "{\"op\":\"observe.rest\",\"within\":0.001}\n");
    assert(!ush_protocol_pump(f->server, &f->tree));
    assert(ush_protocol_timeout_ms(f->server) == 1);
    struct timespec delay = {.tv_nsec = 3000000};
    nanosleep(&delay, NULL);
    assert(!ush_protocol_pump(f->server, &f->tree));
    receive_line(f->fd, "\"rest\":false");
    check(f, "{\"op\":\"observe.rest\",\"within\":0}", "\"rest\":false");
    send_text(f->fd, "{\"op\":\"observe.rest\",\"id\":\"after\"}\n");
    assert(!ush_protocol_pump(f->server, &f->tree));
    silent(f->fd);
    int other = connect_peer(path);
    send_text(other, "{\"op\":\"hello\"}\n");
    assert(!ush_protocol_pump(f->server, NULL));
    receive_line(other, "\"application\":\"Fixture\"");
    assert(!ush_protocol_pump(f->server, NULL));
    receive_line(f->fd, "\"unavailable\"");
    send_text(other, "{\"op\":\"act.key\",\"key\":\"Shift+Tab\"}\n");
    ush_access_tree empty = {0};
    assert(!ush_protocol_pump(f->server, &empty));
    receive_line(other, "\"unavailable\"");
    send_text(f->fd, "{\"op\":\"observe.rest\",\"id\":\"after\"}\n");
    assert(!ush_protocol_pump(f->server, &f->tree));
    silent(f->fd);
    send_text(other, "{\"op\":\"hello\"}\n");
    assert(!ush_protocol_pump(f->server, &f->tree));
    receive_line(other, "\"host\":\"desktop\"");
    silent(f->fd);
    f->tree.at_rest = true;
    assert(!ush_protocol_pump(f->server, &f->tree));
    receive_line(f->fd, "\"id\":\"after\",\"ok\":true,\"result\":{\"rest\":true}");
    close(other);
}

static void slow_reader(fixture *f, const char *path) {
    int other = connect_peer(path);
    char *label = malloc(60001);
    assert(label);
    memset(label, 'a', 60000);
    label[60000] = '\0';
    ush_access_node nodes[16];
    char ids[16][32];
    for (size_t i = 0; i < 16; ++i) {
        int n = snprintf(ids[i], sizeof ids[i], "library/row[%zu]", i);
        assert(n > 0 && (size_t)n < sizeof ids[i]);
        nodes[i] = (ush_access_node){.id = ids[i], .name = label, .role = "label"};
    }
    ush_access_tree large = f->tree;
    large.nodes = nodes;
    large.count = 16;
    send_text(other, "{\"op\":\"inspect.tree\"}\n");
    assert(!ush_protocol_pump(f->server, &large));
    free(label);
    check(f, "{\"op\":\"inspect.node\",\"node\":\"frame/window\"}", "\"id\":\"frame/window\"");
    close(other);
    check(f, "{\"op\":\"hello\"}", "\"ok\":true");
}

static void limits(fixture *f) {
    for (int i = 0; i < 1024; ++i) {
        check(f, "{\"op\":\"no-such-operation\"}", "\"unknown-op\"");
    }
    check(f, "{\"op\":\"observe.events\"}", "\"missed\":");
    char *line = malloc(65536);
    assert(line);
    memset(line, 'x', 65536);
    assert(send(f->fd, line, 65536, MSG_NOSIGNAL) == 65536);
    free(line);
    assert(!ush_protocol_pump(f->server, &f->tree));
    receive_line(f->fd, "\"malformed\"");
    char byte;
    assert(recv(f->fd, &byte, 1, 0) == 0);
}

static void run_fixture(const char *path) {
    fixture f = {
        .nodes =
            {
                {.id = "frame/window", .role = "window", .width = 600, .height = 400},
                {.id = "library/tile[late-trains]",
                 .parent_id = "frame/window",
                 .role = "button",
                 .name = "Late trains",
                 .flags = USH_ACCESS_ENABLED | USH_ACCESS_FOCUSABLE,
                 .actions = USH_ACCESS_ACTIVATE,
                 .x = 10,
                 .y = 20,
                 .width = 100,
                 .height = 40},
                {.id = "library/entry",
                 .parent_id = "frame/window",
                 .role = "entry",
                 .name = "Password",
                 .value = "PRIVATE",
                 .flags = USH_ACCESS_PROTECTED | USH_ACCESS_ENABLED | USH_ACCESS_FOCUSABLE,
                 .actions = USH_ACCESS_TEXT | USH_ACCESS_FOCUS,
                 .width = 240,
                 .height = 32},
                {.id = "library/empty", .role = "label"},
            },
        .tree = {.count = 4,
                 .width = 600,
                 .height = 400,
                 .application = "Fixture",
                 .screen = "library",
                 .revision = 7,
                 .at_rest = true},
    };
    f.tree.nodes = f.nodes;
    f.server = ush_protocol_open(path, dispatch, &f);
    assert(f.server && ush_protocol_timeout_ms(f.server) > 0);
    struct stat st;
    assert(lstat(path, &st) == 0 && S_ISSOCK(st.st_mode) && (st.st_mode & 0777) == 0600);
    assert(!ush_protocol_open(path, NULL, NULL));
    f.fd = connect_peer(path);
    inspect(&f);
    reject(&f);
    act(&f);
    waiting(&f, path);
    slow_reader(&f, path);
    limits(&f);
    close(f.fd);
    ush_protocol_close(f.server);
    assert(lstat(path, &st) < 0 && errno == ENOENT);
    f.server = ush_protocol_open(path, NULL, NULL);
    assert(f.server);
    f.fd = connect_peer(path);
    check(&f, "{\"op\":\"hello\"}", "\"lacks\":[\"act.activate\"");
    check(&f, "{\"op\":\"act.activate\"}", "\"unsupported\"");
    close(f.fd);
    assert(unlink(path) == 0 && symlink("absent", path) == 0);
    ush_protocol_close(f.server);
    assert(!ush_protocol_open(path, NULL, NULL));
    assert(lstat(path, &st) == 0 && S_ISLNK(st.st_mode));
    assert(unlink(path) == 0);
}

static void private_socket(void) {
    char dir[108], path[108];
    int n = snprintf(dir, sizeof dir, "%s/.ush-protocol-XXXXXX", getenv("HOME"));
    assert(n > 0 && (size_t)n < sizeof dir && mkdtemp(dir));
    n = snprintf(path, sizeof path, "%s/sock", dir);
    assert(n > 0 && (size_t)n < sizeof path);
    assert(!ush_protocol_open("relative", NULL, NULL));
    assert(chmod(dir, 0755) == 0);
    assert(!ush_protocol_open(path, NULL, NULL) && errno == EACCES);
    assert(chmod(dir, 0700) == 0);
    run_fixture(path);
    assert(rmdir(dir) == 0);
}

#endif

int main(void) {
    assert(!ush_protocol_pump(NULL, NULL) && ush_protocol_timeout_ms(NULL) == -1);
    ush_protocol_close(NULL);
#if defined(__linux__) && defined(USH_HAVE_JSON_C) && USH_HAVE_JSON_C
    private_socket();
#else
    assert(!ush_protocol_open(NULL, NULL, NULL) && errno == ENOSYS);
#endif
    puts("test_protocol: ok");
    return 0;
}
