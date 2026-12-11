#define _GNU_SOURCE

#include "../src/host/ush_host_internal.h"

#include <umber-shell/host.h>
#include <umber-shell/plat.h>

#include <assert.h>
#include <dlfcn.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <umber_vulkan.h>

/* SDL interposition state for display refresh rates, visibility, and transactional metrics. */
static _Atomic bool g_override_flags = false;
static _Atomic uint64_t g_fake_flags = 0U;
static _Atomic bool g_override_metrics = false;
static _Atomic bool g_fake_size_ok = true;
static _Atomic int g_fake_lw = 0;
static _Atomic int g_fake_lh = 0;
static _Atomic bool g_fake_px_ok = true;
static _Atomic int g_fake_pw = 0;
static _Atomic int g_fake_ph = 0;
static _Atomic int g_fake_density_milli = 1000;
static _Atomic bool g_override_display = false;
static _Atomic SDL_DisplayID g_fake_display_id = 0U;
static SDL_DisplayMode g_fake_display_mode = {0};

/* Umber linker-wrap state for image upload/drop order, errors, resize, and busy acquire. */
static _Atomic bool g_fail_cpu_set_image = false;
static _Atomic bool g_fail_vk_set_image = false;
static _Atomic bool g_force_backend_lost = false;
static _Atomic bool g_fail_target_resize = false;
static _Atomic bool g_inject_draw_flags = false;
static _Atomic uint32_t g_injected_flags = 0U;
static _Atomic bool g_override_wsi_busy = false;
static _Atomic int g_fake_wsi_presented = 0;
static _Atomic int g_fake_wsi_busy = 0;

enum {
    P1_TRACE_CAP = 128,
};

typedef struct p1_trace_log {
    pthread_mutex_t mu;
    int ops[P1_TRACE_CAP];
    uint32_t args[P1_TRACE_CAP];
    size_t count;
} p1_trace_log;

enum {
    P1_OP_SET_IMG = 1,
    P1_OP_DROP_IMG = 2,
    P1_OP_DRAW = 3,
};

static p1_trace_log *g_trace_log = NULL;

typedef struct p1_draw_gate {
    pthread_mutex_t mu;
    pthread_cond_t cv;
    bool active;
    bool entered;
    bool release;
} p1_draw_gate;

static p1_draw_gate *g_draw_gate = NULL;

#ifdef USH_TEST_WRAP_ALLOC
static _Thread_local bool tls_fail_alloc = false;
static _Thread_local uint64_t tls_alloc_calls = 0U;

void *__real_malloc(size_t size);
void *__wrap_malloc(size_t size);
void *__real_calloc(size_t nmemb, size_t size);
void *__wrap_calloc(size_t nmemb, size_t size);
void *__real_realloc(void *ptr, size_t size);
void *__wrap_realloc(void *ptr, size_t size);

void *__wrap_malloc(size_t size) {
    if (tls_fail_alloc) {
        tls_alloc_calls++;
        return NULL;
    }
    return __real_malloc(size);
}

void *__wrap_calloc(size_t nmemb, size_t size) {
    if (tls_fail_alloc) {
        tls_alloc_calls++;
        return NULL;
    }
    return __real_calloc(nmemb, size);
}

void *__wrap_realloc(void *ptr, size_t size) {
    if (tls_fail_alloc) {
        tls_alloc_calls++;
        return NULL;
    }
    return __real_realloc(ptr, size);
}
#endif

static void record_trace(int op, uint32_t arg) {
    p1_trace_log *log = g_trace_log;
    if (log == NULL) {
        return;
    }
    pthread_mutex_lock(&log->mu);
    if (log->count < (size_t)P1_TRACE_CAP) {
        log->ops[log->count] = op;
        log->args[log->count] = arg;
        log->count++;
    }
    pthread_mutex_unlock(&log->mu);
}

static _Atomic bool g_fail_run_on_main = false;
static _Atomic bool g_fail_sdl_teardown_publish = false;
static _Atomic uint32_t g_sdl_teardown_fail_hits = 0U;

bool __real_SDL_RunOnMainThread(SDL_MainThreadCallback callback, void *userdata, bool wait_complete);
bool __wrap_SDL_RunOnMainThread(SDL_MainThreadCallback callback, void *userdata, bool wait_complete);
bool __real_ush_host_schedule_sdl_teardown(ush_sdl_teardown *td);
bool __wrap_ush_host_schedule_sdl_teardown(ush_sdl_teardown *td);

bool __wrap_SDL_RunOnMainThread(SDL_MainThreadCallback callback, void *userdata, bool wait_complete) {
    if (atomic_load_explicit(&g_fail_run_on_main, memory_order_acquire)) {
        return false;
    }
    return __real_SDL_RunOnMainThread(callback, userdata, wait_complete);
}

bool __wrap_ush_host_schedule_sdl_teardown(ush_sdl_teardown *td) {
    if (atomic_load_explicit(&g_fail_sdl_teardown_publish, memory_order_acquire)) {
        atomic_fetch_add_explicit(&g_sdl_teardown_fail_hits, 1U, memory_order_acq_rel);
#ifdef USH_TEST_WRAP_ALLOC
        bool prev = tls_fail_alloc;
        tls_fail_alloc = true;
        bool ok = __real_ush_host_schedule_sdl_teardown(td);
        tls_fail_alloc = prev;
        return ok;
#else
        (void)td;
        return false;
#endif
    }
    return __real_ush_host_schedule_sdl_teardown(td);
}

int __real_umber_draw(umber *g, umber_target *target, const umber_frame *frame, umber_record *record);
int __wrap_umber_draw(umber *g, umber_target *target, const umber_frame *frame, umber_record *record);
int __real_umber_target_resize(umber_target *target, int width, int height);
int __wrap_umber_target_resize(umber_target *target, int width, int height);
int __real_umber_query_backend_info(const umber *g, umber_backend_info *out);
int __wrap_umber_query_backend_info(const umber *g, umber_backend_info *out);
int __real_umber_vulkan_window_presented(const umber_target *target);
int __wrap_umber_vulkan_window_presented(const umber_target *target);
int __real_umber_vulkan_window_busy(const umber_target *target);
int __wrap_umber_vulkan_window_busy(const umber_target *target);
bool __real_umber_cpu_draw(umber_cpu *cpu, const umber_frame *frame, uint8_t *rgba, int width, int height);
bool __wrap_umber_cpu_draw(umber_cpu *cpu, const umber_frame *frame, uint8_t *rgba, int width, int height);
bool __real_umber_cpu_set_image(umber_cpu *c, uint32_t slot, int w, int h, const uint8_t *rgba);
bool __wrap_umber_cpu_set_image(umber_cpu *c, uint32_t slot, int w, int h, const uint8_t *rgba);
void __real_umber_cpu_drop_image(umber_cpu *c, uint32_t slot);
void __wrap_umber_cpu_drop_image(umber_cpu *c, uint32_t slot);
int __real_umber_image(umber *g, uint32_t ref, int w, int h, const uint8_t *rgba);
int __wrap_umber_image(umber *g, uint32_t ref, int w, int h, const uint8_t *rgba);
void __real_umber_image_drop(umber *g, uint32_t ref);
void __wrap_umber_image_drop(umber *g, uint32_t ref);

int __wrap_umber_draw(umber *g, umber_target *target, const umber_frame *frame, umber_record *record) {
    if (atomic_load_explicit(&g_inject_draw_flags, memory_order_acquire)) {
        if (record != NULL) {
            record->flags = atomic_load_explicit(&g_injected_flags, memory_order_acquire);
        }
        return 1;
    }
    return __real_umber_draw(g, target, frame, record);
}

int __wrap_umber_target_resize(umber_target *target, int width, int height) {
    if (atomic_load_explicit(&g_fail_target_resize, memory_order_acquire)) {
        return 0;
    }
    return __real_umber_target_resize(target, width, height);
}

int __wrap_umber_query_backend_info(const umber *g, umber_backend_info *out) {
    int ok = __real_umber_query_backend_info(g, out);
    if (ok && out != NULL && atomic_load_explicit(&g_force_backend_lost, memory_order_acquire)) {
        out->lost = true;
    }
    return ok;
}

int __wrap_umber_vulkan_window_presented(const umber_target *target) {
    if (atomic_load_explicit(&g_override_wsi_busy, memory_order_acquire)) {
        return atomic_load_explicit(&g_fake_wsi_presented, memory_order_acquire);
    }
    return __real_umber_vulkan_window_presented(target);
}

int __wrap_umber_vulkan_window_busy(const umber_target *target) {
    if (atomic_load_explicit(&g_override_wsi_busy, memory_order_acquire)) {
        return atomic_load_explicit(&g_fake_wsi_busy, memory_order_acquire);
    }
    return __real_umber_vulkan_window_busy(target);
}

bool __wrap_umber_cpu_draw(umber_cpu *cpu, const umber_frame *frame, uint8_t *rgba, int width, int height) {
    record_trace(P1_OP_DRAW, frame != NULL ? frame->clear : 0U);
    p1_draw_gate *gate = g_draw_gate;
    if (gate != NULL) {
        pthread_mutex_lock(&gate->mu);
        if (gate->active) {
            gate->entered = true;
            pthread_cond_broadcast(&gate->cv);
            struct timespec dl = {0};
            clock_gettime(CLOCK_MONOTONIC, &dl);
            ush_host_add_ns_to_timespec(&dl, UINT64_C(5000000000));
            while (!gate->release) {
                if (pthread_cond_timedwait(&gate->cv, &gate->mu, &dl) != 0) {
                    break;
                }
            }
        }
        pthread_mutex_unlock(&gate->mu);
    }
    return __real_umber_cpu_draw(cpu, frame, rgba, width, height);
}

bool __wrap_umber_cpu_set_image(umber_cpu *c, uint32_t slot, int w, int h, const uint8_t *rgba) {
    record_trace(P1_OP_SET_IMG, slot);
    if (atomic_load_explicit(&g_fail_cpu_set_image, memory_order_acquire)) {
        return false;
    }
    return __real_umber_cpu_set_image(c, slot, w, h, rgba);
}

void __wrap_umber_cpu_drop_image(umber_cpu *c, uint32_t slot) {
    record_trace(P1_OP_DROP_IMG, slot);
    __real_umber_cpu_drop_image(c, slot);
}

int __wrap_umber_image(umber *g, uint32_t ref, int w, int h, const uint8_t *rgba) {
    if (atomic_load_explicit(&g_fail_vk_set_image, memory_order_acquire)) {
        return 0;
    }
    return __real_umber_image(g, ref, w, h, rgba);
}

void __wrap_umber_image_drop(umber *g, uint32_t ref) {
    __real_umber_image_drop(g, ref);
}

SDL_WindowFlags SDL_GetWindowFlags(SDL_Window *window) {
    typedef SDL_WindowFlags (*real_fn)(SDL_Window *);
    real_fn real_get = NULL;
    void *sym = dlsym(RTLD_NEXT, "SDL_GetWindowFlags");
    memcpy(&real_get, &sym, sizeof real_get);
    if (atomic_load_explicit(&g_override_flags, memory_order_acquire)) {
        return (SDL_WindowFlags)atomic_load_explicit(&g_fake_flags, memory_order_acquire);
    }
    return real_get != NULL ? real_get(window) : 0U;
}

bool SDL_GetWindowSize(SDL_Window *window, int *w, int *h) {
    typedef bool (*real_fn)(SDL_Window *, int *, int *);
    real_fn real_get = NULL;
    void *sym = dlsym(RTLD_NEXT, "SDL_GetWindowSize");
    memcpy(&real_get, &sym, sizeof real_get);
    if (atomic_load_explicit(&g_override_metrics, memory_order_acquire)) {
        if (!atomic_load_explicit(&g_fake_size_ok, memory_order_acquire)) {
            return false;
        }
        if (w != NULL) {
            *w = atomic_load_explicit(&g_fake_lw, memory_order_acquire);
        }
        if (h != NULL) {
            *h = atomic_load_explicit(&g_fake_lh, memory_order_acquire);
        }
        return true;
    }
    return real_get != NULL && real_get(window, w, h);
}

