#include <umber-shell/controls.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct scroll_step {
    double elapsed_sec;
    double distance;
    double gone;
} scroll_step;

struct ush_scroll {
    scroll_step *steps;
    size_t step_count;
    size_t step_cap;
    size_t max_steps;
    double position;
    double last_tick_ms;
    double friction;
    double stop_sec;
    bool active;
};

static double clamp_d(double v, double lo, double hi) {
    if (v < lo) {
        return lo;
    }
    if (v > hi) {
        return hi;
    }
    return v;
}

static double glide_path(double friction, double stop_sec, double t) {
    double held = stop_sec < (1.0 / friction) ? stop_sec : (1.0 / friction);
    double knee = stop_sec - held;
    double t1 = t < knee ? t : knee;
    double tc = t < stop_sec ? t : stop_sec;
    double u = tc - knee;
    if (u < 0.0) {
        u = 0.0;
    }
    return (1.0 - exp(-friction * t1)) / friction + exp(-friction * knee) * (u - (u * u) / (2.0 * held));
}

double ush_scroll_step_progress(double friction_per_sec, double stop_sec, double elapsed_sec) {
    if (elapsed_sec <= 0.0) {
        return 0.0;
    }
    if (stop_sec <= 0.0 || elapsed_sec >= stop_sec) {
        return 1.0;
    }
    if (friction_per_sec <= 0.0) {
        return clamp_d(elapsed_sec / stop_sec, 0.0, 1.0);
    }
    double full = glide_path(friction_per_sec, stop_sec, stop_sec);
    if (full <= 0.0) {
        return 1.0;
    }
    return clamp_d(glide_path(friction_per_sec, stop_sec, elapsed_sec) / full, 0.0, 1.0);
}

