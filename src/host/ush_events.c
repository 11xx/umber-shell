#include "ush_host_internal.h"

#include <limits.h>
#include <math.h>

static bool is_resize_event(Uint32 type) {
    return type == SDL_EVENT_WINDOW_RESIZED || type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED;
}

static bool wheel_axis_is_discrete(float v) {
    if (!isfinite(v)) {
        return false;
    }
    if (v == truncf(v)) {
        return true;
    }
    float av = fabsf(v);
    float ticks = v * 120.0f;
    return av >= 1.0f && av <= 10.0f && fabsf(ticks - roundf(ticks)) < 1e-3f;
}

ush_wheel_kind ush_event_classify_wheel(const SDL_MouseWheelEvent *wheel) {
    if (wheel == NULL) {
        return USH_WHEEL_DISCRETE;
    }
    bool has_x = wheel->x != 0.0f;
    bool has_y = wheel->y != 0.0f;
    if (!has_x && !has_y) {
        return USH_WHEEL_DISCRETE;
    }
    if (has_x && !wheel_axis_is_discrete(wheel->x)) {
        return USH_WHEEL_PRECISE;
    }
    if (has_y && !wheel_axis_is_discrete(wheel->y)) {
        return USH_WHEEL_PRECISE;
    }
    return USH_WHEEL_DISCRETE;
}

bool ush_event_cancels_interaction(const SDL_Event *ev, SDL_WindowID window_id) {
    if (ev == NULL) {
        return false;
    }
    switch (ev->type) {
    case SDL_EVENT_WINDOW_FOCUS_LOST:
    case SDL_EVENT_WINDOW_OCCLUDED:
    case SDL_EVENT_WINDOW_HIDDEN:
    case SDL_EVENT_WINDOW_MINIMIZED:
        return window_id == 0U || ev->window.windowID == window_id;
    default:
        return false;
    }
}

static bool peek_next_event(SDL_Event *next) {
    return SDL_PeepEvents(next, 1, SDL_PEEKEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST) == 1;
}

static bool consume_peeked_event(SDL_Event *out) {
    return SDL_PeepEvents(out, 1, SDL_GETEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST) == 1;
}

static void coalesce_mouse_motion(SDL_Event *out) {
    for (int count = 1; count < USH_EVENT_MAX_COALESCE; count++) {
        SDL_Event next = {0};
        if (!peek_next_event(&next)) {
            break;
        }
        if (next.type != SDL_EVENT_MOUSE_MOTION || next.motion.windowID != out->motion.windowID ||
            next.motion.which != out->motion.which || next.motion.state != out->motion.state) {
            break;
        }
        if (!consume_peeked_event(&next)) {
            break;
        }
        out->motion.x = next.motion.x;
        out->motion.y = next.motion.y;
        out->motion.xrel += next.motion.xrel;
        out->motion.yrel += next.motion.yrel;
        out->motion.timestamp = next.motion.timestamp;
    }
}

static int wheel_float_sign(float v) {
    if (!isfinite(v) || v == 0.0f) {
        return 0;
    }
    return v > 0.0f ? 1 : -1;
}

static bool wheel_s32_compatible_dir(Sint32 a, Sint32 b) {
    return !((a > 0 && b < 0) || (a < 0 && b > 0));
}

static bool wheel_add_s32_checked(Sint32 a, Sint32 b, Sint32 *out) {
    int64_t sum = (int64_t)a + (int64_t)b;
    if (sum < (int64_t)INT32_MIN || sum > (int64_t)INT32_MAX) {
        return false;
    }
    *out = (Sint32)sum;
    return true;
}

