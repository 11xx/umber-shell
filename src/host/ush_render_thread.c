#define _POSIX_C_SOURCE 200809L

#include "ush_host_internal.h"

#include <errno.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef enum rt_op_kind {
    RT_OP_SET_IMAGE,
    RT_OP_DROP_IMAGE,
    RT_OP_SET_TEXT_OPTICS,
} rt_op_kind;

typedef struct rt_op {
    struct rt_op *next;
    uint64_t order;
    rt_op_kind kind;
    union {
        struct {
            uint32_t slot;
            int w;
            int h;
            uint8_t *rgba;
        } image;
        uint32_t drop_slot;
        umber_text_optics optics;
    } data;
} rt_op;

typedef struct owned_frame {
    umber_command *commands;
    int32_t *clips;
    umber_lens *lenses;
    umber_material *materials;
    umber_material_placement *placements;
    umber_studio *studio;
    char *text_buf;
    umber_frame view;
    uint64_t present_gen;
    uint64_t geometry_gen;
    int target_pixel_w;
    int target_pixel_h;
} owned_frame;

typedef struct rt_glass_policy {
    bool dirty;
    uint64_t order;
    bool enable_governor;
    bool manual_override;
    umber_glass manual_mode;
    bool force_reset;
} rt_glass_policy;

struct ush_render_thread {
    ush_host *host;
    pthread_mutex_t mu;
    pthread_cond_t cv;
    pthread_cond_t idle_cv;
    pthread_cond_t wake_cv;
    bool sync_ready;
    pthread_t thread;
    bool thread_started;

    bool stop;
    bool drawable;
    bool inflight;
    bool wake_running;
    bool present_wait_running;
    bool pending_is_retry;
    uint64_t next_order;
    uint64_t present_gen;

    rt_op *op_head;
    rt_op *op_tail;

    rt_glass_policy policy_pre;
    rt_glass_policy policy_post;

    owned_frame *pending_frame;
    uint64_t pending_order;

    ush_host_wake_fn wake_fn;
    void *wake_user_data;
    ush_present_wait_fn present_wait_fn;
    void *present_wait_user_data;
    uint64_t present_wait_timeout_ns;

    ush_host_stats stats;
};

static void owned_frame_free(owned_frame *f) {
    if (f == NULL) {
        return;
    }
    free(f->commands);
    free(f->clips);
    free(f->lenses);
    free(f->materials);
    free(f->placements);
    free(f->studio);
    free(f->text_buf);
    free(f);
}

static void rt_op_free(rt_op *op) {
    if (op == NULL) {
        return;
    }
    if (op->kind == RT_OP_SET_IMAGE) {
        free(op->data.image.rgba);
    }
    free(op);
}

static bool mul_size_ok(size_t count, size_t elem_size, size_t *out) {
    if (elem_size != 0U && count > SIZE_MAX / elem_size) {
        return false;
    }
    *out = count * elem_size;
    return true;
}

static bool clone_frame_commands(const umber_frame *src, owned_frame *dst) {
    if (src->count == 0U || src->commands == NULL) {
        return true;
    }
    size_t cmd_bytes = 0U;
    if (!mul_size_ok(src->count, sizeof *dst->commands, &cmd_bytes)) {
        return false;
    }
    size_t text_total = 0U;
    for (uint32_t i = 0U; i < src->count; i++) {
        uint32_t len = src->commands[i].length;
        if (src->commands[i].text != NULL && len > 0U) {
            if ((size_t)len > SIZE_MAX - text_total - 1U) {
                return false;
            }
            text_total += (size_t)len + 1U;
        }
    }
    dst->commands = malloc(cmd_bytes);
    if (dst->commands == NULL) {
        return false;
    }
    memcpy(dst->commands, src->commands, cmd_bytes);
    if (text_total > 0U) {
        dst->text_buf = malloc(text_total);
        if (dst->text_buf == NULL) {
            return false;
        }
        size_t off = 0U;
        for (uint32_t i = 0U; i < src->count; i++) {
            uint32_t len = src->commands[i].length;
            if (src->commands[i].text != NULL && len > 0U) {
                memcpy(dst->text_buf + off, src->commands[i].text, len);
                dst->text_buf[off + len] = '\0';
                dst->commands[i].text = dst->text_buf + off;
                off += (size_t)len + 1U;
            } else {
                dst->commands[i].text = NULL;
                dst->commands[i].length = 0U;
            }
        }
    } else {
        for (uint32_t i = 0U; i < src->count; i++) {
            dst->commands[i].text = NULL;
            dst->commands[i].length = 0U;
        }
    }
    dst->view.commands = dst->commands;
    dst->view.count = src->count;
    return true;
}

