#include <umber-shell/controls.h>

#include <ctype.h>
#include <float.h>
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct owned_col {
    char *key;
    char *label;
    float preferred_width;
    float min_width;
    gishur_track_priority priority;
    uint32_t drop_rank;
    bool absorber;
    bool visible;
    bool right_align;
} owned_col;

struct ush_table_columns {
    owned_col *cols;
    size_t count;
    size_t cap;

    ush_table_col_layout *solved;
    size_t solved_count;
    size_t solved_cap;
    float last_gap;

    gishur_track_spec *specs;
    int32_t *widths;
    bool *shown;
    size_t scratch_cap;
};

static char *dup_str(const char *s) {
    const char *src = s != NULL ? s : "";
    size_t len = strlen(src);
    char *copy = malloc(len + 1U);
    if (copy == NULL) {
        return NULL;
    }
    memcpy(copy, src, len + 1U);
    return copy;
}

static bool ascii_eq_ci(const char *a, const char *b) {
    if (a == NULL || b == NULL) {
        return false;
    }
    while (*a != '\0' && *b != '\0') {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) {
            return false;
        }
        a++;
        b++;
    }
    return *a == *b;
}

static ush_status map_gishur_status(gishur_status st) {
    switch (st) {
    case GISHUR_OK:
        return USH_OK;
    case GISHUR_ERR_OVERFLOW:
        return USH_ERR_OVERFLOW;
    case GISHUR_ERR_NO_CAPACITY:
        return USH_ERR_CAPACITY;
    case GISHUR_ERR_INVALID_ARG:
    case GISHUR_ERR_DEPTH_LIMIT:
    case GISHUR_ERR_BUDGET_EXCEEDED:
    case GISHUR_ERR_CYCLE:
    case GISHUR_ERR_INVALID_TREE:
    case GISHUR_ERR_TEXT_MEASURE:
    case GISHUR_ERR_STATE:
        return USH_ERR_INVALID_ARG;
    }
    return USH_ERR_INVALID_ARG;
}

