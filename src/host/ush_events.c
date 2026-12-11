#include "ush_host_internal.h"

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
    SDL_FlushEvent(SDL_EVENT_POLL_SENTINEL);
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

static void coalesce_mouse_wheel(SDL_Event *out) {
    ush_wheel_kind kind = ush_event_classify_wheel(&out->wheel);
    for (int count = 1; count < USH_EVENT_MAX_COALESCE; count++) {
        SDL_Event next = {0};
        if (!peek_next_event(&next)) {
            break;
        }
        if (next.type != SDL_EVENT_MOUSE_WHEEL || next.wheel.windowID != out->wheel.windowID ||
            next.wheel.which != out->wheel.which || next.wheel.direction != out->wheel.direction ||
            ush_event_classify_wheel(&next.wheel) != kind) {
            break;
        }
        if (!consume_peeked_event(&next)) {
            break;
        }
        out->wheel.x += next.wheel.x;
        out->wheel.y += next.wheel.y;
        out->wheel.integer_x += next.wheel.integer_x;
        out->wheel.integer_y += next.wheel.integer_y;
        out->wheel.mouse_x = next.wheel.mouse_x;
        out->wheel.mouse_y = next.wheel.mouse_y;
        out->wheel.timestamp = next.wheel.timestamp;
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