bool SDL_GetWindowSizeInPixels(SDL_Window *window, int *w, int *h) {
    typedef bool (*real_fn)(SDL_Window *, int *, int *);
    real_fn real_get = NULL;
    void *sym = dlsym(RTLD_NEXT, "SDL_GetWindowSizeInPixels");
    memcpy(&real_get, &sym, sizeof real_get);
    if (atomic_load_explicit(&g_override_metrics, memory_order_acquire)) {
        if (!atomic_load_explicit(&g_fake_px_ok, memory_order_acquire)) {
            return false;
        }
        if (w != NULL) {
            *w = atomic_load_explicit(&g_fake_pw, memory_order_acquire);
        }
        if (h != NULL) {
            *h = atomic_load_explicit(&g_fake_ph, memory_order_acquire);
        }
        return true;
    }
    return real_get != NULL && real_get(window, w, h);
}

float SDL_GetWindowPixelDensity(SDL_Window *window) {
    typedef float (*real_fn)(SDL_Window *);
    real_fn real_get = NULL;
    void *sym = dlsym(RTLD_NEXT, "SDL_GetWindowPixelDensity");
    memcpy(&real_get, &sym, sizeof real_get);
    if (atomic_load_explicit(&g_override_metrics, memory_order_acquire)) {
        return (float)atomic_load_explicit(&g_fake_density_milli, memory_order_acquire) / 1000.0f;
    }
    return real_get != NULL ? real_get(window) : 1.0f;
}

SDL_DisplayID SDL_GetDisplayForWindow(SDL_Window *window) {
    typedef SDL_DisplayID (*real_fn)(SDL_Window *);
    real_fn real_get = NULL;
    void *sym = dlsym(RTLD_NEXT, "SDL_GetDisplayForWindow");
    memcpy(&real_get, &sym, sizeof real_get);
    if (atomic_load_explicit(&g_override_display, memory_order_acquire)) {
        return atomic_load_explicit(&g_fake_display_id, memory_order_acquire);
    }
    return real_get != NULL ? real_get(window) : 0U;
}

const SDL_DisplayMode *SDL_GetCurrentDisplayMode(SDL_DisplayID displayID) {
    typedef const SDL_DisplayMode *(*real_fn)(SDL_DisplayID);
    real_fn real_get = NULL;
    void *sym = dlsym(RTLD_NEXT, "SDL_GetCurrentDisplayMode");
    memcpy(&real_get, &sym, sizeof real_get);
    if (atomic_load_explicit(&g_override_display, memory_order_acquire)) {
        return &g_fake_display_mode;
    }
    return real_get != NULL ? real_get(displayID) : NULL;
}

typedef struct delayed_push_args {
    int delay_ms;
    int count;
    SDL_Event events[4];
} delayed_push_args;

static void *delayed_push_thread(void *arg) {
    const delayed_push_args *a = arg;
    struct timespec ts = {
        .tv_sec = a->delay_ms / 1000,
        .tv_nsec = (long)(a->delay_ms % 1000) * 1000000L,
    };
    nanosleep(&ts, NULL);
    for (int i = 0; i < a->count; i++) {
        SDL_Event ev = a->events[i];
        (void)SDL_PushEvent(&ev);
    }
    return NULL;
}

static void drain_sdl_events(void) {
    SDL_Event ev = {0};
    while (SDL_PollEvent(&ev)) {
    }
}

