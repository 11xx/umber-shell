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
#include <unistd.h>

/* SDL interposition state for deterministic visibility, metrics, and teardown tests. */
static _Atomic bool g_override_flags = false;
static _Atomic uint64_t g_fake_flags = 0U;
static _Atomic bool g_track_flag_owner = false;
static pthread_t g_flag_owner_tid;
static _Atomic uint64_t g_non_owner_flag_calls = 0U;
static _Atomic bool g_override_metrics = false;
static _Atomic bool g_fake_size_ok = true;
static _Atomic int g_fake_lw = 0;
static _Atomic int g_fake_lh = 0;
static _Atomic bool g_fake_px_ok = true;
static _Atomic int g_fake_pw = 0;
static _Atomic int g_fake_ph = 0;
static _Atomic int g_fake_density_milli = 1000;
static _Atomic bool g_fail_create_window = false;
static _Atomic bool g_fail_run_on_main_thread = false;
static _Atomic uint64_t g_order_seq = 0U;
static _Atomic uint64_t g_last_target_close_seq = 0U;
static _Atomic uint64_t g_target_close_calls = 0U;
static _Atomic uint64_t g_last_sdl_destroy_win_seq = 0U;
static _Atomic uint64_t g_sdl_destroy_win_calls = 0U;
static _Atomic uint64_t g_tex_create_calls = 0U;
static _Atomic uint64_t g_invalid_upto_tex_seq = 0U;

/* Linker-wrapped Umber hooks for WSI-no-finish, timing, resize, recovery, and CPU draw tests. */
static _Atomic uint64_t g_umber_finish_calls = 0U;
static _Atomic uint64_t g_umber_draw_calls = 0U;
static _Atomic bool g_inject_draw_flags = false;
static _Atomic uint32_t g_injected_flags = 0U;
static _Atomic uint64_t g_injected_draw_frame = 0U;
static _Atomic bool g_inject_draw_fail = false;
static _Atomic bool g_force_wsi_presented = false;
static _Atomic uint64_t g_target_close_delay_ns = 0U;
static _Atomic bool g_record_close_tid = false;
static pthread_t g_last_target_close_tid;
static _Atomic bool g_fail_target_resize = false;
static _Atomic bool g_override_backend_info = false;
static _Atomic bool g_fake_backend_lost = false;
static _Atomic uint64_t g_fake_dev_gen = 0U;
static _Atomic bool g_bump_dev_gen_on_draw = false;

typedef struct p0_cpu_draw_gate {
    pthread_mutex_t mu;
    pthread_cond_t cv;
    bool active;
    bool entered;
    bool release;
} p0_cpu_draw_gate;

static p0_cpu_draw_gate *g_cpu_draw_gate = NULL;

int __real_umber_finish(umber *g, umber_record *record);
int __wrap_umber_finish(umber *g, umber_record *record);
int __real_umber_draw(umber *g, umber_target *target, const umber_frame *frame, umber_record *record);
int __wrap_umber_draw(umber *g, umber_target *target, const umber_frame *frame, umber_record *record);
void __real_umber_target_close(umber_target *target);
void __wrap_umber_target_close(umber_target *target);
int __real_umber_target_resize(umber_target *target, int width, int height);
int __wrap_umber_target_resize(umber_target *target, int width, int height);
int __real_umber_query_backend_info(const umber *g, umber_backend_info *out);
int __wrap_umber_query_backend_info(const umber *g, umber_backend_info *out);
int __real_umber_vulkan_window_presented(const umber_target *target);
int __wrap_umber_vulkan_window_presented(const umber_target *target);
bool __real_umber_cpu_draw(umber_cpu *cpu, const umber_frame *frame, uint8_t *rgba, int width, int height);
bool __wrap_umber_cpu_draw(umber_cpu *cpu, const umber_frame *frame, uint8_t *rgba, int width, int height);

int __wrap_umber_finish(umber *g, umber_record *record) {
    atomic_fetch_add_explicit(&g_umber_finish_calls, UINT64_C(1), memory_order_acq_rel);
    return __real_umber_finish(g, record);
}

int __wrap_umber_draw(umber *g, umber_target *target, const umber_frame *frame, umber_record *record) {
    atomic_fetch_add_explicit(&g_umber_draw_calls, UINT64_C(1), memory_order_acq_rel);
    if (atomic_load_explicit(&g_bump_dev_gen_on_draw, memory_order_acquire)) {
        atomic_fetch_add_explicit(&g_fake_dev_gen, UINT64_C(1), memory_order_acq_rel);
        atomic_store_explicit(&g_bump_dev_gen_on_draw, false, memory_order_release);
    }
    if (atomic_load_explicit(&g_inject_draw_fail, memory_order_acquire)) {
        return 0;
    }
    if (atomic_load_explicit(&g_inject_draw_flags, memory_order_acquire)) {
        if (record != NULL) {
            record->flags = atomic_load_explicit(&g_injected_flags, memory_order_acquire);
            uint64_t fno = atomic_load_explicit(&g_injected_draw_frame, memory_order_acquire);
            if (fno != 0U) {
                record->frame = fno;
            }
        }
        return 1;
    }
    return __real_umber_draw(g, target, frame, record);
}

void __wrap_umber_target_close(umber_target *target) {
    uint64_t delay_ns = atomic_load_explicit(&g_target_close_delay_ns, memory_order_acquire);
    if (delay_ns > 0U) {
        struct timespec ts = {
            .tv_sec = (time_t)(delay_ns / UINT64_C(1000000000)),
            .tv_nsec = (long)(delay_ns % UINT64_C(1000000000)),
        };
        nanosleep(&ts, NULL);
    }
    if (atomic_load_explicit(&g_record_close_tid, memory_order_acquire)) {
        g_last_target_close_tid = pthread_self();
    }
    __real_umber_target_close(target);
    uint64_t seq = atomic_fetch_add_explicit(&g_order_seq, UINT64_C(1), memory_order_acq_rel) + UINT64_C(1);
    atomic_store_explicit(&g_last_target_close_seq, seq, memory_order_release);
    atomic_fetch_add_explicit(&g_target_close_calls, UINT64_C(1), memory_order_acq_rel);
}

int __wrap_umber_target_resize(umber_target *target, int width, int height) {
    if (atomic_load_explicit(&g_fail_target_resize, memory_order_acquire)) {
        return 0;
    }
    return __real_umber_target_resize(target, width, height);
}

int __wrap_umber_query_backend_info(const umber *g, umber_backend_info *out) {
    int rc = __real_umber_query_backend_info(g, out);
    if (rc != 0 && out != NULL && atomic_load_explicit(&g_override_backend_info, memory_order_acquire)) {
        out->lost = atomic_load_explicit(&g_fake_backend_lost, memory_order_acquire);
        uint64_t dg = atomic_load_explicit(&g_fake_dev_gen, memory_order_acquire);
        if (dg != 0U) {
            out->device_generation = dg;
        }
    }
    return rc;
}

int __wrap_umber_vulkan_window_presented(const umber_target *target) {
    if (atomic_load_explicit(&g_force_wsi_presented, memory_order_acquire)) {
        return 1;
    }
    return __real_umber_vulkan_window_presented(target);
}