static bool clone_frame_tables(const umber_frame *src, owned_frame *dst) {
    size_t bytes = 0U;
    if (src->clip_count > 0U && src->clips != NULL) {
        if (!mul_size_ok(src->clip_count, 4U * sizeof *dst->clips, &bytes)) {
            return false;
        }
        dst->clips = malloc(bytes);
        if (dst->clips == NULL) {
            return false;
        }
        memcpy(dst->clips, src->clips, bytes);
        dst->view.clips = dst->clips;
        dst->view.clip_count = src->clip_count;
    }
    if (src->lens_count > 0U && src->lenses != NULL) {
        if (!mul_size_ok(src->lens_count, sizeof *dst->lenses, &bytes)) {
            return false;
        }
        dst->lenses = malloc(bytes);
        if (dst->lenses == NULL) {
            return false;
        }
        memcpy(dst->lenses, src->lenses, bytes);
        dst->view.lenses = dst->lenses;
        dst->view.lens_count = src->lens_count;
    }
    if (src->material_count > 0U && src->materials != NULL) {
        if (!mul_size_ok(src->material_count, sizeof *dst->materials, &bytes)) {
            return false;
        }
        dst->materials = malloc(bytes);
        if (dst->materials == NULL) {
            return false;
        }
        memcpy(dst->materials, src->materials, bytes);
        dst->view.materials = dst->materials;
        dst->view.material_count = src->material_count;
    }
    if (src->placement_count > 0U && src->placements != NULL) {
        if (!mul_size_ok(src->placement_count, sizeof *dst->placements, &bytes)) {
            return false;
        }
        dst->placements = malloc(bytes);
        if (dst->placements == NULL) {
            return false;
        }
        memcpy(dst->placements, src->placements, bytes);
        dst->view.placements = dst->placements;
        dst->view.placement_count = src->placement_count;
    }
    if (src->studio != NULL) {
        dst->studio = malloc(sizeof *dst->studio);
        if (dst->studio == NULL) {
            return false;
        }
        *dst->studio = *src->studio;
        dst->view.studio = dst->studio;
    }
    return true;
}

static owned_frame *owned_frame_clone(const umber_frame *src) {
    owned_frame *dst = calloc(1U, sizeof *dst);
    if (dst == NULL) {
        return NULL;
    }
    dst->view.clear = src->clear;
    if (!clone_frame_commands(src, dst) || !clone_frame_tables(src, dst)) {
        owned_frame_free(dst);
        return NULL;
    }
    return dst;
}

static void exec_op(ush_host *h, rt_op *op) {
    switch (op->kind) {
    case RT_OP_SET_IMAGE:
        (void)ush_host_set_image_exec(h, op->data.image.slot, op->data.image.w, op->data.image.h, op->data.image.rgba);
        break;
    case RT_OP_DROP_IMAGE:
        ush_host_drop_image_exec(h, op->data.drop_slot);
        break;
    case RT_OP_SET_TEXT_OPTICS:
        ush_host_apply_optics_exec(h, op->data.optics);
        break;
    }
}

static uint64_t load_latest_geometry_gen(const ush_render_thread *rt) {
    return atomic_load_explicit(&rt->host->geometry_gen, memory_order_acquire);
}