static void test_p1_events_wait_and_coalescing(void) {
    assert(setenv("SDL_VIDEODRIVER", "dummy", 1) == 0);
    assert(SDL_InitSubSystem(SDL_INIT_EVENTS));
    drain_sdl_events();

    SDL_Event ev = {0};
    assert(!ush_event_wait_coalesced(NULL, 0));
    assert(!ush_event_wait_coalesced(&ev, 0));

    /* Timeout expires cleanly without spurious event. */
    uint64_t t0 = ush_host_now_ns();
    assert(!ush_event_wait_coalesced(&ev, 15));
    uint64_t elapsed_ms = (ush_host_now_ns() - t0) / UINT64_C(1000000);
    assert(elapsed_ms >= 8U);

    /* Timed wait wakes promptly when another thread pushes an event. */
    delayed_push_args timed_args = {.delay_ms = 15, .count = 1};
    timed_args.events[0].type = SDL_EVENT_KEY_DOWN;
    timed_args.events[0].key.key = SDLK_K;
    pthread_t th;
    assert(pthread_create(&th, NULL, delayed_push_thread, &timed_args) == 0);
    t0 = ush_host_now_ns();
    assert(ush_event_wait_coalesced(&ev, 500));
    elapsed_ms = (ush_host_now_ns() - t0) / UINT64_C(1000000);
    assert(ev.type == SDL_EVENT_KEY_DOWN && ev.key.key == SDLK_K);
    assert(elapsed_ms < 400U);
    assert(pthread_join(th, NULL) == 0);

    /* Indefinite wait (<0) wakes on pushed burst and coalesces immediately. */
    delayed_push_args inf_args = {.delay_ms = 15, .count = 2};
    inf_args.events[0] = (SDL_Event){.motion = {.type = SDL_EVENT_MOUSE_MOTION,
                                                .windowID = 1U,
                                                .which = 1U,
                                                .state = 1U,
                                                .x = 10.0f,
                                                .y = 20.0f,
                                                .xrel = 2.0f,
                                                .yrel = 3.0f}};
    inf_args.events[1] = (SDL_Event){.motion = {.type = SDL_EVENT_MOUSE_MOTION,
                                                .windowID = 1U,
                                                .which = 1U,
                                                .state = 1U,
                                                .x = 15.0f,
                                                .y = 25.0f,
                                                .xrel = 5.0f,
                                                .yrel = 5.0f}};
    assert(pthread_create(&th, NULL, delayed_push_thread, &inf_args) == 0);
    assert(ush_event_wait_coalesced(&ev, -1));
    assert(ev.type == SDL_EVENT_MOUSE_MOTION);
    assert(pthread_join(th, NULL) == 0);
    drain_sdl_events();

    /* Bounded motion coalescing caps at USH_EVENT_MAX_COALESCE and stops before BUTTON_UP. */
    for (int i = 0; i < 100; i++) {
        SDL_Event m = {0};
        m.type = SDL_EVENT_MOUSE_MOTION;
        m.motion.windowID = 2U;
        m.motion.which = 1U;
        m.motion.state = SDL_BUTTON_LMASK;
        m.motion.x = (float)(i + 1);
        m.motion.y = (float)(i + 101);
        m.motion.xrel = 1.0f;
        m.motion.yrel = 2.0f;
        m.motion.timestamp = (Uint64)(1000 + i);
        assert(SDL_PushEvent(&m));
    }
    SDL_Event up = {.button = {.type = SDL_EVENT_MOUSE_BUTTON_UP,
                               .windowID = 2U,
                               .which = 1U,
                               .button = SDL_BUTTON_LEFT,
                               .x = 100.0f,
                               .y = 200.0f}};
    assert(SDL_PushEvent(&up));

    assert(ush_event_wait_coalesced(&ev, 0));
    assert(ev.type == SDL_EVENT_MOUSE_MOTION);
    assert(fabsf(ev.motion.x - (float)USH_EVENT_MAX_COALESCE) < 1e-4f);
    assert(fabsf(ev.motion.xrel - (float)USH_EVENT_MAX_COALESCE) < 1e-4f);

    assert(ush_event_wait_coalesced(&ev, 0));
    assert(ev.type == SDL_EVENT_MOUSE_MOTION);
    assert(fabsf(ev.motion.x - 100.0f) < 1e-4f);
    assert(fabsf(ev.motion.xrel - (float)(100 - USH_EVENT_MAX_COALESCE)) < 1e-4f);

    assert(ush_event_wait_coalesced(&ev, 0));
    assert(ev.type == SDL_EVENT_MOUSE_BUTTON_UP && ev.button.button == SDL_BUTTON_LEFT);
    assert(!ush_event_wait_coalesced(&ev, 0));

    /* Wheel classification: integral + value120 scaled discrete vs fractional precise trackpad. */
    SDL_MouseWheelEvent w_int = {.y = 1.0f, .integer_y = 1};
    SDL_MouseWheelEvent w_v120 = {.y = 1.5f, .integer_y = 1};
    SDL_MouseWheelEvent w_v120_neg = {.y = -1.25f, .integer_y = -1};
    SDL_MouseWheelEvent w_tp_small = {.y = 0.25f, .integer_y = 0};
    SDL_MouseWheelEvent w_tp_offgrid = {.y = 1.13f, .integer_y = 1};
    SDL_MouseWheelEvent w_tp_large = {.y = 12.5f, .integer_y = 12};
    assert(ush_event_classify_wheel(&w_int) == USH_WHEEL_DISCRETE);
    assert(ush_event_classify_wheel(&w_v120) == USH_WHEEL_DISCRETE);
    assert(ush_event_classify_wheel(&w_v120_neg) == USH_WHEEL_DISCRETE);
    assert(ush_event_classify_wheel(&w_tp_small) == USH_WHEEL_PRECISE);
    assert(ush_event_classify_wheel(&w_tp_offgrid) == USH_WHEEL_PRECISE);
    assert(ush_event_classify_wheel(&w_tp_large) == USH_WHEEL_PRECISE);

    SDL_Event wseq[5] = {
        {.wheel = {.type = SDL_EVENT_MOUSE_WHEEL,
                   .windowID = 3U,
                   .which = 1U,
                   .direction = SDL_MOUSEWHEEL_NORMAL,
                   .y = 1.0f,
                   .integer_y = 1}},
        {.wheel = {.type = SDL_EVENT_MOUSE_WHEEL,
                   .windowID = 3U,
                   .which = 1U,
                   .direction = SDL_MOUSEWHEEL_NORMAL,
                   .y = 1.5f,
                   .integer_y = 1}},
        {.wheel = {.type = SDL_EVENT_MOUSE_WHEEL,
                   .windowID = 3U,
                   .which = 1U,
                   .direction = SDL_MOUSEWHEEL_NORMAL,
                   .y = 0.25f,
                   .integer_y = 0}},
        {.wheel = {.type = SDL_EVENT_MOUSE_WHEEL,
                   .windowID = 3U,
                   .which = 1U,
                   .direction = SDL_MOUSEWHEEL_NORMAL,
                   .y = 0.35f,
                   .integer_y = 0}},
        {.wheel = {.type = SDL_EVENT_MOUSE_WHEEL,
                   .windowID = 3U,
                   .which = 1U,
                   .direction = SDL_MOUSEWHEEL_NORMAL,
                   .y = -1.0f,
                   .integer_y = -1}},
    };
    for (int i = 0; i < 5; i++) {
        assert(SDL_PushEvent(&wseq[i]));
    }
    assert(ush_event_wait_coalesced(&ev, 0));
    assert(ev.type == SDL_EVENT_MOUSE_WHEEL && fabsf(ev.wheel.y - 2.5f) < 1e-4f && ev.wheel.integer_y == 2);
    assert(ush_event_wait_coalesced(&ev, 0));
    assert(ev.type == SDL_EVENT_MOUSE_WHEEL && fabsf(ev.wheel.y - 0.6f) < 1e-4f && ev.wheel.integer_y == 0);
    assert(ush_event_wait_coalesced(&ev, 0));
    assert(ev.type == SDL_EVENT_MOUSE_WHEEL && fabsf(ev.wheel.y + 1.0f) < 1e-4f && ev.wheel.integer_y == -1);
    assert(!ush_event_wait_coalesced(&ev, 0));

    /* Separate logical WINDOW_RESIZED vs WINDOW_PIXEL_SIZE_CHANGED coalescing. */
    SDL_Event rseq[5] = {
        {.window = {.type = SDL_EVENT_WINDOW_RESIZED, .windowID = 4U, .data1 = 400, .data2 = 300}},
        {.window = {.type = SDL_EVENT_WINDOW_RESIZED, .windowID = 4U, .data1 = 500, .data2 = 400}},
        {.window = {.type = SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED, .windowID = 4U, .data1 = 750, .data2 = 600}},
        {.window = {.type = SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED, .windowID = 4U, .data1 = 1000, .data2 = 800}},
        {.window = {.type = SDL_EVENT_WINDOW_RESIZED, .windowID = 4U, .data1 = 600, .data2 = 500}},
    };
    for (int i = 0; i < 5; i++) {
        assert(SDL_PushEvent(&rseq[i]));
    }
    assert(ush_event_wait_coalesced(&ev, 0));
    assert(ev.type == SDL_EVENT_WINDOW_RESIZED && ev.window.data1 == 500 && ev.window.data2 == 400);
    assert(ush_event_wait_coalesced(&ev, 0));
    assert(ev.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED && ev.window.data1 == 1000 && ev.window.data2 == 800);
    assert(ush_event_wait_coalesced(&ev, 0));
    assert(ev.type == SDL_EVENT_WINDOW_RESIZED && ev.window.data1 == 600 && ev.window.data2 == 500);
    assert(!ush_event_wait_coalesced(&ev, 0));

    /* Poll-cycle sentinel is preserved: pushing during nonblocking drain ends after one result. */
    SDL_Event pulse = {
        .motion = {.type = SDL_EVENT_MOUSE_MOTION, .windowID = 5U, .which = 1U, .x = 1.0f, .xrel = 1.0f}};
    assert(SDL_PushEvent(&pulse));
    int cycle_count = 0;
    while (ush_event_wait_coalesced(&ev, 0)) {
        cycle_count++;
        assert(cycle_count <= 4);
        pulse.motion.x += 1.0f;
        assert(SDL_PushEvent(&pulse));
    }
    assert(cycle_count == 1);
    drain_sdl_events();

    /* Large motion backlog drains without O(N^2) sentinel rescans and keeps trailing key order. */
    for (int i = 0; i < 32000; i++) {
        SDL_Event m = {.motion = {.type = SDL_EVENT_MOUSE_MOTION,
                                  .windowID = 6U,
                                  .which = 1U,
                                  .state = SDL_BUTTON_LMASK,
                                  .x = (float)i,
                                  .y = 1.0f,
                                  .xrel = 1.0f}};
        assert(SDL_PushEvent(&m));
    }
    SDL_Event tail_key = {.key = {.type = SDL_EVENT_KEY_DOWN, .windowID = 6U, .key = SDLK_Z}};
    assert(SDL_PushEvent(&tail_key));
    t0 = ush_host_now_ns();
    int chunks = 0;
    float total_xrel = 0.0f;
    bool saw_tail_key = false;
    while (ush_event_wait_coalesced(&ev, 20)) {
        if (ev.type == SDL_EVENT_MOUSE_MOTION) {
            assert(!saw_tail_key);
            chunks++;
            total_xrel += ev.motion.xrel;
        } else if (ev.type == SDL_EVENT_KEY_DOWN && ev.key.key == SDLK_Z) {
            saw_tail_key = true;
            break;
        }
    }
    uint64_t drain_ms = (ush_host_now_ns() - t0) / UINT64_C(1000000);
    assert(chunks == 500 && fabsf(total_xrel - 32000.0f) < 1e-2f && saw_tail_key);
    assert(drain_ms < 250U);
    drain_sdl_events();

    /* Wheel coalescing preserves kind, sign, axis separation, and int32 bounds. */
    SDL_Event wp[2] = {
        {.wheel = {.type = SDL_EVENT_MOUSE_WHEEL, .windowID = 7U, .which = 1U, .y = 0.5f, .integer_y = 0}},
        {.wheel = {.type = SDL_EVENT_MOUSE_WHEEL, .windowID = 7U, .which = 1U, .y = 0.5f, .integer_y = 0}},
    };
    assert(SDL_PushEvent(&wp[0]) && SDL_PushEvent(&wp[1]));
    for (int i = 0; i < 2; i++) {
        assert(ush_event_wait_coalesced(&ev, 0) && ev.type == SDL_EVENT_MOUSE_WHEEL);
        assert(ush_event_classify_wheel(&ev.wheel) == USH_WHEEL_PRECISE && fabsf(ev.wheel.y - 0.5f) < 1e-4f);
    }
    assert(!ush_event_wait_coalesced(&ev, 0));

    SDL_Event wd[2] = {
        {.wheel = {.type = SDL_EVENT_MOUSE_WHEEL, .windowID = 7U, .which = 1U, .y = 5.25f, .integer_y = 5}},
        {.wheel = {.type = SDL_EVENT_MOUSE_WHEEL, .windowID = 7U, .which = 1U, .y = 5.25f, .integer_y = 5}},
    };
    assert(SDL_PushEvent(&wd[0]) && SDL_PushEvent(&wd[1]));
    for (int i = 0; i < 2; i++) {
        assert(ush_event_wait_coalesced(&ev, 0) && ev.type == SDL_EVENT_MOUSE_WHEEL);
        assert(ush_event_classify_wheel(&ev.wheel) == USH_WHEEL_DISCRETE && fabsf(ev.wheel.y - 5.25f) < 1e-4f);
    }
    assert(!ush_event_wait_coalesced(&ev, 0));

    SDL_Event ws[2] = {
        {.wheel = {.type = SDL_EVENT_MOUSE_WHEEL, .windowID = 7U, .which = 1U, .y = 1.0f, .integer_y = 1}},
        {.wheel = {.type = SDL_EVENT_MOUSE_WHEEL, .windowID = 7U, .which = 1U, .y = -1.0f, .integer_y = -1}},
    };
    assert(SDL_PushEvent(&ws[0]) && SDL_PushEvent(&ws[1]));
    assert(ush_event_wait_coalesced(&ev, 0) && fabsf(ev.wheel.y - 1.0f) < 1e-4f && ev.wheel.integer_y == 1);
    assert(ush_event_wait_coalesced(&ev, 0) && fabsf(ev.wheel.y + 1.0f) < 1e-4f && ev.wheel.integer_y == -1);
    assert(!ush_event_wait_coalesced(&ev, 0));

    SDL_Event wa[2] = {
        {.wheel = {.type = SDL_EVENT_MOUSE_WHEEL, .windowID = 7U, .which = 1U, .x = 1.0f, .integer_x = 1}},
        {.wheel = {.type = SDL_EVENT_MOUSE_WHEEL, .windowID = 7U, .which = 1U, .y = 1.0f, .integer_y = 1}},
    };
    assert(SDL_PushEvent(&wa[0]) && SDL_PushEvent(&wa[1]));
    assert(ush_event_wait_coalesced(&ev, 0) && fabsf(ev.wheel.x - 1.0f) < 1e-4f && ev.wheel.y == 0.0f);
    assert(ush_event_wait_coalesced(&ev, 0) && ev.wheel.x == 0.0f && fabsf(ev.wheel.y - 1.0f) < 1e-4f);
    assert(!ush_event_wait_coalesced(&ev, 0));

    SDL_Event wo[2] = {
        {.wheel = {.type = SDL_EVENT_MOUSE_WHEEL, .windowID = 7U, .which = 1U, .x = 1.0f, .integer_x = 1073741824}},
        {.wheel = {.type = SDL_EVENT_MOUSE_WHEEL, .windowID = 7U, .which = 1U, .x = 1.0f, .integer_x = 1073741824}},
    };
    assert(SDL_PushEvent(&wo[0]) && SDL_PushEvent(&wo[1]));
    for (int i = 0; i < 2; i++) {
        assert(ush_event_wait_coalesced(&ev, 0) && ev.type == SDL_EVENT_MOUSE_WHEEL);
        assert(ev.wheel.integer_x == 1073741824);
    }
    assert(!ush_event_wait_coalesced(&ev, 0));

    SDL_QuitSubSystem(SDL_INIT_EVENTS);
    printf("OK: P1 #7a wait-capable dispatcher, bounded motion, wheel classification, separate resizes passed\n");
}