bool __wrap_umber_cpu_draw(umber_cpu *cpu, const umber_frame *frame, uint8_t *rgba, int width, int height) {
    p0_cpu_draw_gate *gate = g_cpu_draw_gate;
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

SDL_Window *SDL_CreateWindow(const char *title, int w, int h, SDL_WindowFlags flags) {
    typedef SDL_Window *(*real_fn)(const char *, int, int, SDL_WindowFlags);
    real_fn real_create = NULL;
    void *sym = dlsym(RTLD_NEXT, "SDL_CreateWindow");
    memcpy(&real_create, &sym, sizeof real_create);
    if (atomic_load_explicit(&g_fail_create_window, memory_order_acquire)) {
        return NULL;
    }
    return real_create != NULL ? real_create(title, w, h, flags) : NULL;
}

bool SDL_RunOnMainThread(SDL_MainThreadCallback callback, void *userdata, bool wait_complete) {
    typedef bool (*real_fn)(SDL_MainThreadCallback, void *, bool);
    real_fn real_run = NULL;
    void *sym = dlsym(RTLD_NEXT, "SDL_RunOnMainThread");
    memcpy(&real_run, &sym, sizeof real_run);
    if (atomic_load_explicit(&g_fail_run_on_main_thread, memory_order_acquire)) {
        return false;
    }
    return real_run != NULL && real_run(callback, userdata, wait_complete);
}

void SDL_DestroyWindow(SDL_Window *window) {
    typedef void (*real_fn)(SDL_Window *);
    real_fn real_destroy = NULL;
    void *sym = dlsym(RTLD_NEXT, "SDL_DestroyWindow");
    memcpy(&real_destroy, &sym, sizeof real_destroy);
    uint64_t seq = atomic_fetch_add_explicit(&g_order_seq, UINT64_C(1), memory_order_acq_rel) + UINT64_C(1);
    atomic_store_explicit(&g_last_sdl_destroy_win_seq, seq, memory_order_release);
    atomic_fetch_add_explicit(&g_sdl_destroy_win_calls, UINT64_C(1), memory_order_acq_rel);
    if (real_destroy != NULL) {
        real_destroy(window);
    }
}

SDL_Texture *SDL_CreateTexture(SDL_Renderer *renderer, SDL_PixelFormat format, SDL_TextureAccess access, int w, int h) {
    typedef SDL_Texture *(*real_fn)(SDL_Renderer *, SDL_PixelFormat, SDL_TextureAccess, int, int);
    real_fn real_create = NULL;
    void *sym = dlsym(RTLD_NEXT, "SDL_CreateTexture");
    memcpy(&real_create, &sym, sizeof real_create);
    SDL_Texture *tex = real_create != NULL ? real_create(renderer, format, access, w, h) : NULL;
    if (tex != NULL) {
        atomic_fetch_add_explicit(&g_tex_create_calls, UINT64_C(1), memory_order_acq_rel);
    }
    return tex;
}

bool SDL_UpdateTexture(SDL_Texture *texture, const SDL_Rect *rect, const void *pixels, int pitch) {
    typedef bool (*real_fn)(SDL_Texture *, const SDL_Rect *, const void *, int);
    real_fn real_update = NULL;
    void *sym = dlsym(RTLD_NEXT, "SDL_UpdateTexture");
    memcpy(&real_update, &sym, sizeof real_update);
    uint64_t invalid_upto = atomic_load_explicit(&g_invalid_upto_tex_seq, memory_order_acquire);
    uint64_t cur_seq = atomic_load_explicit(&g_tex_create_calls, memory_order_acquire);
    if (invalid_upto != 0U && cur_seq <= invalid_upto) {
        return false;
    }
    return real_update != NULL && real_update(texture, rect, pixels, pitch);
}

SDL_WindowFlags SDL_GetWindowFlags(SDL_Window *window) {
    typedef SDL_WindowFlags (*real_fn)(SDL_Window *);
    real_fn real_get = NULL;
    void *sym = dlsym(RTLD_NEXT, "SDL_GetWindowFlags");
    memcpy(&real_get, &sym, sizeof real_get);
    if (atomic_load_explicit(&g_track_flag_owner, memory_order_acquire) &&
        pthread_equal(pthread_self(), g_flag_owner_tid) == 0) {
        atomic_fetch_add_explicit(&g_non_owner_flag_calls, UINT64_C(1), memory_order_acq_rel);
    }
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
            if (w != NULL) {
                *w = 0;
            }
            if (h != NULL) {
                *h = 0;
            }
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
            if (w != NULL) {
                *w = 0;
            }
            if (h != NULL) {
                *h = 0;
            }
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

static void reset_sdl_overrides(void) {
    atomic_store_explicit(&g_override_flags, false, memory_order_release);
    atomic_store_explicit(&g_fake_flags, 0U, memory_order_release);
    atomic_store_explicit(&g_override_metrics, false, memory_order_release);
    atomic_store_explicit(&g_fake_size_ok, true, memory_order_release);
    atomic_store_explicit(&g_fake_px_ok, true, memory_order_release);
}

static void fill_solid_rgba(uint8_t *buf, int w, int h, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    size_t n = (size_t)w * (size_t)h;
    for (size_t i = 0U; i < n; i++) {
        buf[i * 4U + 0U] = r;
        buf[i * 4U + 1U] = g;
        buf[i * 4U + 2U] = b;
        buf[i * 4U + 3U] = a;
    }
}

static struct timespec deadline_from_now_ns(uint64_t add_ns) {
    struct timespec ts = {0};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    ush_host_add_ns_to_timespec(&ts, add_ns);
    return ts;
}

typedef struct p0_wake_probe {
    _Atomic uint64_t calls;
    _Atomic uint64_t last_gen;
} p0_wake_probe;

static void on_p0_wake(void *ud, uint64_t geometry_gen) {
    p0_wake_probe *p = ud;
    atomic_fetch_add_explicit(&p->calls, UINT64_C(1), memory_order_acq_rel);
    atomic_store_explicit(&p->last_gen, geometry_gen, memory_order_release);
}

typedef struct p0_poll_script {
    int phase;
    uint64_t polled_frames[16];
    int polled_count;
} p0_poll_script;

static umber_poll_status on_p0_poll(void *ud, umber *core, umber_record *rec) {
    (void)core;
    p0_poll_script *sc = ud;
    if (sc->polled_count < 16) {
        sc->polled_frames[sc->polled_count++] = rec->frame;
    }
    if (rec->frame == 101U) {
        if (sc->phase == 0) {
            return UMBER_POLL_PENDING;
        }
        rec->flags |= UMBER_RECORD_GPU_TIMED;
        rec->gpu_ns = UINT64_C(2000000);
        return UMBER_POLL_COMPLETE;
    }
    if (rec->frame == 102U) {
        rec->flags |= UMBER_RECORD_GPU_TIMED;
        rec->gpu_ns = UINT64_C(2500000);
        return UMBER_POLL_COMPLETE;
    }
    if (rec->frame == 103U) {
        return UMBER_POLL_EXPIRED;
    }
    if (rec->frame == 104U) {
        rec->flags |= UMBER_RECORD_GPU_TIMED;
        rec->gpu_ns = UINT64_C(3000000);
        return UMBER_POLL_COMPLETE;
    }
    return UMBER_POLL_EXPIRED;
}

static void test_p0_1_nonblocking_fifo_and_zero_wsi_finish(const ush_font_set *fonts) {
    ush_host_config cfg = ush_host_config_default();
    cfg.width = 128;
    cfg.height = 96;
    cfg.backend = USH_BACKEND_VULKAN;
    cfg.offscreen = true;
    cfg.enable_governor = true;
    cfg.frame_budget_ns = UINT64_C(1000000);
    cfg.faces = fonts->faces;
    cfg.face_count = fonts->count;

    ush_host *h = NULL;
    assert(ush_host_open(&cfg, &h) == USH_OK);

    /* Real Wave 1 umber_query_backend_info populates a non-zero device_generation. */
    umber_backend_info binfo = {0};
    assert(umber_query_backend_info(h->vk_core, &binfo) == 1);
    assert(binfo.device_generation >= 1U);
    assert(h->device_generation == binfo.device_generation);

    /* Direct-WSI draw path must NEVER call blocking umber_finish (governor off and on). */
    h->wsi_direct = true;
    ush_host_set_governor_enabled(h, false);
    umber_frame empty = {.clear = ush_rgba_pack(16U, 24U, 32U, 255U)};
    uint64_t finishes_before = atomic_load_explicit(&g_umber_finish_calls, memory_order_acquire);
    ush_draw_outcome wsi_out = {0};
    ush_host_draw_frame_exec(h, &empty, 0U, NULL, &wsi_out);
    assert(atomic_load_explicit(&g_umber_finish_calls, memory_order_acquire) == finishes_before);
    assert(h->pending_count == 0);
    assert(wsi_out.ok && !wsi_out.presented && wsi_out.retry_needed);

    ush_host_set_governor_enabled(h, true);
    ush_host_draw_frame_exec(h, &empty, 0U, NULL, &wsi_out);
    assert(atomic_load_explicit(&g_umber_finish_calls, memory_order_acquire) == finishes_before);
    h->wsi_direct = false;

    /* FIFO polling order: stop at oldest PENDING; on COMPLETE feed governor in submission order; drop EXPIRED. */
    p0_poll_script script = {.phase = 0};
    ush_host_set_poll_record_hook(h, on_p0_poll, &script);
    uint64_t epoch = h->policy_epoch;
    uint64_t dev_gen = h->device_generation;

    umber_record r1 = {.frame = 101U, .lenses = 1U};
    umber_record r2 = {.frame = 102U, .lenses = 1U};
    umber_record r3 = {.frame = 103U, .lenses = 1U};
    umber_record r4 = {.frame = 104U, .lenses = 1U};
    assert(ush_host_enqueue_pending_record(h, &r1, 1U, epoch, dev_gen));
    assert(ush_host_enqueue_pending_record(h, &r2, 1U, epoch, dev_gen));
    assert(ush_host_enqueue_pending_record(h, &r3, 1U, epoch, dev_gen));
    assert(ush_host_enqueue_pending_record(h, &r4, 1U, epoch, dev_gen));
    assert(h->pending_count == 4);

    /* Phase 0: R1 is PENDING -> must NOT skip ahead to R2/R3/R4, and zero umber_finish calls! */
    uint64_t gpu_ns = 0U;
    bool overrun = false;
    ush_host_poll_pending_records(h, &gpu_ns, &overrun);
    assert(atomic_load_explicit(&g_umber_finish_calls, memory_order_acquire) == finishes_before);
    assert(script.polled_count == 1 && script.polled_frames[0] == 101U);
    assert(h->pending_count == 4 && gpu_ns == 0U && !overrun);

    /* Phase 1: R1 completes, R2 completes, R3 expires, R4 completes -> 3 overruns demote FULL -> REDUCED. */
    script.phase = 1;
    ush_host_poll_pending_records(h, &gpu_ns, &overrun);
    assert(atomic_load_explicit(&g_umber_finish_calls, memory_order_acquire) == finishes_before);
    assert(script.polled_count == 5);
    assert(script.polled_frames[1] == 101U && script.polled_frames[2] == 102U && script.polled_frames[3] == 103U &&
           script.polled_frames[4] == 104U);
    assert(h->pending_count == 0);
    assert(gpu_ns == UINT64_C(3000000) && overrun);
    assert(h->active_glass_mode == UMBER_GLASS_REDUCED);

    /* Device generation mismatch discards pending records cleanly without feeding governor. */
    ush_host_set_governor_enabled(h, false);
    ush_host_set_governor_enabled(h, true);
    assert(h->active_glass_mode == UMBER_GLASS_FULL);
    script.polled_count = 0;
    assert(ush_host_enqueue_pending_record(h, &r1, 1U, h->policy_epoch, dev_gen + 99U));
    assert(ush_host_enqueue_pending_record(h, &r2, 1U, h->policy_epoch, dev_gen + 99U));
    assert(ush_host_enqueue_pending_record(h, &r4, 1U, h->policy_epoch, dev_gen + 99U));
    ush_host_poll_pending_records(h, &gpu_ns, &overrun);
    assert(h->pending_count == 0 && script.polled_count == 0);
    assert(h->active_glass_mode == UMBER_GLASS_FULL);

    /* Ring overflow evicts oldest cleanly without leaking or blocking. */
    for (int i = 0; i < USH_HOST_PENDING_RECORDS + 3; i++) {
        umber_record ri = {.frame = (uint64_t)(200 + i), .lenses = 1U};
        assert(ush_host_enqueue_pending_record(h, &ri, 1U, h->policy_epoch, dev_gen));
    }
    assert(h->pending_count == USH_HOST_PENDING_RECORDS);
    assert(h->pending_records[h->pending_head].record.frame == 203U);
    ush_host_discard_pending_records(h);
    assert(h->pending_count == 0);

    ush_host_set_poll_record_hook(h, NULL, NULL);
    ush_host_close(h);
    printf("OK: P0 #1 non-blocking FIFO & zero WSI umber_finish passed\n");
}

static void test_p0_2_visibility_reconcile_and_transactional_geometry(const ush_font_set *fonts) {
    assert(SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "dummy", SDL_HINT_OVERRIDE));
    reset_sdl_overrides();

    ush_host_config cfg = ush_host_config_default();
    cfg.width = 800;
    cfg.height = 600;
    cfg.backend = USH_BACKEND_CPU;
    cfg.offscreen = false;
    cfg.use_render_thread = true;
    cfg.faces = fonts->faces;
    cfg.face_count = fonts->count;

    ush_host *h = NULL;
    assert(ush_host_open(&cfg, &h) == USH_OK);
    SDL_Window *win = ush_host_window(h);
    assert(win != NULL);
    SDL_WindowID wid = SDL_GetWindowID(win);

    /* 1. Sticky OCCLUDED / HIDDEN / MINIMIZED latch recovers when live SDL flags clear without expose event. */
    const struct {
        Uint32 ev_type;
        SDL_WindowFlags flag;
    } hide_cases[3] = {
        {SDL_EVENT_WINDOW_OCCLUDED, SDL_WINDOW_OCCLUDED},
        {SDL_EVENT_WINDOW_HIDDEN, SDL_WINDOW_HIDDEN},
        {SDL_EVENT_WINDOW_MINIMIZED, SDL_WINDOW_MINIMIZED},
    };
    umber_frame frame = {.clear = ush_rgba_pack(40U, 80U, 120U, 255U)};

    for (size_t i = 0U; i < 3U; i++) {
        atomic_store_explicit(&g_fake_flags, (uint64_t)hide_cases[i].flag, memory_order_release);
        atomic_store_explicit(&g_override_flags, true, memory_order_release);

        SDL_Event hide_ev = {.window = {.type = hide_cases[i].ev_type, .windowID = wid}};
        bool redraw = true;
        assert(ush_host_observe_window_event(h, &hide_ev, &redraw));
        assert(!redraw && !ush_host_is_drawable(h));

        ush_geometry_snapshot g = {0};
        assert(!ush_host_begin_frame(h, &g));

        /* Compositor clears the hidden flag without delivering EXPOSED/SHOWN/RESTORED. */
        atomic_store_explicit(&g_fake_flags, 0U, memory_order_release);
        assert(ush_host_is_drawable(h));
        assert(ush_host_begin_frame(h, &g));

        ush_host_stats before = {0};
        ush_host_stats_get(h, &before);
        assert(ush_host_submit_frame_for_geometry(h, &frame, &g) == USH_OK);
        assert(ush_host_wait_idle(h) == USH_OK);
        assert(ush_host_present_pending(h));
        ush_host_stats after = {0};
        ush_host_stats_get(h, &after);
        assert(after.submitted_frames == before.submitted_frames + 1U);
        assert(after.presented_frames == before.presented_frames + 1U);
    }

    /* 2. Late hide in live SDL flags (no event delivered) is caught before submit. */
    ush_geometry_snapshot live_g = {0};
    assert(ush_host_begin_frame(h, &live_g));
    atomic_store_explicit(&g_fake_flags, (uint64_t)SDL_WINDOW_OCCLUDED, memory_order_release);
    assert(!ush_host_is_drawable(h));

    ush_host_stats st_before = {0};
    ush_host_stats_get(h, &st_before);
    assert(ush_host_submit_frame_for_geometry(h, &frame, &live_g) == USH_OK);
    ush_host_stats st_after = {0};
    ush_host_stats_get(h, &st_after);
    assert(st_after.submitted_frames == st_before.submitted_frames);

    atomic_store_explicit(&g_fake_flags, 0U, memory_order_release);
    assert(ush_host_begin_frame(h, &live_g));

    /* 3. Transactional complete-only SDL geometry rejects partial/zero reads and defers scale reset. */
    atomic_store_explicit(&g_override_metrics, true, memory_order_release);
    atomic_store_explicit(&g_fake_size_ok, true, memory_order_release);
    atomic_store_explicit(&g_fake_px_ok, true, memory_order_release);
    atomic_store_explicit(&g_fake_lw, 800, memory_order_release);
    atomic_store_explicit(&g_fake_lh, 600, memory_order_release);
    atomic_store_explicit(&g_fake_pw, 1000, memory_order_release);
    atomic_store_explicit(&g_fake_ph, 750, memory_order_release);
    atomic_store_explicit(&g_fake_density_milli, 1250, memory_order_release);

    ush_geometry_snapshot g0 = {0};
    assert(ush_host_begin_frame(h, &g0));
    assert(g0.logical_w == 800 && g0.logical_h == 600 && g0.pixel_w == 1000 && g0.pixel_h == 750);
    assert(fabsf(g0.scale_x - 1.25f) < 1e-4f && fabsf(g0.text_scale - 1.25f) < 1e-4f);
    uint64_t gen0 = g0.geometry_gen;

    /* Partial logical-only read (pixels zero) must NOT substitute logical size or bump gen. */
    atomic_store_explicit(&g_fake_lw, 820, memory_order_release);
    atomic_store_explicit(&g_fake_pw, 0, memory_order_release);
    atomic_store_explicit(&g_fake_ph, 0, memory_order_release);
    ush_geometry_snapshot g_part = {0};
    assert(ush_host_begin_frame(h, &g_part));
    assert(g_part.geometry_gen == gen0);
    assert(g_part.logical_w == 800 && g_part.pixel_w == 1000);

    /* Partial pixel-only read (logical fails) must NOT commit mixed geometry or bump gen. */
    atomic_store_explicit(&g_fake_size_ok, false, memory_order_release);
    atomic_store_explicit(&g_fake_pw, 1025, memory_order_release);
    atomic_store_explicit(&g_fake_ph, 750, memory_order_release);
    assert(ush_host_begin_frame(h, &g_part));
    assert(g_part.geometry_gen == gen0);
    assert(g_part.logical_w == 800 && g_part.pixel_w == 1000);

    /* DISPLAY_SCALE_CHANGED during partial read defers reset and does NOT bump geometry_gen. */
    atomic_store_explicit(&g_fake_size_ok, true, memory_order_release);
    atomic_store_explicit(&g_fake_lw, 820, memory_order_release);
    atomic_store_explicit(&g_fake_px_ok, false, memory_order_release);
    SDL_Event scale_ev = {.window = {.type = SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED, .windowID = wid}};
    assert(ush_host_observe_window_event(h, &scale_ev, NULL));
    assert(ush_host_geometry_gen(h) == gen0);
    assert(h->text_scale_reset_pending);
    g_part = ush_host_geometry(h);
    assert(g_part.logical_w == 800 && g_part.pixel_w == 1000 && fabsf(g_part.text_scale - 1.25f) < 1e-4f);

    /* Next complete read (even sub-120 extent) consumes deferred reset and bumps geometry_gen once. */
    atomic_store_explicit(&g_fake_px_ok, true, memory_order_release);
    atomic_store_explicit(&g_fake_lw, 100, memory_order_release);
    atomic_store_explicit(&g_fake_lh, 80, memory_order_release);
    atomic_store_explicit(&g_fake_pw, 150, memory_order_release);
    atomic_store_explicit(&g_fake_ph, 120, memory_order_release);
    atomic_store_explicit(&g_fake_density_milli, 1500, memory_order_release);
    ush_geometry_snapshot g_done = {0};
    assert(ush_host_begin_frame(h, &g_done));
    assert(!h->text_scale_reset_pending);
    assert(g_done.geometry_gen == gen0 + 1U);
    assert(g_done.logical_w == 100 && g_done.pixel_w == 150);
    assert(fabsf(g_done.text_scale - 1.5f) < 1e-4f);

    reset_sdl_overrides();
    ush_host_close(h);
    printf("OK: P0 #2 visibility reconciliation & transactional geometry passed\n");
}

typedef struct p0_order_probe {
    pthread_mutex_t mu;
    pthread_cond_t cv;
    bool attempt1_entered;
    bool ops_queued;
    int attempts;
    int retry_glass_mode;
    uint8_t retry_pixel[4];
} p0_order_probe;

static void on_p0_busy_order_draw(void *ud, ush_host *h, const umber_frame *frame, uint64_t expected_gen,
                                  ush_draw_outcome *out) {
    (void)expected_gen;
    p0_order_probe *p = ud;
    pthread_mutex_lock(&p->mu);
    p->attempts++;
    int cur = p->attempts;
    if (cur == 1) {
        p->attempt1_entered = true;
        pthread_cond_broadcast(&p->cv);
        struct timespec dl = deadline_from_now_ns(UINT64_C(5000000000));
        while (!p->ops_queued) {
            if (pthread_cond_timedwait(&p->cv, &p->mu, &dl) != 0) {
                break;
            }
        }
        pthread_mutex_unlock(&p->mu);
        out->ok = true;
        out->busy = true;
        out->retry_needed = true;
        out->glass_mode = (int)h->active_glass_mode;
        return;
    }
    pthread_mutex_unlock(&p->mu);

    p->retry_glass_mode = (int)h->active_glass_mode;
    assert(umber_cpu_draw(h->cpu, frame, h->cpu_rgba, h->draw_pixel_w, h->draw_pixel_h));
    const uint8_t *px = h->cpu_rgba + ((size_t)16U * (size_t)h->draw_pixel_w + 16U) * 4U;
    memcpy(p->retry_pixel, px, 4U);
    out->ok = true;
    out->presented = true;
    out->glass_mode = (int)h->active_glass_mode;
}

typedef struct p0_skip_probe {
    _Atomic int calls;
    int skips_before_ok;
    bool use_out_of_date;
    bool fail_fatally;
} p0_skip_probe;

static void on_p0_skip_draw(void *ud, ush_host *h, const umber_frame *frame, uint64_t expected_gen,
                            ush_draw_outcome *out) {
    (void)frame;
    (void)expected_gen;
    p0_skip_probe *p = ud;
    int n = atomic_fetch_add_explicit(&p->calls, 1, memory_order_acq_rel) + 1;
    out->glass_mode = (int)h->active_glass_mode;
    if (p->fail_fatally) {
        out->ok = false;
        out->fatal_error = true;
        out->backend_lost = true;
        (void)snprintf(out->error, sizeof out->error, "simulated vulkan device lost");
        return;
    }
    if (n <= p->skips_before_ok) {
        out->ok = true;
        out->presented = false;
        out->out_of_date = p->use_out_of_date;
        out->skipped = !p->use_out_of_date;
        out->retry_needed = true;
        return;
    }
    out->ok = true;
    out->presented = true;
}

static void test_p0_3_ordered_busy_retries_skips_and_failures(const ush_font_set *fonts) {
    ush_host_config cfg = ush_host_config_default();
    cfg.width = 64;
    cfg.height = 64;
    cfg.backend = USH_BACKEND_CPU;
    cfg.offscreen = true;
    cfg.use_render_thread = true;
    cfg.faces = fonts->faces;
    cfg.face_count = fonts->count;

    /* 1. Ordered busy retry stays strictly ahead of newer drop/upload/glass-policy ops. */
    ush_host *h = NULL;
    assert(ush_host_open(&cfg, &h) == USH_OK);

    uint8_t red[8U * 8U * 4U];
    uint8_t blue[8U * 8U * 4U];
    fill_solid_rgba(red, 8, 8, 230U, 25U, 30U, 255U);
    fill_solid_rgba(blue, 8, 8, 25U, 60U, 235U, 255U);
    assert(ush_host_set_image(h, 10U, 8, 8, red) == USH_OK);
    ush_host_set_glass_mode(h, UMBER_GLASS_FULL);
    assert(ush_host_wait_idle(h) == USH_OK);

    p0_order_probe op = {0};
    assert(pthread_mutex_init(&op.mu, NULL) == 0);
    pthread_condattr_t cattr;
    assert(pthread_condattr_init(&cattr) == 0);
    (void)pthread_condattr_setclock(&cattr, CLOCK_MONOTONIC);
    assert(pthread_cond_init(&op.cv, &cattr) == 0);
    pthread_condattr_destroy(&cattr);

    ush_host_set_draw_exec_hook(h, on_p0_busy_order_draw, &op);

    umber_command img_cmd = {
        .kind = UMBER_IMAGE,
        .x = 8.0f,
        .y = 8.0f,
        .w = 24.0f,
        .h = 24.0f,
        .colour = ush_rgba_pack(255U, 255U, 255U, 255U),
        .ref = 10U,
    };
    umber_frame img_frame = {
        .commands = &img_cmd,
        .count = 1U,
        .clear = ush_rgba_pack(10U, 10U, 10U, 255U),
    };
    assert(ush_host_submit_frame(h, &img_frame) == USH_OK);

    pthread_mutex_lock(&op.mu);
    struct timespec dl = deadline_from_now_ns(UINT64_C(5000000000));
    while (!op.attempt1_entered) {
        assert(pthread_cond_timedwait(&op.cv, &op.mu, &dl) == 0);
    }
    pthread_mutex_unlock(&op.mu);

    /* Queue drop, blue upload, and FALLBACK policy while frame 1 is in-flight before it returns BUSY. */
    ush_host_drop_image(h, 10U);
    assert(ush_host_set_image(h, 10U, 8, 8, blue) == USH_OK);
    ush_host_set_glass_mode(h, UMBER_GLASS_FALLBACK);

    pthread_mutex_lock(&op.mu);
    op.ops_queued = true;
    pthread_cond_broadcast(&op.cv);
    pthread_mutex_unlock(&op.mu);

    assert(ush_host_wait_idle(h) == USH_OK);
    assert(op.attempts == 2);
    /* Retried frame 1 MUST have observed FULL glass mode and RED image slot 10! */
    assert(op.retry_glass_mode == (int)UMBER_GLASS_FULL);
    assert(op.retry_pixel[0] > 200U && op.retry_pixel[1] < 60U && op.retry_pixel[2] < 60U);

    /* Queued ops executed AFTER the retried frame: final glass mode is FALLBACK and slot 10 is BLUE. */
    ush_host_stats st = {0};
    ush_host_stats_get(h, &st);
    assert(st.active_glass_mode == (int)UMBER_GLASS_FALLBACK);
    assert(st.busy_skips == 1U && st.presented_frames == 1U);

    ush_host_set_draw_exec_hook(h, NULL, NULL);
    uint8_t *cap = NULL;
    int cw = 0;
    int ch = 0;
    assert(ush_host_capture_rgba(h, &img_frame, &cap, &cw, &ch) == USH_OK);
    const uint8_t *bpx = cap + ((size_t)16U * (size_t)cw + 16U) * 4U;
    assert(bpx[0] < 60U && bpx[1] < 90U && bpx[2] > 200U);
    free(cap);

    pthread_cond_destroy(&op.cv);
    pthread_mutex_destroy(&op.mu);
    ush_host_close(h);

    /* 2. Transient OUT_OF_DATE self-heals on bounded retry; persistent SKIPPED exhausts bounded retries & wakes. */
    assert(ush_host_open(&cfg, &h) == USH_OK);
    p0_wake_probe wp = {0};
    atomic_init(&wp.calls, 0U);
    ush_host_set_wake_callback(h, on_p0_wake, &wp);

    p0_skip_probe sp = {.skips_before_ok = 1, .use_out_of_date = true, .fail_fatally = false};
    atomic_init(&sp.calls, 0);
    ush_host_set_draw_exec_hook(h, on_p0_skip_draw, &sp);

    umber_frame plain = {.clear = ush_rgba_pack(12U, 16U, 20U, 255U)};
    assert(ush_host_submit_frame(h, &plain) == USH_OK);
    assert(ush_host_wait_idle(h) == USH_OK);
    assert(atomic_load_explicit(&sp.calls, memory_order_acquire) == 2);
    ush_host_stats_get(h, &st);
    assert(st.transient_skips == 1U && st.presented_frames == 1U);
    assert(!ush_host_take_redraw_needed(h));

    /* Persistent SKIPPED exhausts bounded retries, sets redraw_needed, and invokes wake callback. */
    sp.skips_before_ok = 100;
    sp.use_out_of_date = false;
    atomic_store_explicit(&sp.calls, 0, memory_order_release);
    assert(ush_host_submit_frame(h, &plain) == USH_OK);
    assert(ush_host_wait_idle(h) == USH_OK);
    assert(atomic_load_explicit(&sp.calls, memory_order_acquire) == USH_HOST_SKIP_RETRY_LIMIT + 1);
    assert(atomic_load_explicit(&wp.calls, memory_order_acquire) >= 1U);
    assert(ush_host_has_pending_retry(h));
    assert(ush_host_take_redraw_needed(h));
    assert(!ush_host_take_redraw_needed(h));

    /* 3. Terminal worker draw failure propagates error, lost flags, stats bit, and invokes wake. */
    uint64_t wakes_before = atomic_load_explicit(&wp.calls, memory_order_acquire);
    sp.fail_fatally = true;
    assert(ush_host_submit_frame(h, &plain) == USH_OK);
    assert(ush_host_wait_idle(h) == USH_OK);
    assert(atomic_load_explicit(&wp.calls, memory_order_acquire) > wakes_before);
    assert(ush_host_has_worker_failure(h));

    ush_host_stats_get(h, &st);
    assert(st.worker_failed);
    char err[128] = "";
    bool blost = false;
    bool slost = true;
    assert(ush_host_take_worker_failure(h, err, sizeof err, &blost, &slost));
    assert(strstr(err, "simulated vulkan device lost") != NULL);
    assert(blost && !slost);
    assert(!ush_host_has_worker_failure(h));
    assert(!ush_host_take_worker_failure(h, err, sizeof err, &blost, &slost));

    ush_host_set_draw_exec_hook(h, NULL, NULL);
    ush_host_close(h);

    /* 4. Real draw_vulkan_exec() flag decoding: SKIPPED, OUT_OF_DATE, BUSY, STALE, and hard error. */
    ush_host_config vk_cfg = cfg;
    vk_cfg.backend = USH_BACKEND_VULKAN;
    vk_cfg.use_render_thread = false;
    assert(ush_host_open(&vk_cfg, &h) == USH_OK);
    h->wsi_direct = true;
    ush_draw_outcome vo = {0};

    atomic_store_explicit(&g_injected_flags, (uint32_t)UMBER_RECORD_SKIPPED, memory_order_release);
    atomic_store_explicit(&g_inject_draw_flags, true, memory_order_release);
    ush_host_draw_frame_exec(h, &plain, 0U, NULL, &vo);
    assert(vo.ok && !vo.presented && vo.skipped && !vo.out_of_date && !vo.busy && vo.retry_needed && !vo.fatal_error);

    atomic_store_explicit(&g_injected_flags, (uint32_t)UMBER_RECORD_OUT_OF_DATE, memory_order_release);
    ush_host_draw_frame_exec(h, &plain, 0U, NULL, &vo);
    assert(vo.ok && !vo.presented && !vo.skipped && vo.out_of_date && !vo.busy && vo.retry_needed && !vo.fatal_error);

    atomic_store_explicit(&g_injected_flags, (uint32_t)UMBER_RECORD_BUSY, memory_order_release);
    ush_host_draw_frame_exec(h, &plain, 0U, NULL, &vo);
    assert(vo.ok && !vo.presented && vo.busy && vo.retry_needed && !vo.fatal_error);

    atomic_store_explicit(&g_injected_flags, (uint32_t)UMBER_RECORD_STALE, memory_order_release);
    ush_host_draw_frame_exec(h, &plain, 0U, NULL, &vo);
    assert(vo.stale_dropped && !vo.presented && !vo.fatal_error);

    atomic_store_explicit(&g_inject_draw_flags, false, memory_order_release);
    atomic_store_explicit(&g_inject_draw_fail, true, memory_order_release);
    ush_host_draw_frame_exec(h, &plain, 0U, NULL, &vo);
    assert(!vo.ok && vo.fatal_error && vo.error[0] != '\0');
    atomic_store_explicit(&g_inject_draw_fail, false, memory_order_release);
    h->wsi_direct = false;
    ush_host_close(h);

    printf("OK: P0 #3 ordered busy retries, transient skips, and terminal failures passed\n");
}

typedef struct p0_blit_probe {
    pthread_t owner_tid;
    bool return_ok;
    int calls;
    bool saw_owner_thread;
    uint8_t sample_px[4];
} p0_blit_probe;

static bool on_p0_blit(void *ud, SDL_Window *window, const uint8_t *rgba, int w, int h_px) {
    (void)window;
    p0_blit_probe *p = ud;
    p->calls++;
    p->saw_owner_thread = pthread_equal(pthread_self(), p->owner_tid) != 0;
    if (rgba != NULL && w > 0 && h_px > 0) {
        const uint8_t *mid = rgba + ((size_t)(h_px / 2) * (size_t)w + (size_t)(w / 2)) * 4U;
        memcpy(p->sample_px, mid, 4U);
    }
    return p->return_ok;
}

static void check_windowed_present_mode(const ush_font_set *fonts, ush_backend_kind backend, bool threaded) {
    assert(SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "dummy", SDL_HINT_OVERRIDE));
    ush_host_config cfg = ush_host_config_default();
    cfg.width = 96;
    cfg.height = 64;
    cfg.backend = backend;
    cfg.offscreen = false;
    cfg.use_render_thread = threaded;
    cfg.faces = fonts->faces;
    cfg.face_count = fonts->count;

    ush_host *h = NULL;
    assert(ush_host_open(&cfg, &h) == USH_OK);
    assert(ush_host_window(h) != NULL);
    ush_host_stats st = {0};
    ush_host_stats_get(h, &st);
    assert(!st.wsi_direct);
    if (backend == USH_BACKEND_VULKAN) {
        assert(st.vulkan_active);
    }

    p0_blit_probe bp = {.owner_tid = pthread_self(), .return_ok = true};
    ush_host_set_present_blit_hook(h, on_p0_blit, &bp);

    umber_command fill = {
        .kind = UMBER_FILL,
        .x = 0.0f,
        .y = 0.0f,
        .w = 96.0f,
        .h = 64.0f,
        .colour = ush_rgba_pack(210U, 55U, 95U, 255U),
    };
    umber_frame frame = {
        .commands = &fill,
        .count = 1U,
        .clear = ush_rgba_pack(210U, 55U, 95U, 255U),
    };

    assert(ush_host_submit_frame(h, &frame) == USH_OK);
    assert(ush_host_wait_idle(h) == USH_OK);
    if (threaded) {
        assert(ush_host_present_pending(h));
    }
    assert(bp.calls == 1 && bp.saw_owner_thread);
    assert(bp.sample_px[0] > 190U && bp.sample_px[1] < 80U && bp.sample_px[2] > 70U && bp.sample_px[3] == 255U);
    ush_host_stats_get(h, &st);
    assert(st.presented_frames == 1U && st.last_presented);

    /* Blit failure must NOT count as presented. */
    bp.return_ok = false;
    assert(ush_host_submit_frame(h, &frame) == USH_OK);
    assert(ush_host_wait_idle(h) == USH_OK);
    if (threaded) {
        assert(!ush_host_present_pending(h));
    }
    assert(bp.calls == 2 && bp.saw_owner_thread);
    ush_host_stats_get(h, &st);
    assert(st.presented_frames == 1U && !st.last_presented);

    /* Real default SDL presenter (streaming texture / surface) also succeeds cleanly on dummy driver. */
    ush_host_set_present_blit_hook(h, NULL, NULL);
    assert(ush_host_submit_frame(h, &frame) == USH_OK);
    assert(ush_host_wait_idle(h) == USH_OK);
    if (threaded) {
        assert(ush_host_present_pending(h));
    }
    ush_host_stats_get(h, &st);
    assert(st.presented_frames == 2U && st.last_presented);

    ush_host_close(h);
}

