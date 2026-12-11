#include <umber-shell/controls.h>

#include <float.h>
#include <math.h>

ush_marquee_config ush_marquee_config_default(void) {
    return (ush_marquee_config){
        .start_dwell_sec = 3.0,
        .end_dwell_sec = 0.35,
        .velocity_px_per_sec = 42.0f,
        .min_velocity_px_per_sec = 24.0f,
        .gap_px = 24.0f,
        .max_laps = 2U,
    };
}

ush_status ush_marquee_init(ush_marquee *m, const ush_marquee_config *config) {
    const ush_marquee_config defaults = ush_marquee_config_default();
    config = config != NULL ? config : &defaults;
    if (m == NULL || !isfinite(config->start_dwell_sec) || config->start_dwell_sec < 0.0 ||
        !isfinite(config->end_dwell_sec) || config->end_dwell_sec < 0.0 || !isfinite(config->velocity_px_per_sec) ||
        config->velocity_px_per_sec < 0.0f || !isfinite(config->min_velocity_px_per_sec) ||
        config->min_velocity_px_per_sec < 0.0f ||
        fmaxf(config->velocity_px_per_sec, config->min_velocity_px_per_sec) <= 0.0f || !isfinite(config->gap_px) ||
        config->gap_px < 0.0f) {
        return USH_ERR_INVALID_ARG;
    }
    *m = (ush_marquee){.config = *config};
    return USH_OK;
}

void ush_marquee_reset(ush_marquee *m) {
    if (m == NULL) {
        return;
    }
    m->elapsed_sec = 0.0;
    m->laps = 0U;
    m->tap_active = false;
}

void ush_marquee_set_engagement(ush_marquee *m, bool hovered, bool focused, bool tapped) {
    if (m == NULL) {
        return;
    }
    if (tapped || ((hovered || focused) && !m->hovered && !m->focused && !m->tap_active)) {
        ush_marquee_reset(m);
    }
    m->hovered = hovered;
    m->focused = focused;
    m->tap_active = (tapped || m->tap_active) && !m->reduced_motion;
}

void ush_marquee_set_reduced_motion(ush_marquee *m, bool reduced_motion) {
    if (m == NULL) {
        return;
    }
    m->reduced_motion = reduced_motion;
    if (reduced_motion) {
        ush_marquee_reset(m);
    }
}

static bool advance_marquee(ush_marquee *m, double dt, double period, uint32_t max_laps) {
    if (max_laps != 0U && m->laps >= max_laps) {
        return false;
    }
    double to_wrap = period - m->elapsed_sec;
    if (dt < to_wrap) {
        m->elapsed_sec += dt;
        return true;
    }
    double after_wrap = dt - to_wrap;
    if (max_laps != 0U) {
        double laps = 1.0 + floor(after_wrap / period);
        if (laps >= (double)(max_laps - m->laps)) {
            m->laps = max_laps;
            m->tap_active = false;
            return false;
        }
        m->laps += (uint32_t)laps;
    }
    m->elapsed_sec = fmod(after_wrap, period);
    return true;
}

static ush_marquee_frame tick(ush_marquee *m, double dt_sec, float content_w, float viewport_w, bool automatic,
                              uint32_t max_laps, double *rest_sec) {
    if (m == NULL) {
        return (ush_marquee_frame){0};
    }
    bool active = false;
    float offset = 0.0f;
    if (m->content_w != content_w || m->viewport_w != viewport_w) {
        m->elapsed_sec = 0.0;
        m->laps = 0U;
        m->content_w = content_w;
        m->viewport_w = viewport_w;
    }
    if (m->reduced_motion || !isfinite(content_w) || !isfinite(viewport_w) || viewport_w <= 0.0f ||
        content_w <= viewport_w || (double)content_w + (double)m->config.gap_px > (double)FLT_MAX ||
        (!automatic && !m->hovered && !m->focused && !m->tap_active)) {
        ush_marquee_reset(m);
    } else {
        double velocity = (double)fmaxf(m->config.velocity_px_per_sec, m->config.min_velocity_px_per_sec);
        double overflow = (double)content_w - (double)viewport_w;
        double end_start = m->config.start_dwell_sec + overflow / velocity;
        double end_finish = end_start + m->config.end_dwell_sec;
        double period = end_finish + ((double)viewport_w + (double)m->config.gap_px) / velocity;
        double dt = isfinite(dt_sec) ? fmax(0.0, dt_sec) : 0.0;
        if (isfinite(period) && period > 0.0 && advance_marquee(m, dt, period, max_laps)) {
            active = true;
            if (m->elapsed_sec < m->config.start_dwell_sec) {
                *rest_sec = m->config.start_dwell_sec - m->elapsed_sec;
            } else if (m->elapsed_sec >= end_start && m->elapsed_sec < end_finish) {
                *rest_sec = end_finish - m->elapsed_sec;
            }
            double first_leg = fmin(overflow, fmax(0.0, m->elapsed_sec - m->config.start_dwell_sec) * velocity);
            double last_leg = fmax(0.0, m->elapsed_sec - end_finish) * velocity;
            offset = (float)(-first_leg - last_leg);
        }
    }
    bool changed = m->active != active || m->offset_x != offset;
    m->active = active;
    m->offset_x = offset;
    return (ush_marquee_frame){.offset_x = offset, .active = active, .needs_redraw = changed};
}