static void test_p1_focus_display_and_refresh_hz(void) {
    assert(setenv("SDL_VIDEODRIVER", "dummy", 1) == 0);
    ush_host_config cfg = ush_host_config_default();
    cfg.width = 400;
    cfg.height = 300;
    cfg.backend = USH_BACKEND_CPU;
    cfg.offscreen = false;
    cfg.use_render_thread = false;

    ush_host *h = NULL;
    assert(ush_host_open(&cfg, &h) == USH_OK);
    SDL_WindowID wid = SDL_GetWindowID(ush_host_window(h));
    assert(wid != 0U);

    /* Focus-loss and hide cancellation routing. */
    SDL_Event flost = {.window = {.type = SDL_EVENT_WINDOW_FOCUS_LOST, .windowID = wid}};
    SDL_Event fgain = {.window = {.type = SDL_EVENT_WINDOW_FOCUS_GAINED, .windowID = wid}};
    SDL_Event other_flost = {.window = {.type = SDL_EVENT_WINDOW_FOCUS_LOST, .windowID = wid + 99U}};
    assert(ush_event_cancels_interaction(&flost, wid));
    assert(!ush_event_cancels_interaction(&other_flost, wid));
    assert(!ush_event_cancels_interaction(&fgain, wid));

    bool redraw = true;
    assert(ush_host_observe_window_event(h, &flost, &redraw));
    assert(!redraw);
    assert(!ush_host_is_focused(h));
    assert(ush_host_is_drawable(h));
    assert(ush_host_take_cancel_interaction(h));
    assert(!ush_host_take_cancel_interaction(h));

    assert(ush_host_observe_window_event(h, &fgain, &redraw));
    assert(redraw);
    assert(ush_host_is_focused(h));
    assert(!ush_host_take_cancel_interaction(h));

    SDL_Event min_ev = {.window = {.type = SDL_EVENT_WINDOW_MINIMIZED, .windowID = wid}};
    assert(ush_host_observe_window_event(h, &min_ev, &redraw));
    assert(!redraw);
    assert(ush_host_take_cancel_interaction(h));

    /* Sub-60 Hz native refresh rate preservation and invalid-rate rejection. */
    atomic_store_explicit(&g_fake_display_id, 1U, memory_order_release);
    atomic_store_explicit(&g_override_display, true, memory_order_release);

    const float valid_rates[] = {30.0f, 48.0f, 50.0f, 59.95f, 144.0f};
    for (size_t i = 0U; i < sizeof valid_rates / sizeof valid_rates[0]; i++) {
        g_fake_display_mode.refresh_rate = valid_rates[i];
        assert(fabs(ush_host_refresh_hz(h) - (double)valid_rates[i]) < 1e-3);
    }
    const float bad_rates[] = {0.0f, -60.0f, NAN, INFINITY};
    for (size_t i = 0U; i < sizeof bad_rates / sizeof bad_rates[0]; i++) {
        g_fake_display_mode.refresh_rate = bad_rates[i];
        assert(fabs(ush_host_refresh_hz(h) - 60.0) < 1e-6);
    }

    /* WINDOW_DISPLAY_CHANGED refreshes display metrics, scale, and refresh rate. */
    g_fake_display_mode.refresh_rate = 48.0f;
    atomic_store_explicit(&g_fake_size_ok, true, memory_order_release);
    atomic_store_explicit(&g_fake_px_ok, true, memory_order_release);
    atomic_store_explicit(&g_fake_lw, 800, memory_order_release);
    atomic_store_explicit(&g_fake_lh, 600, memory_order_release);
    atomic_store_explicit(&g_fake_pw, 1200, memory_order_release);
    atomic_store_explicit(&g_fake_ph, 900, memory_order_release);
    atomic_store_explicit(&g_fake_density_milli, 1500, memory_order_release);
    atomic_store_explicit(&g_override_metrics, true, memory_order_release);

    uint64_t gen_before = ush_host_geometry_gen(h);
    SDL_Event disp_ev = {.window = {.type = SDL_EVENT_WINDOW_DISPLAY_CHANGED, .windowID = wid}};
    assert(ush_host_observe_window_event(h, &disp_ev, &redraw));
    assert(redraw);
    assert(ush_host_geometry_gen(h) > gen_before);
    ush_geometry_snapshot g = ush_host_geometry(h);
    assert(g.pixel_w == 1200 && g.pixel_h == 900 && fabsf(g.text_scale - 1.5f) < 1e-4f);
    assert(fabs(ush_host_refresh_hz(h) - 48.0) < 1e-3);

    atomic_store_explicit(&g_override_metrics, false, memory_order_release);
    atomic_store_explicit(&g_override_display, false, memory_order_release);
    ush_host_close(h);

    /* Offscreen main host stays non-drawable across DISPLAY_CHANGED and FOCUS_GAINED while hidden. */
    for (int threaded = 0; threaded < 2; threaded++) {
        ush_host_config ocfg = ush_host_config_default();
        ocfg.width = 32;
        ocfg.height = 24;
        ocfg.backend = USH_BACKEND_CPU;
        ocfg.offscreen = true;
        ocfg.use_render_thread = (threaded == 1);
        ush_host *oh = NULL;
        assert(ush_host_open(&ocfg, &oh) == USH_OK);

        SDL_Event hide_ev = {.window = {.type = SDL_EVENT_WINDOW_HIDDEN, .windowID = 0U}};
        assert(ush_host_observe_window_event(oh, &hide_ev, &redraw));
        assert(!redraw);
        assert(!ush_host_begin_frame(oh, NULL));

        SDL_Event odisp = {.window = {.type = SDL_EVENT_WINDOW_DISPLAY_CHANGED, .windowID = 0U}};
        assert(ush_host_observe_window_event(oh, &odisp, &redraw));
        assert(!redraw);
        assert(!ush_host_begin_frame(oh, NULL));

        SDL_Event ofocus = {.window = {.type = SDL_EVENT_WINDOW_FOCUS_GAINED, .windowID = 0U}};
        assert(ush_host_observe_window_event(oh, &ofocus, &redraw));
        assert(!redraw);
        assert(!ush_host_begin_frame(oh, NULL));

        umber_frame hidden_f = {.clear = ush_rgba_pack(12U, 34U, 56U, 255U)};
        assert(ush_host_submit_frame(oh, &hidden_f) == USH_OK);
        assert(ush_host_wait_idle(oh) == USH_OK);
        ush_host_stats ost = {0};
        ush_host_stats_get(oh, &ost);
        assert(ost.presented_frames == 0U);

        SDL_Event oshow = {.window = {.type = SDL_EVENT_WINDOW_SHOWN, .windowID = 0U}};
        assert(ush_host_observe_window_event(oh, &oshow, &redraw));
        assert(redraw);
        assert(ush_host_begin_frame(oh, NULL));
        assert(ush_host_submit_frame(oh, &hidden_f) == USH_OK);
        assert(ush_host_wait_idle(oh) == USH_OK);
        ush_host_stats_get(oh, &ost);
        assert(ost.presented_frames == 1U);
        ush_host_close(oh);
    }
    printf("OK: P1 #7b focus-loss cancellation, display change, and sub-60 Hz refresh rates passed\n");
}

typedef struct p1_wake_probe {
    _Atomic uint32_t typed_mask;
    _Atomic uint64_t typed_calls;
    _Atomic uint64_t legacy_calls;
} p1_wake_probe;

static void on_p1_typed_wake(void *ud, uint32_t wake_flags, uint64_t geometry_gen) {
    (void)geometry_gen;
    p1_wake_probe *p = ud;
    atomic_fetch_or_explicit(&p->typed_mask, wake_flags, memory_order_acq_rel);
    atomic_fetch_add_explicit(&p->typed_calls, UINT64_C(1), memory_order_acq_rel);
}

static void on_p1_legacy_wake(void *ud, uint64_t geometry_gen) {
    (void)geometry_gen;
    p1_wake_probe *p = ud;
    atomic_fetch_add_explicit(&p->legacy_calls, UINT64_C(1), memory_order_acq_rel);
}

static void fake_draw_fail_exec(void *ud, ush_host *h, const umber_frame *frame, uint64_t expected_geometry_gen,
                                ush_draw_outcome *out) {
    (void)ud;
    (void)h;
    (void)frame;
    (void)expected_geometry_gen;
    out->ok = false;
    out->fatal_error = true;
    snprintf(out->error, sizeof out->error, "synthetic p1 draw failure");
}

typedef struct p1_unreg_probe {
    ush_host *host;
    _Atomic bool legacy_retired;
    _Atomic uint64_t typed_calls;
    _Atomic uint64_t legacy_calls;
    _Atomic uint64_t retired_legacy_calls;
} p1_unreg_probe;

static void on_p1_typed_unreg_legacy(void *ud, uint32_t wake_flags, uint64_t geometry_gen) {
    (void)wake_flags;
    (void)geometry_gen;
    p1_unreg_probe *p = ud;
    atomic_fetch_add_explicit(&p->typed_calls, UINT64_C(1), memory_order_acq_rel);
    ush_host_set_wake_callback(p->host, NULL, NULL);
    atomic_store_explicit(&p->legacy_retired, true, memory_order_release);
}

static void on_p1_legacy_check_retired(void *ud, uint64_t geometry_gen) {
    (void)geometry_gen;
    p1_unreg_probe *p = ud;
    atomic_fetch_add_explicit(&p->legacy_calls, UINT64_C(1), memory_order_acq_rel);
    if (atomic_load_explicit(&p->legacy_retired, memory_order_acquire)) {
        atomic_fetch_add_explicit(&p->retired_legacy_calls, UINT64_C(1), memory_order_acq_rel);
    }
}

