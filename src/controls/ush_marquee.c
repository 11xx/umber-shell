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

static bool advance_marquee(ush_marquee *m, double dt, double period) {
    if (m->config.max_laps != 0U && m->laps >= m->config.max_laps) {
        return false;
    }
    double to_wrap = period - m->elapsed_sec;
    if (dt < to_wrap) {
        m->elapsed_sec += dt;
        return true;
    }
    double after_wrap = dt - to_wrap;
    if (m->config.max_laps != 0U) {
        double laps = 1.0 + floor(after_wrap / period);
        if (laps >= (double)(m->config.max_laps - m->laps)) {
            m->laps = m->config.max_laps;
            m->tap_active = false;
            return false;
        }
        m->laps += (uint32_t)laps;
    }
    m->elapsed_sec = fmod(after_wrap, period);
    return true;
}

ush_marquee_frame ush_marquee_tick(ush_marquee *m, double dt_sec, float content_w, float viewport_w) {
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
        (!m->hovered && !m->focused && !m->tap_active)) {
        ush_marquee_reset(m);
    } else {
        double velocity = (double)fmaxf(m->config.velocity_px_per_sec, m->config.min_velocity_px_per_sec);
        double overflow = (double)content_w - (double)viewport_w;
        double end_start = m->config.start_dwell_sec + overflow / velocity;
        double end_finish = end_start + m->config.end_dwell_sec;
        double period = end_finish + ((double)viewport_w + (double)m->config.gap_px) / velocity;
        double dt = isfinite(dt_sec) ? fmax(0.0, dt_sec) : 0.0;
        if (isfinite(period) && period > 0.0 && advance_marquee(m, dt, period)) {
            active = true;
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
