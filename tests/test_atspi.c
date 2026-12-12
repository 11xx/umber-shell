#include <umber-shell/atspi.h>

#include <assert.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef struct fixture {
    ush_access_node nodes[7];
    ush_access_tree tree;
    bool changed;
} fixture;

static const char *dispatch(void *data, const ush_access_request *request) {
    fixture *app = data;
    assert(request->revision == app->tree.revision);
    assert(!request->text);
    if (!strcmp(request->op, "act.focus") && !strcmp(request->node, "password")) {
        app->nodes[3].flags &= ~(uint32_t)USH_ACCESS_FOCUSED;
        app->nodes[4].flags |= USH_ACCESS_FOCUSED;
    } else if (!strcmp(request->op, "act.activate") && !strcmp(request->node, "next")) {
        app->nodes[2].flags &= ~(uint32_t)USH_ACCESS_SELECTED;
        app->nodes[3].flags |= USH_ACCESS_SELECTED;
        app->nodes[5].name = "Done";
        app->nodes[5].flags |= USH_ACCESS_CHECKED;
        app->tree.count = 6;
    } else if (!strcmp(request->node, "obsolete")) {
        return "refused";
    } else {
        abort();
    }
    app->tree.revision++;
    app->changed = true;
    return NULL;
}

static void serve(ush_atspi *bridge, fixture *app) {
    for (;;) {
        bool more = ush_atspi_pump(bridge);
        if (app->changed && ush_atspi_active(bridge)) {
            assert(ush_atspi_publish(bridge, &app->tree));
            app->changed = false;
        }
        struct pollfd fds[] = {{.fd = ush_atspi_fd(bridge), .events = POLLIN}, {.fd = STDIN_FILENO, .events = POLLIN}};
        assert(fds[0].fd >= 0);
        assert(poll(fds, 2, more ? 0 : -1) >= 0);
        if (fds[1].revents) {
            char byte;
            if (read(STDIN_FILENO, &byte, 1) != 1 || byte == 'q') {
                return;
            }
            if (byte == 'w') {
                assert(ush_atspi_publish(bridge, NULL));
            } else if (byte == 'i') {
                app->nodes[1].parent_id = "missing";
                assert(!ush_atspi_publish(bridge, &app->tree));
                app->nodes[1].parent_id = "window";
            } else {
                assert(ush_atspi_publish(bridge, &app->tree));
            }
        }
    }
}

int main(void) {
    assert(!ush_atspi_active(NULL));
    assert(ush_atspi_fd(NULL) == -1 && !ush_atspi_pump(NULL) && !ush_atspi_publish(NULL, NULL));
    ush_atspi_close(NULL);
    assert(getenv("USH_PRIVATE_TEST"));
    fixture app = {
        .nodes = {{.id = "window",
                   .role = "window",
                   .name = "Library",
                   .width = 640,
                   .height = 480,
                   .flags = USH_ACCESS_ENABLED},
                  {.id = "list",
                   .parent_id = "window",
                   .role = "list",
                   .name = "Tracks",
                   .x = 10,
                   .y = 10,
                   .width = 100,
                   .height = 70},
                  {.id = "first",
                   .parent_id = "list",
                   .role = "row",
                   .name = "One",
                   .flags = USH_ACCESS_SELECTED | USH_ACCESS_SELECTABLE},
                  {.id = "second",
                   .parent_id = "list",
                   .role = "row",
                   .name = "Two",
                   .flags = USH_ACCESS_FOCUSED | USH_ACCESS_SELECTABLE},
                  {.id = "password",
                   .parent_id = "window",
                   .role = "entry",
                   .name = "Passphrase",
                   .description = "sentinel",
                   .value = "sentinel",
                   .flags = USH_ACCESS_ENABLED | USH_ACCESS_PROTECTED | USH_ACCESS_EDITABLE | USH_ACCESS_FOCUSABLE,
                   .actions = USH_ACCESS_FOCUS | USH_ACCESS_TEXT},
                  {.id = "next",
                   .parent_id = "window",
                   .role = "checkbox",
                   .name = "Next",
                   .x = 50,
                   .y = 120,
                   .width = 110,
                   .height = 40,
                   .flags = USH_ACCESS_ENABLED | USH_ACCESS_CHECKABLE,
                   .actions = USH_ACCESS_ACTIVATE},
                  {.id = "obsolete",
                   .parent_id = "window",
                   .role = "button",
                   .name = "Temporary",
                   .flags = USH_ACCESS_ENABLED,
                   .actions = USH_ACCESS_ACTIVATE}},
        .tree = {.count = 7, .revision = 12, .width = 640, .height = 480, .application = "Test player"}};
    app.tree.nodes = app.nodes;
    ush_atspi *bridge = ush_atspi_open(dispatch, &app);
    if (getenv("USH_EXPECT_UNAVAILABLE")) {
        assert(!bridge);
        return 0;
    }
    assert(bridge);
    ush_atspi_set_origin(bridge, 10, 30);
    if (getenv("USH_DORMANT")) {
        assert(!ush_atspi_active(bridge));
        assert(!ush_atspi_publish(bridge, &app.tree));
        app.changed = true;
        puts("waiting");
        fflush(stdout);
    } else {
        assert(ush_atspi_active(bridge));
        assert(ush_atspi_publish(bridge, &app.tree));
    }
    serve(bridge, &app);
    ush_atspi_close(bridge);
    return 0;
}