static void test_p1_distinct_wake_flags(void) {
    assert(setenv("SDL_VIDEODRIVER", "dummy", 1) == 0);
    ush_host_config cfg = ush_host_config_default();
    cfg.width = 64;
    cfg.height = 48;
    cfg.backend = USH_BACKEND_CPU;
    cfg.offscreen = false;
    cfg.use_render_thread = true;

    ush_host *h = NULL;
    assert(ush_host_open(&cfg, &h) == USH_OK);

    p1_wake_probe probe = {0};
    ush_host_set_wake_callback(h, on_p1_legacy_wake, &probe);
    ush_host_set_typed_wake_callback(h, on_p1_typed_wake, &probe);

    /* 1. USH_WAKE_PRESENT from staged UI present on threaded windowed CPU host. */
    umber_frame frame = {.clear = ush_rgba_pack(10U, 20U, 30U, 255U)};
    ush_geometry_snapshot g = {0};
    assert(ush_host_begin_frame(h, &g));
    assert(ush_host_submit_frame_for_geometry(h, &frame, &g) == USH_OK);
    assert(ush_host_wait_idle(h) == USH_OK);
    uint32_t wf = ush_host_take_wake_flags(h);
    assert(wf == (uint32_t)USH_WAKE_PRESENT);
    assert(ush_host_take_wake_flags(h) == (uint32_t)USH_WAKE_NONE);
    assert(atomic_load_explicit(&probe.typed_calls, memory_order_acquire) == 1U);
    assert(atomic_load_explicit(&probe.typed_mask, memory_order_acquire) == (uint32_t)USH_WAKE_PRESENT);
    assert(atomic_load_explicit(&probe.legacy_calls, memory_order_acquire) == 1U);

    /* 2. USH_WAKE_RETIREMENT only: typed callback fires once, legacy wake_fn does not fire. */
    atomic_store_explicit(&probe.typed_mask, 0U, memory_order_release);
    uint64_t legacy_before = atomic_load_explicit(&probe.legacy_calls, memory_order_acquire);
    uint8_t px[16] = {255U};
    assert(ush_host_set_image(h, 1U, 2, 2, px) == USH_OK);
    assert(ush_host_wait_idle(h) == USH_OK);
    wf = ush_host_take_wake_flags(h);
    assert(wf == (uint32_t)USH_WAKE_RETIREMENT);
    assert(atomic_load_explicit(&probe.typed_calls, memory_order_acquire) == 2U);
    assert(atomic_load_explicit(&probe.typed_mask, memory_order_acquire) == (uint32_t)USH_WAKE_RETIREMENT);
    assert(atomic_load_explicit(&probe.legacy_calls, memory_order_acquire) == legacy_before);

    /* 2b. Coalesced typed wake: 515 retirements without take fire typed callback ONCE, rearmed at take. */
    atomic_store_explicit(&probe.typed_mask, 0U, memory_order_release);
    uint64_t typed_before = atomic_load_explicit(&probe.typed_calls, memory_order_acquire);
    for (int i = 0; i < 515; i++) {
        ush_host_drop_image(h, 1U);
        if ((i % 64) == 0) {
            assert(ush_host_wait_idle(h) == USH_OK);
        }
    }
    assert(ush_host_wait_idle(h) == USH_OK);
    assert(atomic_load_explicit(&probe.typed_calls, memory_order_acquire) == typed_before + 1U);
    assert(atomic_load_explicit(&probe.typed_mask, memory_order_acquire) == (uint32_t)USH_WAKE_RETIREMENT);
    assert(ush_host_take_wake_flags(h) == (uint32_t)USH_WAKE_RETIREMENT);
    ush_host_drop_image(h, 1U);
    assert(ush_host_wait_idle(h) == USH_OK);
    assert(atomic_load_explicit(&probe.typed_calls, memory_order_acquire) == typed_before + 2U);
    assert(ush_host_take_wake_flags(h) == (uint32_t)USH_WAKE_RETIREMENT);

    /* 3. Coalescing USH_WAKE_RETIREMENT + USH_WAKE_REDRAW across stale drop without draining. */
    atomic_store_explicit(&probe.typed_mask, 0U, memory_order_release);
    typed_before = atomic_load_explicit(&probe.typed_calls, memory_order_acquire);
    ush_host_drop_image(h, 1U);
    assert(ush_host_wait_idle(h) == USH_OK);
    ush_geometry_snapshot stale_g = g;
    assert(ush_host_note_geometry_change(h, 80, 80, 80, 80));
    assert(ush_host_submit_frame_for_geometry(h, &frame, &stale_g) == USH_OK);
    wf = ush_host_peek_wake_flags(h);
    assert(wf == (uint32_t)(USH_WAKE_RETIREMENT | USH_WAKE_REDRAW));
    assert(atomic_load_explicit(&probe.typed_calls, memory_order_acquire) == typed_before + 2U);
    assert(atomic_load_explicit(&probe.typed_mask, memory_order_acquire) ==
           (uint32_t)(USH_WAKE_RETIREMENT | USH_WAKE_REDRAW));
    assert(ush_host_take_wake_flags(h) == wf);
    assert(ush_host_take_wake_flags(h) == (uint32_t)USH_WAKE_NONE);

    /* 3b. Typed callback unregistering legacy callback suppresses legacy invocation on both threads. */
    p1_unreg_probe unreg = {.host = h};
    ush_host_set_wake_callback(h, on_p1_legacy_check_retired, &unreg);
    ush_host_set_typed_wake_callback(h, on_p1_typed_unreg_legacy, &unreg);
    assert(ush_host_begin_frame(h, &g));
    assert(ush_host_submit_frame_for_geometry(h, &frame, &g) == USH_OK);
    assert(ush_host_wait_idle(h) == USH_OK);
    assert(ush_host_take_wake_flags(h) == (uint32_t)USH_WAKE_PRESENT);
    assert(atomic_load_explicit(&unreg.typed_calls, memory_order_acquire) == 1U);
    assert(atomic_load_explicit(&unreg.legacy_calls, memory_order_acquire) == 0U);
    assert(atomic_load_explicit(&unreg.retired_legacy_calls, memory_order_acquire) == 0U);

    atomic_store_explicit(&unreg.legacy_retired, false, memory_order_release);
    ush_host_set_wake_callback(h, on_p1_legacy_check_retired, &unreg);
    assert(ush_host_submit_frame_for_geometry(h, &frame, &stale_g) == USH_OK);
    assert(ush_host_take_wake_flags(h) == (uint32_t)USH_WAKE_REDRAW);
    assert(atomic_load_explicit(&unreg.typed_calls, memory_order_acquire) == 2U);
    assert(atomic_load_explicit(&unreg.legacy_calls, memory_order_acquire) == 0U);
    assert(atomic_load_explicit(&unreg.retired_legacy_calls, memory_order_acquire) == 0U);

    /* 4. USH_WAKE_FAILURE on terminal worker error. */
    ush_host_set_wake_callback(h, on_p1_legacy_wake, &probe);
    ush_host_set_typed_wake_callback(h, on_p1_typed_wake, &probe);
    atomic_store_explicit(&probe.typed_mask, 0U, memory_order_release);
    typed_before = atomic_load_explicit(&probe.typed_calls, memory_order_acquire);
    ush_host_set_draw_exec_hook(h, fake_draw_fail_exec, NULL);
    assert(ush_host_begin_frame(h, &g));
    assert(ush_host_submit_frame_for_geometry(h, &frame, &g) == USH_OK);
    assert(ush_host_wait_idle(h) == USH_OK);
    wf = ush_host_take_wake_flags(h);
    assert((wf & (uint32_t)USH_WAKE_FAILURE) != 0U);
    assert(atomic_load_explicit(&probe.typed_calls, memory_order_acquire) == typed_before + 1U);
    assert(atomic_load_explicit(&probe.typed_mask, memory_order_acquire) == (uint32_t)USH_WAKE_FAILURE);
    assert(ush_host_has_worker_failure(h));

    ush_host_set_typed_wake_callback(h, NULL, NULL);
    ush_host_set_wake_callback(h, NULL, NULL);
    ush_host_close(h);

    /* 5. Synchronous host: typed callback unregistering legacy callback suppresses legacy invocation. */
    cfg.use_render_thread = false;
    cfg.offscreen = true;
    assert(ush_host_open(&cfg, &h) == USH_OK);
    p1_unreg_probe sync_unreg = {.host = h};
    ush_host_set_wake_callback(h, on_p1_legacy_check_retired, &sync_unreg);
    ush_host_set_typed_wake_callback(h, on_p1_typed_unreg_legacy, &sync_unreg);
    ush_geometry_snapshot sg = ush_host_geometry(h);
    assert(ush_host_note_geometry_change(h, 96, 96, 96, 96));
    assert(ush_host_submit_frame_for_geometry(h, &frame, &sg) == USH_OK);
    assert(ush_host_take_wake_flags(h) == (uint32_t)USH_WAKE_REDRAW);
    assert(atomic_load_explicit(&sync_unreg.typed_calls, memory_order_acquire) == 1U);
    assert(atomic_load_explicit(&sync_unreg.legacy_calls, memory_order_acquire) == 0U);
    ush_host_close(h);

    /* 6. Fatal Vulkan upload error delivers FAILURE|RETIREMENT identically in sync and threaded modes. */
    ush_host_config vk_cfg = ush_host_config_default();
    vk_cfg.width = 64;
    vk_cfg.height = 64;
    vk_cfg.backend = USH_BACKEND_VULKAN;
    vk_cfg.offscreen = true;
    bool sync_vk_tested = false;
    bool threaded_vk_tested = false;
    for (int mode = 0; mode < 2; mode++) {
        vk_cfg.use_render_thread = (mode == 1);
        ush_host *vh = NULL;
        if (ush_host_open(&vk_cfg, &vh) != USH_OK) {
            continue;
        }
        if (mode == 0) {
            sync_vk_tested = true;
        } else {
            threaded_vk_tested = true;
        }
        p1_wake_probe vprobe = {0};
        ush_host_set_typed_wake_callback(vh, on_p1_typed_wake, &vprobe);
        atomic_store_explicit(&g_fail_vk_set_image, true, memory_order_release);
        atomic_store_explicit(&g_force_backend_lost, true, memory_order_release);
        ush_status st = ush_host_set_image(vh, 1U, 1, 1, px);
        if (mode == 0) {
            assert(st == USH_ERR_UNAVAILABLE);
        } else {
            assert(st == USH_OK);
            assert(ush_host_wait_idle(vh) == USH_OK);
        }
        atomic_store_explicit(&g_fail_vk_set_image, false, memory_order_release);
        atomic_store_explicit(&g_force_backend_lost, false, memory_order_release);
        uint32_t expected = (uint32_t)(USH_WAKE_FAILURE | USH_WAKE_RETIREMENT);
        assert(atomic_load_explicit(&vprobe.typed_calls, memory_order_acquire) == 1U);
        assert(atomic_load_explicit(&vprobe.typed_mask, memory_order_acquire) == expected);
        assert(ush_host_take_wake_flags(vh) == expected);
        ush_host_set_typed_wake_callback(vh, NULL, NULL);
        ush_host_close(vh);
    }
    if (sync_vk_tested && threaded_vk_tested) {
        printf("OK: P1 #7c distinct coalesced wake flags, unregister revalidation, and Vulkan parity passed\n");
    } else if (sync_vk_tested || threaded_vk_tested) {
        printf("OK: P1 #7c distinct coalesced wake flags and unregister revalidation passed\n");
        printf("SKIP: P1 #7c Vulkan fatal upload wake parity (%s Vulkan mode unavailable)\n",
               sync_vk_tested ? "threaded" : "synchronous");
    } else {
        printf("OK: P1 #7c distinct coalesced wake flags and unregister revalidation passed\n");
        printf("SKIP: P1 #7c Vulkan fatal upload wake parity (Vulkan unavailable)\n");
    }
}

static void init_gate(p1_draw_gate *gate) {
    memset(gate, 0, sizeof *gate);
    assert(pthread_mutex_init(&gate->mu, NULL) == 0);
    pthread_condattr_t cattr;
    assert(pthread_condattr_init(&cattr) == 0);
    (void)pthread_condattr_setclock(&cattr, CLOCK_MONOTONIC);
    assert(pthread_cond_init(&gate->cv, &cattr) == 0);
    pthread_condattr_destroy(&cattr);
    gate->active = true;
}

static void wait_gate_entered(p1_draw_gate *gate) {
    pthread_mutex_lock(&gate->mu);
    struct timespec dl = {0};
    clock_gettime(CLOCK_MONOTONIC, &dl);
    ush_host_add_ns_to_timespec(&dl, UINT64_C(5000000000));
    while (!gate->entered) {
        assert(pthread_cond_timedwait(&gate->cv, &gate->mu, &dl) == 0);
    }
    pthread_mutex_unlock(&gate->mu);
}

static void release_gate(p1_draw_gate *gate) {
    pthread_mutex_lock(&gate->mu);
    gate->release = true;
    gate->active = false;
    pthread_cond_broadcast(&gate->cv);
    pthread_mutex_unlock(&gate->mu);
}

static void destroy_gate(p1_draw_gate *gate) {
    pthread_cond_destroy(&gate->cv);
    pthread_mutex_destroy(&gate->mu);
}

static void test_p1_image_backpressure_and_errors(void) {
    uint8_t img128[128] = {0};
    memset(img128, 0xAB, sizeof img128);

    /* 1. Count cap backpressure (max_pending_uploads = 2). */
    ush_host_config cfg = ush_host_config_default();
    cfg.width = 64;
    cfg.height = 64;
    cfg.backend = USH_BACKEND_CPU;
    cfg.offscreen = true;
    cfg.use_render_thread = true;
    cfg.max_pending_uploads = 2U;
    cfg.max_pending_upload_bytes = 1024U * 1024U;

    ush_host *h = NULL;
    assert(ush_host_open(&cfg, &h) == USH_OK);

    p1_draw_gate gate;
    init_gate(&gate);
    g_draw_gate = &gate;
    umber_frame f = {.clear = ush_rgba_pack(1U, 2U, 3U, 255U)};
    assert(ush_host_submit_frame(h, &f) == USH_OK);
    wait_gate_entered(&gate);

    assert(ush_host_set_image(h, 1U, 4, 8, img128) == USH_OK);
    assert(ush_host_set_image(h, 2U, 4, 8, img128) == USH_OK);
    assert(ush_host_set_image(h, 3U, 4, 8, img128) == USH_ERR_BUSY);

    release_gate(&gate);
    assert(ush_host_wait_idle(h) == USH_OK);
    g_draw_gate = NULL;
    destroy_gate(&gate);
    assert(ush_host_image_retire_seq(h) == 2U);
    assert(ush_host_set_image(h, 3U, 4, 8, img128) == USH_OK);
    assert(ush_host_wait_idle(h) == USH_OK);
    assert(ush_host_image_retire_seq(h) == 3U);
    ush_host_close(h);

    /* 2. Byte cap backpressure (max_pending_upload_bytes = 256 -> two 128B images, third BUSY). */
    cfg.max_pending_uploads = 16U;
    cfg.max_pending_upload_bytes = 256U;
    assert(ush_host_open(&cfg, &h) == USH_OK);

    init_gate(&gate);
    g_draw_gate = &gate;
    assert(ush_host_submit_frame(h, &f) == USH_OK);
    wait_gate_entered(&gate);

    assert(ush_host_set_image(h, 1U, 4, 8, img128) == USH_OK);
    assert(ush_host_set_image(h, 2U, 4, 8, img128) == USH_OK);
    assert(ush_host_set_image(h, 3U, 4, 8, img128) == USH_ERR_BUSY);

    release_gate(&gate);
    assert(ush_host_wait_idle(h) == USH_OK);
    g_draw_gate = NULL;
    destroy_gate(&gate);
    assert(ush_host_image_retire_seq(h) == 2U);

    /* 3. Upload error reporting on threaded host. */
    (void)ush_host_take_wake_flags(h);
    atomic_store_explicit(&g_fail_cpu_set_image, true, memory_order_release);
    assert(ush_host_set_image(h, 7U, 4, 8, img128) == USH_OK);
    assert(ush_host_wait_idle(h) == USH_OK);
    atomic_store_explicit(&g_fail_cpu_set_image, false, memory_order_release);

    assert(ush_host_has_image_error(h));
    uint32_t err_slot = 0U;
    char err_msg[128] = "";
    assert(ush_host_take_image_error(h, &err_slot, err_msg, sizeof err_msg));
    assert(err_slot == 7U && err_msg[0] != '\0');
    assert(!ush_host_has_image_error(h));
    assert(!ush_host_take_image_error(h, &err_slot, err_msg, sizeof err_msg));

    ush_host_stats st = {0};
    ush_host_stats_get(h, &st);
    assert(st.image_upload_errors == 1U && st.retired_image_ops == 3U);
    uint32_t wf = ush_host_take_wake_flags(h);
    assert((wf & (uint32_t)(USH_WAKE_FAILURE | USH_WAKE_RETIREMENT)) ==
           (uint32_t)(USH_WAKE_FAILURE | USH_WAKE_RETIREMENT));
    ush_host_close(h);

    /* 4. Upload error reporting on synchronous host. */
    cfg.use_render_thread = false;
    assert(ush_host_open(&cfg, &h) == USH_OK);
    atomic_store_explicit(&g_fail_cpu_set_image, true, memory_order_release);
    assert(ush_host_set_image(h, 9U, 4, 8, img128) == USH_ERR_UNAVAILABLE);
    atomic_store_explicit(&g_fail_cpu_set_image, false, memory_order_release);
    assert(ush_host_has_image_error(h));
    assert(ush_host_take_image_error(h, &err_slot, err_msg, sizeof err_msg));
    assert(err_slot == 9U && err_msg[0] != '\0');
    ush_host_stats_get(h, &st);
    assert(st.image_upload_errors == 1U && st.retired_image_ops == 1U);
    assert(ush_host_image_retire_seq(h) == 1U);
    ush_host_close(h);

    printf("OK: P1 #8a bounded upload admission and upload error surfacing passed\n");
}