static bool rt_is_idle_locked(const ush_render_thread *rt) {
    return !rt->inflight && !rt->policy_pre.dirty && !rt->policy_post.dirty && rt->op_head == NULL &&
           (rt->pending_frame == NULL || !rt->drawable);
}

static void fold_post_policy_locked(ush_render_thread *rt) {
    if (!rt->policy_post.dirty) {
        return;
    }
    bool reset = rt->policy_pre.dirty ? (rt->policy_pre.force_reset || rt->policy_post.force_reset)
                                      : rt->policy_post.force_reset;
    rt->policy_pre = rt->policy_post;
    rt->policy_pre.force_reset = reset;
    rt->policy_post.dirty = false;
}

static void invoke_wake_unlocked(ush_render_thread *rt, uint64_t geometry_gen) {
    ush_host_wake_fn fn = rt->wake_fn;
    void *ud = rt->wake_user_data;
    if (fn == NULL) {
        return;
    }
    rt->wake_running = true;
    pthread_mutex_unlock(&rt->mu);
    fn(ud, geometry_gen);
    pthread_mutex_lock(&rt->mu);
    rt->wake_running = false;
    pthread_cond_broadcast(&rt->wake_cv);
}

static void add_ns_to_timespec(struct timespec *ts, uint64_t delta_ns) {
    uint64_t total_ns = (uint64_t)ts->tv_nsec + delta_ns;
    ts->tv_sec += (time_t)(total_ns / UINT64_C(1000000000));
    ts->tv_nsec = (long)(total_ns % UINT64_C(1000000000));
}

static void handle_busy_retry_locked(ush_render_thread *rt, owned_frame *frame, uint64_t draw_wall_ns) {
    uint64_t latest_gen = load_latest_geometry_gen(rt);
    bool stale = frame->geometry_gen != latest_gen;
    bool drop =
        rt->stop || !rt->drawable || frame->present_gen != rt->present_gen || stale || rt->pending_frame != NULL;
    if (drop) {
        owned_frame_free(frame);
        if (stale) {
            rt->stats.stale_frame_drops++;
            if (!rt->stop) {
                invoke_wake_unlocked(rt, latest_gen);
            }
        }
        rt->inflight = false;
        if (rt_is_idle_locked(rt)) {
            pthread_cond_broadcast(&rt->idle_cv);
        }
        return;
    }
    rt->pending_frame = frame;
    rt->pending_order = ++rt->next_order;
    rt->pending_is_retry = true;
    rt->inflight = false;
    pthread_cond_broadcast(&rt->idle_cv);

    if (draw_wall_ns < (uint64_t)USH_HOST_RETRY_BACKOFF_NS) {
        struct timespec deadline = {0};
        clock_gettime(CLOCK_MONOTONIC, &deadline);
        add_ns_to_timespec(&deadline, (uint64_t)USH_HOST_RETRY_BACKOFF_NS - draw_wall_ns);
        (void)pthread_cond_timedwait(&rt->cv, &rt->mu, &deadline);
    }
}

static void worker_run_policy_locked(ush_render_thread *rt) {
    rt_glass_policy pol = rt->policy_pre;
    rt->policy_pre.dirty = false;
    rt->policy_pre.force_reset = false;
    rt->inflight = true;
    pthread_mutex_unlock(&rt->mu);
    ush_host_apply_glass_policy_exec(rt->host, pol.enable_governor, pol.manual_override, pol.manual_mode,
                                     pol.force_reset);
    pthread_mutex_lock(&rt->mu);
    rt->stats.active_glass_mode = (int)rt->host->active_glass_mode;
    rt->inflight = false;
    if (rt_is_idle_locked(rt)) {
        pthread_cond_broadcast(&rt->idle_cv);
    }
}

static void worker_run_op_locked(ush_render_thread *rt) {
    rt_op *op = rt->op_head;
    rt->op_head = op->next;
    if (rt->op_head == NULL) {
        rt->op_tail = NULL;
    }
    rt->inflight = true;
    pthread_mutex_unlock(&rt->mu);
    exec_op(rt->host, op);
    rt_op_free(op);
    pthread_mutex_lock(&rt->mu);
    rt->inflight = false;
    if (rt_is_idle_locked(rt)) {
        pthread_cond_broadcast(&rt->idle_cv);
    }
}