ush_status ush_table_columns_open(ush_table_columns **out) {
    if (out == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    ush_table_columns *tc = calloc(1U, sizeof *tc);
    if (tc == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    *out = tc;
    return USH_OK;
}

void ush_table_columns_close(ush_table_columns *tc) {
    if (tc == NULL) {
        return;
    }
    for (size_t i = 0U; i < tc->count; i++) {
        free(tc->cols[i].key);
        free(tc->cols[i].label);
    }
    free(tc->cols);
    free(tc->solved);
    free(tc->specs);
    free(tc->widths);
    free(tc->shown);
    free(tc);
}

ush_status ush_table_columns_add(ush_table_columns *tc, const ush_table_col_spec *spec) {
    if (tc == NULL || spec == NULL || spec->key == NULL || spec->key[0] == '\0') {
        return USH_ERR_INVALID_ARG;
    }
    if (!isfinite(spec->preferred_width) || !isfinite(spec->min_width) || spec->preferred_width < 0.0f ||
        spec->min_width < 0.0f) {
        return USH_ERR_INVALID_ARG;
    }
    if (tc->count >= (size_t)UINT32_MAX) {
        return USH_ERR_CAPACITY;
    }
    if (tc->count >= tc->cap) {
        size_t ncap = (tc->cap == 0U) ? 8U : tc->cap;
        if (tc->cap > 0U) {
            if (ncap > SIZE_MAX / 2U) {
                return USH_ERR_OVERFLOW;
            }
            ncap *= 2U;
        }
        if (ncap > SIZE_MAX / sizeof *tc->cols) {
            return USH_ERR_OVERFLOW;
        }
        owned_col *grown = realloc(tc->cols, ncap * sizeof *grown);
        if (grown == NULL) {
            return USH_ERR_NO_MEMORY;
        }
        tc->cols = grown;
        tc->cap = ncap;
    }

    char *key = dup_str(spec->key);
    char *label = dup_str(spec->label != NULL ? spec->label : spec->key);
    if (key == NULL || label == NULL) {
        free(key);
        free(label);
        return USH_ERR_NO_MEMORY;
    }

    float min_w = spec->min_width >= 1.0f ? spec->min_width : 1.0f;
    float pref_w = spec->preferred_width >= min_w ? spec->preferred_width : min_w;
    tc->cols[tc->count++] = (owned_col){
        .key = key,
        .label = label,
        .preferred_width = pref_w,
        .min_width = min_w,
        .priority = spec->priority,
        .drop_rank = spec->drop_rank,
        .absorber = spec->absorber,
        .visible = spec->visible,
        .right_align = spec->right_align,
    };
    return USH_OK;
}

size_t ush_table_columns_count(const ush_table_columns *tc) {
    return tc != NULL ? tc->count : 0U;
}

bool ush_table_columns_get(const ush_table_columns *tc, size_t index, ush_table_col_spec *out_spec) {
    if (tc == NULL || out_spec == NULL || index >= tc->count) {
        return false;
    }
    const owned_col *c = &tc->cols[index];
    *out_spec = (ush_table_col_spec){
        .key = c->key,
        .label = c->label,
        .preferred_width = c->preferred_width,
        .min_width = c->min_width,
        .priority = c->priority,
        .drop_rank = c->drop_rank,
        .absorber = c->absorber,
        .visible = c->visible,
        .right_align = c->right_align,
    };
    return true;
}

bool ush_table_columns_find_key(const ush_table_columns *tc, const char *key, size_t *out_index) {
    if (tc == NULL || key == NULL) {
        return false;
    }
    for (size_t i = 0U; i < tc->count; i++) {
        if (ascii_eq_ci(tc->cols[i].key, key)) {
            if (out_index != NULL) {
                *out_index = i;
            }
            return true;
        }
    }
    return false;
}

ush_status ush_table_columns_set_visible(ush_table_columns *tc, size_t index, bool visible) {
    if (tc == NULL || index >= tc->count) {
        return USH_ERR_INVALID_ARG;
    }
    tc->cols[index].visible = visible;
    return USH_OK;
}

ush_status ush_table_columns_swap(ush_table_columns *tc, size_t idx_a, size_t idx_b) {
    if (tc == NULL || idx_a >= tc->count || idx_b >= tc->count) {
        return USH_ERR_INVALID_ARG;
    }
    if (idx_a == idx_b) {
        return USH_OK;
    }
    owned_col tmp = tc->cols[idx_a];
    tc->cols[idx_a] = tc->cols[idx_b];
    tc->cols[idx_b] = tmp;
    return USH_OK;
}

ush_status ush_table_columns_move(ush_table_columns *tc, size_t from_idx, size_t to_idx) {
    if (tc == NULL || from_idx >= tc->count || to_idx >= tc->count) {
        return USH_ERR_INVALID_ARG;
    }
    if (from_idx == to_idx) {
        return USH_OK;
    }
    owned_col moved = tc->cols[from_idx];
    if (from_idx < to_idx) {
        for (size_t i = from_idx; i < to_idx; i++) {
            tc->cols[i] = tc->cols[i + 1U];
        }
    } else {
        for (size_t i = from_idx; i > to_idx; i--) {
            tc->cols[i] = tc->cols[i - 1U];
        }
    }
    tc->cols[to_idx] = moved;
    return USH_OK;
}

static int32_t net_available_width(float available_width, float gap, size_t shown_count) {
    double gaps = (shown_count > 1U) ? ((double)gap * (double)(shown_count - 1U)) : 0.0;
    double net = (double)available_width - gaps;
    if (net <= 0.0) {
        return 0;
    }
    if (net >= (double)INT32_MAX) {
        return INT32_MAX;
    }
    return (int32_t)floor(net + 0.5);
}

static void position_columns(ush_table_col_layout *layouts, size_t count, float gap) {
    float x = 0.0f;
    for (size_t i = 0U; i < count; i++) {
        layouts[i].x = x;
        x += layouts[i].width + gap;
    }
}

static ush_status reserve_solved(ush_table_columns *tc, size_t need) {
    if (need <= tc->solved_cap) {
        return USH_OK;
    }
    if (need > SIZE_MAX / sizeof *tc->solved) {
        return USH_ERR_OVERFLOW;
    }
    ush_table_col_layout *grown = realloc(tc->solved, need * sizeof *grown);
    if (grown == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    tc->solved = grown;
    tc->solved_cap = need;
    return USH_OK;
}

static ush_status reserve_scratch(ush_table_columns *tc, size_t need) {
    if (need <= tc->scratch_cap) {
        return USH_OK;
    }
    if (need > SIZE_MAX / sizeof *tc->specs) {
        return USH_ERR_OVERFLOW;
    }
    gishur_track_spec *specs = malloc(need * sizeof *specs);
    int32_t *widths = malloc(need * sizeof *widths);
    bool *shown = malloc(need * sizeof *shown);
    if (specs == NULL || widths == NULL || shown == NULL) {
        free(specs);
        free(widths);
        free(shown);
        return USH_ERR_NO_MEMORY;
    }
    free(tc->specs);
    free(tc->widths);
    free(tc->shown);
    tc->specs = specs;
    tc->widths = widths;
    tc->shown = shown;
    tc->scratch_cap = need;
    return USH_OK;
}

ush_status ush_table_columns_solve(ush_table_columns *tc, float available_width, float gap, bool *out_needs_hscroll) {
    if (tc == NULL || !isfinite(available_width) || available_width < 0.0f || !isfinite(gap) || gap < 0.0f) {
        return USH_ERR_INVALID_ARG;
    }
    if (tc->count == 0U) {
        tc->solved_count = 0U;
        tc->last_gap = gap;
        if (out_needs_hscroll != NULL) {
            *out_needs_hscroll = false;
        }
        return USH_OK;
    }
    ush_status st = reserve_scratch(tc, tc->cap);
    if (st != USH_OK) {
        return st;
    }
    st = reserve_solved(tc, tc->cap);
    if (st != USH_OK) {
        return st;
    }
    gishur_track_spec *specs = tc->specs;
    int32_t *widths = tc->widths;
    bool *shown = tc->shown;

    size_t initial_vis = 0U;
    for (size_t i = 0U; i < tc->count; i++) {
        const owned_col *c = &tc->cols[i];
        specs[i] = (gishur_track_spec){
            .kind = c->absorber ? GISHUR_TRACK_GROW : GISHUR_TRACK_FIXED,
            .priority = c->priority,
            .drop_rank = c->drop_rank,
            .min_size = c->min_width,
            .preferred_size = c->preferred_width,
            .max_size = 0.0f,
            .weight = 1.0f,
            .flags = (c->visible ? GISHUR_TRACK_VISIBLE : 0U) | (c->absorber ? GISHUR_TRACK_ABSORBER : 0U),
        };
        if (c->visible) {
            initial_vis++;
        }
    }

    bool needs_hscroll = false;
    size_t est_vis = initial_vis;
    gishur_status gst = GISHUR_OK;
    for (int pass = 0; pass < 3; pass++) {
        int32_t avail_px = net_available_width(available_width, gap, est_vis);
        gst = gishur_tracks_solve_responsive(specs, (uint32_t)tc->count, avail_px, widths, shown, &needs_hscroll);
        if (gst != GISHUR_OK) {
            break;
        }
        size_t actual_vis = 0U;
        for (size_t i = 0U; i < tc->count; i++) {
            if (shown[i]) {
                actual_vis++;
            }
        }
        if (actual_vis == est_vis || gap == 0.0f) {
            break;
        }
        est_vis = actual_vis;
    }

    if (gst == GISHUR_OK) {
        size_t out_n = 0U;
        for (size_t i = 0U; i < tc->count; i++) {
            if (!shown[i]) {
                continue;
            }
            tc->solved[out_n++] = (ush_table_col_layout){
                .col_index = i,
                .x = 0.0f,
                .width = (float)widths[i],
            };
        }
        tc->solved_count = out_n;
        tc->last_gap = gap;
        position_columns(tc->solved, tc->solved_count, tc->last_gap);
        if (out_needs_hscroll != NULL) {
            *out_needs_hscroll = needs_hscroll;
        }
    }

    return map_gishur_status(gst);
}

const ush_table_col_layout *ush_table_columns_solved(const ush_table_columns *tc, size_t *out_count) {
    if (tc == NULL) {
        if (out_count != NULL) {
            *out_count = 0U;
        }
        return NULL;
    }
    if (out_count != NULL) {
        *out_count = tc->solved_count;
    }
    return tc->solved;
}

bool ush_table_columns_hit_grip_layouts(const ush_table_col_layout *layouts, size_t count, float gap,
                                        float grip_half_px, float mx, size_t *out_vis_pos) {
    if (layouts == NULL || count <= 1U || grip_half_px <= 0.0f || !isfinite(mx) || !isfinite(gap) || gap < 0.0f) {
        return false;
    }
    bool found = false;
    size_t best = 0U;
    float best_dist = grip_half_px;
    for (size_t i = 0U; i + 1U < count; i++) {
        float edge = layouts[i].x + layouts[i].width + gap * 0.5f;
        float dist = fabsf(mx - edge);
        if (dist <= best_dist) {
            best_dist = dist;
            best = i;
            found = true;
        }
    }
    if (found && out_vis_pos != NULL) {
        *out_vis_pos = best;
    }
    return found;
}

bool ush_table_columns_hit_grip(const ush_table_columns *tc, float grip_half_px, float mx, size_t *out_vis_pos) {
    return tc != NULL && ush_table_columns_hit_grip_layouts(tc->solved, tc->solved_count, tc->last_gap, grip_half_px,
                                                            mx, out_vis_pos);
}

ush_status ush_table_columns_resize_pair(ush_table_columns *tc, size_t vis_pos, float delta_px, bool *out_changed) {
    if (tc == NULL || !isfinite(delta_px) || vis_pos >= tc->solved_count || tc->solved_count - vis_pos < 2U) {
        return USH_ERR_INVALID_ARG;
    }
    size_t left_idx = tc->solved[vis_pos].col_index;
    size_t right_idx = tc->solved[vis_pos + 1U].col_index;
    if (left_idx >= tc->count || right_idx >= tc->count) {
        return USH_ERR_INVALID_ARG;
    }

    int32_t left_w = (int32_t)lroundf(tc->solved[vis_pos].width);
    int32_t right_w = (int32_t)lroundf(tc->solved[vis_pos + 1U].width);
    int32_t left_min = (int32_t)lroundf(tc->cols[left_idx].min_width);
    int32_t right_min = (int32_t)lroundf(tc->cols[right_idx].min_width);
    double req_d = (double)left_w + (double)delta_px;
    int32_t requested = 0;
    if (req_d <= 0.0) {
        requested = 0;
    } else if (req_d >= (double)INT32_MAX) {
        requested = INT32_MAX;
    } else {
        requested = (int32_t)llround(req_d);
    }

    int32_t new_left = 0;
    int32_t new_right = 0;
    gishur_status gst =
        gishur_tracks_resize_pair(left_w, left_min, right_w, right_min, requested, &new_left, &new_right);
    if (gst != GISHUR_OK) {
        return map_gishur_status(gst);
    }

    bool changed = (new_left != left_w || new_right != right_w);
    tc->solved[vis_pos].width = (float)new_left;
    tc->solved[vis_pos + 1U].width = (float)new_right;
    tc->cols[left_idx].preferred_width = (float)new_left;
    tc->cols[right_idx].preferred_width = (float)new_right;
    position_columns(tc->solved, tc->solved_count, tc->last_gap);

    if (out_changed != NULL) {
        *out_changed = changed;
    }
    return USH_OK;
}

ush_table_solve_policy ush_table_solve_policy_default(void) {
    return (ush_table_solve_policy){
        .min_avail_net_px = 60.0f,
        .min_col_floor_px = 16.0f,
        .fallback_to_preferred_when_zero_width = true,
        .proportional_shrink = true,
        .snap_integer_widths = true,
    };
}

static float column_min(const ush_table_col_item *item, const ush_table_solve_policy *policy) {
    return fmaxf(item->min_width, policy->min_col_floor_px);
}

static bool column_requested(const ush_table_col_item *item, const ush_table_solve_policy *policy) {
    return item->mandatory || (item->visible && (item->role_mask & policy->suppress_roles) == 0U);
}

static double column_gaps(size_t count, float gap) {
    return count > 1U ? (double)(count - 1U) * (double)gap : 0.0;
}

typedef struct table_measurement {
    double base_total;
    double min_total;
    double absorber_slack;
    size_t absorber;
    size_t drop;
    bool all_keep;
} table_measurement;

static table_measurement measure_columns(const ush_table_col_item *items, const ush_table_col_layout *layouts,
                                         size_t count, const ush_table_solve_policy *policy) {
    table_measurement m = {.absorber = SIZE_MAX, .drop = SIZE_MAX, .all_keep = true};
    for (size_t i = 0U; i < count; i++) {
        const ush_table_col_item *item = &items[layouts[i].col_index];
        double min_width = (double)column_min(item, policy);
        m.base_total += (double)layouts[i].width;
        m.min_total += min_width;
        if (item->absorber) {
            m.absorber = i;
            m.absorber_slack += (double)layouts[i].width - min_width;
        }
        if (item->priority != GISHUR_TRACK_KEEP) {
            m.all_keep = false;
            if (!item->mandatory) {
                const ush_table_col_item *drop = m.drop == SIZE_MAX ? NULL : &items[layouts[m.drop].col_index];
                if (drop == NULL ||
                    (item->priority == GISHUR_TRACK_HIDE_EARLY && drop->priority == GISHUR_TRACK_NORMAL) ||
                    (item->priority == drop->priority && item->drop_rank <= drop->drop_rank)) {
                    m.drop = i;
                }
            }
        }
    }
    return m;
}

static void shrink_columns(const ush_table_col_item *items, ush_table_col_layout *layouts, size_t count,
                           const ush_table_solve_policy *policy, double excess, double slack) {
    if (excess <= (policy->snap_integer_widths ? 0.01 : 0.0) || !policy->proportional_shrink) {
        return;
    }
    if (excess >= slack || (policy->snap_integer_widths && slack <= 0.01)) {
        for (size_t i = 0U; i < count; i++) {
            layouts[i].width = column_min(&items[layouts[i].col_index], policy);
        }
        return;
    }
    double remaining = excess;
    for (size_t i = 0U; i < count; i++) {
        double min_width = (double)column_min(&items[layouts[i].col_index], policy);
        double cut = excess * ((double)layouts[i].width - min_width) / slack;
        if (policy->snap_integer_widths) {
            cut = floor(cut);
        }
        layouts[i].width = (float)((double)layouts[i].width - cut);
        remaining -= cut;
    }
    if (policy->snap_integer_widths) {
        /* Distribute whole pixels from the trailing edge, retaining each column's minimum. */
        for (unsigned pass = 0U; pass < 2U && remaining >= 1.0; pass++) {
            for (size_t i = count; i > 0U && remaining >= 1.0; i--) {
                ush_table_col_layout *layout = &layouts[i - 1U];
                if (layout->width - 1.0f >= column_min(&items[layout->col_index], policy)) {
                    layout->width -= 1.0f;
                    remaining -= 1.0;
                }
            }
        }
    }
}

ush_status ush_table_columns_solve_values(const ush_table_col_item *items, size_t count, float available_width,
                                          float gap, const ush_table_solve_policy *policy,
                                          ush_table_col_layout *out_layouts, size_t layout_capacity, size_t *out_count,
                                          bool *out_needs_hscroll) {
    const ush_table_solve_policy defaults = ush_table_solve_policy_default();
    policy = policy != NULL ? policy : &defaults;
    if ((count > 0U && (items == NULL || out_layouts == NULL)) || out_count == NULL || !isfinite(available_width) ||
        available_width < 0.0f || !isfinite(gap) || gap < 0.0f || !isfinite(policy->min_avail_net_px) ||
        policy->min_avail_net_px < 0.0f || !isfinite(policy->min_col_floor_px) || policy->min_col_floor_px < 0.0f) {
        return USH_ERR_INVALID_ARG;
    }
    if (layout_capacity < count) {
        return USH_ERR_CAPACITY;
    }

    size_t shown = 0U;
    double preferred = 0.0;
    for (size_t i = 0U; i < count; i++) {
        const ush_table_col_item *item = &items[i];
        if (!isfinite(item->preferred_width) || item->preferred_width < 0.0f || !isfinite(item->min_width) ||
            item->min_width < 0.0f ||
            (item->priority != GISHUR_TRACK_KEEP && item->priority != GISHUR_TRACK_NORMAL &&
             item->priority != GISHUR_TRACK_HIDE_EARLY)) {
            return USH_ERR_INVALID_ARG;
        }
        if (column_requested(item, policy)) {
            preferred += (double)fmaxf(item->preferred_width, column_min(item, policy));
            shown++;
        }
    }
    preferred += column_gaps(shown, gap);
    if (preferred > (double)FLT_MAX) {
        return USH_ERR_OVERFLOW;
    }

    shown = 0U;
    for (size_t i = 0U; i < count; i++) {
        const ush_table_col_item *item = &items[i];
        if (column_requested(item, policy)) {
            out_layouts[shown++] = (ush_table_col_layout){
                .col_index = i,
                .width = fmaxf(item->preferred_width, column_min(item, policy)),
            };
        }
    }
    double available = (available_width == 0.0f && policy->fallback_to_preferred_when_zero_width)
                           ? preferred
                           : (double)available_width;
    table_measurement m = measure_columns(items, out_layouts, shown, policy);
    while (shown > 1U) {
        double net = fmax(available - column_gaps(shown, gap), (double)policy->min_avail_net_px);
        if (m.base_total - m.absorber_slack <= net + 0.5 || (m.all_keep && m.min_total <= net + 0.5) ||
            m.drop == SIZE_MAX) {
            break;
        }
        shown--;
        memmove(&out_layouts[m.drop], &out_layouts[m.drop + 1U], (shown - m.drop) * sizeof *out_layouts);
        m = measure_columns(items, out_layouts, shown, policy);
    }

    double net = fmax(available - column_gaps(shown, gap), 1.0);
    double target = fmax(net, m.min_total);
    if (shown > 0U) {
        if (m.base_total <= target) {
            size_t grow = m.absorber != SIZE_MAX ? m.absorber : shown - 1U;
            out_layouts[grow].width = (float)((double)out_layouts[grow].width + (target - m.base_total));
        } else {
            double cut = 0.0;
            if (m.absorber != SIZE_MAX) {
                ush_table_col_layout *layout = &out_layouts[m.absorber];
                double min_width = (double)column_min(&items[layout->col_index], policy);
                cut = fmin(m.base_total - target, (double)layout->width - min_width);
                layout->width = (float)((double)layout->width - cut);
            }
            shrink_columns(items, out_layouts, shown, policy, m.base_total - target - cut,
                           m.base_total - m.min_total - cut);
        }
        if (policy->snap_integer_widths) {
            for (size_t i = 0U; i < shown; i++) {
                ush_table_col_layout *layout = &out_layouts[i];
                layout->width = fmaxf(roundf(layout->width), column_min(&items[layout->col_index], policy));
            }
        }
        position_columns(out_layouts, shown, gap);
    }

    *out_count = shown;
    if (out_needs_hscroll != NULL) {
        *out_needs_hscroll = m.min_total > net + 0.5;
    }
    return USH_OK;
}

ush_status ush_table_columns_trade_pair_values(ush_table_col_item *items, size_t item_count,
                                               ush_table_col_layout *layouts, size_t layout_count, size_t vis_pos,
                                               float delta_px, const ush_table_solve_policy *policy,
                                               bool *out_changed) {
    if (items == NULL || layouts == NULL || vis_pos >= layout_count || layout_count - vis_pos < 2U ||
        !isfinite(delta_px)) {
        return USH_ERR_INVALID_ARG;
    }
    ush_table_col_layout *left = &layouts[vis_pos];
    ush_table_col_layout *right = &layouts[vis_pos + 1U];
    if (left->col_index >= item_count || right->col_index >= item_count || left->col_index == right->col_index) {
        return USH_ERR_INVALID_ARG;
    }
    const ush_table_solve_policy defaults = ush_table_solve_policy_default();
    policy = policy != NULL ? policy : &defaults;
    ush_table_col_item *left_item = &items[left->col_index];
    ush_table_col_item *right_item = &items[right->col_index];
    double total = (double)left->width + (double)right->width;
    double low = (double)column_min(left_item, policy);
    double high = total - (double)column_min(right_item, policy);
    if (!isfinite(total) || !isfinite(low) || !isfinite(high) || high < low || low < 0.0 || left->width < 0.0f ||
        right->width < 0.0f) {
        return USH_ERR_INVALID_ARG;
    }
    double requested = round((double)left->width + (double)delta_px);
    double next_left = fmin(fmax(requested, low), high);
    if (fmax(next_left, total - next_left) > (double)FLT_MAX) {
        return USH_ERR_OVERFLOW;
    }
    float new_left = (float)next_left;
    float new_right = (float)(total - next_left);
    if (out_changed != NULL) {
        *out_changed = new_left != left->width || new_right != right->width;
    }
    right->x += new_left - left->width;
    left->width = left_item->preferred_width = new_left;
    right->width = right_item->preferred_width = new_right;
    return USH_OK;
}