static void test_p0_4_windowed_cpu_and_offscreen_vulkan_present(const ush_font_set *fonts) {
    check_windowed_present_mode(fonts, USH_BACKEND_CPU, false);
    check_windowed_present_mode(fonts, USH_BACKEND_CPU, true);
    check_windowed_present_mode(fonts, USH_BACKEND_VULKAN, false);
    check_windowed_present_mode(fonts, USH_BACKEND_VULKAN, true);
    printf("OK: P0 #4 windowed CPU & offscreen-Vulkan checked presentation passed\n");
}

typedef struct p0_stall_gate {
    pthread_mutex_t mu;
    pthread_cond_t cv;
    bool entered;
    bool release;
    bool exited;
} p0_stall_gate;

static void p0_stall_gate_init(p0_stall_gate *g) {
    memset(g, 0, sizeof *g);
    assert(pthread_mutex_init(&g->mu, NULL) == 0);
    pthread_condattr_t attr;
    assert(pthread_condattr_init(&attr) == 0);
    (void)pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
    assert(pthread_cond_init(&g->cv, &attr) == 0);
    pthread_condattr_destroy(&attr);
}

static void p0_stall_gate_deinit(p0_stall_gate *g) {
    pthread_cond_destroy(&g->cv);
    pthread_mutex_destroy(&g->mu);
}