static void worker_finish_stale_drop_locked(ush_render_thread *rt, owned_frame *frame, uint64_t latest_gen) {
    owned_frame_free(frame);
    rt->stats.stale_frame_drops++;
    rt->inflight = true;
    if (!rt->stop) {
        invoke_wake_unlocked(rt, latest_gen);
    }
    rt->inflight = false;
    if (rt_is_idle_locked(rt)) {
        pthread_cond_broadcast(&rt->idle_cv);
    }
}

static void worker_run_frame_locked(ush_render_thread *rt) {
    owned_frame *frame = rt->pending_frame;
    rt->pending_frame = NULL;
    rt->pending_is_retry = false;
    fold_post_policy_locked(rt);
    if (!rt->drawable || frame->present_gen != rt->present_gen) {
        owned_frame_free(frame);
        if (rt_is_idle_locked(rt)) {
            pthread_cond_broadcast(&rt->idle_cv);
        }
        return;
    }
    uint64_t latest_gen = load_latest_geometry_gen(rt);
    if (frame->geometry_gen != latest_gen) {
        worker_finish_stale_drop_locked(rt, frame, latest_gen);
        return;
    }
    rt->inflight = true;
    pthread_mutex_unlock(&rt->mu);

    latest_gen = load_latest_geometry_gen(rt);
    if (frame->geometry_gen != latest_gen) {
        pthread_mutex_lock(&rt->mu);
        worker_finish_stale_drop_locked(rt, frame, latest_gen);
        return;
    }
    bool resize_ok = true;
    if (frame->target_pixel_w != rt->host->draw_pixel_w || frame->target_pixel_h != rt->host->draw_pixel_h) {
        resize_ok = ush_host_apply_resize_exec(rt->host, frame->target_pixel_w, frame->target_pixel_h);
        latest_gen = load_latest_geometry_gen(rt);
        if (frame->geometry_gen != latest_gen) {
            pthread_mutex_lock(&rt->mu);
            worker_finish_stale_drop_locked(rt, frame, latest_gen);
            return;
        }
    }

    ush_draw_outcome out = {
        .glass_mode = (int)rt->host->active_glass_mode,
    };
    if (resize_ok) {
        ush_host_draw_frame_exec(rt->host, &frame->view, frame->geometry_gen, &out);
    }

    pthread_mutex_lock(&rt->mu);
    if (out.stale_dropped) {
        rt->stats.active_glass_mode = out.glass_mode;
        worker_finish_stale_drop_locked(rt, frame, out.stale_latest_gen);
        return;
    }
    ush_host_record_stats_outcome(&rt->stats, &out);
    if (out.busy) {
        handle_busy_retry_locked(rt, frame, out.wall_ns);
        return;
    }
    owned_frame_free(frame);
    rt->inflight = false;
    if (rt_is_idle_locked(rt)) {
        pthread_cond_broadcast(&rt->idle_cv);
    }
}

static bool worker_should_pace_frame_locked(const ush_render_thread *rt) {
    if (rt->pending_frame == NULL || !rt->drawable) {
        return false;
    }
    if (rt->present_wait_fn == NULL && (!rt->host->wsi_direct || rt->host->vk_target == NULL)) {
        return false;
    }
    if (rt->pending_frame->present_gen != rt->present_gen) {
        return false;
    }
    return rt->pending_frame->geometry_gen == load_latest_geometry_gen(rt);
}

