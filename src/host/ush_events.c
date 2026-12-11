#include "ush_host_internal.h"

static bool is_resize_event(Uint32 type) {
    return type == SDL_EVENT_WINDOW_RESIZED || type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED;
}

static void coalesce_mouse_motion(ush_event_queue *q, SDL_Event *out) {
    SDL_Event next = {0};
    while (SDL_PollEvent(&next)) {
        if (next.type == SDL_EVENT_MOUSE_MOTION && next.motion.windowID == out->motion.windowID &&
            next.motion.which == out->motion.which && next.motion.state == out->motion.state) {
            out->motion.x = next.motion.x;
            out->motion.y = next.motion.y;
            out->motion.xrel += next.motion.xrel;
            out->motion.yrel += next.motion.yrel;
            out->motion.timestamp = next.motion.timestamp;
        } else {
            q->pending = next;
            q->has_pending = true;
            break;
        }
    }
}

static void coalesce_mouse_wheel(ush_event_queue *q, SDL_Event *out) {
    SDL_Event next = {0};
    while (SDL_PollEvent(&next)) {
        if (next.type == SDL_EVENT_MOUSE_WHEEL && next.wheel.windowID == out->wheel.windowID &&
            next.wheel.which == out->wheel.which && next.wheel.direction == out->wheel.direction) {
            out->wheel.x += next.wheel.x;
            out->wheel.y += next.wheel.y;
            out->wheel.integer_x += next.wheel.integer_x;
            out->wheel.integer_y += next.wheel.integer_y;
            out->wheel.mouse_x = next.wheel.mouse_x;
            out->wheel.mouse_y = next.wheel.mouse_y;
            out->wheel.timestamp = next.wheel.timestamp;
        } else {
            q->pending = next;
            q->has_pending = true;
            break;
        }
    }
}

static void coalesce_window_resize(ush_event_queue *q, SDL_Event *out) {
    SDL_Event next = {0};
    while (SDL_PollEvent(&next)) {
        if (is_resize_event(next.type) && next.window.windowID == out->window.windowID) {
            *out = next;
        } else {
            q->pending = next;
            q->has_pending = true;
            break;
        }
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

    if (out->type == SDL_EVENT_MOUSE_MOTION) {
        coalesce_mouse_motion(q, out);
    } else if (out->type == SDL_EVENT_MOUSE_WHEEL) {
        coalesce_mouse_wheel(q, out);
    } else if (is_resize_event(out->type)) {
        coalesce_window_resize(q, out);
    }
    return true;
}