static int on_p0_stall_wait(void *ud, umber_target *target, uint32_t max_in_flight, uint64_t timeout_ns) {
    (void)target;
    (void)max_in_flight;
    (void)timeout_ns;
    p0_stall_gate *g = ud;
    pthread_mutex_lock(&g->mu);
    g->entered = true;
    pthread_cond_broadcast(&g->cv);
    struct timespec dl = deadline_from_now_ns(UINT64_C(5000000000));
    while (!g->release) {
        if (pthread_cond_timedwait(&g->cv, &g->mu, &dl) != 0) {
            break;
        }
    }
    g->exited = true;
    pthread_cond_broadcast(&g->cv);
    pthread_mutex_unlock(&g->mu);
    return 1;
}

static void wait_gate_entered(p0_stall_gate *g) {
    pthread_mutex_lock(&g->mu);
    struct timespec dl = deadline_from_now_ns(UINT64_C(5000000000));
    while (!g->entered) {
        assert(pthread_cond_timedwait(&g->cv, &g->mu, &dl) == 0);
    }
    pthread_mutex_unlock(&g->mu);
}

static void release_gate_and_wait_exit(p0_stall_gate *g) {
    pthread_mutex_lock(&g->mu);
    g->release = true;
    pthread_cond_broadcast(&g->cv);
    struct timespec dl = deadline_from_now_ns(UINT64_C(5000000000));
    while (!g->exited) {
        assert(pthread_cond_timedwait(&g->cv, &g->mu, &dl) == 0);
    }
    pthread_mutex_unlock(&g->mu);
}

typedef struct p0_cap_thread_args {
    ush_host *host;
    const umber_frame *frame;
    uint64_t timeout_ns;
    ush_status status;
    uint8_t *rgba;
    int w;
    int h;
} p0_cap_thread_args;

typedef struct p0_destroyed_signal {
    pthread_mutex_t mu;
    pthread_cond_t cv;
    bool done;
} p0_destroyed_signal;

static void p0_destroyed_signal_init(p0_destroyed_signal *s) {
    memset(s, 0, sizeof *s);
    assert(pthread_mutex_init(&s->mu, NULL) == 0);
    pthread_condattr_t attr;
    assert(pthread_condattr_init(&attr) == 0);
    (void)pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
    assert(pthread_cond_init(&s->cv, &attr) == 0);
    pthread_condattr_destroy(&attr);
}

static void p0_destroyed_signal_deinit(p0_destroyed_signal *s) {
    pthread_cond_destroy(&s->cv);
    pthread_mutex_destroy(&s->mu);
}

static void on_p0_host_destroyed(void *ud) {
    p0_destroyed_signal *s = ud;
    pthread_mutex_lock(&s->mu);
    s->done = true;
    pthread_cond_broadcast(&s->cv);
    pthread_mutex_unlock(&s->mu);
}

static void wait_host_destroyed(p0_destroyed_signal *s) {
    pthread_mutex_lock(&s->mu);
    struct timespec dl = deadline_from_now_ns(UINT64_C(5000000000));
    while (!s->done) {
        assert(pthread_cond_timedwait(&s->cv, &s->mu, &dl) == 0);
    }
    pthread_mutex_unlock(&s->mu);
}

static void *cap_thread_fn(void *arg) {
    p0_cap_thread_args *a = arg;
    a->status = ush_host_capture_rgba_timeout(a->host, a->frame, a->timeout_ns, &a->rgba, &a->w, &a->h);
    return NULL;
}

static void test_p0_5_bounded_wait_capture_close_and_studio(const ush_font_set *fonts) {
    ush_host_config vk_cfg = ush_host_config_default();
    vk_cfg.width = 128;
    vk_cfg.height = 96;
    vk_cfg.backend = USH_BACKEND_VULKAN;
    vk_cfg.offscreen = true;
    vk_cfg.use_render_thread = true;
    vk_cfg.faces = fonts->faces;
    vk_cfg.face_count = fonts->count;

    ush_host *h = NULL;
    assert(ush_host_open(&vk_cfg, &h) == USH_OK);

    /* Open shared Vulkan Studio window while worker is idle. */
    ush_studio_window_config scfg = ush_studio_window_config_default();
    scfg.width = 128;
    scfg.height = 96;
    scfg.host = h;
    scfg.offscreen = true;
    ush_studio_window *sw = NULL;
    assert(ush_studio_window_open(&scfg, &sw) == USH_OK);
    assert(ush_studio_window_is_vulkan(sw));

    /* Warm up Vulkan host with 1 presented frame, then stall the render worker via present-wait hook. */
    umber_frame frame = {.clear = ush_rgba_pack(40U, 120U, 200U, 255U)};
    assert(ush_host_submit_frame(h, &frame) == USH_OK);
    assert(ush_host_wait_idle(h) == USH_OK);

    p0_stall_gate gate;
    p0_stall_gate_init(&gate);
    ush_host_set_present_wait_hook(h, on_p0_stall_wait, &gate, UINT64_C(5000000000));

    assert(ush_host_submit_frame(h, &frame) == USH_OK);
    wait_gate_entered(&gate);

    /* 1. Bounded wait_idle_timeout returns USH_ERR_TIMEOUT promptly instead of deadlocking. */
    uint64_t t0 = ush_host_now_ns();
    assert(ush_host_wait_idle_timeout(h, UINT64_C(25000000)) == USH_ERR_TIMEOUT);
    uint64_t dt_ms = (ush_host_now_ns() - t0) / UINT64_C(1000000);
    assert(dt_ms >= 15U && dt_ms < 500U);

    /* 2. Bounded capture_rgba_timeout returns USH_ERR_TIMEOUT without racing Vulkan on caller thread. */
    uint8_t *rgba = NULL;
    int cw = 0;
    int ch = 0;
    t0 = ush_host_now_ns();
    assert(ush_host_capture_rgba_timeout(h, &frame, UINT64_C(25000000), &rgba, &cw, &ch) == USH_ERR_TIMEOUT);
    assert(rgba == NULL);
    dt_ms = (ush_host_now_ns() - t0) / UINT64_C(1000000);
    assert(dt_ms >= 15U && dt_ms < 500U);

    /* 3. Studio present, resize, fallback open, and close never deadlock when main worker is stalled. */
    t0 = ush_host_now_ns();
    assert(ush_studio_window_present(sw, &frame) == USH_ERR_TIMEOUT);
    dt_ms = (ush_host_now_ns() - t0) / UINT64_C(1000000);
    assert(dt_ms < 500U);

    SDL_Event rev = {.window = {.type = SDL_EVENT_WINDOW_RESIZED, .windowID = 0U, .data1 = 160, .data2 = 120}};
    bool sresized = false;
    t0 = ush_host_now_ns();
    assert(ush_studio_window_handle_event(sw, &rev, NULL, &sresized) && sresized);
    assert((ush_host_now_ns() - t0) / UINT64_C(1000000) < 500U);

    /* Opening a Studio window while main worker is stalled falls back cleanly to independent CPU. */
    ush_studio_window *sw_fb = NULL;
    t0 = ush_host_now_ns();
    assert(ush_studio_window_open(&scfg, &sw_fb) == USH_OK);
    assert((ush_host_now_ns() - t0) / UINT64_C(1000000) < 500U);
    assert(!ush_studio_window_is_vulkan(sw_fb));
    assert(ush_studio_window_present(sw_fb, &frame) == USH_OK);
    assert(ush_studio_window_presented_frames(sw_fb) == 1U);
    ush_studio_window_close(sw_fb);

    /* Closing shared Vulkan Studio window while main worker is stalled defers Vulkan teardown cleanly. */
    t0 = ush_host_now_ns();
    ush_studio_window_close(sw);
    assert((ush_host_now_ns() - t0) / UINT64_C(1000000) < 500U);

    /* 4. Pending capture cancels immediately on supersede and on hide with deterministic enqueue rendezvous. */
    uint64_t serial_before = ush_rt_capture_serial(h->rt);
    p0_cap_thread_args sup_args = {.host = h, .frame = &frame, .timeout_ns = UINT64_C(2000000000)};
    pthread_t sup_tid;
    assert(pthread_create(&sup_tid, NULL, cap_thread_fn, &sup_args) == 0);
    assert(ush_rt_wait_capture_serial(h->rt, serial_before + 1U, UINT64_C(5000000000)));
    /* Second capture supersedes the first pending capture immediately. */
    assert(ush_host_capture_rgba_timeout(h, &frame, UINT64_C(15000000), &rgba, &cw, &ch) == USH_ERR_TIMEOUT);
    assert(pthread_join(sup_tid, NULL) == 0);
    assert(sup_args.status == USH_ERR_UNAVAILABLE && sup_args.rgba == NULL);

    serial_before = ush_rt_capture_serial(h->rt);
    p0_cap_thread_args cargs = {.host = h, .frame = &frame, .timeout_ns = UINT64_C(2000000000)};
    pthread_t cap_tid;
    assert(pthread_create(&cap_tid, NULL, cap_thread_fn, &cargs) == 0);
    assert(ush_rt_wait_capture_serial(h->rt, serial_before + 1U, UINT64_C(5000000000)));
    t0 = ush_host_now_ns();
    SDL_Event hide_ev = {.window = {.type = SDL_EVENT_WINDOW_OCCLUDED}};
    assert(ush_host_observe_window_event(h, &hide_ev, NULL));
    assert(pthread_join(cap_tid, NULL) == 0);
    assert(cargs.status == USH_ERR_UNAVAILABLE && cargs.rgba == NULL);
    assert((ush_host_now_ns() - t0) / UINT64_C(1000000) < 500U);

    /* Release worker: deferred Studio target close drains cleanly and capture succeeds once exposed. */
    release_gate_and_wait_exit(&gate);
    ush_host_set_present_wait_hook(h, NULL, NULL, 0U);
    assert(ush_host_wait_idle(h) == USH_OK);

    SDL_Event show_ev = {.window = {.type = SDL_EVENT_WINDOW_EXPOSED}};
    assert(ush_host_observe_window_event(h, &show_ev, NULL));

    uint8_t green[8U * 8U * 4U];
    fill_solid_rgba(green, 8, 8, 30U, 225U, 70U, 255U);
    assert(ush_host_set_image(h, 42U, 8, 8, green) == USH_OK);
    umber_command cap_cmd = {
        .kind = UMBER_IMAGE,
        .x = 8.0f,
        .y = 8.0f,
        .w = 24.0f,
        .h = 24.0f,
        .colour = ush_rgba_pack(255U, 255U, 255U, 255U),
        .ref = 42U,
    };
    umber_frame cap_frame = {
        .commands = &cap_cmd,
        .count = 1U,
        .clear = ush_rgba_pack(10U, 10U, 10U, 255U),
    };
    assert(ush_host_capture_rgba(h, &cap_frame, &rgba, &cw, &ch) == USH_OK);
    assert(cw == 128 && ch == 96 && rgba != NULL);
    const uint8_t *gpx = rgba + ((size_t)16U * 128U + 16U) * 4U;
    assert(gpx[0] < 60U && gpx[1] > 200U && gpx[2] < 90U);
    free(rgba);
    rgba = NULL;

    /* Pre-submit skip during capture must NOT read stale retained pixels from the earlier capture. */
    atomic_store_explicit(&g_injected_flags, (uint32_t)UMBER_RECORD_SKIPPED, memory_order_release);
    atomic_store_explicit(&g_inject_draw_flags, true, memory_order_release);
    assert(ush_host_capture_rgba(h, &cap_frame, &rgba, &cw, &ch) == USH_ERR_UNAVAILABLE);
    assert(rgba == NULL);
    atomic_store_explicit(&g_inject_draw_flags, false, memory_order_release);

    ush_host_close(h);
    p0_stall_gate_deinit(&gate);

    /* 5. Bounded close without UAF when worker is stalled past close_timeout_ns. */
    ush_host_config cpu_cfg = vk_cfg;
    cpu_cfg.backend = USH_BACKEND_CPU;
    ush_host *stalled_h = NULL;
    assert(ush_host_open(&cpu_cfg, &stalled_h) == USH_OK);

    p0_stall_gate close_gate;
    p0_stall_gate_init(&close_gate);
    p0_destroyed_signal destroyed_sig;
    p0_destroyed_signal_init(&destroyed_sig);
    ush_host_set_present_wait_hook(stalled_h, on_p0_stall_wait, &close_gate, UINT64_C(5000000000));
    ush_host_set_destroyed_hook(stalled_h, on_p0_host_destroyed, &destroyed_sig);
    ush_host_set_close_timeout(stalled_h, UINT64_C(30000000));

    assert(ush_host_submit_frame(stalled_h, &frame) == USH_OK);
    wait_gate_entered(&close_gate);

    t0 = ush_host_now_ns();
    ush_host_close(stalled_h);
    dt_ms = (ush_host_now_ns() - t0) / UINT64_C(1000000);
    assert(dt_ms >= 20U && dt_ms < 500U);

    /* Release detached worker and wait deterministically for abandoned host cleanup. */
    release_gate_and_wait_exit(&close_gate);
    wait_host_destroyed(&destroyed_sig);
    p0_destroyed_signal_deinit(&destroyed_sig);
    p0_stall_gate_deinit(&close_gate);

    printf("OK: P0 #5 bounded wait/capture/close & Studio non-deadlock passed\n");
}