static void worker_wait_presents_locked(ush_render_thread *rt) {
    ush_present_wait_fn fn = rt->present_wait_fn;
    void *ud = rt->present_wait_user_data;
    uint64_t timeout_ns =
        rt->present_wait_timeout_ns > 0U ? rt->present_wait_timeout_ns : USH_HOST_PRESENT_WAIT_TIMEOUT_NS;
    rt->inflight = true;
    rt->present_wait_running = true;
    pthread_mutex_unlock(&rt->mu);

    int wait_rc = 1;
    if (fn != NULL) {
        wait_rc = fn(ud, rt->host->vk_target, 1U, timeout_ns);
    } else if (rt->host->wsi_direct && rt->host->vk_target != NULL) {
        wait_rc = umber_target_wait_presents(rt->host->vk_target, 1U, timeout_ns);
    }

    pthread_mutex_lock(&rt->mu);
    rt->stats.present_wait_calls++;
    if (wait_rc == 0) {
        rt->stats.present_wait_timeouts++;
    }
    rt->present_wait_running = false;
    pthread_cond_broadcast(&rt->wake_cv);
    rt->inflight = false;
    if (rt_is_idle_locked(rt)) {
        pthread_cond_broadcast(&rt->idle_cv);
    }
}

static void *worker_main(void *arg) {
    ush_render_thread *rt = arg;
    bool present_paced = false;
    pthread_mutex_lock(&rt->mu);
    for (;;) {
        if (rt->stop) {
            break;
        }
        if (rt->pending_frame == NULL && rt->policy_post.dirty) {
            fold_post_policy_locked(rt);
        }
        uint64_t op_ord = rt->op_head != NULL ? rt->op_head->order : UINT64_MAX;
        uint64_t pol_ord = rt->policy_pre.dirty ? rt->policy_pre.order : UINT64_MAX;
        uint64_t frm_ord = rt->pending_frame != NULL ? rt->pending_order : UINT64_MAX;
        if (pol_ord != UINT64_MAX && pol_ord <= op_ord && pol_ord <= frm_ord) {
            worker_run_policy_locked(rt);
            continue;
        }
        if (op_ord != UINT64_MAX && op_ord <= frm_ord) {
            worker_run_op_locked(rt);
            continue;
        }
        if (frm_ord != UINT64_MAX) {
            if (!present_paced && worker_should_pace_frame_locked(rt)) {
                worker_wait_presents_locked(rt);
                present_paced = true;
                continue;
            }
            present_paced = false;
            worker_run_frame_locked(rt);
            continue;
        }
        present_paced = false;
        pthread_cond_wait(&rt->cv, &rt->mu);
    }

    while (rt->op_head != NULL) {
        rt_op *op = rt->op_head;
        rt->op_head = op->next;
        rt_op_free(op);
    }
    rt->op_tail = NULL;
    rt->policy_pre.dirty = false;
    rt->policy_post.dirty = false;
    owned_frame_free(rt->pending_frame);
    rt->pending_frame = NULL;
    rt->pending_is_retry = false;
    rt->inflight = false;
    pthread_cond_broadcast(&rt->idle_cv);
    pthread_mutex_unlock(&rt->mu);
    return NULL;
}

static bool init_rt_sync(ush_render_thread *rt) {
    if (pthread_mutex_init(&rt->mu, NULL) != 0) {
        return false;
    }
    pthread_condattr_t cattr;
    if (pthread_condattr_init(&cattr) != 0) {
        pthread_mutex_destroy(&rt->mu);
        return false;
    }
    (void)pthread_condattr_setclock(&cattr, CLOCK_MONOTONIC);
    bool cv_ok = pthread_cond_init(&rt->cv, &cattr) == 0;
    bool idle_ok = cv_ok && pthread_cond_init(&rt->idle_cv, &cattr) == 0;
    bool wake_ok = idle_ok && pthread_cond_init(&rt->wake_cv, &cattr) == 0;
    pthread_condattr_destroy(&cattr);
    if (!wake_ok) {
        if (idle_ok) {
            pthread_cond_destroy(&rt->idle_cv);
        }
        if (cv_ok) {
            pthread_cond_destroy(&rt->cv);
        }
        pthread_mutex_destroy(&rt->mu);
        return false;
    }
    rt->sync_ready = true;
    return true;
}