static void test_p1_oom_safe_drops_purge_and_order(void) {
    uint8_t img16[16] = {0xFFU};
    ush_host_config cfg = ush_host_config_default();
    cfg.width = 32;
    cfg.height = 32;
    cfg.backend = USH_BACKEND_CPU;
    cfg.offscreen = true;
    cfg.use_render_thread = true;

    ush_host *h = NULL;
    assert(ush_host_open(&cfg, &h) == USH_OK);

    p1_trace_log log = {0};
    assert(pthread_mutex_init(&log.mu, NULL) == 0);
    g_trace_log = &log;

    p1_draw_gate gate;
    init_gate(&gate);
    g_draw_gate = &gate;

    /* Upload slot 1, then submit F1 (worker pauses in F1). */
    assert(ush_host_set_image(h, 1U, 2, 2, img16) == USH_OK);
    umber_frame f1 = {.clear = 0x11111111U};
    assert(ush_host_submit_frame(h, &f1) == USH_OK);
    wait_gate_entered(&gate);

    /* Drop slot 1 under caller-thread OOM injection: zero allocations, ordered after F1. */
#ifdef USH_TEST_WRAP_ALLOC
    tls_alloc_calls = 0U;
    tls_fail_alloc = true;
#endif
    ush_host_drop_image(h, 1U);
#ifdef USH_TEST_WRAP_ALLOC
    tls_fail_alloc = false;
    assert(tls_alloc_calls == 0U);
#endif

    /* Queue slot 2 + F2 after drop(1), then purge all under caller-thread OOM injection. */
    assert(ush_host_set_image(h, 2U, 2, 2, img16) == USH_OK);
    umber_frame f2 = {.clear = 0x22222222U};
    assert(ush_host_submit_frame(h, &f2) == USH_OK);

#ifdef USH_TEST_WRAP_ALLOC
    tls_alloc_calls = 0U;
    tls_fail_alloc = true;
#endif
    ush_host_purge_images(h);
#ifdef USH_TEST_WRAP_ALLOC
    tls_fail_alloc = false;
    assert(tls_alloc_calls == 0U);
#endif

    release_gate(&gate);
    assert(ush_host_wait_idle(h) == USH_OK);
    g_draw_gate = NULL;
    g_trace_log = NULL;
    destroy_gate(&gate);

    /* Exact worker order: set(1) -> draw(F1) -> drop(1) -> set(2) -> draw(F2) -> drop(2). */
    assert(log.count == 6U);
    assert(log.ops[0] == P1_OP_SET_IMG && log.args[0] == 1U);
    assert(log.ops[1] == P1_OP_DRAW && log.args[1] == 0x11111111U);
    assert(log.ops[2] == P1_OP_DROP_IMG && log.args[2] == 1U);
    assert(log.ops[3] == P1_OP_SET_IMG && log.args[3] == 2U);
    assert(log.ops[4] == P1_OP_DRAW && log.args[4] == 0x22222222U);
    assert(log.ops[5] == P1_OP_DROP_IMG && log.args[5] == 2U);
    assert(ush_host_image_retire_seq(h) == 4U);
    ush_host_stats st = {0};
    ush_host_stats_get(h, &st);
    assert(st.retired_image_ops == 4U);

    /* Stress >512 drops + multiple purges without losing exact retirement count or OOM safety. */
    init_gate(&gate);
    g_draw_gate = &gate;
    assert(ush_host_submit_frame(h, &f1) == USH_OK);
    wait_gate_entered(&gate);

    uint64_t seq_before = ush_host_image_retire_seq(h);
#ifdef USH_TEST_WRAP_ALLOC
    tls_alloc_calls = 0U;
    tls_fail_alloc = true;
#endif
    for (int i = 0; i < 514; i++) {
        ush_host_drop_image(h, 1U);
    }
    ush_host_purge_images(h);
    ush_host_purge_images(h);
#ifdef USH_TEST_WRAP_ALLOC
    tls_fail_alloc = false;
    assert(tls_alloc_calls == 0U);
#endif
    release_gate(&gate);
    assert(ush_host_wait_idle(h) == USH_OK);
    g_draw_gate = NULL;
    destroy_gate(&gate);
    assert(ush_host_image_retire_seq(h) == seq_before + UINT64_C(516));
    ush_host_stats_get(h, &st);
    assert(st.retired_image_ops == seq_before + UINT64_C(516));

    pthread_mutex_destroy(&log.mu);
    ush_host_close(h);
    printf("OK: P1 #8b OOM-proof non-allocating drop/purge boundaries and retirement order passed\n");
}

typedef struct p1_retry_order_ctx {
    pthread_mutex_t mu;
    pthread_cond_t cv;
    int f1_calls;
    bool f1_first_entered;
    bool f1_first_release;
    bool f1_second_entered;
    bool f1_second_release;
    uint64_t f1_seq_1;
    uint64_t f1_seq_2;
    uint64_t f2_seq;
    bool fail_next;
} p1_retry_order_ctx;

static void wait_flag(pthread_mutex_t *mu, pthread_cond_t *cv, const bool *flag) {
    struct timespec dl = {0};
    clock_gettime(CLOCK_MONOTONIC, &dl);
    ush_host_add_ns_to_timespec(&dl, UINT64_C(5000000000));
    while (!*flag) {
        assert(pthread_cond_timedwait(cv, mu, &dl) == 0);
    }
}

static void retry_order_draw_hook(void *ud, ush_host *h, const umber_frame *frame, uint64_t expected_geometry_gen,
                                  ush_draw_outcome *out) {
    (void)expected_geometry_gen;
    p1_retry_order_ctx *ctx = ud;
    pthread_mutex_lock(&ctx->mu);
    if (frame->clear == 0xAAAA0001U) {
        int n = ++ctx->f1_calls;
        if (n == 1) {
            ctx->f1_seq_1 = ush_host_image_retire_seq(h);
            ctx->f1_first_entered = true;
            pthread_cond_broadcast(&ctx->cv);
            wait_flag(&ctx->mu, &ctx->cv, &ctx->f1_first_release);
            pthread_mutex_unlock(&ctx->mu);
            out->ok = true;
            out->busy = true;
            out->retry_needed = true;
            return;
        }
        ctx->f1_seq_2 = ush_host_image_retire_seq(h);
        ctx->f1_second_entered = true;
        pthread_cond_broadcast(&ctx->cv);
        wait_flag(&ctx->mu, &ctx->cv, &ctx->f1_second_release);
        pthread_mutex_unlock(&ctx->mu);
        out->ok = true;
        out->presented = true;
        return;
    }
    if (frame->clear == 0xAAAA0002U) {
        ctx->f2_seq = ush_host_image_retire_seq(h);
        pthread_mutex_unlock(&ctx->mu);
        out->ok = true;
        out->presented = true;
        return;
    }
    bool do_fail = ctx->fail_next;
    pthread_mutex_unlock(&ctx->mu);
    if (do_fail) {
        out->ok = false;
        out->fatal_error = true;
        snprintf(out->error, sizeof out->error, "synthetic post-gate draw failure");
    } else {
        out->ok = true;
        out->presented = true;
    }
}

static void test_p1_retirement_stream_position_and_terminal_discard(void) {
    uint8_t img4[4] = {1U, 2U, 3U, 255U};
    ush_host_config cfg = ush_host_config_default();
    cfg.width = 32;
    cfg.height = 32;
    cfg.backend = USH_BACKEND_CPU;
    cfg.offscreen = true;
    cfg.use_render_thread = true;

    ush_host *h = NULL;
    assert(ush_host_open(&cfg, &h) == USH_OK);

    p1_retry_order_ctx ctx = {0};
    assert(pthread_mutex_init(&ctx.mu, NULL) == 0);
    pthread_condattr_t cattr;
    assert(pthread_condattr_init(&cattr) == 0);
    (void)pthread_condattr_setclock(&cattr, CLOCK_MONOTONIC);
    assert(pthread_cond_init(&ctx.cv, &cattr) == 0);
    pthread_condattr_destroy(&cattr);
    ush_host_set_draw_exec_hook(h, retry_order_draw_hook, &ctx);

    /* 1. Busy-retry + >512 drops + purge + F2 + purge preserves exact barrier stream positions. */
    assert(ush_host_set_image(h, 1U, 1, 1, img4) == USH_OK);
    assert(ush_host_wait_idle(h) == USH_OK);
    assert(ush_host_image_retire_seq(h) == 1U);

    umber_frame f1 = {.clear = 0xAAAA0001U};
    umber_frame f2 = {.clear = 0xAAAA0002U};
    assert(ush_host_submit_frame(h, &f1) == USH_OK);

    pthread_mutex_lock(&ctx.mu);
    wait_flag(&ctx.mu, &ctx.cv, &ctx.f1_first_entered);
    pthread_mutex_unlock(&ctx.mu);

    ush_host_drop_image(h, 1U);
    assert(ush_host_set_image(h, 1U, 1, 1, img4) == USH_OK);

    pthread_mutex_lock(&ctx.mu);
    ctx.f1_first_release = true;
    pthread_cond_broadcast(&ctx.cv);
    wait_flag(&ctx.mu, &ctx.cv, &ctx.f1_second_entered);
    pthread_mutex_unlock(&ctx.mu);

#ifdef USH_TEST_WRAP_ALLOC
    tls_alloc_calls = 0U;
    tls_fail_alloc = true;
#endif
    for (int i = 0; i < 511; i++) {
        ush_host_drop_image(h, 2U);
    }
    ush_host_purge_images(h);
#ifdef USH_TEST_WRAP_ALLOC
    tls_fail_alloc = false;
    assert(tls_alloc_calls == 0U);
#endif
    assert(ush_host_submit_frame(h, &f2) == USH_OK);
#ifdef USH_TEST_WRAP_ALLOC
    tls_alloc_calls = 0U;
    tls_fail_alloc = true;
#endif
    ush_host_purge_images(h);
#ifdef USH_TEST_WRAP_ALLOC
    tls_fail_alloc = false;
    assert(tls_alloc_calls == 0U);
#endif

    pthread_mutex_lock(&ctx.mu);
    ctx.f1_second_release = true;
    pthread_cond_broadcast(&ctx.cv);
    pthread_mutex_unlock(&ctx.mu);

    assert(ush_host_wait_idle(h) == USH_OK);
    assert(ctx.f1_seq_1 == 1U && ctx.f1_seq_2 == 1U);
    assert(ctx.f2_seq == 515U);
    assert(ush_host_image_retire_seq(h) == 516U);
    ush_host_stats st = {0};
    ush_host_stats_get(h, &st);
    assert(st.retired_image_ops == 516U);
    ush_host_close(h);
    pthread_cond_destroy(&ctx.cv);
    pthread_mutex_destroy(&ctx.mu);

    /* 2. Terminal worker failure settles already-accepted image upload and drop with RETIREMENT wake. */
    assert(ush_host_open(&cfg, &h) == USH_OK);
    memset(&ctx, 0, sizeof ctx);
    assert(pthread_mutex_init(&ctx.mu, NULL) == 0);
    assert(pthread_condattr_init(&cattr) == 0);
    (void)pthread_condattr_setclock(&cattr, CLOCK_MONOTONIC);
    assert(pthread_cond_init(&ctx.cv, &cattr) == 0);
    pthread_condattr_destroy(&cattr);
    ctx.fail_next = true;
    ush_host_set_draw_exec_hook(h, retry_order_draw_hook, &ctx);

    p1_wake_probe wprobe = {0};
    ush_host_set_typed_wake_callback(h, on_p1_typed_wake, &wprobe);

    assert(ush_host_submit_frame(h, &f1) == USH_OK);
    pthread_mutex_lock(&ctx.mu);
    wait_flag(&ctx.mu, &ctx.cv, &ctx.f1_first_entered);
    pthread_mutex_unlock(&ctx.mu);

    umber_frame f_fail = {.clear = 0xBBBB0001U};
    assert(ush_host_submit_frame(h, &f_fail) == USH_OK);
    assert(ush_host_set_image(h, 3U, 1, 1, img4) == USH_OK);
    ush_host_drop_image(h, 3U);

    pthread_mutex_lock(&ctx.mu);
    ctx.f1_first_release = true;
    pthread_cond_broadcast(&ctx.cv);
    pthread_mutex_unlock(&ctx.mu);

    assert(ush_host_wait_idle(h) == USH_OK);
    assert(ush_host_has_worker_failure(h));
    assert(ush_host_image_retire_seq(h) == 2U);
    ush_host_stats_get(h, &st);
    assert(st.retired_image_ops == 2U);
    uint32_t wf = ush_host_take_wake_flags(h);
    assert(wf == (uint32_t)(USH_WAKE_FAILURE | USH_WAKE_RETIREMENT));
    assert(atomic_load_explicit(&wprobe.typed_mask, memory_order_acquire) ==
           (uint32_t)(USH_WAKE_FAILURE | USH_WAKE_RETIREMENT));

    ush_host_set_typed_wake_callback(h, NULL, NULL);
    ush_host_close(h);
    pthread_cond_destroy(&ctx.cv);
    pthread_mutex_destroy(&ctx.mu);
    printf("OK: P1 #8c retirement stream ordering across retry/frames and terminal discard passed\n");
}