static bool on_p0_slow_blit(void *ud, SDL_Window *window, const uint8_t *rgba, int w, int h_px) {
    (void)window;
    (void)rgba;
    (void)w;
    (void)h_px;
    _Atomic int *calls = ud;
    atomic_fetch_add_explicit(calls, 1, memory_order_acq_rel);
    struct timespec ts = {.tv_sec = 0, .tv_nsec = 120000000L};
    nanosleep(&ts, NULL);
    return true;
}

static void test_p0_6_teardown_ordering_and_abandonment(const ush_font_set *fonts) {
    assert(SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "dummy", SDL_HINT_OVERRIDE));
    umber_frame frame = {.clear = ush_rgba_pack(40U, 90U, 140U, 255U)};

    /* 1. Abandoned windowed CPU host destroys SDL window/renderer immediately on owner thread. */
    ush_host_config cpu_cfg = ush_host_config_default();
    cpu_cfg.width = 64;
    cpu_cfg.height = 48;
    cpu_cfg.backend = USH_BACKEND_CPU;
    cpu_cfg.offscreen = false;
    cpu_cfg.use_render_thread = true;
    cpu_cfg.faces = fonts->faces;
    cpu_cfg.face_count = fonts->count;

    ush_host *ch = NULL;
    assert(ush_host_open(&cpu_cfg, &ch) == USH_OK);
    SDL_Window *cwin = ush_host_window(ch);
    assert(cwin != NULL);
    SDL_WindowID cwid = SDL_GetWindowID(cwin);
    assert(ush_host_submit_frame(ch, &frame) == USH_OK);
    assert(ush_host_wait_idle(ch) == USH_OK);
    assert(ush_host_present_pending(ch));
    assert(SDL_GetWindowFromID(cwid) == cwin && SDL_GetRenderer(cwin) != NULL);

    p0_stall_gate gate;
    p0_stall_gate_init(&gate);
    p0_destroyed_signal dsig;
    p0_destroyed_signal_init(&dsig);
    ush_host_set_present_wait_hook(ch, on_p0_stall_wait, &gate, UINT64_C(5000000000));
    ush_host_set_destroyed_hook(ch, on_p0_host_destroyed, &dsig);
    ush_host_set_close_timeout(ch, UINT64_C(15000000));

    assert(ush_host_submit_frame(ch, &frame) == USH_OK);
    wait_gate_entered(&gate);
    uint64_t t0 = ush_host_now_ns();
    ush_host_close(ch);
    assert((ush_host_now_ns() - t0) / UINT64_C(1000000) < 250U);
    assert(SDL_GetWindowFromID(cwid) == NULL);
    release_gate_and_wait_exit(&gate);
    wait_host_destroyed(&dsig);
    p0_destroyed_signal_deinit(&dsig);
    p0_stall_gate_deinit(&gate);

    /* 2. Idle threaded Vulkan host & Studio bound slow umber_target_close to worker within close timeout. */
    ush_host_config vk_cfg = ush_host_config_default();
    vk_cfg.width = 64;
    vk_cfg.height = 48;
    vk_cfg.backend = USH_BACKEND_VULKAN;
    vk_cfg.offscreen = true;
    vk_cfg.use_render_thread = true;
    vk_cfg.faces = fonts->faces;
    vk_cfg.face_count = fonts->count;

    ush_host *vh = NULL;
    assert(ush_host_open(&vk_cfg, &vh) == USH_OK);
    ush_host_set_close_timeout(vh, UINT64_C(15000000));

    ush_studio_window_config scfg = ush_studio_window_config_default();
    scfg.width = 64;
    scfg.height = 48;
    scfg.host = vh;
    scfg.offscreen = true;
    ush_studio_window *sw = NULL;
    assert(ush_studio_window_open(&scfg, &sw) == USH_OK);
    assert(ush_studio_window_is_vulkan(sw));

    pthread_t main_tid = pthread_self();
    atomic_store_explicit(&g_record_close_tid, true, memory_order_release);
    atomic_store_explicit(&g_target_close_delay_ns, UINT64_C(90000000), memory_order_release);

    t0 = ush_host_now_ns();
    ush_studio_window_close(sw);
    uint64_t studio_close_ms = (ush_host_now_ns() - t0) / UINT64_C(1000000);
    assert(studio_close_ms < 70U);
    assert(ush_host_wait_idle(vh) == USH_OK);
    assert(pthread_equal(g_last_target_close_tid, main_tid) == 0);

    /* 3. Deferred external Vulkan close tears down Vulkan target strictly before SDL_DestroyWindow. */
    atomic_store_explicit(&g_target_close_delay_ns, 0U, memory_order_release);
    p0_stall_gate ord_gate;
    p0_stall_gate_init(&ord_gate);
    ush_host_set_present_wait_hook(vh, on_p0_stall_wait, &ord_gate, UINT64_C(5000000000));
    assert(ush_host_submit_frame(vh, &frame) == USH_OK);
    wait_gate_entered(&ord_gate);

    assert(SDL_InitSubSystem(SDL_INIT_VIDEO));
    SDL_Window *ext_win = SDL_CreateWindow("ext-vk-order", 64, 48, 0);
    assert(ext_win != NULL);
    SDL_WindowID ext_wid = SDL_GetWindowID(ext_win);
    char why[128] = "";
    umber_target *ext_target = umber_offscreen_target(ush_host_vk_backend(vh), 64, 48, why, sizeof why);
    assert(ext_target != NULL);
    ush_rt_ext_vk_handle *prep = ush_rt_prepare_external_vk_close();
    assert(prep != NULL);

    uint64_t tc_before = atomic_load_explicit(&g_target_close_calls, memory_order_acquire);
    uint64_t dw_before = atomic_load_explicit(&g_sdl_destroy_win_calls, memory_order_acquire);
    bool handed_off = false;
    assert(ush_rt_close_external_vk_bounded(vh->rt, prep, ext_target, NULL, ext_win, false, true, UINT64_C(15000000),
                                            &handed_off));
    assert(handed_off);
    assert(atomic_load_explicit(&g_target_close_calls, memory_order_acquire) == tc_before);
    assert(atomic_load_explicit(&g_sdl_destroy_win_calls, memory_order_acquire) == dw_before);

    release_gate_and_wait_exit(&ord_gate);
    ush_host_set_present_wait_hook(vh, NULL, NULL, 0U);
    assert(ush_host_wait_idle(vh) == USH_OK);
    assert(atomic_load_explicit(&g_target_close_calls, memory_order_acquire) == tc_before + 1U);
    assert(atomic_load_explicit(&g_sdl_destroy_win_calls, memory_order_acquire) == dw_before + 1U);
    assert(atomic_load_explicit(&g_last_target_close_seq, memory_order_acquire) <
           atomic_load_explicit(&g_last_sdl_destroy_win_seq, memory_order_acquire));
    assert(SDL_GetWindowFromID(ext_wid) == NULL);
    p0_stall_gate_deinit(&ord_gate);

    /* Close idle Vulkan host with slow target close: bounded on UI thread and closes on worker. */
    p0_destroyed_signal vdsig;
    p0_destroyed_signal_init(&vdsig);
    ush_host_set_destroyed_hook(vh, on_p0_host_destroyed, &vdsig);
    atomic_store_explicit(&g_target_close_delay_ns, UINT64_C(90000000), memory_order_release);
    t0 = ush_host_now_ns();
    ush_host_close(vh);
    uint64_t host_close_ms = (ush_host_now_ns() - t0) / UINT64_C(1000000);
    assert(host_close_ms < 70U);
    wait_host_destroyed(&vdsig);
    assert(pthread_equal(g_last_target_close_tid, main_tid) == 0);
    atomic_store_explicit(&g_target_close_delay_ns, 0U, memory_order_release);
    atomic_store_explicit(&g_record_close_tid, false, memory_order_release);
    p0_destroyed_signal_deinit(&vdsig);
}