bool ush_rt_is_worker_thread(const ush_render_thread *rt) {
    return rt != NULL && rt->thread_started && pthread_equal(pthread_self(), rt->thread) != 0;
}

ush_status ush_rt_open(ush_host *h, ush_render_thread **out) {
    ush_render_thread *rt = calloc(1U, sizeof *rt);
    if (rt == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    rt->host = h;
    rt->drawable = h->drawable;
    rt->present_gen = h->present_gen;
    rt->wake_fn = h->wake_fn;
    rt->wake_user_data = h->wake_user_data;
    rt->present_wait_fn = h->present_wait_fn;
    rt->present_wait_user_data = h->present_wait_user_data;
    rt->present_wait_timeout_ns = h->present_wait_timeout_ns;
    rt->stats = h->stats;
    if (!init_rt_sync(rt)) {
        free(rt);
        return USH_ERR_UNAVAILABLE;
    }
    if (pthread_create(&rt->thread, NULL, worker_main, rt) != 0) {
        ush_rt_close(rt);
        return USH_ERR_UNAVAILABLE;
    }
    rt->thread_started = true;
    *out = rt;
    return USH_OK;
}

void ush_rt_close(ush_render_thread *rt) {
    if (rt == NULL) {
        return;
    }
    if (rt->thread_started) {
        pthread_mutex_lock(&rt->mu);
        rt->stop = true;
        pthread_cond_broadcast(&rt->cv);
        pthread_mutex_unlock(&rt->mu);
        (void)pthread_join(rt->thread, NULL);
        rt->thread_started = false;
    }
    while (rt->op_head != NULL) {
        rt_op *op = rt->op_head;
        rt->op_head = op->next;
        rt_op_free(op);
    }
    owned_frame_free(rt->pending_frame);
    if (rt->sync_ready) {
        pthread_cond_destroy(&rt->wake_cv);
        pthread_cond_destroy(&rt->idle_cv);
        pthread_cond_destroy(&rt->cv);
        pthread_mutex_destroy(&rt->mu);
        rt->sync_ready = false;
    }
    free(rt);
}

static void push_op_locked(ush_render_thread *rt, rt_op *op) {
    op->order = ++rt->next_order;
    op->next = NULL;
    if (rt->op_tail != NULL) {
        rt->op_tail->next = op;
    } else {
        rt->op_head = op;
    }
    rt->op_tail = op;
    pthread_cond_signal(&rt->cv);
}

ush_status ush_rt_submit_frame(ush_render_thread *rt, const umber_frame *frame, int pixel_w, int pixel_h,
                               uint64_t geometry_gen) {
    uint64_t latest_gen = load_latest_geometry_gen(rt);
    if (geometry_gen != latest_gen) {
        ush_rt_note_stale_drop(rt, latest_gen);
        return USH_OK;
    }
    owned_frame *copy = owned_frame_clone(frame);
    if (copy == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    copy->geometry_gen = geometry_gen;
    copy->target_pixel_w = pixel_w;
    copy->target_pixel_h = pixel_h;

    ush_host_wake_fn wake_fn = NULL;
    void *wake_ud = NULL;
    uint64_t wake_gen = 0U;
    pthread_mutex_lock(&rt->mu);
    if (rt->stop || !rt->drawable) {
        pthread_mutex_unlock(&rt->mu);
        owned_frame_free(copy);
        return USH_OK;
    }
    latest_gen = load_latest_geometry_gen(rt);
    if (geometry_gen != latest_gen) {
        rt->stats.stale_frame_drops++;
        wake_fn = rt->wake_fn;
        wake_ud = rt->wake_user_data;
        wake_gen = latest_gen;
        pthread_mutex_unlock(&rt->mu);
        owned_frame_free(copy);
        if (wake_fn != NULL) {
            wake_fn(wake_ud, wake_gen);
        }
        return USH_OK;
    }
    owned_frame_free(rt->pending_frame);
    fold_post_policy_locked(rt);
    copy->present_gen = rt->present_gen;
    rt->pending_frame = copy;
    rt->pending_order = ++rt->next_order;
    rt->pending_is_retry = false;
    rt->stats.submitted_frames++;
    pthread_cond_signal(&rt->cv);
    pthread_mutex_unlock(&rt->mu);
    return USH_OK;
}

ush_status ush_rt_wait_idle(ush_render_thread *rt) {
    if (ush_rt_is_worker_thread(rt)) {
        return USH_ERR_DENIED;
    }
    pthread_mutex_lock(&rt->mu);
    while (!rt->stop && !rt_is_idle_locked(rt)) {
        pthread_cond_wait(&rt->idle_cv, &rt->mu);
    }
    pthread_mutex_unlock(&rt->mu);
    ush_host_finish_pending_records(rt->host);
    pthread_mutex_lock(&rt->mu);
    rt->stats.active_glass_mode = (int)rt->host->active_glass_mode;
    pthread_mutex_unlock(&rt->mu);
    return USH_OK;
}

ush_status ush_rt_set_image(ush_render_thread *rt, uint32_t slot, int w, int h_px, const uint8_t *rgba) {
    size_t bytes = (size_t)w * (size_t)h_px * 4U;
    uint8_t *copy = malloc(bytes);
    rt_op *op = calloc(1U, sizeof *op);
    if (copy == NULL || op == NULL) {
        free(copy);
        free(op);
        return USH_ERR_NO_MEMORY;
    }
    memcpy(copy, rgba, bytes);
    op->kind = RT_OP_SET_IMAGE;
    op->data.image.slot = slot;
    op->data.image.w = w;
    op->data.image.h = h_px;
    op->data.image.rgba = copy;

    pthread_mutex_lock(&rt->mu);
    if (rt->stop) {
        pthread_mutex_unlock(&rt->mu);
        rt_op_free(op);
        return USH_ERR_UNAVAILABLE;
    }
    push_op_locked(rt, op);
    pthread_mutex_unlock(&rt->mu);
    return USH_OK;
}

void ush_rt_drop_image(ush_render_thread *rt, uint32_t slot) {
    rt_op *op = calloc(1U, sizeof *op);
    if (op == NULL) {
        return;
    }
    op->kind = RT_OP_DROP_IMAGE;
    op->data.drop_slot = slot;
    pthread_mutex_lock(&rt->mu);
    if (rt->stop) {
        pthread_mutex_unlock(&rt->mu);
        free(op);
        return;
    }
    push_op_locked(rt, op);
    pthread_mutex_unlock(&rt->mu);
}

void ush_rt_set_text_optics(ush_render_thread *rt, umber_text_optics optics) {
    rt_op *op = calloc(1U, sizeof *op);
    if (op == NULL) {
        return;
    }
    op->kind = RT_OP_SET_TEXT_OPTICS;
    op->data.optics = optics;
    pthread_mutex_lock(&rt->mu);
    if (rt->stop) {
        pthread_mutex_unlock(&rt->mu);
        free(op);
        return;
    }
    push_op_locked(rt, op);
    pthread_mutex_unlock(&rt->mu);
}

void ush_rt_set_glass_policy(ush_render_thread *rt, bool enable_governor, bool manual_override, umber_glass manual_mode,
                             bool force_reset) {
    pthread_mutex_lock(&rt->mu);
    if (rt->stop) {
        pthread_mutex_unlock(&rt->mu);
        return;
    }
    rt_glass_policy *slot = rt->pending_frame != NULL ? &rt->policy_post : &rt->policy_pre;
    bool reset = slot->dirty ? (slot->force_reset || force_reset) : force_reset;
    slot->enable_governor = enable_governor;
    slot->manual_override = manual_override;
    slot->manual_mode = manual_mode;
    slot->force_reset = reset;
    slot->order = ++rt->next_order;
    slot->dirty = true;
    pthread_cond_signal(&rt->cv);
    pthread_mutex_unlock(&rt->mu);
}

void ush_rt_on_geometry_change(ush_render_thread *rt, uint64_t geometry_gen) {
    ush_host_wake_fn wake_fn = NULL;
    void *wake_ud = NULL;
    owned_frame *dropped = NULL;

    pthread_mutex_lock(&rt->mu);
    if (rt->pending_frame != NULL && rt->pending_frame->geometry_gen != geometry_gen) {
        dropped = rt->pending_frame;
        rt->pending_frame = NULL;
        rt->pending_is_retry = false;
        fold_post_policy_locked(rt);
        rt->stats.stale_frame_drops++;
        wake_fn = rt->wake_fn;
        wake_ud = rt->wake_user_data;
        if (rt_is_idle_locked(rt)) {
            pthread_cond_broadcast(&rt->idle_cv);
        }
    }
    pthread_mutex_unlock(&rt->mu);

    owned_frame_free(dropped);
    if (wake_fn != NULL) {
        wake_fn(wake_ud, geometry_gen);
    }
}

void ush_rt_note_stale_drop(ush_render_thread *rt, uint64_t geometry_gen) {
    ush_host_wake_fn wake_fn = NULL;
    void *wake_ud = NULL;

    pthread_mutex_lock(&rt->mu);
    rt->stats.stale_frame_drops++;
    wake_fn = rt->wake_fn;
    wake_ud = rt->wake_user_data;
    pthread_mutex_unlock(&rt->mu);

    if (wake_fn != NULL) {
        wake_fn(wake_ud, geometry_gen);
    }
}

void ush_rt_set_wake_callback(ush_render_thread *rt, ush_host_wake_fn fn, void *user_data) {
    bool on_worker = ush_rt_is_worker_thread(rt);
    pthread_mutex_lock(&rt->mu);
    rt->wake_fn = fn;
    rt->wake_user_data = user_data;
    if (!on_worker) {
        while (rt->wake_running) {
            pthread_cond_wait(&rt->wake_cv, &rt->mu);
        }
    }
    pthread_mutex_unlock(&rt->mu);
}

void ush_rt_set_present_wait_hook(ush_render_thread *rt, ush_present_wait_fn fn, void *user_data, uint64_t timeout_ns) {
    bool on_worker = ush_rt_is_worker_thread(rt);
    pthread_mutex_lock(&rt->mu);
    rt->present_wait_fn = fn;
    rt->present_wait_user_data = user_data;
    rt->present_wait_timeout_ns = timeout_ns;
    if (!on_worker) {
        while (rt->present_wait_running) {
            pthread_cond_wait(&rt->wake_cv, &rt->mu);
        }
    }
    pthread_mutex_unlock(&rt->mu);
}

void ush_rt_set_drawable(ush_render_thread *rt, bool drawable) {
    pthread_mutex_lock(&rt->mu);
    if (rt->drawable == drawable) {
        pthread_mutex_unlock(&rt->mu);
        return;
    }
    rt->drawable = drawable;
    rt->present_gen++;
    if (!drawable) {
        owned_frame_free(rt->pending_frame);
        rt->pending_frame = NULL;
        rt->pending_is_retry = false;
        fold_post_policy_locked(rt);
        pthread_cond_broadcast(&rt->idle_cv);
    }
    pthread_cond_signal(&rt->cv);
    pthread_mutex_unlock(&rt->mu);
}

bool ush_rt_has_pending_retry(const ush_render_thread *rt) {
    if (rt == NULL) {
        return false;
    }
    ush_render_thread *mut = rt->host->rt;
    pthread_mutex_lock(&mut->mu);
    bool retry = mut->pending_is_retry;
    pthread_mutex_unlock(&mut->mu);
    return retry;
}

void ush_rt_stats_get(const ush_render_thread *rt, ush_host_stats *out) {
    ush_render_thread *mut = rt->host->rt;
    pthread_mutex_lock(&mut->mu);
    *out = mut->stats;
    out->geometry_gen = load_latest_geometry_gen(mut);
    out->present_gen = mut->present_gen;
    pthread_mutex_unlock(&mut->mu);
}