static void test_p1_sync_vulkan_zero_alloc_drop_and_purge(void) {
    uint8_t px[4] = {10U, 20U, 30U, 255U};
    ush_host_config cfg = ush_host_config_default();
    cfg.width = 64;
    cfg.height = 64;
    cfg.backend = USH_BACKEND_VULKAN;
    cfg.offscreen = true;
    cfg.use_render_thread = false;

    ush_host *h = NULL;
    if (ush_host_open(&cfg, &h) != USH_OK) {
        printf("SKIP: P1 #8d synchronous Vulkan zero-allocation drop and purge (Vulkan unavailable)\n");
        return;
    }

    for (uint32_t s = 1U; s <= 80U; s++) {
        assert(ush_host_set_image(h, s, 1, 1, px) == USH_OK);
    }
    umber_command cmd = {
        .kind = UMBER_IMAGE, .x = 0.0f, .y = 0.0f, .w = 8.0f, .h = 8.0f, .ref = 1U, .colour = 0xFFFFFFFFU};
    umber_frame f = {.commands = &cmd, .count = 1U, .clear = 0xFF000000U};
    umber_record direct_rec = {0};
    assert(umber_draw(ush_host_vk_core(h), h->vk_target, &f, &direct_rec) != 0);

#ifdef USH_TEST_WRAP_ALLOC
    tls_alloc_calls = 0U;
    tls_fail_alloc = true;
#endif
    ush_host_purge_images(h);
#ifdef USH_TEST_WRAP_ALLOC
    tls_fail_alloc = false;
    assert(tls_alloc_calls == 0U);
#endif
    assert(umber_has_image(ush_host_vk_core(h), 1U) == 0);
    umber_forget_record(ush_host_vk_core(h), &direct_rec);
    ush_host_close(h);

    /* Repeat with 80 individual drop_image calls behind a submitted direct record. */
    assert(ush_host_open(&cfg, &h) == USH_OK);
    for (uint32_t s = 1U; s <= 80U; s++) {
        assert(ush_host_set_image(h, s, 1, 1, px) == USH_OK);
    }
    memset(&direct_rec, 0, sizeof direct_rec);
    assert(umber_draw(ush_host_vk_core(h), h->vk_target, &f, &direct_rec) != 0);

#ifdef USH_TEST_WRAP_ALLOC
    tls_alloc_calls = 0U;
    tls_fail_alloc = true;
#endif
    for (uint32_t s = 1U; s <= 80U; s++) {
        ush_host_drop_image(h, s);
    }
#ifdef USH_TEST_WRAP_ALLOC
    tls_fail_alloc = false;
    assert(tls_alloc_calls == 0U);
#endif
    assert(umber_has_image(ush_host_vk_core(h), 1U) == 0);
    umber_forget_record(ush_host_vk_core(h), &direct_rec);
    ush_host_close(h);

    /* Repeat with governor enabled -> frame submitted -> governor disabled -> purge (zero allocs). */
    cfg.enable_governor = true;
    assert(ush_host_open(&cfg, &h) == USH_OK);
    for (uint32_t s = 1U; s <= 80U; s++) {
        assert(ush_host_set_image(h, s, 1, 1, px) == USH_OK);
    }
    assert(ush_host_submit_frame(h, &f) == USH_OK);
    ush_host_set_governor_enabled(h, false);
#ifdef USH_TEST_WRAP_ALLOC
    tls_alloc_calls = 0U;
    tls_fail_alloc = true;
#endif
    ush_host_purge_images(h);
#ifdef USH_TEST_WRAP_ALLOC
    tls_fail_alloc = false;
    assert(tls_alloc_calls == 0U);
#endif
    assert(umber_has_image(ush_host_vk_core(h), 1U) == 0);
    ush_host_close(h);

    /* Repeat with a shared offscreen Vulkan Studio presenting an image before host purge. */
    cfg.enable_governor = false;
    assert(ush_host_open(&cfg, &h) == USH_OK);
    ush_studio_window_config scfg = ush_studio_window_config_default();
    scfg.width = 64;
    scfg.height = 64;
    scfg.host = h;
    scfg.offscreen = true;
    ush_studio_window *sw = NULL;
    assert(ush_studio_window_open(&scfg, &sw) == USH_OK);
    for (uint32_t s = 1U; s <= 80U; s++) {
        assert(ush_host_set_image(h, s, 1, 1, px) == USH_OK);
    }
    assert(ush_studio_window_present(sw, &f) == USH_OK);
    assert(ush_studio_window_presented_frames(sw) == 1U);
#ifdef USH_TEST_WRAP_ALLOC
    tls_alloc_calls = 0U;
    tls_fail_alloc = true;
#endif
    ush_host_purge_images(h);
#ifdef USH_TEST_WRAP_ALLOC
    tls_fail_alloc = false;
    assert(tls_alloc_calls == 0U);
#endif
    assert(umber_has_image(ush_host_vk_core(h), 1U) == 0);
    ush_studio_window_close(sw);
    ush_host_close(h);
    printf("OK: P1 #8d synchronous Vulkan zero-allocation drop and purge passed\n");
}

static void test_p1_idle_wait_drains_studio_sdl_teardown(void) {
    assert(setenv("SDL_VIDEODRIVER", "dummy", 1) == 0);
    ush_host_config cfg = ush_host_config_default();
    cfg.width = 64;
    cfg.height = 64;
    cfg.backend = USH_BACKEND_CPU;
    cfg.offscreen = false;
    cfg.use_render_thread = true;

    ush_host *h = NULL;
    assert(ush_host_open(&cfg, &h) == USH_OK);

    char why[128] = "";
    umber *ext_core = umber_open(NULL, NULL, 0, why, sizeof why);
    assert(ext_core != NULL);
    SDL_Window *pop = SDL_CreateWindow("p1-handoff-studio", 64, 64, 0);
    assert(pop != NULL);
    SDL_WindowID pop_id = SDL_GetWindowID(pop);
    assert(pop_id != 0U && SDL_GetWindowFromID(pop_id) == pop);

    p1_draw_gate gate;
    init_gate(&gate);
    g_draw_gate = &gate;
    umber_frame f = {.clear = ush_rgba_pack(5U, 10U, 15U, 255U)};
    assert(ush_host_submit_frame(h, &f) == USH_OK);
    wait_gate_entered(&gate);

    ush_rt_ext_vk_handle *prep = ush_rt_prepare_external_vk_close();
    assert(prep != NULL);
    bool handed_off = false;
    assert(ush_rt_close_external_vk_bounded(h->rt, prep, NULL, ext_core, pop, false, false, UINT64_C(1), &handed_off));
    assert(handed_off);

    release_gate(&gate);
    assert(ush_host_wait_idle_timeout(h, UINT64_C(5000000000)) == USH_OK);
    g_draw_gate = NULL;
    destroy_gate(&gate);

    /* Without calling ush_host_begin_frame(), event waiting drains the completed Studio teardown. */
    SDL_Event ev = {0};
    while (ush_event_wait_coalesced(&ev, 10)) {
    }
    assert(SDL_GetWindowFromID(pop_id) == NULL);

    /* Dual publication failure (queue OOM + SDL_RunOnMainThread failure) still retains window ownership
     * on the render thread so begin_frame/close destroys it instead of leaking it. */
    ext_core = umber_open(NULL, NULL, 0, why, sizeof why);
    assert(ext_core != NULL);
    pop = SDL_CreateWindow("p1-handoff-studio-fallback", 64, 64, 0);
    assert(pop != NULL);
    pop_id = SDL_GetWindowID(pop);
    assert(pop_id != 0U && SDL_GetWindowFromID(pop_id) == pop);

    init_gate(&gate);
    g_draw_gate = &gate;
    assert(ush_host_submit_frame(h, &f) == USH_OK);
    wait_gate_entered(&gate);

    prep = ush_rt_prepare_external_vk_close();
    assert(prep != NULL);
    handed_off = false;
    assert(ush_rt_close_external_vk_bounded(h->rt, prep, NULL, ext_core, pop, false, false, UINT64_C(1), &handed_off));
    assert(handed_off);

    atomic_store_explicit(&g_sdl_teardown_fail_hits, 0U, memory_order_release);
    atomic_store_explicit(&g_fail_run_on_main, true, memory_order_release);
    atomic_store_explicit(&g_fail_sdl_teardown_publish, true, memory_order_release);
    release_gate(&gate);
    assert(ush_host_wait_idle_timeout(h, UINT64_C(5000000000)) == USH_OK);
    atomic_store_explicit(&g_fail_sdl_teardown_publish, false, memory_order_release);
    atomic_store_explicit(&g_fail_run_on_main, false, memory_order_release);
    g_draw_gate = NULL;
    destroy_gate(&gate);
    assert(atomic_load_explicit(&g_sdl_teardown_fail_hits, memory_order_acquire) >= 1U);

    /* Event wait could not see it because global publication failed; begin_frame drains rt fallback. */
    while (ush_event_wait_coalesced(&ev, 10)) {
    }
    assert(SDL_GetWindowFromID(pop_id) == pop);
    assert(ush_host_begin_frame(h, NULL));
    assert(SDL_GetWindowFromID(pop_id) == NULL);

    ush_host_close(h);
    printf("OK: P1 #7d idle event wait drains completed deferred Studio SDL teardown passed\n");
}