ush_marquee_frame ush_marquee_tick(ush_marquee *m, double dt_sec, float content_w, float viewport_w) {
    double rest_sec = 0.0;
    return tick(m, dt_sec, content_w, viewport_w, false, m != NULL ? m->config.max_laps : 0U, &rest_sec);
}

static bool same_config(ush_marquee_config a, ush_marquee_config b) {
    return a.start_dwell_sec == b.start_dwell_sec && a.end_dwell_sec == b.end_dwell_sec &&
           a.velocity_px_per_sec == b.velocity_px_per_sec && a.min_velocity_px_per_sec == b.min_velocity_px_per_sec &&
           a.gap_px == b.gap_px && a.max_laps == b.max_laps;
}

static uint64_t dwell_ns(double seconds) {
    double ns = ceil(seconds * 1e9);
    return ns >= (double)UINT64_MAX ? UINT64_MAX : (uint64_t)ns;
}

ush_marquee_sample ush_marquee_update(ush_marquee_run *run, const ush_marquee_input *input) {
    if (run == NULL || input == NULL) {
        return (ush_marquee_sample){0};
    }
    ush_marquee *m = &run->motion;
    bool was_active = m->active;
    float prior_offset = m->offset_x;
    bool held = input->hovered || input->focused;
    bool entered = (input->hovered && !m->hovered) || (input->focused && !m->focused);
    bool restart = !run->initialized || input->content_id != run->content_id || input->automatic != run->automatic ||
                   input->visible_ns < run->visible_ns || !same_config(input->config, m->config);
    if (restart && ush_marquee_init(m, &input->config) != USH_OK) {
        *run = (ush_marquee_run){0};
        return (ush_marquee_sample){.needs_redraw = was_active};
    }
    bool tapped = input->tapped && !held;
    bool resized = input->content_w != m->content_w || input->viewport_w != m->viewport_w;
    bool promoting = held && m->tap_active;
    if (tapped || (entered && !was_active)) {
        ush_marquee_reset(m);
    }
    m->hovered = input->hovered;
    m->focused = input->focused;
    m->reduced_motion = input->reduced_motion;
    m->tap_active = !input->automatic && !held && (tapped || m->tap_active);
    double dt = 0.0;
    if (was_active && !restart && !resized && !tapped) {
        dt = (double)(input->visible_ns - run->visible_ns) / 1e9;
    }
    run->initialized = true;
    run->content_id = input->content_id;
    run->visible_ns = input->visible_ns;
    run->automatic = input->automatic;

    double rest_sec = 0.0;
    /* The interval before a hold still belongs to the tap. Only an unexpired run can be promoted. */
    uint32_t max_laps = held && !input->automatic && !promoting ? 0U : m->config.max_laps;
    ush_marquee_frame frame = tick(m, dt, input->content_w, input->viewport_w, input->automatic, max_laps, &rest_sec);
    if (!frame.active && entered && max_laps != 0U && m->laps == max_laps) {
        ush_marquee_reset(m);
        frame = tick(m, 0.0, input->content_w, input->viewport_w, input->automatic, max_laps, &rest_sec);
    }
    ush_marquee_sample sample = {
        .offset_x = frame.offset_x,
        .active = frame.active,
        .needs_redraw = was_active != frame.active || prior_offset != frame.offset_x,
    };
    if (frame.active) {
        sample.wrap_x = (float)((double)frame.offset_x + (double)m->content_w + (double)m->config.gap_px);
        sample.wake = rest_sec > 0.0 ? USH_MARQUEE_REST : USH_MARQUEE_FRAME;
        sample.wait_ns = dwell_ns(rest_sec);
    }
    return sample;
}