ush_status ush_scroll_open(ush_scroll **out) {
    if (out == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    ush_scroll *sc = calloc(1U, sizeof *sc);
    if (sc == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    sc->friction = USH_SCROLL_FRICTION_PER_SEC;
    sc->stop_sec = USH_SCROLL_STOP_SEC;
    *out = sc;
    return USH_OK;
}

void ush_scroll_close(ush_scroll *sc) {
    if (sc == NULL) {
        return;
    }
    free(sc->steps);
    free(sc);
}

void ush_scroll_set_physics(ush_scroll *sc, double friction_per_sec, double stop_sec) {
    if (sc == NULL) {
        return;
    }
    if (isfinite(friction_per_sec) && friction_per_sec > 0.0) {
        sc->friction = friction_per_sec;
    }
    if (isfinite(stop_sec) && stop_sec > 0.0) {
        sc->stop_sec = stop_sec;
    }
}

void ush_scroll_set_max_steps(ush_scroll *sc, size_t max_steps) {
    if (sc != NULL) {
        sc->max_steps = max_steps;
    }
}

void ush_scroll_cancel(ush_scroll *sc) {
    if (sc == NULL) {
        return;
    }
    sc->step_count = 0U;
    sc->active = false;
}

bool ush_scroll_is_active(const ush_scroll *sc) {
    return sc != NULL && sc->active;
}

double ush_scroll_position(const ush_scroll *sc) {
    return sc != NULL ? sc->position : 0.0;
}

double ush_scroll_pending_distance(const ush_scroll *sc) {
    if (sc == NULL) {
        return 0.0;
    }
    double sum = 0.0;
    for (size_t i = 0U; i < sc->step_count; i++) {
        sum += sc->steps[i].distance * (1.0 - sc->steps[i].gone);
    }
    return sum;
}

static bool push_scroll_step(ush_scroll *sc, double delta) {
    if (sc->step_count >= sc->step_cap) {
        size_t ncap = (sc->step_cap == 0U) ? 16U : sc->step_cap;
        if (sc->step_cap > 0U) {
            if (ncap > SIZE_MAX / 2U) {
                return false;
            }
            ncap *= 2U;
        }
        if (ncap > SIZE_MAX / sizeof *sc->steps) {
            return false;
        }
        scroll_step *ns = realloc(sc->steps, ncap * sizeof *ns);
        if (ns == NULL) {
            return false;
        }
        sc->steps = ns;
        sc->step_cap = ncap;
    }
    sc->steps[sc->step_count++] = (scroll_step){
        .elapsed_sec = 0.0,
        .distance = delta,
        .gone = 0.0,
    };
    return true;
}

bool ush_scroll_advance(ush_scroll *sc, double *io_pos, double dt_sec, double max_scroll) {
    if (sc == NULL || io_pos == NULL) {
        return false;
    }
    if (max_scroll <= 0.0) {
        ush_scroll_cancel(sc);
        if (*io_pos != 0.0) {
            *io_pos = 0.0;
            return true;
        }
        return false;
    }
    if (!sc->active || sc->step_count == 0U || dt_sec <= 0.0) {
        sc->active = false;
        return false;
    }

    double friction = sc->friction > 0.0 ? sc->friction : USH_SCROLL_FRICTION_PER_SEC;
    double stop_sec = sc->stop_sec > 0.0 ? sc->stop_sec : USH_SCROLL_STOP_SEC;

    double delta = 0.0;
    size_t write_idx = 0U;
    for (size_t i = 0U; i < sc->step_count; i++) {
        scroll_step s = sc->steps[i];
        s.elapsed_sec += dt_sec;
        double next_gone = ush_scroll_step_progress(friction, stop_sec, s.elapsed_sec);
        delta += s.distance * (next_gone - s.gone);
        s.gone = next_gone;
        if (s.elapsed_sec < stop_sec && s.gone < 1.0 - 1e-9) {
            sc->steps[write_idx++] = s;
        }
    }
    sc->step_count = write_idx;
    sc->position = clamp_d(sc->position + delta, 0.0, max_scroll);
    if (sc->step_count == 0U) {
        sc->active = false;
        sc->position = clamp_d(floor(sc->position + 0.5), 0.0, max_scroll);
    }

    double next = clamp_d(sc->position, 0.0, max_scroll);
    bool changed = fabs(next - *io_pos) >= 1e-3;
    *io_pos = next;
    return changed || sc->active;
}

bool ush_scroll_apply_wheel(ush_scroll *sc, double *io_pos, double delta_px, bool immediate, double max_scroll,
                            double now_ms) {
    if (sc == NULL || io_pos == NULL || delta_px == 0.0) {
        return false;
    }
    if (max_scroll <= 0.0) {
        ush_scroll_cancel(sc);
        *io_pos = 0.0;
        return false;
    }

    double live = clamp_d(*io_pos, 0.0, max_scroll);
    if (immediate) {
        ush_scroll_cancel(sc);
        double next = clamp_d(live + delta_px, 0.0, max_scroll);
        if (fabs(next - live) < 1e-3) {
            return false;
        }
        sc->position = next;
        *io_pos = next;
        return true;
    }

    bool was_active = sc->active && sc->step_count > 0U;
    if (!was_active) {
        sc->position = live;
        sc->step_count = 0U;
        sc->last_tick_ms = now_ms;
    } else {
        double elapsed_sec = clamp_d((now_ms - sc->last_tick_ms) / 1000.0, 0.0, 0.050);
        sc->last_tick_ms = now_ms;
        if (elapsed_sec > 0.0) {
            (void)ush_scroll_advance(sc, io_pos, elapsed_sec, max_scroll);
        }
        sc->position = clamp_d(sc->position, 0.0, max_scroll);
    }

    double projected = sc->position + ush_scroll_pending_distance(sc);
    double clamped_target = clamp_d(projected + delta_px, 0.0, max_scroll);
    double clamped_delta = clamped_target - projected;
    if (fabs(clamped_delta) < USH_SCROLL_MIN_STEP_PX) {
        return sc->step_count > 0U;
    }
    if (sc->max_steps > 0U && sc->step_count >= sc->max_steps) {
        size_t fold_count = sc->step_count - sc->max_steps + 1U;
        for (size_t i = 0U; i < fold_count; i++) {
            double remaining = sc->steps[i].distance * (1.0 - sc->steps[i].gone);
            sc->position = clamp_d(sc->position + remaining, 0.0, max_scroll);
        }
        sc->step_count -= fold_count;
        if (sc->step_count > 0U) {
            memmove(sc->steps, sc->steps + fold_count, sc->step_count * sizeof *sc->steps);
        }
    }
    if (!push_scroll_step(sc, clamped_delta)) {
        sc->position = clamp_d(sc->position + clamped_delta, 0.0, max_scroll);
        *io_pos = sc->position;
        return true;
    }
    sc->active = true;
    sc->last_tick_ms = now_ms;
    if (!was_active) {
        (void)ush_scroll_advance(sc, io_pos, USH_SCROLL_INITIAL_NUDGE, max_scroll);
    }
    return true;
}

bool ush_scroll_tick(ush_scroll *sc, double *io_pos, double max_scroll, double now_ms) {
    if (sc == NULL || !sc->active || sc->step_count == 0U) {
        return false;
    }
    double elapsed_sec = (now_ms - sc->last_tick_ms) / 1000.0;
    if (elapsed_sec <= 0.0) {
        return sc->active;
    }
    double dt = clamp_d(elapsed_sec, 0.0, 0.050);
    sc->last_tick_ms = now_ms;
    return ush_scroll_advance(sc, io_pos, dt, max_scroll);
}

void ush_paging_reset(ush_paging *paging, uint64_t content_id) {
    if (paging != NULL) {
        *paging = (ush_paging){.content_id = content_id, .serial = paging->serial};
    }
}

static bool paging_near_end(const ush_paging_input *input) {
    double viewport = input->viewport_px;
    double velocity = input->velocity_px_per_sec;
    double remaining = input->remaining_px;
    if (!isfinite(viewport) || viewport <= 0.0 || !isfinite(remaining) || remaining < 0.0 || !isfinite(velocity)) {
        return false;
    }
    double base_vp = (isfinite(input->lead_viewports) && input->lead_viewports > 0.0) ? input->lead_viewports : 0.75;
    double cap_vp =
        (isfinite(input->max_lead_viewports) && input->max_lead_viewports > 0.0) ? input->max_lead_viewports : 2.0;
    if (cap_vp < base_vp) {
        cap_vp = base_vp;
    }
    double lead = base_vp * viewport + 0.25 * fmax(0.0, velocity);
    return remaining <= fmin(cap_vp * viewport, lead);
}

static uint64_t paging_reserve(ush_paging *paging, bool followup) {
    paging->serial = paging->serial == UINT64_MAX ? 1U : paging->serial + 1U;
    paging->in_flight = true;
    paging->followup = followup;
    paging->blocked = false;
    return paging->serial;
}

uint64_t ush_paging_update(ush_paging *paging, const ush_paging_input *input, ush_paging_event event) {
    if (paging == NULL || input == NULL) {
        return 0;
    }
    if (paging->content_id != input->content_id) {
        ush_paging_reset(paging, input->content_id);
    }
    if (!input->has_more || (event != USH_PAGING_TOWARD_END && event != USH_PAGING_MANUAL)) {
        paging->followup = false;
        return 0;
    }
    if (paging->in_flight) {
        return 0;
    }
    if (event == USH_PAGING_MANUAL) {
        return paging_reserve(paging, false);
    }
    if (paging->blocked || !paging_near_end(input)) {
        return 0;
    }
    return paging_reserve(paging, true);
}

uint64_t ush_paging_settle(ush_paging *paging, const ush_paging_input *input, uint64_t ticket, bool progressed) {
    if (paging == NULL || input == NULL || !paging->in_flight || paging->serial != ticket ||
        paging->content_id != input->content_id) {
        return 0;
    }
    bool followup = paging->followup;
    paging->in_flight = false;
    paging->followup = false;
    paging->blocked = !progressed;
    if (followup && progressed && input->has_more && paging_near_end(input)) {
        return paging_reserve(paging, false);
    }
    return 0;
}

void ush_overlay_scrollbar_init(ush_overlay_scrollbar *sb) {
    if (sb == NULL) {
        return;
    }
    *sb = (ush_overlay_scrollbar){0};
}

ush_overlay_scrollbar_metrics ush_overlay_scrollbar_metrics_default(void) {
    return (ush_overlay_scrollbar_metrics){
        .ghost_zone_px = USH_OVERLAY_SB_GHOST_ZONE,
        .handle_thickness_px = USH_OVERLAY_SB_HANDLE_W,
        .idle_thickness_px = USH_OVERLAY_SB_IDLE_W,
        .min_length_px = USH_OVERLAY_SB_MIN_LEN,
        .fade_delay_sec = 0.6,
        .fade_duration_sec = 0.2,
    };
}

static ush_rect orient_rect(ush_rect rect, ush_scroll_axis axis) {
    if (axis == USH_SCROLL_AXIS_HORIZONTAL) {
        return ush_rect_make(rect.y, rect.x, rect.height, rect.width);
    }
    return rect;
}

static void orient_point(ush_scroll_axis axis, float *x, float *y) {
    if (axis == USH_SCROLL_AXIS_HORIZONTAL) {
        float tmp = *x;
        *x = *y;
        *y = tmp;
    }
}

void ush_overlay_scrollbar_set_layout_axis(ush_overlay_scrollbar *sb, ush_rect viewport, double max_scroll,
                                           double page_extent, ush_scroll_axis axis) {
    if (sb == NULL) {
        return;
    }
    sb->last_viewport = orient_rect(viewport, axis);
    sb->last_max_scroll = max_scroll;
    sb->last_page_h = page_extent;
}

static bool scrollbar_handle_rect(ush_rect viewport, double scroll_y, double max_scroll, double page_h,
                                  const ush_overlay_scrollbar_metrics *metrics, ush_rect *out_handle) {
    if (out_handle == NULL || max_scroll <= 0.5 || viewport.height <= 4.0f || viewport.width <= 4.0f) {
        return false;
    }
    double page = page_h > 1.0 ? page_h : (double)viewport.height;
    double full = max_scroll + page;
    float len = (float)((double)viewport.height * (page / full));
    if (len < metrics->min_length_px) {
        len = metrics->min_length_px;
    }
    if (len > viewport.height) {
        len = viewport.height;
    }
    float track = viewport.height - len;
    double frac = clamp_d(scroll_y / max_scroll, 0.0, 1.0);
    float off = track > 0.0f ? (float)(frac * (double)track) : 0.0f;

    *out_handle = (ush_rect){
        .x = viewport.x + viewport.width - metrics->handle_thickness_px,
        .y = viewport.y + off,
        .width = metrics->handle_thickness_px,
        .height = len,
    };
    return true;
}

static bool scrollbar_in_ghost_zone(ush_rect viewport, double max_scroll, float mx, float my,
                                    const ush_overlay_scrollbar_metrics *metrics) {
    if (max_scroll <= 0.5 || viewport.width <= 1.0f || viewport.height <= 1.0f) {
        return false;
    }
    return mx >= (viewport.x + viewport.width - metrics->ghost_zone_px) && mx <= (viewport.x + viewport.width) &&
           my >= viewport.y && my <= (viewport.y + viewport.height);
}

bool ush_overlay_scrollbar_mouse_down_axis(ush_overlay_scrollbar *sb, ush_scroll *sc, double *io_pos, float mx,
                                           float my, ush_scroll_axis axis,
                                           const ush_overlay_scrollbar_metrics *metrics) {
    if (sb == NULL || io_pos == NULL || sb->last_max_scroll <= 0.5) {
        return false;
    }
    const ush_overlay_scrollbar_metrics defaults = ush_overlay_scrollbar_metrics_default();
    metrics = metrics != NULL ? metrics : &defaults;
    orient_point(axis, &mx, &my);
    if (!scrollbar_in_ghost_zone(sb->last_viewport, sb->last_max_scroll, mx, my, metrics)) {
        return false;
    }
    ush_rect hr = {0};
    if (!scrollbar_handle_rect(sb->last_viewport, *io_pos, sb->last_max_scroll, sb->last_page_h, metrics, &hr)) {
        return false;
    }
    bool on_thumb = (my >= hr.y && my <= hr.y + hr.height);
    if (!on_thumb) {
        float track = sb->last_viewport.height - hr.height;
        if (track > 0.5f) {
            double frac = clamp_d((double)(my - sb->last_viewport.y - hr.height * 0.5f) / (double)track, 0.0, 1.0);
            *io_pos = floor(frac * sb->last_max_scroll + 0.5);
            if (sc != NULL) {
                sc->position = *io_pos;
            }
        }
    }
    if (sc != NULL) {
        ush_scroll_cancel(sc);
    }
    sb->hovered = true;
    sb->dragging = true;
    sb->drag_start_y = my;
    sb->drag_start_val = *io_pos;
    sb->drag_track = sb->last_viewport.height - hr.height;
    return true;
}

bool ush_overlay_scrollbar_mouse_move_axis(ush_overlay_scrollbar *sb, ush_scroll *sc, double *io_pos, float mx,
                                           float my, bool left_held, ush_scroll_axis axis,
                                           const ush_overlay_scrollbar_metrics *metrics, bool *out_redraw) {
    if (sb == NULL || io_pos == NULL) {
        return false;
    }
    orient_point(axis, &mx, &my);
    if (sb->dragging) {
        if (!left_held) {
            sb->dragging = false;
            if (out_redraw != NULL) {
                *out_redraw = true;
            }
            return false;
        }
        if (sb->drag_track > 0.5f && sb->last_max_scroll > 0.5) {
            double delta = (double)(my - sb->drag_start_y);
            double next = clamp_d(sb->drag_start_val + (delta * sb->last_max_scroll / (double)sb->drag_track), 0.0,
                                  sb->last_max_scroll);
            *io_pos = next;
            if (sc != NULL) {
                ush_scroll_cancel(sc);
                sc->position = *io_pos;
            }
        }
        if (out_redraw != NULL) {
            *out_redraw = true;
        }
        return true;
    }

    const ush_overlay_scrollbar_metrics defaults = ush_overlay_scrollbar_metrics_default();
    bool in_zone =
        scrollbar_in_ghost_zone(sb->last_viewport, sb->last_max_scroll, mx, my, metrics != NULL ? metrics : &defaults);
    if (in_zone != sb->hovered) {
        sb->hovered = in_zone;
        if (out_redraw != NULL) {
            *out_redraw = true;
        }
    }
    return false;
}

bool ush_overlay_scrollbar_handle_rect_axis(ush_rect viewport, double position, double max_scroll, double page_extent,
                                            ush_scroll_axis axis, const ush_overlay_scrollbar_metrics *metrics,
                                            ush_rect *out_handle) {
    const ush_overlay_scrollbar_metrics defaults = ush_overlay_scrollbar_metrics_default();
    ush_rect handle;
    if (out_handle == NULL || !scrollbar_handle_rect(orient_rect(viewport, axis), position, max_scroll, page_extent,
                                                     metrics != NULL ? metrics : &defaults, &handle)) {
        return false;
    }
    *out_handle = orient_rect(handle, axis);
    return true;
}

bool ush_overlay_scrollbar_in_ghost_zone_axis(ush_rect viewport, double max_scroll, float mx, float my,
                                              ush_scroll_axis axis, const ush_overlay_scrollbar_metrics *metrics) {
    const ush_overlay_scrollbar_metrics defaults = ush_overlay_scrollbar_metrics_default();
    orient_point(axis, &mx, &my);
    return scrollbar_in_ghost_zone(orient_rect(viewport, axis), max_scroll, mx, my,
                                   metrics != NULL ? metrics : &defaults);
}

float ush_overlay_scrollbar_fade_alpha(bool hovered, bool dragging, double idle_sec,
                                       const ush_overlay_scrollbar_metrics *metrics) {
    const ush_overlay_scrollbar_metrics defaults = ush_overlay_scrollbar_metrics_default();
    metrics = metrics != NULL ? metrics : &defaults;
    if (hovered || dragging || !isfinite(idle_sec) || !isfinite(metrics->fade_delay_sec) ||
        idle_sec <= metrics->fade_delay_sec) {
        return 1.0f;
    }
    if (!isfinite(metrics->fade_duration_sec) || metrics->fade_duration_sec <= 0.0) {
        return 0.0f;
    }
    double elapsed = idle_sec - metrics->fade_delay_sec;
    return (float)clamp_d(1.0 - elapsed / metrics->fade_duration_sec, 0.0, 1.0);
}

void ush_overlay_scrollbar_set_layout(ush_overlay_scrollbar *sb, ush_rect viewport, double max_scroll, double page_h) {
    ush_overlay_scrollbar_set_layout_axis(sb, viewport, max_scroll, page_h, USH_SCROLL_AXIS_VERTICAL);
}

bool ush_overlay_scrollbar_handle_rect(ush_rect viewport, double scroll_y, double max_scroll, double page_h,
                                       ush_rect *out_handle) {
    return ush_overlay_scrollbar_handle_rect_axis(viewport, scroll_y, max_scroll, page_h, USH_SCROLL_AXIS_VERTICAL,
                                                  NULL, out_handle);
}

bool ush_overlay_scrollbar_in_ghost_zone(ush_rect viewport, double max_scroll, float mx, float my) {
    return ush_overlay_scrollbar_in_ghost_zone_axis(viewport, max_scroll, mx, my, USH_SCROLL_AXIS_VERTICAL, NULL);
}

bool ush_overlay_scrollbar_mouse_down(ush_overlay_scrollbar *sb, ush_scroll *sc, double *io_pos, float mx, float my) {
    return ush_overlay_scrollbar_mouse_down_axis(sb, sc, io_pos, mx, my, USH_SCROLL_AXIS_VERTICAL, NULL);
}

bool ush_overlay_scrollbar_mouse_move(ush_overlay_scrollbar *sb, ush_scroll *sc, double *io_pos, float mx, float my,
                                      bool left_held, bool *out_redraw) {
    return ush_overlay_scrollbar_mouse_move_axis(sb, sc, io_pos, mx, my, left_held, USH_SCROLL_AXIS_VERTICAL, NULL,
                                                 out_redraw);
}

bool ush_overlay_scrollbar_mouse_up(ush_overlay_scrollbar *sb) {
    if (sb == NULL || !sb->dragging) {
        return false;
    }
    sb->dragging = false;
    return true;
}