static void test_p0_7_staging_deadlines_and_captures(const ush_font_set *fonts) {
    assert(SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "dummy", SDL_HINT_OVERRIDE));
    reset_sdl_overrides();
    umber_frame frame = {.clear = ush_rgba_pack(60U, 120U, 180U, 255U)};

    /* 1. Staged pixels do not cross resize or hide/show, and timed wait_idle skips slow UI blit. */
    ush_host_config cfg = ush_host_config_default();
    cfg.width = 64;
    cfg.height = 48;
    cfg.backend = USH_BACKEND_CPU;
    cfg.offscreen = false;
    cfg.use_render_thread = true;
    cfg.faces = fonts->faces;
    cfg.face_count = fonts->count;

    ush_host *h = NULL;
    assert(ush_host_open(&cfg, &h) == USH_OK);

    assert(ush_host_submit_frame(h, &frame) == USH_OK);
    assert(ush_host_wait_idle(h) == USH_OK);

    /* Timed wait_idle with slow blit hook must NOT run synchronous presentation. */
    _Atomic int slow_calls = 0;
    ush_host_set_present_blit_hook(h, on_p0_slow_blit, &slow_calls);
    uint64_t t0 = ush_host_now_ns();
    assert(ush_host_wait_idle_timeout(h, UINT64_C(1000000)) == USH_OK);
    assert((ush_host_now_ns() - t0) / UINT64_C(1000000) < 40U);
    assert(atomic_load_explicit(&slow_calls, memory_order_acquire) == 0);

    /* Resize before UI drain discards 64x48 staged pixels on begin_frame. */
    p0_blit_probe bp = {.owner_tid = pthread_self(), .return_ok = true};
    ush_host_set_present_blit_hook(h, on_p0_blit, &bp);
    assert(ush_host_resize(h, 96, 72) == USH_OK);
    ush_geometry_snapshot g = {0};
    assert(ush_host_begin_frame(h, &g));
    assert(g.pixel_w == 96 && g.pixel_h == 72 && bp.calls == 0);

    /* Hide + show while CPU draw is in-flight discards the pre-hide staged frame after restore. */
    p0_cpu_draw_gate cgate = {0};
    assert(pthread_mutex_init(&cgate.mu, NULL) == 0);
    pthread_condattr_t cattr;
    assert(pthread_condattr_init(&cattr) == 0);
    (void)pthread_condattr_setclock(&cattr, CLOCK_MONOTONIC);
    assert(pthread_cond_init(&cgate.cv, &cattr) == 0);
    pthread_condattr_destroy(&cattr);
    cgate.active = true;
    g_cpu_draw_gate = &cgate;

    assert(ush_host_submit_frame_for_geometry(h, &frame, &g) == USH_OK);
    pthread_mutex_lock(&cgate.mu);
    struct timespec dl = deadline_from_now_ns(UINT64_C(5000000000));
    while (!cgate.entered) {
        assert(pthread_cond_timedwait(&cgate.cv, &cgate.mu, &dl) == 0);
    }
    pthread_mutex_unlock(&cgate.mu);

    atomic_store_explicit(&g_fake_flags, (uint64_t)SDL_WINDOW_HIDDEN, memory_order_release);
    atomic_store_explicit(&g_override_flags, true, memory_order_release);
    assert(!ush_host_begin_frame(h, &g));
    atomic_store_explicit(&g_fake_flags, 0U, memory_order_release);
    assert(ush_host_begin_frame(h, &g));

    pthread_mutex_lock(&cgate.mu);
    cgate.release = true;
    pthread_cond_broadcast(&cgate.cv);
    pthread_mutex_unlock(&cgate.mu);
    assert(ush_host_wait_idle(h) == USH_OK);
    g_cpu_draw_gate = NULL;
    assert(!ush_host_present_pending(h));
    assert(bp.calls == 0);
    reset_sdl_overrides();

    /* 2. Six timed-out captures behind a stalled worker retain 0 queued items and 0 live requests. */
    p0_stall_gate sgate;
    p0_stall_gate_init(&sgate);
    ush_host_set_present_wait_hook(h, on_p0_stall_wait, &sgate, UINT64_C(5000000000));
    assert(ush_host_submit_frame(h, &frame) == USH_OK);
    wait_gate_entered(&sgate);

    for (int i = 0; i < 6; i++) {
        uint8_t *rgba = NULL;
        int cw = 0;
        int ch = 0;
        assert(ush_host_capture_rgba_timeout(h, &frame, UINT64_C(1000000), &rgba, &cw, &ch) == USH_ERR_TIMEOUT);
        assert(rgba == NULL);
    }
    assert(ush_rt_live_capture_count(h->rt) == 0U);
    assert(ush_rt_queued_capture_count(h->rt) == 0U);

    /* 3. Background capture never calls SDL_GetWindowFlags off owner thread, and close retains sync storage. */
    g_flag_owner_tid = pthread_self();
    atomic_store_explicit(&g_non_owner_flag_calls, 0U, memory_order_release);
    atomic_store_explicit(&g_track_flag_owner, true, memory_order_release);
    uint64_t ser = ush_rt_capture_serial(h->rt);
    p0_cap_thread_args bg_args = {.host = h, .frame = &frame, .timeout_ns = UINT64_C(2000000000)};
    pthread_t bg_tid;
    assert(pthread_create(&bg_tid, NULL, cap_thread_fn, &bg_args) == 0);
    assert(ush_rt_wait_capture_serial(h->rt, ser + 1U, UINT64_C(5000000000)));
    assert(atomic_load_explicit(&g_non_owner_flag_calls, memory_order_acquire) == 0U);

    release_gate_and_wait_exit(&sgate);
    ush_host_set_present_wait_hook(h, NULL, NULL, 0U);
    assert(pthread_join(bg_tid, NULL) == 0);
    assert(bg_args.status == USH_OK && bg_args.rgba != NULL);
    free(bg_args.rgba);
    atomic_store_explicit(&g_track_flag_owner, false, memory_order_release);
    p0_stall_gate_deinit(&sgate);

    /* 4. Running capture A superseded by capture B wakes A immediately instead of waiting for 2 s timeout. */
    cgate.active = true;
    cgate.entered = false;
    cgate.release = false;
    g_cpu_draw_gate = &cgate;

    p0_cap_thread_args cap_a = {.host = h, .frame = &frame, .timeout_ns = UINT64_C(2000000000)};
    pthread_t tid_a;
    assert(pthread_create(&tid_a, NULL, cap_thread_fn, &cap_a) == 0);
    pthread_mutex_lock(&cgate.mu);
    dl = deadline_from_now_ns(UINT64_C(5000000000));
    while (!cgate.entered) {
        assert(pthread_cond_timedwait(&cgate.cv, &cgate.mu, &dl) == 0);
    }
    pthread_mutex_unlock(&cgate.mu);

    t0 = ush_host_now_ns();
    uint8_t *rgba_b = NULL;
    int bw = 0;
    int bh = 0;
    assert(ush_host_capture_rgba_timeout(h, &frame, UINT64_C(5000000), &rgba_b, &bw, &bh) == USH_ERR_TIMEOUT);
    assert(pthread_join(tid_a, NULL) == 0);
    assert((ush_host_now_ns() - t0) / UINT64_C(1000000) < 300U);
    assert(cap_a.status == USH_ERR_UNAVAILABLE && cap_a.rgba == NULL);

    pthread_mutex_lock(&cgate.mu);
    cgate.release = true;
    pthread_cond_broadcast(&cgate.cv);
    pthread_mutex_unlock(&cgate.mu);
    assert(ush_host_wait_idle(h) == USH_OK);
    g_cpu_draw_gate = NULL;
    assert(ush_rt_live_capture_count(h->rt) == 0U);
    pthread_cond_destroy(&cgate.cv);
    pthread_mutex_destroy(&cgate.mu);

    /* 4b. Allowed order: capture completes successfully before host close. */
    p0_stall_gate ok_gate;
    p0_stall_gate_init(&ok_gate);
    ush_host_set_present_wait_hook(h, on_p0_stall_wait, &ok_gate, UINT64_C(5000000000));
    assert(ush_host_submit_frame(h, &frame) == USH_OK);
    wait_gate_entered(&ok_gate);
    ser = ush_rt_capture_serial(h->rt);
    p0_cap_thread_args ok_cap = {.host = h, .frame = &frame, .timeout_ns = UINT64_C(2000000000)};
    pthread_t ok_tid;
    assert(pthread_create(&ok_tid, NULL, cap_thread_fn, &ok_cap) == 0);
    assert(ush_rt_wait_capture_serial(h->rt, ser + 1U, UINT64_C(5000000000)));
    assert(ush_rt_ref_count(h->rt) == 3U);
    release_gate_and_wait_exit(&ok_gate);
    ush_host_set_present_wait_hook(h, NULL, NULL, 0U);
    assert(ush_host_wait_idle(h) == USH_OK);
    assert(pthread_join(ok_tid, NULL) == 0);
    assert(ok_cap.status == USH_OK && ok_cap.rgba != NULL);
    free(ok_cap.rgba);
    assert(ush_rt_ref_count(h->rt) == 2U);
    p0_stall_gate_deinit(&ok_gate);

    /* 4c. Deterministic cancellation: hold worker across close, verify cancel before release + destroy rendezvous. */
    p0_stall_gate cclose_gate;
    p0_stall_gate_init(&cclose_gate);
    p0_destroyed_signal cclose_dsig;
    p0_destroyed_signal_init(&cclose_dsig);
    ush_host_set_present_wait_hook(h, on_p0_stall_wait, &cclose_gate, UINT64_C(5000000000));
    ush_host_set_destroyed_hook(h, on_p0_host_destroyed, &cclose_dsig);
    ush_host_set_close_timeout(h, UINT64_C(15000000));
    assert(ush_host_submit_frame(h, &frame) == USH_OK);
    wait_gate_entered(&cclose_gate);
    ser = ush_rt_capture_serial(h->rt);
    p0_cap_thread_args close_cap = {.host = h, .frame = &frame, .timeout_ns = UINT64_C(2000000000)};
    pthread_t ccap_tid;
    assert(pthread_create(&ccap_tid, NULL, cap_thread_fn, &close_cap) == 0);
    assert(ush_rt_wait_capture_serial(h->rt, ser + 1U, UINT64_C(5000000000)));
    ush_host_close(h);
    assert(pthread_join(ccap_tid, NULL) == 0);
    assert(close_cap.status == USH_ERR_UNAVAILABLE && close_cap.rgba == NULL);
    release_gate_and_wait_exit(&cclose_gate);
    wait_host_destroyed(&cclose_dsig);
    p0_destroyed_signal_deinit(&cclose_dsig);
    p0_stall_gate_deinit(&cclose_gate);

    /* 5. Nonthreaded capture_rgba_timeout rejects unsupported timed mode immediately. */
    cfg.use_render_thread = false;
    cfg.offscreen = true;
    assert(ush_host_open(&cfg, &h) == USH_OK);
    uint8_t *srgba = NULL;
    int sw_px = 0;
    int sh_px = 0;
    assert(ush_host_capture_rgba_timeout(h, &frame, UINT64_C(1000000), &srgba, &sw_px, &sh_px) == USH_ERR_UNAVAILABLE);
    assert(srgba == NULL);
    assert(ush_host_capture_rgba(h, &frame, &srgba, &sw_px, &sh_px) == USH_OK && srgba != NULL);
    free(srgba);
    ush_host_close(h);
}