static void test_p1_studio_redraw_metrics_and_busy(const ush_font_set *fonts) {
    assert(setenv("SDL_VIDEODRIVER", "dummy", 1) == 0);

    /* 1. Same-size expose/show/restore/focus-gain/display-changed redraw flags + live begin_frame. */
    ush_studio_window_config scfg = ush_studio_window_config_default();
    scfg.width = 240;
    scfg.height = 180;
    scfg.offscreen = false;
    scfg.faces = fonts->faces;
    scfg.face_count = fonts->count;

    ush_studio_window *sw = NULL;
    assert(ush_studio_window_open(&scfg, &sw) == USH_OK);
    SDL_WindowID wid = ush_studio_window_id(sw);
    assert(wid != 0U);

    const Uint32 redraw_events[] = {
        SDL_EVENT_WINDOW_EXPOSED,      SDL_EVENT_WINDOW_SHOWN,           SDL_EVENT_WINDOW_RESTORED,
        SDL_EVENT_WINDOW_FOCUS_GAINED, SDL_EVENT_WINDOW_DISPLAY_CHANGED,
    };
    for (size_t i = 0U; i < sizeof redraw_events / sizeof redraw_events[0]; i++) {
        SDL_Event ev = {.window = {.type = redraw_events[i], .windowID = wid}};
        bool close_req = true;
        bool needs_redraw = false;
        assert(ush_studio_window_handle_event(sw, &ev, &close_req, &needs_redraw));
        assert(!close_req && needs_redraw);
    }

    SDL_Event flost = {.window = {.type = SDL_EVENT_WINDOW_FOCUS_LOST, .windowID = wid}};
    bool close_req = true;
    bool needs_redraw = true;
    assert(ush_studio_window_handle_event(sw, &flost, &close_req, &needs_redraw));
    assert(!close_req && !needs_redraw);

    /* Transactional complete-only metrics & live visibility reconciliation at Studio begin_frame. */
    atomic_store_explicit(&g_fake_size_ok, true, memory_order_release);
    atomic_store_explicit(&g_fake_px_ok, true, memory_order_release);
    atomic_store_explicit(&g_fake_lw, 300, memory_order_release);
    atomic_store_explicit(&g_fake_lh, 200, memory_order_release);
    atomic_store_explicit(&g_fake_pw, 600, memory_order_release);
    atomic_store_explicit(&g_fake_ph, 400, memory_order_release);
    atomic_store_explicit(&g_fake_density_milli, 2000, memory_order_release);
    atomic_store_explicit(&g_override_metrics, true, memory_order_release);

    ush_window_metrics m = {0};
    assert(ush_studio_window_begin_frame(sw, &m));
    assert(m.logical_w == 300 && m.logical_h == 200 && m.pixel_w == 600 && m.pixel_h == 400);

    /* Partial/zero SDL read must not clobber last valid metrics. */
    atomic_store_explicit(&g_fake_pw, 0, memory_order_release);
    atomic_store_explicit(&g_fake_ph, 0, memory_order_release);
    assert(ush_studio_window_begin_frame(sw, &m));
    assert(m.logical_w == 300 && m.logical_h == 200 && m.pixel_w == 600 && m.pixel_h == 400);

    /* Live visibility clears stale hidden latch without requiring a SHOWN event. */
    atomic_store_explicit(&g_fake_flags, SDL_WINDOW_HIDDEN, memory_order_release);
    atomic_store_explicit(&g_override_flags, true, memory_order_release);
    assert(!ush_studio_window_begin_frame(sw, &m));
    assert(!ush_studio_window_is_drawable(sw));

    atomic_store_explicit(&g_fake_flags, 0U, memory_order_release);
    assert(ush_studio_window_begin_frame(sw, &m));
    assert(ush_studio_window_is_drawable(sw));

    atomic_store_explicit(&g_override_flags, false, memory_order_release);
    atomic_store_explicit(&g_override_metrics, false, memory_order_release);
    ush_studio_window_close(sw);

    /* 1b. Hidden offscreen Studio stays hidden across display/focus/resize until shown/restored/exposed. */
    ush_studio_window_config off_cfg = ush_studio_window_config_default();
    off_cfg.width = 200;
    off_cfg.height = 150;
    off_cfg.offscreen = true;
    off_cfg.faces = fonts->faces;
    off_cfg.face_count = fonts->count;
    ush_studio_window *osw = NULL;
    assert(ush_studio_window_open(&off_cfg, &osw) == USH_OK);
    assert(ush_studio_window_id(osw) == 0U);
    assert(ush_studio_window_begin_frame(osw, &m));

    const Uint32 hide_types[3] = {
        SDL_EVENT_WINDOW_HIDDEN,
        SDL_EVENT_WINDOW_MINIMIZED,
        SDL_EVENT_WINDOW_OCCLUDED,
    };
    const Uint32 show_types[3] = {
        SDL_EVENT_WINDOW_SHOWN,
        SDL_EVENT_WINDOW_RESTORED,
        SDL_EVENT_WINDOW_EXPOSED,
    };
    for (size_t i = 0U; i < 3U; i++) {
        SDL_Event hev = {.window = {.type = hide_types[i], .windowID = 0U}};
        needs_redraw = true;
        assert(ush_studio_window_handle_event(osw, &hev, NULL, &needs_redraw));
        assert(!needs_redraw && !ush_studio_window_is_drawable(osw) && !ush_studio_window_begin_frame(osw, &m));

        SDL_Event dev = {.window = {.type = SDL_EVENT_WINDOW_DISPLAY_CHANGED, .windowID = 0U}};
        needs_redraw = true;
        assert(ush_studio_window_handle_event(osw, &dev, NULL, &needs_redraw));
        assert(!needs_redraw && !ush_studio_window_is_drawable(osw) && !ush_studio_window_begin_frame(osw, &m));

        SDL_Event fev = {.window = {.type = SDL_EVENT_WINDOW_FOCUS_GAINED, .windowID = 0U}};
        needs_redraw = true;
        assert(ush_studio_window_handle_event(osw, &fev, NULL, &needs_redraw));
        assert(!needs_redraw && !ush_studio_window_is_drawable(osw) && !ush_studio_window_begin_frame(osw, &m));

        SDL_Event sev = {.window = {.type = show_types[i], .windowID = 0U}};
        needs_redraw = false;
        assert(ush_studio_window_handle_event(osw, &sev, NULL, &needs_redraw));
        assert(needs_redraw && ush_studio_window_is_drawable(osw) && ush_studio_window_begin_frame(osw, &m));
    }
    ush_studio_window_close(osw);
    printf("OK: P1 #9a Studio pop-out redraws, transactional begin_frame, and offscreen visibility passed\n");

    /* 2. Vulkan Studio deferred resize retry + busy-acquire USH_ERR_BUSY surfacing. */
    ush_host_config hcfg = ush_host_config_default();
    hcfg.width = 160;
    hcfg.height = 120;
    hcfg.backend = USH_BACKEND_VULKAN;
    hcfg.offscreen = true;
    hcfg.faces = fonts->faces;
    hcfg.face_count = fonts->count;

    ush_host *vh = NULL;
    if (ush_host_open(&hcfg, &vh) == USH_OK) {
        ush_studio_window_config vk_scfg = ush_studio_window_config_default();
        vk_scfg.width = 160;
        vk_scfg.height = 120;
        vk_scfg.host = vh;
        vk_scfg.offscreen = true;
        vk_scfg.faces = fonts->faces;
        vk_scfg.face_count = fonts->count;

        ush_studio_window *vsw = NULL;
        assert(ush_studio_window_open(&vk_scfg, &vsw) == USH_OK);
        assert(ush_studio_window_is_vulkan(vsw));

        umber_frame frame = {.clear = ush_rgba_pack(40U, 60U, 80U, 255U)};

        /* Deferred resize failure blocks stale-extent draw and retries cleanly on recovery. */
        atomic_store_explicit(&g_fail_target_resize, true, memory_order_release);
        SDL_Event rev = {.window = {.type = SDL_EVENT_WINDOW_RESIZED, .data1 = 200, .data2 = 150}};
        assert(ush_studio_window_handle_event(vsw, &rev, NULL, &needs_redraw) && needs_redraw);
        assert(ush_studio_window_present(vsw, &frame) == USH_ERR_UNAVAILABLE);
        assert(ush_studio_window_presented_frames(vsw) == 0U);
        atomic_store_explicit(&g_fail_target_resize, false, memory_order_release);
        assert(ush_studio_window_present(vsw, &frame) == USH_OK);
        assert(ush_studio_window_presented_frames(vsw) == 1U);

        /* UMBER_RECORD_BUSY surfaces USH_ERR_BUSY + observable retry_needed state. */
        atomic_store_explicit(&g_injected_flags, UMBER_RECORD_BUSY, memory_order_release);
        atomic_store_explicit(&g_inject_draw_flags, true, memory_order_release);
        assert(ush_studio_window_present(vsw, &frame) == USH_ERR_BUSY);
        assert(ush_studio_window_presented_frames(vsw) == 1U);
        assert(ush_studio_window_needs_retry(vsw));
        assert(ush_studio_window_take_retry_needed(vsw));
        assert(!ush_studio_window_needs_retry(vsw));

        /* WSI-direct umber_vulkan_window_busy() also surfaces USH_ERR_BUSY + retry_needed. */
        ush_studio_window_set_wsi_direct_for_test(vsw, true);
        atomic_store_explicit(&g_injected_flags, 0U, memory_order_release);
        atomic_store_explicit(&g_fake_wsi_presented, 0, memory_order_release);
        atomic_store_explicit(&g_fake_wsi_busy, 1, memory_order_release);
        atomic_store_explicit(&g_override_wsi_busy, true, memory_order_release);
        assert(ush_studio_window_present(vsw, &frame) == USH_ERR_BUSY);
        assert(ush_studio_window_presented_frames(vsw) == 1U);
        assert(ush_studio_window_needs_retry(vsw));

        /* Next successful present clears retry_needed and increments presented_frames. */
        atomic_store_explicit(&g_fake_wsi_presented, 1, memory_order_release);
        atomic_store_explicit(&g_fake_wsi_busy, 0, memory_order_release);
        assert(ush_studio_window_present(vsw, &frame) == USH_OK);
        assert(ush_studio_window_presented_frames(vsw) == 2U);
        assert(!ush_studio_window_needs_retry(vsw));

        atomic_store_explicit(&g_override_wsi_busy, false, memory_order_release);
        atomic_store_explicit(&g_inject_draw_flags, false, memory_order_release);
        ush_studio_window_set_wsi_direct_for_test(vsw, false);

        ush_studio_window_close(vsw);
        ush_host_close(vh);
        printf("OK: P1 #9b Vulkan Studio deferred resize and busy retry passed\n");
    } else {
        printf("SKIP: P1 #9b Vulkan Studio deferred resize and busy retry (Vulkan unavailable)\n");
    }
}

int main(void) {
    const char *pin_icd = getenv("USH_PIN_VK_ICD");
    if (pin_icd != NULL && pin_icd[0] != '\0') {
        void *icd = dlopen(pin_icd, RTLD_NOW | RTLD_LOCAL | RTLD_NODELETE);
        if (icd != NULL) {
            (void)dlclose(icd);
        }
    }

    ush_font_set fonts = {0};
    assert(ush_fonts_discover(NULL, &fonts) == USH_OK);
    assert(fonts.count > 0U);

    test_p1_events_wait_and_coalescing();
    test_p1_focus_display_and_refresh_hz();
    test_p1_distinct_wake_flags();
    test_p1_image_backpressure_and_errors();
    test_p1_oom_safe_drops_purge_and_order();
    test_p1_retirement_stream_position_and_terminal_discard();
    test_p1_sync_vulkan_zero_alloc_drop_and_purge();
    test_p1_idle_wait_drains_studio_sdl_teardown();
    test_p1_studio_redraw_metrics_and_busy(&fonts);

    ush_font_set_deinit(&fonts);
    SDL_Quit();
    printf("OK: test_host_p1 passed\n");
    return 0;
}
