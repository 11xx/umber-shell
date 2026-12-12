#ifndef UMBER_SHELL_ACCESS_H
#define UMBER_SHELL_ACCESS_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
enum {
    USH_ACCESS_ENABLED = 1u << 0,
    USH_ACCESS_FOCUSABLE = 1u << 1,
    USH_ACCESS_FOCUSED = 1u << 2,
    USH_ACCESS_SELECTED = 1u << 3,
    USH_ACCESS_CHECKED = 1u << 4,
    USH_ACCESS_EXPANDED = 1u << 5,
    USH_ACCESS_PROTECTED = 1u << 6,
    USH_ACCESS_MODAL = 1u << 7,
    USH_ACCESS_EDITABLE = 1u << 8,
    USH_ACCESS_SELECTABLE = 1u << 9,
    USH_ACCESS_CHECKABLE = 1u << 10
};
enum {
    USH_ACCESS_ACTIVATE = 1u << 0,
    USH_ACCESS_FOCUS = 1u << 1,
    USH_ACCESS_TEXT = 1u << 2,
    USH_ACCESS_SCROLL = 1u << 3
};
/* Visible nodes, parent first. Rectangles in window coordinates. A protected
 * node never contains its contents in any field, including its identifier. */

/* Roles: window, dialog, panel, button, checkbox, slider, tab, list, row,
 * menu, menuitem, entry, label, heading, link, status, combobox, separator. */
typedef struct ush_access_node {
    const char *id, *parent_id, *role, *name, *description, *value;
    int32_t x, y, width, height;
    uint32_t flags, actions;
} ush_access_node;
typedef struct ush_access_tree {
    const ush_access_node *nodes;
    size_t count;
    uint64_t revision;
    int32_t width, height;
    const char *application, *screen;
    bool at_rest;
} ush_access_tree;
typedef struct ush_access_request {
    const char *op, *node, *text, *key, *action;
    double x, y, dx, dy;
    int clicks, moves;
    bool physical, has_point, secondary, lose_focus;
    uint64_t revision;
} ush_access_request;
/* Synchronous on UI thread. Return NULL for accepted, otherwise a static
 * protocol error name. Borrowed strings are valid for the call only. */
typedef const char *(*ush_access_dispatch)(void *app, const ush_access_request *request);
#ifdef __cplusplus
}
#endif
#endif