static void test_p0_8_fifo_reset_render_and_errors(const ush_font_set *fonts) {
    assert(SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "dummy", SDL_HINT_OVERRIDE));
    umber_frame frame = {.clear = ush_rgba_pack(80U, 100U, 120U, 255U)};

    /* 1. Device recovery mid-draw commits new WSI record at post-reset head, and policy epoch flushes FIFO. */
    ush_host_config vk_cfg = ush_host_config_default();
    vk_cfg.width = 64;
    vk_cfg.height = 48;
    vk_cfg.backend = USH_BACKEND_VULKAN;
    vk_cfg.offscreen = true;
    vk_cfg.enable_governor = true;
    vk_cfg.faces = fonts->faces;
    vk_cfg.face_count = fonts->count;

    ush_host *vh = NULL;
    assert(ush_host_open(&vk_cfg, &vh) == USH_OK);
    vh->wsi_direct = true;
    uint64_t dev_gen = vh->device_generation;
    umber_record r0 = {.frame = 501U, .lenses = 1U};
    assert(ush_host_enqueue_pending_record(vh, &r0, 1U, vh->policy_epoch, dev_gen));
    assert(vh->pending_head == 0 && vh->pending_count == 1);

    p0_poll_script script = {.phase = 0};
    ush_host_set_poll_record_hook(vh, on_p0_poll, &script);
    atomic_store_explicit(&g_fake_dev_gen, dev_gen, memory_order_release);
    atomic_store_explicit(&g_fake_backend_lost, false, memory_order_release);
    atomic_store_explicit(&g_override_backend_info, true, memory_order_release);
    atomic_store_explicit(&g_bump_dev_gen_on_draw, true, memory_order_release);
    atomic_store_explicit(&g_injected_flags, 0U, memory_order_release);
    atomic_store_explicit(&g_injected_draw_frame, 777U, memory_order_release);
    atomic_store_explicit(&g_inject_draw_flags, true, memory_order_release);
    atomic_store_explicit(&g_force_wsi_presented, true, memory_order_release);

    ush_draw_outcome dout = {0};
    ush_host_draw_frame_exec(vh, &frame, 0U, NULL, &dout);
    assert(dout.ok && dout.presented);
    assert(vh->pending_head == 0 && vh->pending_count == 1);
    assert(vh->pending_records[0].valid && vh->pending_records[0].record.frame == 777U);
    assert(vh->pending_records[0].device_generation == dev_gen + 1U);
    assert(!vh->pending_records[1].valid);

    atomic_store_explicit(&g_force_wsi_presented, false, memory_order_release);
    atomic_store_explicit(&g_inject_draw_flags, false, memory_order_release);
    atomic_store_explicit(&g_injected_draw_frame, 0U, memory_order_release);
    atomic_store_explicit(&g_override_backend_info, false, memory_order_release);

    /* Policy epoch change flushes old FIFO entries even when gpu_timing remains enabled. */
    ush_host_set_gpu_timing_enabled(vh, true);
    assert(vh->pending_count == 1);
    ush_host_set_governor_enabled(vh, false);
    assert(vh->pending_count == 0);
    vh->device_generation = dev_gen;
    ush_host_set_governor_enabled(vh, true);
    umber_record r_new = {.frame = 104U, .lenses = 1U};
    assert(ush_host_enqueue_pending_record(vh, &r_new, 1U, vh->policy_epoch, vh->device_generation));
    script.polled_count = 0;
    uint64_t polled_gpu = 0U;
    ush_host_poll_pending_records(vh, &polled_gpu, NULL);
    assert(script.polled_count == 1 && script.polled_frames[0] == 104U && polled_gpu == UINT64_C(3000000));
    ush_host_set_poll_record_hook(vh, NULL, NULL);
    vh->wsi_direct = false;
    ush_host_close(vh);

    /* 2. SDL_EVENT_RENDER_DEVICE_RESET and SDL_EVENT_RENDER_DEVICE_LOST recreate invalid textures/renderer. */
    ush_host_config win_cfg = ush_host_config_default();
    win_cfg.width = 64;
    win_cfg.height = 48;
    win_cfg.backend = USH_BACKEND_CPU;
    win_cfg.offscreen = false;
    win_cfg.use_render_thread = false;
    win_cfg.faces = fonts->faces;
    win_cfg.face_count = fonts->count;

    ush_host *wh = NULL;
    assert(ush_host_open(&win_cfg, &wh) == USH_OK);
    SDL_WindowID wid = SDL_GetWindowID(ush_host_window(wh));
    uint64_t tc0 = atomic_load_explicit(&g_tex_create_calls, memory_order_acquire);
    assert(ush_host_submit_frame(wh, &frame) == USH_OK);
    ush_host_stats wst = {0};
    ush_host_stats_get(wh, &wst);
    assert(wst.presented_frames == 1U);
    assert(atomic_load_explicit(&g_tex_create_calls, memory_order_acquire) == tc0 + 1U);

    atomic_store_explicit(&g_invalid_upto_tex_seq, tc0 + 1U, memory_order_release);
    SDL_Event reset_ev = {.render = {.type = SDL_EVENT_RENDER_DEVICE_RESET, .windowID = wid}};
    bool needs_redraw = false;
    assert(ush_host_observe_window_event(wh, &reset_ev, &needs_redraw) && needs_redraw);
    assert(ush_host_submit_frame(wh, &frame) == USH_OK);
    ush_host_stats_get(wh, &wst);
    assert(wst.presented_frames == 2U);
    assert(atomic_load_explicit(&g_tex_create_calls, memory_order_acquire) == tc0 + 2U);

    /* Runtime texture invalidation without prior event also recovers by recreating the texture once. */
    atomic_store_explicit(&g_invalid_upto_tex_seq, tc0 + 2U, memory_order_release);
    assert(ush_host_submit_frame(wh, &frame) == USH_OK);
    ush_host_stats_get(wh, &wst);
    assert(wst.presented_frames == 3U);
    assert(atomic_load_explicit(&g_tex_create_calls, memory_order_acquire) == tc0 + 3U);
    atomic_store_explicit(&g_invalid_upto_tex_seq, 0U, memory_order_release);

    SDL_Event lost_ev = {.render = {.type = SDL_EVENT_RENDER_DEVICE_LOST, .windowID = wid}};
    needs_redraw = false;
    assert(ush_host_observe_window_event(wh, &lost_ev, &needs_redraw) && needs_redraw);
    assert(ush_host_submit_frame(wh, &frame) == USH_OK);
    ush_host_stats_get(wh, &wst);
    assert(wst.presented_frames == 4U);
    ush_host_close(wh);

    /* 3. Windowed Vulkan open fails cleanly if SDL_CreateWindow returns NULL. */
    ush_host_config bad_vk = vk_cfg;
    bad_vk.offscreen = false;
    atomic_store_explicit(&g_fail_create_window, true, memory_order_release);
    ush_host *bad_h = NULL;
    assert(ush_host_open(&bad_vk, &bad_h) == USH_ERR_UNAVAILABLE && bad_h == NULL);
    atomic_store_explicit(&g_fail_create_window, false, memory_order_release);

    /* 4. Terminal resize failure populates backend_lost (sync & threaded), and latched failure stops extra wakes. */
    vk_cfg.use_render_thread = true;
    assert(ush_host_open(&vk_cfg, &vh) == USH_OK);
    atomic_store_explicit(&g_fail_target_resize, true, memory_order_release);
    atomic_store_explicit(&g_fake_backend_lost, true, memory_order_release);
    atomic_store_explicit(&g_fake_dev_gen, 0U, memory_order_release);
    atomic_store_explicit(&g_override_backend_info, true, memory_order_release);

    assert(ush_host_resize(vh, 96, 72) == USH_OK);
    assert(ush_host_submit_frame(vh, &frame) == USH_OK);
    assert(ush_host_wait_idle(vh) == USH_OK);
    bool blost = false;
    bool slost = false;
    char errbuf[128] = "";
    assert(ush_host_take_worker_failure(vh, errbuf, sizeof errbuf, &blost, &slost) && blost);
    assert(ush_host_submit_frame(vh, &frame) == USH_ERR_UNAVAILABLE);
    ush_host_close(vh);

    vk_cfg.use_render_thread = false;
    assert(ush_host_open(&vk_cfg, &vh) == USH_OK);
    assert(ush_host_resize(vh, 96, 72) == USH_OK);
    assert(ush_host_submit_frame(vh, &frame) == USH_ERR_UNAVAILABLE);
    blost = false;
    assert(ush_host_take_worker_failure(vh, errbuf, sizeof errbuf, &blost, &slost) && blost);
    atomic_store_explicit(&g_fail_target_resize, false, memory_order_release);
    atomic_store_explicit(&g_override_backend_info, false, memory_order_release);
    ush_host_close(vh);

    /* Latched worker_failed executes one failing draw and emits one wake across multiple submits. */
    ush_host_config fail_cfg = win_cfg;
    fail_cfg.offscreen = true;
    fail_cfg.use_render_thread = true;
    ush_host *fh = NULL;
    assert(ush_host_open(&fail_cfg, &fh) == USH_OK);
    p0_wake_probe fwp = {0};
    atomic_init(&fwp.calls, 0U);
    ush_host_set_wake_callback(fh, on_p0_wake, &fwp);
    p0_skip_probe fsp = {.skips_before_ok = 0, .fail_fatally = true};
    atomic_init(&fsp.calls, 0);
    ush_host_set_draw_exec_hook(fh, on_p0_skip_draw, &fsp);
    (void)ush_host_submit_frame(fh, &frame);
    assert(ush_host_wait_idle(fh) == USH_OK);
    assert(ush_host_submit_frame(fh, &frame) == USH_ERR_UNAVAILABLE);
    assert(ush_host_submit_frame(fh, &frame) == USH_ERR_UNAVAILABLE);
    assert(atomic_load_explicit(&fsp.calls, memory_order_acquire) == 1);
    assert(atomic_load_explicit(&fwp.calls, memory_order_acquire) == 1U);
    ush_host_close(fh);

    /* 5. Studio deferred Vulkan resize failure returns USH_ERR_UNAVAILABLE without drawing at old extent. */
    assert(ush_host_open(&vk_cfg, &vh) == USH_OK);
    ush_studio_window_config scfg = ush_studio_window_config_default();
    scfg.width = 64;
    scfg.height = 48;
    scfg.host = vh;
    scfg.offscreen = true;
    ush_studio_window *sw = NULL;
    assert(ush_studio_window_open(&scfg, &sw) == USH_OK);
    assert(ush_studio_window_is_vulkan(sw));

    atomic_store_explicit(&g_fail_target_resize, true, memory_order_release);
    SDL_Event rev = {.window = {.type = SDL_EVENT_WINDOW_RESIZED, .windowID = 0U, .data1 = 96, .data2 = 72}};
    assert(ush_studio_window_handle_event(sw, &rev, NULL, NULL));
    uint64_t draws_before = atomic_load_explicit(&g_umber_draw_calls, memory_order_acquire);
    assert(ush_studio_window_present(sw, &frame) == USH_ERR_UNAVAILABLE);
    assert(atomic_load_explicit(&g_umber_draw_calls, memory_order_acquire) == draws_before);
    assert(ush_studio_window_presented_frames(sw) == 0U);

    atomic_store_explicit(&g_fail_target_resize, false, memory_order_release);
    assert(ush_studio_window_present(sw, &frame) == USH_OK);
    assert(ush_studio_window_presented_frames(sw) == 1U);
    ush_studio_window_close(sw);
    ush_host_close(vh);

    printf("OK: P0 #6-#8 teardown, staging, capture, FIFO, reset, and error regressions passed\n");
}

typedef struct p0_extent_race_args {
    ush_host *host;
    const umber_frame *frame;
    _Atomic bool stop;
    _Atomic uint64_t ok_count;
} p0_extent_race_args;

static void *extent_race_cap_fn(void *arg) {
    p0_extent_race_args *a = arg;
    while (!atomic_load_explicit(&a->stop, memory_order_acquire)) {
        uint8_t *rgba = NULL;
        int w = 0;
        int h_px = 0;
        ush_status st = ush_host_capture_rgba_timeout(a->host, a->frame, UINT64_C(200000000), &rgba, &w, &h_px);
        if (st == USH_OK) {
            assert((w == 64 && h_px == 48) || (w == 96 && h_px == 72));
            free(rgba);
            atomic_fetch_add_explicit(&a->ok_count, UINT64_C(1), memory_order_acq_rel);
        }
    }
    return NULL;
}

