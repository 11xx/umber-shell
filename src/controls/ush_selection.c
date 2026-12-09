#include <umber-shell/controls.h>

#include <stdlib.h>
#include <string.h>

struct ush_selection {
    size_t *indices;
    size_t count;
    size_t cap;
    size_t anchor;
    size_t focus;
    bool has_anchor;
    bool has_focus;
};

static ush_status reserve_indices(ush_selection *sel, size_t need) {
    if (need <= sel->cap) {
        return USH_OK;
    }
    size_t ncap = (sel->cap == 0U) ? 16U : sel->cap;
    while (ncap < need) {
        if (ncap > SIZE_MAX / 2U) {
            ncap = need;
            break;
        }
        ncap *= 2U;
    }
    if (ncap > SIZE_MAX / sizeof *sel->indices) {
        return USH_ERR_OVERFLOW;
    }
    size_t *grown = realloc(sel->indices, ncap * sizeof *grown);
    if (grown == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    sel->indices = grown;
    sel->cap = ncap;
    return USH_OK;
}

static size_t lower_bound(const size_t *arr, size_t count, size_t target) {
    size_t lo = 0U;
    size_t hi = count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2U;
        if (arr[mid] < target) {
            lo = mid + 1U;
        } else {
            hi = mid;
        }
    }
    return lo;
}

static ush_status insert_single(ush_selection *sel, size_t index) {
    size_t pos = lower_bound(sel->indices, sel->count, index);
    if (pos < sel->count && sel->indices[pos] == index) {
        return USH_OK;
    }
    if (sel->count == SIZE_MAX) {
        return USH_ERR_OVERFLOW;
    }
    ush_status st = reserve_indices(sel, sel->count + 1U);
    if (st != USH_OK) {
        return st;
    }
    if (pos < sel->count) {
        memmove(sel->indices + pos + 1U, sel->indices + pos, (sel->count - pos) * sizeof *sel->indices);
    }
    sel->indices[pos] = index;
    sel->count++;
    return USH_OK;
}

static void remove_at(ush_selection *sel, size_t pos) {
    if (pos + 1U < sel->count) {
        memmove(sel->indices + pos, sel->indices + pos + 1U, (sel->count - pos - 1U) * sizeof *sel->indices);
    }
    sel->count--;
}

static ush_status set_range(ush_selection *sel, size_t lo, size_t hi) {
    size_t len = (hi - lo) + 1U;
    ush_status st = reserve_indices(sel, len);
    if (st != USH_OK) {
        return st;
    }
    for (size_t i = 0U; i < len; i++) {
        sel->indices[i] = lo + i;
    }
    sel->count = len;
    return USH_OK;
}

static ush_status union_range(ush_selection *sel, size_t lo, size_t hi) {
    size_t range_len = (hi - lo) + 1U;
    if (sel->count > SIZE_MAX - range_len) {
        return USH_ERR_OVERFLOW;
    }
    size_t max_total = sel->count + range_len;
    if (max_total > SIZE_MAX / sizeof *sel->indices) {
        return USH_ERR_OVERFLOW;
    }
    size_t *merged = malloc(max_total * sizeof *merged);
    if (merged == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    size_t i = 0U;
    size_t r = lo;
    size_t out = 0U;
    while (i < sel->count && r <= hi) {
        if (sel->indices[i] < r) {
            merged[out++] = sel->indices[i++];
        } else if (r < sel->indices[i]) {
            merged[out++] = r++;
        } else {
            merged[out++] = r++;
            i++;
        }
    }
    while (i < sel->count) {
        merged[out++] = sel->indices[i++];
    }
    while (r <= hi) {
        merged[out++] = r++;
    }
    free(sel->indices);
    sel->indices = merged;
    sel->count = out;
    sel->cap = max_total;
    return USH_OK;
}

ush_status ush_selection_open(ush_selection **out) {
    if (out == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    ush_selection *sel = calloc(1U, sizeof *sel);
    if (sel == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    *out = sel;
    return USH_OK;
}

void ush_selection_close(ush_selection *sel) {
    if (sel == NULL) {
        return;
    }
    free(sel->indices);
    free(sel);
}

ush_status ush_selection_click(ush_selection *sel, size_t index, size_t item_count, uint32_t mods) {
    if (sel == NULL || index >= item_count) {
        return USH_ERR_INVALID_ARG;
    }
    bool shift = (mods & USH_MOD_SHIFT) != 0U;
    bool ctrl = (mods & USH_MOD_CTRL) != 0U;

    if (shift) {
        size_t anchor = sel->has_anchor && sel->anchor < item_count ? sel->anchor : index;
        size_t lo = anchor <= index ? anchor : index;
        size_t hi = anchor <= index ? index : anchor;
        ush_status st = ctrl ? union_range(sel, lo, hi) : set_range(sel, lo, hi);
        if (st != USH_OK) {
            return st;
        }
        sel->anchor = anchor;
        sel->has_anchor = true;
        sel->focus = index;
        sel->has_focus = true;
        return USH_OK;
    }

    if (ctrl) {
        size_t pos = lower_bound(sel->indices, sel->count, index);
        if (pos < sel->count && sel->indices[pos] == index) {
            remove_at(sel, pos);
        } else {
            ush_status st = insert_single(sel, index);
            if (st != USH_OK) {
                return st;
            }
        }
        sel->anchor = index;
        sel->has_anchor = true;
        sel->focus = index;
        sel->has_focus = true;
        return USH_OK;
    }

    ush_status st = set_range(sel, index, index);
    if (st != USH_OK) {
        return st;
    }
    sel->anchor = index;
    sel->has_anchor = true;
    sel->focus = index;
    sel->has_focus = true;
    return USH_OK;
}

ush_status ush_selection_select_all(ush_selection *sel, size_t item_count) {
    if (sel == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    if (item_count == 0U) {
        ush_selection_clear(sel);
        return USH_OK;
    }
    ush_status st = set_range(sel, 0U, item_count - 1U);
    if (st != USH_OK) {
        return st;
    }
    sel->anchor = 0U;
    sel->has_anchor = true;
    sel->focus = item_count - 1U;
    sel->has_focus = true;
    return USH_OK;
}

void ush_selection_clear(ush_selection *sel) {
    if (sel == NULL) {
        return;
    }
    sel->count = 0U;
    sel->has_anchor = false;
    sel->has_focus = false;
}

bool ush_selection_contains(const ush_selection *sel, size_t index) {
    if (sel == NULL || sel->count == 0U) {
        return false;
    }
    size_t pos = lower_bound(sel->indices, sel->count, index);
    return pos < sel->count && sel->indices[pos] == index;
}

size_t ush_selection_count(const ush_selection *sel) {
    return sel != NULL ? sel->count : 0U;
}

const size_t *ush_selection_indices(const ush_selection *sel, size_t *out_count) {
    if (sel == NULL) {
        if (out_count != NULL) {
            *out_count = 0U;
        }
        return NULL;
    }
    if (out_count != NULL) {
        *out_count = sel->count;
    }
    return sel->indices;
}

bool ush_selection_anchor(const ush_selection *sel, size_t *out_anchor) {
    if (sel == NULL || !sel->has_anchor) {
        return false;
    }
    if (out_anchor != NULL) {
        *out_anchor = sel->anchor;
    }
    return true;
}

bool ush_selection_focus(const ush_selection *sel, size_t *out_focus) {
    if (sel == NULL || !sel->has_focus) {
        return false;
    }
    if (out_focus != NULL) {
        *out_focus = sel->focus;
    }
    return true;
}