static bool wheel_can_merge(const SDL_MouseWheelEvent *acc, const SDL_MouseWheelEvent *next, ush_wheel_kind kind,
                            SDL_MouseWheelEvent *out_merged) {
    if (next->windowID != acc->windowID || next->which != acc->which || next->direction != acc->direction) {
        return false;
    }
    if (!isfinite(acc->x) || !isfinite(acc->y) || !isfinite(next->x) || !isfinite(next->y)) {
        return false;
    }
    if (ush_event_classify_wheel(next) != kind) {
        return false;
    }
    if (wheel_float_sign(acc->x) != wheel_float_sign(next->x) ||
        wheel_float_sign(acc->y) != wheel_float_sign(next->y)) {
        return false;
    }
    if (!wheel_s32_compatible_dir(acc->integer_x, next->integer_x) ||
        !wheel_s32_compatible_dir(acc->integer_y, next->integer_y)) {
        return false;
    }
    Sint32 sum_ix = 0;
    Sint32 sum_iy = 0;
    if (!wheel_add_s32_checked(acc->integer_x, next->integer_x, &sum_ix) ||
        !wheel_add_s32_checked(acc->integer_y, next->integer_y, &sum_iy)) {
        return false;
    }
    float sum_x = acc->x + next->x;
    float sum_y = acc->y + next->y;
    if (!isfinite(sum_x) || !isfinite(sum_y)) {
        return false;
    }
    SDL_MouseWheelEvent merged = *acc;
    merged.x = sum_x;
    merged.y = sum_y;
    merged.integer_x = sum_ix;
    merged.integer_y = sum_iy;
    merged.mouse_x = next->mouse_x;
    merged.mouse_y = next->mouse_y;
    merged.timestamp = next->timestamp;
    if (ush_event_classify_wheel(&merged) != kind) {
        return false;
    }
    *out_merged = merged;
    return true;
}

static void coalesce_mouse_wheel(SDL_Event *out) {
    ush_wheel_kind kind = ush_event_classify_wheel(&out->wheel);
    for (int count = 1; count < USH_EVENT_MAX_COALESCE; count++) {
        SDL_Event next = {0};
        if (!peek_next_event(&next) || next.type != SDL_EVENT_MOUSE_WHEEL) {
            break;
        }
        SDL_MouseWheelEvent merged = {0};
        if (!wheel_can_merge(&out->wheel, &next.wheel, kind, &merged)) {
            break;
        }
        if (!consume_peeked_event(&next)) {
            break;
        }
        out->wheel = merged;
    }
}

static void coalesce_window_resize(SDL_Event *out) {
    for (int count = 1; count < USH_EVENT_MAX_COALESCE; count++) {
        SDL_Event next = {0};
        if (!peek_next_event(&next)) {
            break;
        }
        if (next.type != out->type || next.window.windowID != out->window.windowID) {
            break;
        }
        if (!consume_peeked_event(&next)) {
            break;
        }
        *out = next;
    }
}

static void coalesce_event(SDL_Event *out) {
    if (out->type == SDL_EVENT_MOUSE_MOTION) {
        coalesce_mouse_motion(out);
    } else if (out->type == SDL_EVENT_MOUSE_WHEEL) {
        coalesce_mouse_wheel(out);
    } else if (is_resize_event(out->type)) {
        coalesce_window_resize(out);
    }
}

bool ush_event_poll_coalesced(ush_event_queue *q, SDL_Event *out) {
    ush_host_drain_pending_sdl_teardowns();
    if (q == NULL || out == NULL) {
        return false;
    }
    if (q->has_pending) {
        *out = q->pending;
        q->has_pending = false;
    } else if (!SDL_PollEvent(out)) {
        return false;
    }
    coalesce_event(out);
    return true;
}

bool ush_event_wait_coalesced(SDL_Event *out, int timeout_ms) {
    ush_host_drain_pending_sdl_teardowns();
    if (out == NULL) {
        return false;
    }
    bool got = false;
    if (timeout_ms < 0) {
        got = SDL_WaitEvent(out);
    } else if (timeout_ms == 0) {
        got = SDL_PollEvent(out);
    } else {
        got = SDL_WaitEventTimeout(out, timeout_ms);
    }
    ush_host_drain_pending_sdl_teardowns();
    if (!got) {
        return false;
    }
    coalesce_event(out);
    return true;
}