static void test_p0_9_round2_regressions(const ush_font_set *fonts) {
    assert(SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "dummy", SDL_HINT_OVERRIDE));
    reset_sdl_overrides();
    umber_frame frame = {.clear = ush_rgba_pack(40U, 140U, 200U, 255U)};

    /* 1. Rejected SDL_RunOnMainThread retains abandoned WSI windows until owner-thread cleanup drains them. */
    ush_host_config vk_cfg = ush_host_config_default();
    vk_cfg.width = 64;
    vk_cfg.height = 48;
    vk_cfg.backend = USH_BACKEND_VULKAN;
    vk_cfg.offscreen = true;
    vk_cfg.use_render_thread = true;
    vk_cfg.faces = fonts->faces;
    vk_cfg.face_count = fonts->count;

    ush_host *vh = NULL;
    assert(ush_host_open(&vk_cfg, &vh) == USH_OK);
    assert(SDL_InitSubSystem(SDL_INIT_VIDEO));
    assert(SDL_InitSubSystem(SDL_INIT_VIDEO));
    SDL_Window *host_win = SDL_CreateWindow("abandoned-host-wsi", 64, 48, 0);
    SDL_Window *ext_win = SDL_CreateWindow("abandoned-studio-wsi", 64, 48, 0);
    assert(host_win != NULL && ext_win != NULL);
    SDL_WindowID host_wid = SDL_GetWindowID(host_win);
    SDL_WindowID ext_wid = SDL_GetWindowID(ext_win);
    vh->window = host_win;
    vh->sdl_video_inited = true;
    vh->wsi_direct = true;
    vh->wsi_teardown = calloc(1U, sizeof *vh->wsi_teardown);
    assert(vh->wsi_teardown != NULL);

    p0_stall_gate rej_gate;
    p0_stall_gate_init(&rej_gate);
    p0_destroyed_signal rej_dsig;
    p0_destroyed_signal_init(&rej_dsig);
    ush_host_set_present_wait_hook(vh, on_p0_stall_wait, &rej_gate, UINT64_C(5000000000));
    ush_host_set_destroyed_hook(vh, on_p0_host_destroyed, &rej_dsig);
    ush_host_set_close_timeout(vh, UINT64_C(15000000));
    assert(ush_host_submit_frame(vh, &frame) == USH_OK);
    wait_gate_entered(&rej_gate);

    char why[128] = "";
    umber_target *ext_target = umber_offscreen_target(ush_host_vk_backend(vh), 64, 48, why, sizeof why);
    assert(ext_target != NULL);
    ush_rt_ext_vk_handle *prep = ush_rt_prepare_external_vk_close();
    assert(prep != NULL);
    bool handed_off = false;
    assert(ush_rt_close_external_vk_bounded(vh->rt, prep, ext_target, NULL, ext_win, false, true, UINT64_C(15000000),
                                            &handed_off));
    assert(handed_off);

    uint64_t tc0 = atomic_load_explicit(&g_target_close_calls, memory_order_acquire);
    uint64_t dw0 = atomic_load_explicit(&g_sdl_destroy_win_calls, memory_order_acquire);
    atomic_store_explicit(&g_fail_run_on_main_thread, true, memory_order_release);
    ush_host_close(vh);
    release_gate_and_wait_exit(&rej_gate);
    wait_host_destroyed(&rej_dsig);
    assert(atomic_load_explicit(&g_target_close_calls, memory_order_acquire) == tc0 + 2U);
    assert(atomic_load_explicit(&g_sdl_destroy_win_calls, memory_order_acquire) == dw0);
    assert(SDL_GetWindowFromID(host_wid) == host_win && SDL_GetWindowFromID(ext_wid) == ext_win);
    assert(SDL_WasInit(SDL_INIT_VIDEO) != 0U);

    /* Owner-thread event loop / host drain reclaims both retained windows and releases SDL video. */
    atomic_store_explicit(&g_fail_run_on_main_thread, false, memory_order_release);
    ush_event_queue drain_q = {0};
    SDL_Event drain_ev = {0};
    (void)ush_event_poll_coalesced(&drain_q, &drain_ev);
    assert(atomic_load_explicit(&g_sdl_destroy_win_calls, memory_order_acquire) == dw0 + 2U);
    assert(SDL_GetWindowFromID(host_wid) == NULL && SDL_GetWindowFromID(ext_wid) == NULL);
    assert(SDL_WasInit(SDL_INIT_VIDEO) == 0U);
    p0_destroyed_signal_deinit(&rej_dsig);
    p0_stall_gate_deinit(&rej_gate);

    /* 2. Tracked WSI frame enqueue preserves Umber's last visible record for umber_finish(core, NULL). */
    vk_cfg.use_render_thread = false;
    vk_cfg.enable_governor = false;
    assert(ush_host_open(&vk_cfg, &vh) == USH_OK);
    ush_host_set_gpu_timing_enabled(vh, true);
    vh->wsi_direct = true;
    atomic_store_explicit(&g_force_wsi_presented, true, memory_order_release);
    ush_draw_outcome wout = {0};
    ush_host_draw_frame_exec(vh, &frame, 0U, NULL, &wout);
    assert(wout.ok && wout.presented);
    assert(vh->pending_count == 1 && vh->pending_records[vh->pending_head].valid);
    assert(umber_finish(ush_host_vk_core(vh), NULL) == 1);
    atomic_store_explicit(&g_force_wsi_presented, false, memory_order_release);
    vh->wsi_direct = false;
    ush_host_close(vh);

    /* 3. Coherent geometry snapshot prevents torn extents during concurrent resize and capture, and pre-expired
     * capture deadline aborts before submitting work. */
    ush_host_config cpu_cfg = ush_host_config_default();
    cpu_cfg.width = 64;
    cpu_cfg.height = 48;
    cpu_cfg.backend = USH_BACKEND_CPU;
    cpu_cfg.offscreen = true;
    cpu_cfg.use_render_thread = true;
    cpu_cfg.faces = fonts->faces;
    cpu_cfg.face_count = fonts->count;

    ush_host *ch = NULL;
    assert(ush_host_open(&cpu_cfg, &ch) == USH_OK);
    uint64_t ser0 = ush_rt_capture_serial(ch->rt);
    uint8_t *exp_rgba = NULL;
    int exp_w = 0;
    int exp_h = 0;
    assert(ush_host_capture_rgba_timeout(ch, &frame, 0U, &exp_rgba, &exp_w, &exp_h) == USH_ERR_TIMEOUT);
    assert(exp_rgba == NULL && ush_rt_capture_serial(ch->rt) == ser0);
    struct timespec past_dl = {0};
    clock_gettime(CLOCK_MONOTONIC, &past_dl);
    if (past_dl.tv_sec > 0) {
        past_dl.tv_sec -= 1;
    }
    assert(ush_rt_capture_rgba(ch->rt, &frame, UINT64_C(10000000), &past_dl, NULL, &exp_rgba, &exp_w, &exp_h) ==
           USH_ERR_TIMEOUT);
    assert(exp_rgba == NULL && ush_rt_capture_serial(ch->rt) == ser0 && ush_rt_ref_count(ch->rt) == 2U);

    p0_extent_race_args race = {.host = ch, .frame = &frame};
    atomic_init(&race.stop, false);
    atomic_init(&race.ok_count, 0U);
    pthread_t race_tid;
    assert(pthread_create(&race_tid, NULL, extent_race_cap_fn, &race) == 0);
    for (int i = 0; i < 60; i++) {
        assert(ush_host_resize(ch, (i % 2 == 0) ? 96 : 64, (i % 2 == 0) ? 72 : 48) == USH_OK);
    }
    atomic_store_explicit(&race.stop, true, memory_order_release);
    assert(pthread_join(race_tid, NULL) == 0);
    assert(ush_rt_ref_count(ch->rt) == 2U);
    ush_host_close(ch);

    /* 4. Capture-origin terminal Vulkan loss latches worker_failed + wake, reports resize diagnostic (not stale core
     * error), rejects post-failure image uploads, and still drains external target close. */
    vk_cfg.use_render_thread = true;
    assert(ush_host_open(&vk_cfg, &vh) == USH_OK);
    p0_wake_probe cap_wake = {0};
    atomic_init(&cap_wake.calls, 0U);
    ush_host_set_wake_callback(vh, on_p0_wake, &cap_wake);

    umber_record bogus = {0};
    assert(umber_finish(ush_host_vk_core(vh), &bogus) == 0);
    assert(strstr(umber_error(ush_host_vk_core(vh)), "record") != NULL);

    atomic_store_explicit(&g_fail_target_resize, true, memory_order_release);
    atomic_store_explicit(&g_fake_backend_lost, true, memory_order_release);
    atomic_store_explicit(&g_fake_dev_gen, 0U, memory_order_release);
    atomic_store_explicit(&g_override_backend_info, true, memory_order_release);

    assert(ush_host_resize(vh, 96, 72) == USH_OK);
    uint8_t *lost_rgba = NULL;
    int lw = 0;
    int lh = 0;
    assert(ush_host_capture_rgba_timeout(vh, &frame, UINT64_C(2000000000), &lost_rgba, &lw, &lh) ==
           USH_ERR_UNAVAILABLE);
    assert(lost_rgba == NULL);
    assert(ush_host_wait_idle(vh) == USH_OK);

    bool blost = false;
    bool slost = false;
    char errbuf[128] = "";
    assert(ush_host_take_worker_failure(vh, errbuf, sizeof errbuf, &blost, &slost) && blost);
    assert(strstr(errbuf, "resize") != NULL && strstr(errbuf, "record") == NULL);
    assert(atomic_load_explicit(&cap_wake.calls, memory_order_acquire) == 1U);
    assert(ush_host_submit_frame(vh, &frame) == USH_ERR_UNAVAILABLE);
    assert(atomic_load_explicit(&cap_wake.calls, memory_order_acquire) == 1U);

    uint8_t px[4] = {255U, 0U, 0U, 255U};
    assert(ush_host_set_image(vh, 1U, 1, 1, px) == USH_ERR_UNAVAILABLE);

    umber_target *post_fail_ext = umber_offscreen_target(ush_host_vk_backend(vh), 32, 32, why, sizeof why);
    assert(post_fail_ext != NULL);
    ush_rt_ext_vk_handle *pf_prep = ush_rt_prepare_external_vk_close();
    assert(pf_prep != NULL);
    uint64_t tc_pf = atomic_load_explicit(&g_target_close_calls, memory_order_acquire);
    assert(ush_rt_close_external_vk_bounded(vh->rt, pf_prep, post_fail_ext, NULL, NULL, false, false,
                                            UINT64_C(2000000000), NULL));
    assert(ush_host_wait_idle(vh) == USH_OK);
    assert(atomic_load_explicit(&g_target_close_calls, memory_order_acquire) == tc_pf + 1U);

    atomic_store_explicit(&g_fail_target_resize, false, memory_order_release);
    atomic_store_explicit(&g_override_backend_info, false, memory_order_release);
    ush_host_close(vh);

    /* 5. Offscreen host ignores foreign window SDL_EVENT_RENDER_DEVICE_RESET / TARGETS_RESET / DEVICE_LOST. */
    ush_host_config off_cfg = cpu_cfg;
    off_cfg.use_render_thread = false;
    off_cfg.offscreen = true;
    ush_host_config win_cfg = off_cfg;
    win_cfg.offscreen = false;
    ush_host *oh = NULL;
    ush_host *wh = NULL;
    assert(ush_host_open(&off_cfg, &oh) == USH_OK);
    assert(ush_host_open(&win_cfg, &wh) == USH_OK);
    SDL_WindowID foreign_wid = SDL_GetWindowID(ush_host_window(wh));
    assert(foreign_wid != 0U);
    Uint32 render_evs[3] = {SDL_EVENT_RENDER_DEVICE_RESET, SDL_EVENT_RENDER_TARGETS_RESET,
                            SDL_EVENT_RENDER_DEVICE_LOST};
    for (int i = 0; i < 3; i++) {
        SDL_Event rev = {.render = {.type = render_evs[i], .windowID = foreign_wid}};
        bool needs_redraw = true;
        assert(!ush_host_observe_window_event(oh, &rev, &needs_redraw));
        assert(!needs_redraw);
    }
    ush_host_close(wh);
    ush_host_close(oh);

    printf("OK: P0 #9 Round 2 regressions passed\n");
}

static uint32_t pack_nv_driver(uint32_t major, uint32_t minor, uint32_t subminor) {
    return ((major & 0x3ffU) << 22) | ((minor & 0xffU) << 14) | ((subminor & 0xffU) << 6);
}

static void test_p0_10_nvidia_wayland_fifo_guard(void) {
    const char *nv_desc = "device=NVIDIA GeForce RTX 3080 driver=NVIDIA 615.78.08 (0x99d38200)";
    const char *nvk_desc = "device=NVIDIA GeForce RTX 3080 driver=NVK Mesa 26.2.7 (0x06802007)";
    const char *amd_desc = "device=AMD Radeon driver=radv Mesa 26.2.7 (0x06802007)";

    struct {
        uint32_t major;
        uint32_t minor;
        uint32_t sub;
        ush_present_mode expect;
    } cases[] = {
        {594U, 99U, 99U, USH_PRESENT_FIFO},   {595U, 0U, 0U, USH_PRESENT_MAILBOX},
        {595U, 45U, 4U, USH_PRESENT_MAILBOX}, {615U, 78U, 8U, USH_PRESENT_MAILBOX},
        {620U, 85U, 1U, USH_PRESENT_MAILBOX}, {620U, 85U, 2U, USH_PRESENT_FIFO},
        {621U, 0U, 0U, USH_PRESENT_FIFO},
    };
    (void)unsetenv("USH_ALLOW_NVIDIA_WAYLAND_FIFO");
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        char cid[128];
        uint32_t ver = pack_nv_driver(cases[i].major, cases[i].minor, cases[i].sub);
        (void)snprintf(cid, sizeof cid, "vk1:10de:2206:%08x:0000:gpu:lens:dyn:bl:dual:push", ver);
        assert(ush_host_resolve_wsi_present_mode(USH_PRESENT_FIFO, "wayland", nv_desc, cid) == cases[i].expect);
        assert(ush_host_resolve_wsi_present_mode(USH_PRESENT_FIFO, "x11", nv_desc, cid) == USH_PRESENT_FIFO);
        assert(ush_host_resolve_wsi_present_mode(USH_PRESENT_FIFO, "offscreen", nv_desc, cid) == USH_PRESENT_FIFO);
        assert(ush_host_resolve_wsi_present_mode(USH_PRESENT_FIFO, NULL, nv_desc, cid) == USH_PRESENT_FIFO);
        assert(ush_host_resolve_wsi_present_mode(USH_PRESENT_MAILBOX, "wayland", nv_desc, cid) == USH_PRESENT_MAILBOX);
    }

    const char *cid_615 = "vk1:10de:2206:99d38200:0000:gpu:lens:dyn:bl:dual:push";
    assert(ush_host_resolve_wsi_present_mode(USH_PRESENT_FIFO, "wayland", nvk_desc, cid_615) == USH_PRESENT_FIFO);
    assert(ush_host_resolve_wsi_present_mode(USH_PRESENT_FIFO, "wayland", amd_desc,
                                             "vk1:1002:73bf:99d38200:0000:gpu:lens:dyn:bl:dual:push") ==
           USH_PRESENT_FIFO);
    assert(ush_host_resolve_wsi_present_mode(USH_PRESENT_FIFO, "wayland", nv_desc, "invalid") == USH_PRESENT_FIFO);
    assert(ush_host_resolve_wsi_present_mode(USH_PRESENT_FIFO, "wayland", nv_desc, NULL) == USH_PRESENT_FIFO);

    assert(setenv("USH_ALLOW_NVIDIA_WAYLAND_FIFO", "1", 1) == 0);
    assert(ush_host_resolve_wsi_present_mode(USH_PRESENT_FIFO, "wayland", nv_desc, cid_615) == USH_PRESENT_FIFO);
    (void)unsetenv("USH_ALLOW_NVIDIA_WAYLAND_FIFO");

    assert(ush_host_present_mode(NULL) == USH_PRESENT_FIFO);
    ush_host_config cfg = ush_host_config_default();
    cfg.backend = USH_BACKEND_CPU;
    cfg.offscreen = true;
    cfg.present_mode = USH_PRESENT_MAILBOX;
    ush_host *h = NULL;
    assert(ush_host_open(&cfg, &h) == USH_OK);
    assert(ush_host_present_mode(h) == USH_PRESENT_MAILBOX);
    ush_host_close(h);

    printf("OK: P0 #10 NVIDIA Wayland FIFO commit-timing guard passed\n");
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

    test_p0_1_nonblocking_fifo_and_zero_wsi_finish(&fonts);
    test_p0_2_visibility_reconcile_and_transactional_geometry(&fonts);
    test_p0_3_ordered_busy_retries_skips_and_failures(&fonts);
    test_p0_4_windowed_cpu_and_offscreen_vulkan_present(&fonts);
    test_p0_5_bounded_wait_capture_close_and_studio(&fonts);
    test_p0_6_teardown_ordering_and_abandonment(&fonts);
    test_p0_7_staging_deadlines_and_captures(&fonts);
    test_p0_8_fifo_reset_render_and_errors(&fonts);
    test_p0_9_round2_regressions(&fonts);
    test_p0_10_nvidia_wayland_fifo_guard();

    ush_font_set_deinit(&fonts);
    SDL_Quit();
    printf("OK: test_host_p0 passed\n");
    return 0;
}
