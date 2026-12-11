#include <umber-shell/controls.h>

#include <stdlib.h>
#include <string.h>

typedef struct toast_entry {
    ush_toast_view view;
    char *text;
    uint64_t remaining_ms;
    bool hovered;
} toast_entry;

struct ush_toast_stack {
    toast_entry *entries;
    size_t count;
    size_t capacity;
    size_t max_visible;
    uint64_t last_id;
    uint64_t clock_ms;
};

ush_status ush_toast_stack_open(size_t max_visible, ush_toast_stack **out) {
    if (out == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    ush_toast_stack *st = calloc(1U, sizeof *st);
    if (st == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    st->max_visible = max_visible;
    *out = st;
    return USH_OK;
}

void ush_toast_stack_close(ush_toast_stack *st) {
    if (st != NULL) {
        for (size_t i = 0U; i < st->count; i++) {
            free(st->entries[i].text);
        }
        free(st->entries);
        free(st);
    }
}

size_t ush_toast_stack_visible_count(const ush_toast_stack *st) {
    if (st == NULL) {
        return 0U;
    }
    return st->max_visible == 0U || st->count < st->max_visible ? st->count : st->max_visible;
}

bool ush_toast_stack_get_visible(const ush_toast_stack *st, size_t index, ush_toast_view *out_toast) {
    if (out_toast == NULL || index >= ush_toast_stack_visible_count(st)) {
        return false;
    }
    *out_toast = st->entries[index].view;
    return true;
}

size_t ush_toast_stack_tick(ush_toast_stack *st, uint64_t now_ms) {
    if (st == NULL || now_ms <= st->clock_ms) {
        return 0U;
    }
    uint64_t elapsed_ms = now_ms - st->clock_ms;
    st->clock_ms = now_ms;
    size_t visible = ush_toast_stack_visible_count(st);
    size_t write = 0U;
    for (size_t i = 0U; i < visible; i++) {
        toast_entry entry = st->entries[i];
        if (!entry.hovered && entry.remaining_ms > 0U) {
            if (elapsed_ms >= entry.remaining_ms) {
                free(entry.text);
                continue;
            }
            entry.remaining_ms -= elapsed_ms;
        }
        st->entries[write++] = entry;
    }
    size_t expired = visible - write;
    if (expired > 0U) {
        memmove(st->entries + write, st->entries + visible, (st->count - visible) * sizeof *st->entries);
        st->count -= expired;
    }
    return expired;
}

ush_status ush_toast_stack_push(ush_toast_stack *st, const ush_toast_spec *spec, uint64_t now_ms, uint64_t *out_id) {
    if (st == NULL || spec == NULL || spec->message.data == NULL || spec->message.len == 0U ||
        (spec->action_label.data == NULL && spec->action_label.len > 0U) || spec->level < USH_TOAST_INFO ||
        spec->level > USH_TOAST_ERROR) {
        return USH_ERR_INVALID_ARG;
    }
    if (st->last_id == UINT64_MAX || spec->message.len > SIZE_MAX - spec->action_label.len) {
        return USH_ERR_OVERFLOW;
    }
    char *text = malloc(spec->message.len + spec->action_label.len);
    if (text == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    memcpy(text, spec->message.data, spec->message.len);
    ush_text_view action = {0};
    if (spec->action_label.len > 0U) {
        char *label = text + spec->message.len;
        memcpy(label, spec->action_label.data, spec->action_label.len);
        action = ush_text_view_make(label, spec->action_label.len);
    }
    if (st->count == st->capacity) {
        if (st->capacity > SIZE_MAX / 2U / sizeof *st->entries) {
            free(text);
            return USH_ERR_OVERFLOW;
        }
        size_t capacity = st->capacity == 0U ? 4U : st->capacity * 2U;
        toast_entry *entries = realloc(st->entries, capacity * sizeof *entries);
        if (entries == NULL) {
            free(text);
            return USH_ERR_NO_MEMORY;
        }
        st->entries = entries;
        st->capacity = capacity;
    }
    (void)ush_toast_stack_tick(st, now_ms);
    uint64_t id = ++st->last_id;
    st->entries[st->count++] = (toast_entry){
        .view = {.id = id,
                 .level = spec->level,
                 .message = ush_text_view_make(text, spec->message.len),
                 .action_label = action,
                 .action_tag = spec->action_tag},
        .text = text,
        .remaining_ms = spec->ttl_ms,
    };
    if (out_id != NULL) {
        *out_id = id;
    }
    return USH_OK;
}

static size_t find_toast(const ush_toast_stack *st, uint64_t id, size_t count) {
    for (size_t i = 0U; i < count; i++) {
        if (st->entries[i].view.id == id) {
            return i;
        }
    }
    return SIZE_MAX;
}

static void remove_toast(ush_toast_stack *st, size_t index) {
    free(st->entries[index].text);
    st->count--;
    memmove(st->entries + index, st->entries + index + 1U, (st->count - index) * sizeof *st->entries);
}

bool ush_toast_stack_set_hovered(ush_toast_stack *st, uint64_t id, bool hovered, uint64_t now_ms) {
    (void)ush_toast_stack_tick(st, now_ms);
    size_t index = find_toast(st, id, ush_toast_stack_visible_count(st));
    if (index == SIZE_MAX) {
        return false;
    }
    st->entries[index].hovered = hovered;
    return true;
}

bool ush_toast_stack_dismiss(ush_toast_stack *st, uint64_t id, uint64_t now_ms) {
    if (st == NULL) {
        return false;
    }
    (void)ush_toast_stack_tick(st, now_ms);
    size_t index = find_toast(st, id, st->count);
    if (index == SIZE_MAX) {
        return false;
    }
    remove_toast(st, index);
    return true;
}

bool ush_toast_stack_trigger_action(ush_toast_stack *st, uint64_t id, uint64_t now_ms, ush_toast_action *out_action) {
    (void)ush_toast_stack_tick(st, now_ms);
    size_t index = find_toast(st, id, ush_toast_stack_visible_count(st));
    if (index == SIZE_MAX || st->entries[index].view.action_label.len == 0U) {
        return false;
    }
    if (out_action != NULL) {
        *out_action = (ush_toast_action){.id = id, .action_tag = st->entries[index].view.action_tag};
    }
    remove_toast(st, index);
    return true;
}
