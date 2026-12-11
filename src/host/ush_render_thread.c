#define _POSIX_C_SOURCE 200809L

#include "ush_host_internal.h"

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef enum rt_item_kind {
    RT_ITEM_OP,
    RT_ITEM_FRAME,
    RT_ITEM_CAPTURE,
} rt_item_kind;

typedef enum rt_op_kind {
    RT_OP_SET_IMAGE,
    RT_OP_SET_TEXT_OPTICS,
    RT_OP_GLASS_POLICY,
    RT_OP_CLOSE_EXT_VK,
} rt_op_kind;

enum {
    USH_IMAGE_BIT_WORDS = (UMBER_MAX_IMAGES + 63) / 64,
};

typedef struct rt_retire_batch {
    uint64_t count;
    bool purge;
    uint64_t drop_bits[USH_IMAGE_BIT_WORDS];
} rt_retire_batch;

typedef enum rt_cap_state {
    RT_CAP_PENDING = 0,
    RT_CAP_RUNNING,
    RT_CAP_DONE,
    RT_CAP_CANCELLED,
} rt_cap_state;

typedef struct owned_frame {
    umber_command *commands;
    int32_t *clips;
    umber_lens *lenses;
    umber_material *materials;
    umber_material_placement *placements;
    umber_studio *studio;
    char *text_buf;
    umber_frame view;
    uint64_t seq;
    uint64_t present_gen;
    uint64_t geometry_gen;
    int target_pixel_w;
    int target_pixel_h;
    bool has_blur;
    bool test_skip;
    ush_blur_stage blur[];
} owned_frame;

typedef struct rt_capture_req {
    struct rt_capture_req *next_live;
    owned_frame *frame;
    uint64_t serial;
    uint64_t seq;
    uint64_t present_gen;
    rt_cap_state state;
    bool caller_waiting;
    bool worker_done;
    ush_status status;
    uint8_t *rgba;
    int width;
    int height;
} rt_capture_req;

struct ush_rt_ext_vk_handle {
    struct rt_item *item;
    umber_target *target;
    umber *owned_core;
    ush_sdl_teardown *sdl_td;
    bool done;
    bool caller_waiting;
    bool sdl_handed_off;
};

typedef struct rt_item {
    struct rt_item *next;
    rt_item_kind kind;
    rt_op_kind op_kind;
    bool is_retry;
    uint32_t skip_retries;
    rt_retire_batch after_retire;
    union {
        struct {
            uint32_t slot;
            int w;
            int h;
            size_t bytes;
            uint8_t *rgba;
        } image;
        umber_text_optics optics;
        struct {
            bool enable_governor;
            bool gpu_timing;
            bool manual_override;
            umber_glass manual_mode;
            bool force_reset;
        } policy;
        ush_rt_ext_vk_handle *ext_vk;
        owned_frame *frame;
        rt_capture_req *cap;
    } data;
} rt_item;

struct ush_render_thread {
    ush_host *host;
    pthread_mutex_t mu;
    pthread_cond_t cv;
    pthread_cond_t idle_cv;
    pthread_cond_t wake_cv;
    pthread_cond_t cap_cv;
    pthread_cond_t exit_cv;
    bool sync_ready;
    uint32_t refs;
    pthread_t thread;
    bool thread_started;

    bool stop;
    bool worker_exited;
    bool abandoned;
    bool drawable;
    bool inflight;
    bool wake_typed_running;
    bool wake_legacy_running;
    bool present_wait_running;
    bool pending_is_retry;
    bool redraw_needed;

    bool worker_failed;
    bool worker_failure_pending;
    bool worker_backend_lost;
    bool worker_surface_lost;
    char worker_error[USH_HOST_ERROR_SIZE];
    bool image_error_pending;
    uint32_t image_error_slot;
    char image_error[USH_HOST_ERROR_SIZE];

    uint32_t max_pending_uploads;
    size_t max_pending_upload_bytes;
    uint32_t pending_upload_count;
    size_t pending_upload_bytes;

    bool worker_slot_live[UMBER_MAX_IMAGES + 1];
    rt_retire_batch head_retire;

    uint64_t next_frame_seq;
    uint64_t next_capture_serial;
    uint64_t active_capture_serial;
    uint64_t present_gen;
    int snap_pixel_w;
    int snap_pixel_h;
    uint64_t snap_geometry_gen;

    rt_item *stream_head;
    rt_item *stream_tail;
    rt_capture_req *caps_head;
    ush_sdl_teardown *abandoned_sdl_td;
    ush_sdl_teardown *retired_sdl_head;

    ush_host_wake_fn wake_fn;
    void *wake_user_data;
    ush_host_wake_typed_fn wake_typed_fn;
    void *wake_typed_user_data;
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

static void rt_capture_req_free(rt_capture_req *req) {
    if (req == NULL) {
        return;
    }
    owned_frame_free(req->frame);
    free(req->rgba);
    free(req);
}

static void rt_cap_unlink_locked(ush_render_thread *rt, rt_capture_req *req) {
    rt_capture_req **pp = &rt->caps_head;
    while (*pp != NULL) {
        if (*pp == req) {
            *pp = req->next_live;
            req->next_live = NULL;
            return;
        }
        pp = &(*pp)->next_live;
    }
}

static void rt_item_free(rt_item *it) {
    if (it == NULL) {
        return;
    }
    if (it->kind == RT_ITEM_OP && it->op_kind == RT_OP_SET_IMAGE) {
        free(it->data.image.rgba);
    } else if (it->kind == RT_ITEM_FRAME) {
        owned_frame_free(it->data.frame);
    }
    free(it);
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

static owned_frame *owned_frame_clone(const umber_frame *src, const ush_blur_stage *blur) {
    size_t bytes = sizeof(owned_frame) + (blur != NULL ? sizeof *blur : 0U);
    owned_frame *dst = calloc(1U, bytes);
    if (dst == NULL) {
        return NULL;
    }
    dst->has_blur = blur != NULL;
    if (dst->has_blur) {
        dst->blur[0] = *blur;
    }
    dst->view.clear = src->clear;
    if (!clone_frame_commands(src, dst) || !clone_frame_tables(src, dst)) {
        owned_frame_free(dst);
        return NULL;
    }
    return dst;
}

static uint64_t load_latest_geometry_gen(const ush_render_thread *rt) {
    return atomic_load_explicit(&rt->host->geometry_gen, memory_order_acquire);
}

static void rt_retire_batch_set_slot(rt_retire_batch *b, uint32_t slot) {
    if (slot < 1U || slot > (uint32_t)UMBER_MAX_IMAGES) {
        return;
    }
    uint32_t bit = slot - 1U;
    b->drop_bits[bit / 64U] |= UINT64_C(1) << (bit % 64U);
}

static bool rt_retire_batch_has_slot(const rt_retire_batch *b, uint32_t slot) {
    if (slot < 1U || slot > (uint32_t)UMBER_MAX_IMAGES) {
        return false;
    }
    uint32_t bit = slot - 1U;
    return (b->drop_bits[bit / 64U] & (UINT64_C(1) << (bit % 64U))) != UINT64_C(0);
}

static void rt_retire_batch_clear(rt_retire_batch *b) {
    memset(b, 0, sizeof *b);
}

static void rt_retire_batch_merge(rt_retire_batch *dst, const rt_retire_batch *src) {
    if (src->count == UINT64_C(0)) {
        return;
    }
    dst->count += src->count;
    dst->purge = dst->purge || src->purge;
    for (int w = 0; w < USH_IMAGE_BIT_WORDS; w++) {
        dst->drop_bits[w] |= src->drop_bits[w];
    }
}

static bool rt_is_idle_locked(const ush_render_thread *rt) {
    return !rt->inflight && rt->stream_head == NULL && rt->head_retire.count == UINT64_C(0);
}

static void rt_stream_append_locked(ush_render_thread *rt, rt_item *it) {
    it->next = NULL;
    if (rt->stream_tail != NULL) {
        rt->stream_tail->next = it;
    } else {
        rt->stream_head = it;
    }
    rt->stream_tail = it;
}

static void rt_stream_prepend_locked(ush_render_thread *rt, rt_item *it) {
    rt_retire_batch_merge(&it->after_retire, &rt->head_retire);
    rt_retire_batch_clear(&rt->head_retire);
    it->next = rt->stream_head;
    rt->stream_head = it;
    if (rt->stream_tail == NULL) {
        rt->stream_tail = it;
    }
}

static rt_item *rt_stream_pop_locked(ush_render_thread *rt) {
    rt_item *it = rt->stream_head;
    if (it == NULL) {
        return NULL;
    }
    rt->stream_head = it->next;
    if (rt->stream_head == NULL) {
        rt->stream_tail = NULL;
    }
    it->next = NULL;
    return it;
}

static bool rt_stream_has_frame_locked(const ush_render_thread *rt) {
    for (const rt_item *cur = rt->stream_head; cur != NULL; cur = cur->next) {
        if (cur->kind == RT_ITEM_FRAME) {
            return true;
        }
    }
    return false;
}

static rt_item *rt_stream_detach_frames_locked(ush_render_thread *rt, bool stale_only, uint64_t expected_gen) {
    rt_item *detached = NULL;
    rt_item *prev = NULL;
    rt_item *cur = rt->stream_head;
    while (cur != NULL) {
        rt_item *next = cur->next;
        bool match = cur->kind == RT_ITEM_FRAME && (!stale_only || cur->data.frame->geometry_gen != expected_gen);
        if (match) {
            rt_retire_batch *target = prev != NULL ? &prev->after_retire : &rt->head_retire;
            rt_retire_batch_merge(target, &cur->after_retire);
            rt_retire_batch_clear(&cur->after_retire);
            if (prev != NULL) {
                prev->next = next;
            } else {
                rt->stream_head = next;
            }
            if (rt->stream_tail == cur) {
                rt->stream_tail = prev;
            }
            if (cur->is_retry) {
                rt->pending_is_retry = false;
            }
            cur->next = detached;
            detached = cur;
        } else {
            prev = cur;
        }
        cur = next;
    }
    return detached;
}

static void free_item_list(rt_item *list) {
    while (list != NULL) {
        rt_item *next = list->next;
        rt_item_free(list);
        list = next;
    }
}

static void rt_stream_remove_capture_locked(ush_render_thread *rt, rt_capture_req *req) {
    rt_item *prev = NULL;
    rt_item *cur = rt->stream_head;
    while (cur != NULL) {
        if (cur->kind == RT_ITEM_CAPTURE && cur->data.cap == req) {
            rt_retire_batch *target = prev != NULL ? &prev->after_retire : &rt->head_retire;
            rt_retire_batch_merge(target, &cur->after_retire);
            rt_retire_batch_clear(&cur->after_retire);
            if (prev != NULL) {
                prev->next = cur->next;
            } else {
                rt->stream_head = cur->next;
            }
            if (rt->stream_tail == cur) {
                rt->stream_tail = prev;
            }
            free(cur);
            break;
        }
        prev = cur;
        cur = cur->next;
    }
    owned_frame_free(req->frame);
    req->frame = NULL;
    req->worker_done = true;
    if (rt_is_idle_locked(rt)) {
        pthread_cond_broadcast(&rt->idle_cv);
    }
}

static void cancel_live_captures_locked(ush_render_thread *rt, ush_status reason, bool pending_only) {
    bool any = false;
    rt_capture_req *req = rt->caps_head;
    while (req != NULL) {
        rt_capture_req *next = req->next_live;
        if (req->state == RT_CAP_PENDING) {
            rt_stream_remove_capture_locked(rt, req);
            req->state = RT_CAP_CANCELLED;
            req->status = reason;
            any = true;
            if (!req->caller_waiting) {
                rt_cap_unlink_locked(rt, req);
                rt_capture_req_free(req);
            }
        } else if (!pending_only && req->state == RT_CAP_RUNNING) {
            req->state = RT_CAP_CANCELLED;
            req->status = reason;
            any = true;
        }
        req = next;
    }
    if (any) {
        pthread_cond_broadcast(&rt->cap_cv);
    }
}

static void invoke_caller_wake(ush_render_thread *rt, uint32_t flags, uint64_t geometry_gen) {
    if (rt == NULL || flags == (uint32_t)USH_WAKE_NONE) {
        return;
    }
    uint32_t typed_flags = ush_host_raise_wake_flags(rt->host, flags);
    uint32_t legacy_mask = (uint32_t)(USH_WAKE_PRESENT | USH_WAKE_REDRAW | USH_WAKE_FAILURE);
    bool want_legacy = (flags & legacy_mask) != 0U;

    if (typed_flags != 0U) {
        pthread_mutex_lock(&rt->mu);
        ush_host_wake_typed_fn tfn = rt->wake_typed_fn;
        void *tud = rt->wake_typed_user_data;
        pthread_mutex_unlock(&rt->mu);
        if (tfn != NULL) {
            tfn(tud, typed_flags, geometry_gen);
        }
    }
    if (want_legacy) {
        pthread_mutex_lock(&rt->mu);
        ush_host_wake_fn fn = rt->wake_fn;
        void *ud = rt->wake_user_data;
        pthread_mutex_unlock(&rt->mu);
        if (fn != NULL) {
            fn(ud, geometry_gen);
        }
    }
}

static void invoke_wake_unlocked(ush_render_thread *rt, uint32_t flags, uint64_t geometry_gen) {
    if (flags == (uint32_t)USH_WAKE_NONE) {
        return;
    }
    uint32_t typed_flags = ush_host_raise_wake_flags(rt->host, flags);
    uint32_t legacy_mask = (uint32_t)(USH_WAKE_PRESENT | USH_WAKE_REDRAW | USH_WAKE_FAILURE);
    bool want_legacy = (flags & legacy_mask) != 0U;

    if (typed_flags != 0U && rt->wake_typed_fn != NULL) {
        ush_host_wake_typed_fn tfn = rt->wake_typed_fn;
        void *tud = rt->wake_typed_user_data;
        rt->wake_typed_running = true;
        pthread_mutex_unlock(&rt->mu);
        tfn(tud, typed_flags, geometry_gen);
        pthread_mutex_lock(&rt->mu);
        rt->wake_typed_running = false;
        pthread_cond_broadcast(&rt->wake_cv);
    }
    if (want_legacy && !rt->stop && rt->wake_fn != NULL) {
        ush_host_wake_fn fn = rt->wake_fn;
        void *ud = rt->wake_user_data;
        rt->wake_legacy_running = true;
        pthread_mutex_unlock(&rt->mu);
        fn(ud, geometry_gen);
        pthread_mutex_lock(&rt->mu);
        rt->wake_legacy_running = false;
        pthread_cond_broadcast(&rt->wake_cv);
    }
}

static bool record_worker_failure_locked(ush_render_thread *rt, const char *err, bool backend_lost, bool surface_lost,
                                         rt_item **out_dropped) {
    bool first = !rt->worker_failed;
    rt->worker_failed = true;
    rt->stats.worker_failed = true;
    rt->worker_backend_lost = rt->worker_backend_lost || backend_lost;
    rt->worker_surface_lost = rt->worker_surface_lost || surface_lost;
    if (rt->worker_error[0] == '\0') {
        const char *msg = (err != NULL && err[0] != '\0') ? err : "render worker failed";
        (void)snprintf(rt->worker_error, sizeof rt->worker_error, "%s", msg);
    }
    if (first) {
        rt->worker_failure_pending = true;
    }
    if (out_dropped != NULL) {
        *out_dropped = rt_stream_detach_frames_locked(rt, false, 0U);
    }
    cancel_live_captures_locked(rt, USH_ERR_UNAVAILABLE, false);
    return first;
}

static void exec_op(ush_host *h, rt_item *it) {
    switch (it->op_kind) {
    case RT_OP_SET_IMAGE:
        break;
    case RT_OP_SET_TEXT_OPTICS:
        ush_host_apply_optics_exec(h, it->data.optics);
        break;
    case RT_OP_GLASS_POLICY:
        ush_host_apply_glass_policy_exec(h, it->data.policy.enable_governor, it->data.policy.gpu_timing,
                                         it->data.policy.manual_override, it->data.policy.manual_mode,
                                         it->data.policy.force_reset);
        break;
    case RT_OP_CLOSE_EXT_VK:
        if (it->data.ext_vk != NULL) {
            if (it->data.ext_vk->target != NULL) {
                umber_target_close(it->data.ext_vk->target);
            }
            if (it->data.ext_vk->owned_core != NULL) {
                umber_close(it->data.ext_vk->owned_core);
            }
        }
        break;
    }
}

static void rt_note_image_retired_locked(ush_render_thread *rt, uint64_t count, uint32_t wake_flags) {
    if (count == UINT64_C(0)) {
        return;
    }
    atomic_fetch_add_explicit(&rt->host->image_retire_seq, count, memory_order_acq_rel);
    rt->stats.retired_image_ops += count;
    if (!rt->stop) {
        invoke_wake_unlocked(rt, wake_flags, load_latest_geometry_gen(rt));
    }
}

static void rt_release_pending_upload_locked(ush_render_thread *rt, size_t bytes) {
    if (rt->pending_upload_count > 0U) {
        rt->pending_upload_count--;
    }
    if (rt->pending_upload_bytes >= bytes) {
        rt->pending_upload_bytes -= bytes;
    } else {
        rt->pending_upload_bytes = 0U;
    }
}

static void worker_run_set_image_locked(ush_render_thread *rt, rt_item *it) {
    uint32_t slot = it->data.image.slot;
    size_t bytes = it->data.image.bytes;
    if (rt->worker_failed) {
        rt_release_pending_upload_locked(rt, bytes);
        rt_item_free(it);
        rt->inflight = true;
        rt_note_image_retired_locked(rt, UINT64_C(1), (uint32_t)USH_WAKE_RETIREMENT);
        rt->inflight = false;
        if (rt_is_idle_locked(rt)) {
            pthread_cond_broadcast(&rt->idle_cv);
        }
        return;
    }
    rt->inflight = true;
    pthread_mutex_unlock(&rt->mu);

    char err[USH_HOST_ERROR_SIZE] = "";
    bool backend_lost = false;
    bool surface_lost = false;
    bool ok = ush_host_set_image_exec(rt->host, slot, it->data.image.w, it->data.image.h, it->data.image.rgba, err,
                                      sizeof err, &backend_lost, &surface_lost);
    rt_item_free(it);

    pthread_mutex_lock(&rt->mu);
    rt_release_pending_upload_locked(rt, bytes);
    if (ok) {
        rt->worker_slot_live[slot] = true;
        rt_note_image_retired_locked(rt, UINT64_C(1), (uint32_t)USH_WAKE_RETIREMENT);
    } else {
        rt->worker_slot_live[slot] = false;
        rt->stats.image_upload_errors++;
        rt->image_error_pending = true;
        rt->image_error_slot = slot;
        const char *msg = err[0] != '\0' ? err : "image upload failed";
        (void)snprintf(rt->image_error, sizeof rt->image_error, "%s", msg);
        if (backend_lost || surface_lost) {
            rt_item *dropped = NULL;
            (void)record_worker_failure_locked(rt, rt->image_error, backend_lost, surface_lost, &dropped);
            free_item_list(dropped);
        }
        rt_note_image_retired_locked(rt, UINT64_C(1), (uint32_t)(USH_WAKE_FAILURE | USH_WAKE_RETIREMENT));
    }
    rt->inflight = false;
    if (rt_is_idle_locked(rt)) {
        pthread_cond_broadcast(&rt->idle_cv);
    }
}

static void worker_run_retire_locked(ush_render_thread *rt) {
    rt_retire_batch batch = rt->head_retire;
    rt_retire_batch_clear(&rt->head_retire);
    if (batch.count == UINT64_C(0)) {
        return;
    }
    if (rt->worker_failed) {
        rt->inflight = true;
        rt_note_image_retired_locked(rt, batch.count, (uint32_t)USH_WAKE_RETIREMENT);
        rt->inflight = false;
        if (rt_is_idle_locked(rt)) {
            pthread_cond_broadcast(&rt->idle_cv);
        }
        return;
    }
    bool drop_mask[UMBER_MAX_IMAGES + 1] = {false};
    if (batch.purge) {
        for (uint32_t s = 1U; s <= (uint32_t)UMBER_MAX_IMAGES; s++) {
            if (rt->worker_slot_live[s] || rt_retire_batch_has_slot(&batch, s)) {
                drop_mask[s] = true;
                rt->worker_slot_live[s] = false;
            }
        }
    } else {
        for (int w = 0; w < USH_IMAGE_BIT_WORDS; w++) {
            uint64_t word = batch.drop_bits[w];
            while (word != UINT64_C(0)) {
                uint32_t bit = (uint32_t)__builtin_ctzll(word);
                uint32_t s = (uint32_t)w * 64U + bit + 1U;
                if (s <= (uint32_t)UMBER_MAX_IMAGES) {
                    drop_mask[s] = true;
                    rt->worker_slot_live[s] = false;
                }
                word &= word - UINT64_C(1);
            }
        }
    }
    rt->inflight = true;
    pthread_mutex_unlock(&rt->mu);
    for (uint32_t s = 1U; s <= (uint32_t)UMBER_MAX_IMAGES; s++) {
        if (drop_mask[s]) {
            ush_host_drop_image_exec(rt->host, s);
        }
    }
    pthread_mutex_lock(&rt->mu);
    rt_note_image_retired_locked(rt, batch.count, (uint32_t)USH_WAKE_RETIREMENT);
    rt->inflight = false;
    if (rt_is_idle_locked(rt)) {
        pthread_cond_broadcast(&rt->idle_cv);
    }
}

static void worker_run_close_ext_vk_locked(ush_render_thread *rt, rt_item *it) {
    ush_rt_ext_vk_handle *op = it->data.ext_vk;
    rt->inflight = true;
    pthread_mutex_unlock(&rt->mu);
    exec_op(rt->host, it);
    free(it);
    pthread_mutex_lock(&rt->mu);
    ush_sdl_teardown *td_to_schedule = NULL;
    if (op != NULL) {
        op->item = NULL;
        op->done = true;
        pthread_cond_broadcast(&rt->cap_cv);
        if (!op->caller_waiting) {
            if (op->sdl_handed_off && op->sdl_td != NULL) {
                td_to_schedule = op->sdl_td;
                op->sdl_td = NULL;
            }
            free(op->sdl_td);
            free(op);
        }
    }
    if (td_to_schedule != NULL) {
        pthread_mutex_unlock(&rt->mu);
        bool scheduled = ush_host_schedule_sdl_teardown(td_to_schedule);
        pthread_mutex_lock(&rt->mu);
        if (!scheduled) {
            td_to_schedule->next = rt->retired_sdl_head;
            rt->retired_sdl_head = td_to_schedule;
        }
    }
    rt->inflight = false;
    if (rt_is_idle_locked(rt)) {
        pthread_cond_broadcast(&rt->idle_cv);
    }
}

static void worker_run_op_locked(ush_render_thread *rt, rt_item *it) {
    rt_retire_batch_merge(&rt->head_retire, &it->after_retire);
    rt_retire_batch_clear(&it->after_retire);
    if (it->op_kind == RT_OP_CLOSE_EXT_VK) {
        worker_run_close_ext_vk_locked(rt, it);
        return;
    }
    if (it->op_kind == RT_OP_SET_IMAGE) {
        worker_run_set_image_locked(rt, it);
        return;
    }
    if (rt->worker_failed) {
        rt_item_free(it);
        if (rt_is_idle_locked(rt)) {
            pthread_cond_broadcast(&rt->idle_cv);
        }
        return;
    }
    bool is_policy = it->op_kind == RT_OP_GLASS_POLICY;
    rt->inflight = true;
    pthread_mutex_unlock(&rt->mu);
    exec_op(rt->host, it);
    rt_item_free(it);
    pthread_mutex_lock(&rt->mu);
    if (is_policy) {
        rt->stats.active_glass_mode = (int)rt->host->active_glass_mode;
    }
    rt->inflight = false;
    if (rt_is_idle_locked(rt)) {
        pthread_cond_broadcast(&rt->idle_cv);
    }
}

static void worker_finish_stale_drop_locked(ush_render_thread *rt, rt_item *it, uint64_t latest_gen) {
    rt_retire_batch_merge(&rt->head_retire, &it->after_retire);
    rt_item_free(it);
    rt->stats.stale_frame_drops++;
    rt->inflight = true;
    if (!rt->stop) {
        invoke_wake_unlocked(rt, (uint32_t)USH_WAKE_REDRAW, latest_gen);
    }
    rt->inflight = false;
    if (rt_is_idle_locked(rt)) {
        pthread_cond_broadcast(&rt->idle_cv);
    }
}

static void handle_frame_retry_locked(ush_render_thread *rt, rt_item *it, uint64_t draw_wall_ns) {
    owned_frame *frame = it->data.frame;
    uint64_t latest_gen = load_latest_geometry_gen(rt);
    bool stale = frame->geometry_gen != latest_gen;
    bool drop =
        rt->stop || !rt->drawable || frame->present_gen != rt->present_gen || stale || rt_stream_has_frame_locked(rt);
    if (drop) {
        rt_retire_batch_merge(&rt->head_retire, &it->after_retire);
        rt_item_free(it);
        if (stale) {
            rt->stats.stale_frame_drops++;
            if (!rt->stop) {
                invoke_wake_unlocked(rt, (uint32_t)USH_WAKE_REDRAW, latest_gen);
            }
        }
        rt->inflight = false;
        if (rt_is_idle_locked(rt)) {
            pthread_cond_broadcast(&rt->idle_cv);
        }
        return;
    }
    /* Head-reinsert so the retried frame stays ahead of newer image ops and policy changes. */
    it->is_retry = true;
    rt_stream_prepend_locked(rt, it);
    rt->pending_is_retry = true;
    rt->inflight = false;

    if (draw_wall_ns < (uint64_t)USH_HOST_RETRY_BACKOFF_NS) {
        struct timespec deadline = {0};
        clock_gettime(CLOCK_MONOTONIC, &deadline);
        ush_host_add_ns_to_timespec(&deadline, (uint64_t)USH_HOST_RETRY_BACKOFF_NS - draw_wall_ns);
        (void)pthread_cond_timedwait(&rt->cv, &rt->mu, &deadline);
    }
}

static void handle_frame_outcome_locked(ush_render_thread *rt, rt_item *it, bool resize_ok,
                                        const ush_draw_outcome *out) {
    uint64_t latest_gen = load_latest_geometry_gen(rt);
    if (out->stale_dropped) {
        rt->stats.active_glass_mode = out->glass_mode;
        worker_finish_stale_drop_locked(rt, it, out->stale_latest_gen);
        return;
    }
    ush_host_record_stats_outcome(&rt->stats, out);
    if (!resize_ok || !out->ok) {
        rt_item *dropped = NULL;
        const char *msg = out->error[0] != '\0' ? out->error : (!resize_ok ? "target resize failed" : "draw failed");
        rt_retire_batch_merge(&rt->head_retire, &it->after_retire);
        bool first_fail = record_worker_failure_locked(rt, msg, out->backend_lost, out->surface_lost, &dropped);
        rt_item_free(it);
        free_item_list(dropped);
        if (first_fail && !rt->stop) {
            invoke_wake_unlocked(rt, (uint32_t)USH_WAKE_FAILURE, latest_gen);
        }
        rt->inflight = false;
        if (rt_is_idle_locked(rt)) {
            pthread_cond_broadcast(&rt->idle_cv);
        }
        return;
    }
    if (out->busy) {
        handle_frame_retry_locked(rt, it, out->wall_ns);
        return;
    }
    if (out->staged_present) {
        rt_retire_batch_merge(&rt->head_retire, &it->after_retire);
        rt_item_free(it);
        if (!rt->stop) {
            invoke_wake_unlocked(rt, (uint32_t)USH_WAKE_PRESENT, latest_gen);
        }
        rt->inflight = false;
        if (rt_is_idle_locked(rt)) {
            pthread_cond_broadcast(&rt->idle_cv);
        }
        return;
    }
    if (!out->presented && (out->retry_needed || out->skipped || out->out_of_date)) {
        if (it->skip_retries < (uint32_t)USH_HOST_SKIP_RETRY_LIMIT) {
            it->skip_retries++;
            handle_frame_retry_locked(rt, it, out->wall_ns);
            return;
        }
        rt->redraw_needed = true;
        rt_retire_batch_merge(&rt->head_retire, &it->after_retire);
        rt_item_free(it);
        if (!rt->stop) {
            invoke_wake_unlocked(rt, (uint32_t)USH_WAKE_REDRAW, latest_gen);
        }
        rt->inflight = false;
        if (rt_is_idle_locked(rt)) {
            pthread_cond_broadcast(&rt->idle_cv);
        }
        return;
    }
    rt->redraw_needed = false;
    rt_retire_batch_merge(&rt->head_retire, &it->after_retire);
    rt_item_free(it);
    rt->inflight = false;
    if (rt_is_idle_locked(rt)) {
        pthread_cond_broadcast(&rt->idle_cv);
    }
}

static void worker_run_frame_locked(ush_render_thread *rt, rt_item *it) {
    owned_frame *frame = it->data.frame;
    if (it->is_retry) {
        rt->pending_is_retry = false;
    }
    if (rt->worker_failed || !rt->drawable || frame->present_gen != rt->present_gen) {
        rt_retire_batch_merge(&rt->head_retire, &it->after_retire);
        rt_item_free(it);
        if (rt_is_idle_locked(rt)) {
            pthread_cond_broadcast(&rt->idle_cv);
        }
        return;
    }
    uint64_t latest_gen = load_latest_geometry_gen(rt);
    if (frame->geometry_gen != latest_gen) {
        worker_finish_stale_drop_locked(rt, it, latest_gen);
        return;
    }
    rt->inflight = true;
    pthread_mutex_unlock(&rt->mu);

    latest_gen = load_latest_geometry_gen(rt);
    if (frame->geometry_gen != latest_gen) {
        pthread_mutex_lock(&rt->mu);
        worker_finish_stale_drop_locked(rt, it, latest_gen);
        return;
    }
    bool resize_ok = true;
    if (frame->target_pixel_w != rt->host->draw_pixel_w || frame->target_pixel_h != rt->host->draw_pixel_h) {
        resize_ok = ush_host_apply_resize_exec(rt->host, frame->target_pixel_w, frame->target_pixel_h);
        latest_gen = load_latest_geometry_gen(rt);
        if (frame->geometry_gen != latest_gen) {
            pthread_mutex_lock(&rt->mu);
            worker_finish_stale_drop_locked(rt, it, latest_gen);
            return;
        }
    }

    ush_draw_outcome out = {.glass_mode = (int)rt->host->active_glass_mode};
    if (!resize_ok) {
        ush_host_populate_resize_error(rt->host, &out);
    } else if (frame->test_skip) {
        out.ok = true;
        out.skipped = true;
    } else {
        rt->host->draw_present_gen = frame->present_gen;
        ush_host_draw_frame_exec(rt->host, &frame->view, frame->geometry_gen, frame->has_blur ? frame->blur : NULL,
                                 &out);
    }

    pthread_mutex_lock(&rt->mu);
    handle_frame_outcome_locked(rt, it, resize_ok, &out);
}

static void worker_finish_capture_locked(ush_render_thread *rt, rt_capture_req *req, ush_status st, uint8_t *rgba,
                                         int cw, int ch) {
    req->worker_done = true;
    bool cancelled = req->state == RT_CAP_CANCELLED || rt->stop || !rt->drawable ||
                     req->present_gen != rt->present_gen || req->serial != rt->active_capture_serial;
    if (cancelled) {
        free(rgba);
        if (req->state != RT_CAP_CANCELLED) {
            req->state = RT_CAP_CANCELLED;
            req->status = USH_ERR_UNAVAILABLE;
        }
    } else {
        req->rgba = rgba;
        req->width = cw;
        req->height = ch;
        req->status = st;
        req->state = RT_CAP_DONE;
    }
    pthread_cond_broadcast(&rt->cap_cv);
    if (!req->caller_waiting) {
        rt_cap_unlink_locked(rt, req);
        rt_capture_req_free(req);
    }
}

static void worker_run_capture_locked(ush_render_thread *rt, rt_item *it) {
    rt_retire_batch_merge(&rt->head_retire, &it->after_retire);
    rt_retire_batch_clear(&it->after_retire);
    rt_capture_req *req = it->data.cap;
    free(it);
    bool cancelled = req->state == RT_CAP_CANCELLED || rt->stop || rt->worker_failed || !rt->drawable ||
                     req->present_gen != rt->present_gen || req->serial != rt->active_capture_serial;
    if (cancelled) {
        worker_finish_capture_locked(rt, req, USH_ERR_UNAVAILABLE, NULL, 0, 0);
        if (rt_is_idle_locked(rt)) {
            pthread_cond_broadcast(&rt->idle_cv);
        }
        return;
    }
    req->state = RT_CAP_RUNNING;
    owned_frame *frame = req->frame;
    rt->inflight = true;
    pthread_mutex_unlock(&rt->mu);

    uint8_t *rgba = NULL;
    int cw = 0;
    int ch = 0;
    ush_draw_outcome cap_err = {0};
    ush_status st = ush_host_capture_exec(rt->host, &frame->view, frame->target_pixel_w, frame->target_pixel_h, &rgba,
                                          &cw, &ch, frame->has_blur ? frame->blur : NULL, &cap_err);

    pthread_mutex_lock(&rt->mu);
    worker_finish_capture_locked(rt, req, st, rgba, cw, ch);
    if (st != USH_OK && (cap_err.backend_lost || cap_err.surface_lost)) {
        rt_item *dropped = NULL;
        bool first_fail =
            record_worker_failure_locked(rt, cap_err.error, cap_err.backend_lost, cap_err.surface_lost, &dropped);
        free_item_list(dropped);
        if (first_fail && !rt->stop) {
            invoke_wake_unlocked(rt, (uint32_t)USH_WAKE_FAILURE, load_latest_geometry_gen(rt));
        }
    }
    rt->inflight = false;
    if (rt_is_idle_locked(rt)) {
        pthread_cond_broadcast(&rt->idle_cv);
    }
}

static bool worker_should_pace_frame_locked(const ush_render_thread *rt, const rt_item *head) {
    if (head == NULL || head->kind != RT_ITEM_FRAME || !rt->drawable || rt->worker_failed) {
        return false;
    }
    if (rt->present_wait_fn == NULL && (!rt->host->wsi_direct || rt->host->vk_target == NULL)) {
        return false;
    }
    if (head->data.frame->present_gen != rt->present_gen) {
        return false;
    }
    return head->data.frame->geometry_gen == load_latest_geometry_gen(rt);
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

static void destroy_rt_sync_and_free(ush_render_thread *rt) {
    if (rt->sync_ready) {
        pthread_cond_destroy(&rt->exit_cv);
        pthread_cond_destroy(&rt->cap_cv);
        pthread_cond_destroy(&rt->wake_cv);
        pthread_cond_destroy(&rt->idle_cv);
        pthread_cond_destroy(&rt->cv);
        pthread_mutex_destroy(&rt->mu);
        rt->sync_ready = false;
    }
    free(rt);
}

static void rt_release_unlocked(ush_render_thread *rt) {
    pthread_mutex_lock(&rt->mu);
    uint32_t rem = --rt->refs;
    pthread_mutex_unlock(&rt->mu);
    if (rem == 0U) {
        destroy_rt_sync_and_free(rt);
    }
}

static void worker_drain_on_exit_locked(ush_render_thread *rt) {
    while (rt->stream_head != NULL) {
        rt_item *it = rt_stream_pop_locked(rt);
        if (it->kind == RT_ITEM_OP && it->op_kind == RT_OP_CLOSE_EXT_VK) {
            worker_run_close_ext_vk_locked(rt, it);
        } else if (it->kind == RT_ITEM_CAPTURE) {
            rt_capture_req *req = it->data.cap;
            free(it);
            worker_finish_capture_locked(rt, req, USH_ERR_UNAVAILABLE, NULL, 0, 0);
        } else {
            if (it->kind == RT_ITEM_OP && it->op_kind == RT_OP_SET_IMAGE) {
                rt_release_pending_upload_locked(rt, it->data.image.bytes);
            }
            rt_item_free(it);
        }
    }
    rt_retire_batch_clear(&rt->head_retire);
    rt->pending_is_retry = false;
    rt->inflight = false;
}

static void *worker_main(void *arg) {
    ush_render_thread *rt = arg;
    bool present_paced = false;
    pthread_mutex_lock(&rt->mu);
    for (;;) {
        if (rt->stop) {
            break;
        }
        if (rt->head_retire.count > UINT64_C(0)) {
            present_paced = false;
            worker_run_retire_locked(rt);
            continue;
        }
        rt_item *head = rt->stream_head;
        if (head == NULL) {
            present_paced = false;
            pthread_cond_wait(&rt->cv, &rt->mu);
            continue;
        }
        if (head->kind == RT_ITEM_OP) {
            worker_run_op_locked(rt, rt_stream_pop_locked(rt));
            continue;
        }
        if (head->kind == RT_ITEM_CAPTURE) {
            present_paced = false;
            worker_run_capture_locked(rt, rt_stream_pop_locked(rt));
            continue;
        }
        if (!present_paced && worker_should_pace_frame_locked(rt, head)) {
            worker_wait_presents_locked(rt);
            present_paced = true;
            continue;
        }
        present_paced = false;
        worker_run_frame_locked(rt, rt_stream_pop_locked(rt));
    }

    worker_drain_on_exit_locked(rt);
    ush_host *host_for_close = rt->host;
    pthread_mutex_unlock(&rt->mu);

    /* Close blocking Vulkan/CPU backend objects on the worker within the close deadline. */
    ush_host_close_backend_on_worker(host_for_close);

    pthread_mutex_lock(&rt->mu);
    rt->worker_exited = true;
    pthread_cond_broadcast(&rt->cap_cv);
    pthread_cond_broadcast(&rt->idle_cv);
    pthread_cond_broadcast(&rt->exit_cv);

    bool was_abandoned = rt->abandoned;
    ush_host *abandoned_host = NULL;
    ush_sdl_teardown *host_sdl = NULL;
    ush_sdl_teardown *abandoned_retired_sdl = NULL;
    if (was_abandoned) {
        abandoned_host = rt->host;
        rt->host = NULL;
        host_sdl = rt->abandoned_sdl_td;
        rt->abandoned_sdl_td = NULL;
        abandoned_retired_sdl = rt->retired_sdl_head;
        rt->retired_sdl_head = NULL;
    }
    pthread_mutex_unlock(&rt->mu);

    if (was_abandoned) {
        ush_host_destroyed_fn dfn = NULL;
        void *dud = NULL;
        ush_host_destroy_abandoned(abandoned_host, &dfn, &dud);
        if (host_sdl != NULL && !ush_host_schedule_sdl_teardown(host_sdl)) {
            free(host_sdl);
        }
        while (abandoned_retired_sdl != NULL) {
            ush_sdl_teardown *next = abandoned_retired_sdl->next;
            abandoned_retired_sdl->next = NULL;
            if (!ush_host_schedule_sdl_teardown(abandoned_retired_sdl)) {
                free(abandoned_retired_sdl);
            }
            abandoned_retired_sdl = next;
        }
        if (dfn != NULL) {
            dfn(dud);
        }
    }
    rt_release_unlocked(rt);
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
    bool cap_ok = wake_ok && pthread_cond_init(&rt->cap_cv, &cattr) == 0;
    bool exit_ok = cap_ok && pthread_cond_init(&rt->exit_cv, &cattr) == 0;
    pthread_condattr_destroy(&cattr);
    if (!exit_ok) {
        if (cap_ok) {
            pthread_cond_destroy(&rt->cap_cv);
        }
        if (wake_ok) {
            pthread_cond_destroy(&rt->wake_cv);
        }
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
    rt->present_gen = atomic_load_explicit(&h->present_gen, memory_order_acquire);
    rt->snap_pixel_w = h->pixel_w;
    rt->snap_pixel_h = h->pixel_h;
    rt->snap_geometry_gen = atomic_load_explicit(&h->geometry_gen, memory_order_acquire);
    rt->max_pending_uploads =
        h->max_pending_uploads > 0U ? h->max_pending_uploads : (uint32_t)USH_RT_MAX_PENDING_UPLOADS;
    rt->max_pending_upload_bytes =
        h->max_pending_upload_bytes > 0U ? h->max_pending_upload_bytes : (size_t)USH_RT_MAX_PENDING_UPLOAD_BYTES;
    rt->wake_fn = h->wake_fn;
    rt->wake_user_data = h->wake_user_data;
    rt->wake_typed_fn = h->wake_typed_fn;
    rt->wake_typed_user_data = h->wake_typed_user_data;
    rt->present_wait_fn = h->present_wait_fn;
    rt->present_wait_user_data = h->present_wait_user_data;
    rt->present_wait_timeout_ns = h->present_wait_timeout_ns;
    rt->stats = h->stats;
    if (!init_rt_sync(rt)) {
        free(rt);
        return USH_ERR_UNAVAILABLE;
    }
    rt->refs = 2U;
    if (pthread_create(&rt->thread, NULL, worker_main, rt) != 0) {
        destroy_rt_sync_and_free(rt);
        return USH_ERR_UNAVAILABLE;
    }
    rt->thread_started = true;
    *out = rt;
    return USH_OK;
}

bool ush_rt_close(ush_render_thread *rt, uint64_t timeout_ns, ush_sdl_teardown *abandoned_wsi_td) {
    if (rt == NULL) {
        return true;
    }
    if (!rt->thread_started) {
        destroy_rt_sync_and_free(rt);
        return true;
    }
    pthread_mutex_lock(&rt->mu);
    rt->stop = true;
    cancel_live_captures_locked(rt, USH_ERR_UNAVAILABLE, false);
    pthread_cond_broadcast(&rt->cv);

    struct timespec deadline = {0};
    clock_gettime(CLOCK_MONOTONIC, &deadline);
    ush_host_add_ns_to_timespec(&deadline, timeout_ns);
    while (!rt->worker_exited) {
        int rc = pthread_cond_timedwait(&rt->exit_cv, &rt->mu, &deadline);
        if (rc == ETIMEDOUT) {
            break;
        }
    }
    bool exited = rt->worker_exited;
    ush_sdl_teardown *retired_sdl = rt->retired_sdl_head;
    rt->retired_sdl_head = NULL;
    if (!exited) {
        /* Transfer host and render-thread ownership to the live detached worker to avoid UAF. */
        rt->abandoned = true;
        rt->abandoned_sdl_td = abandoned_wsi_td;
        pthread_t th = rt->thread;
        rt->thread_started = false;
        (void)pthread_detach(th);
        uint32_t rem = --rt->refs;
        pthread_mutex_unlock(&rt->mu);
        while (retired_sdl != NULL) {
            ush_sdl_teardown *next = retired_sdl->next;
            retired_sdl->next = NULL;
            ush_host_exec_sdl_teardown(retired_sdl);
            retired_sdl = next;
        }
        if (rem == 0U) {
            destroy_rt_sync_and_free(rt);
        }
        return false;
    }
    pthread_mutex_unlock(&rt->mu);

    (void)pthread_join(rt->thread, NULL);
    rt->thread_started = false;
    while (retired_sdl != NULL) {
        ush_sdl_teardown *next = retired_sdl->next;
        retired_sdl->next = NULL;
        ush_host_exec_sdl_teardown(retired_sdl);
        retired_sdl = next;
    }
    ush_sdl_teardown *tail_retired = rt->retired_sdl_head;
    rt->retired_sdl_head = NULL;
    while (tail_retired != NULL) {
        ush_sdl_teardown *next = tail_retired->next;
        tail_retired->next = NULL;
        ush_host_exec_sdl_teardown(tail_retired);
        tail_retired = next;
    }
    ush_host_drain_pending_sdl_teardowns();
    rt_release_unlocked(rt);
    return true;
}

ush_sdl_teardown *ush_rt_take_retired_sdl(ush_render_thread *rt) {
    if (rt == NULL) {
        return NULL;
    }
    pthread_mutex_lock(&rt->mu);
    ush_sdl_teardown *list = rt->retired_sdl_head;
    rt->retired_sdl_head = NULL;
    pthread_mutex_unlock(&rt->mu);
    return list;
}

ush_status ush_rt_submit_frame(ush_render_thread *rt, const umber_frame *frame, int pixel_w, int pixel_h,
                               uint64_t geometry_gen, const ush_blur_stage *blur, bool test_skip) {
    uint64_t latest_gen = load_latest_geometry_gen(rt);
    if (geometry_gen != latest_gen) {
        ush_rt_note_stale_drop(rt, latest_gen);
        return USH_OK;
    }
    owned_frame *copy = owned_frame_clone(frame, blur);
    rt_item *it = calloc(1U, sizeof *it);
    if (copy == NULL || it == NULL) {
        owned_frame_free(copy);
        free(it);
        return USH_ERR_NO_MEMORY;
    }
    copy->geometry_gen = geometry_gen;
    copy->test_skip = test_skip;
    copy->target_pixel_w = pixel_w;
    copy->target_pixel_h = pixel_h;
    it->kind = RT_ITEM_FRAME;
    it->data.frame = copy;

    rt_item *superseded = NULL;

    pthread_mutex_lock(&rt->mu);
    if (rt->worker_failed) {
        pthread_mutex_unlock(&rt->mu);
        rt_item_free(it);
        return USH_ERR_UNAVAILABLE;
    }
    if (rt->stop || !rt->drawable) {
        pthread_mutex_unlock(&rt->mu);
        rt_item_free(it);
        return USH_OK;
    }
    latest_gen = load_latest_geometry_gen(rt);
    if (geometry_gen != latest_gen) {
        rt->stats.stale_frame_drops++;
        pthread_mutex_unlock(&rt->mu);
        rt_item_free(it);
        invoke_caller_wake(rt, (uint32_t)USH_WAKE_REDRAW, latest_gen);
        return USH_OK;
    }
    superseded = rt_stream_detach_frames_locked(rt, false, 0U);
    copy->seq = ++rt->next_frame_seq;
    copy->present_gen = rt->present_gen;
    rt_stream_append_locked(rt, it);
    rt->stats.submitted_frames++;
    pthread_cond_signal(&rt->cv);
    pthread_mutex_unlock(&rt->mu);

    free_item_list(superseded);
    return USH_OK;
}

static bool timespec_reached(const struct timespec *deadline) {
    struct timespec now = {0};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return now.tv_sec > deadline->tv_sec || (now.tv_sec == deadline->tv_sec && now.tv_nsec >= deadline->tv_nsec);
}

static bool rt_capture_alloc(const umber_frame *frame, const ush_blur_stage *blur, rt_capture_req **out_req,
                             rt_item **out_it) {
    owned_frame *copy = owned_frame_clone(frame, blur);
    rt_capture_req *req = calloc(1U, sizeof *req);
    rt_item *it = calloc(1U, sizeof *it);
    if (copy == NULL || req == NULL || it == NULL) {
        owned_frame_free(copy);
        free(req);
        free(it);
        return false;
    }
    req->frame = copy;
    req->state = RT_CAP_PENDING;
    req->caller_waiting = true;
    req->status = USH_ERR_UNAVAILABLE;
    it->kind = RT_ITEM_CAPTURE;
    it->data.cap = req;
    *out_req = req;
    *out_it = it;
    return true;
}

static ush_status rt_capture_wait_locked(ush_render_thread *rt, rt_capture_req *req, const struct timespec *deadline,
                                         uint8_t **out_rgba, int *out_w, int *out_h) {
    bool timed_out = false;
    while (req->state == RT_CAP_PENDING || req->state == RT_CAP_RUNNING) {
        int rc = pthread_cond_timedwait(&rt->cap_cv, &rt->mu, deadline);
        if (rc == ETIMEDOUT) {
            timed_out = (req->state == RT_CAP_PENDING || req->state == RT_CAP_RUNNING);
            break;
        }
    }
    ush_status st = req->status;
    if (timed_out) {
        if (req->state == RT_CAP_PENDING) {
            rt_stream_remove_capture_locked(rt, req);
        }
        req->state = RT_CAP_CANCELLED;
        req->status = USH_ERR_TIMEOUT;
        return USH_ERR_TIMEOUT;
    }
    if (req->state == RT_CAP_DONE && st == USH_OK) {
        *out_rgba = req->rgba;
        *out_w = req->width;
        *out_h = req->height;
        req->rgba = NULL;
    }
    return st;
}

ush_status ush_rt_capture_rgba(ush_render_thread *rt, const umber_frame *frame, uint64_t timeout_ns,
                               const struct timespec *deadline, const ush_blur_stage *blur, uint8_t **out_rgba,
                               int *out_w, int *out_h) {
    if (ush_rt_is_worker_thread(rt)) {
        return USH_ERR_DENIED;
    }
    struct timespec local_dl = {0};
    if (deadline == NULL) {
        clock_gettime(CLOCK_MONOTONIC, &local_dl);
        ush_host_add_ns_to_timespec(&local_dl, timeout_ns);
        deadline = &local_dl;
    }

    pthread_mutex_lock(&rt->mu);
    if (rt->stop || rt->worker_failed || !rt->drawable) {
        pthread_mutex_unlock(&rt->mu);
        return USH_ERR_UNAVAILABLE;
    }
    if (timeout_ns == 0U || timespec_reached(deadline)) {
        pthread_mutex_unlock(&rt->mu);
        return USH_ERR_TIMEOUT;
    }
    rt->refs++;
    pthread_mutex_unlock(&rt->mu);

    rt_capture_req *req = NULL;
    rt_item *it = NULL;
    if (!rt_capture_alloc(frame, blur, &req, &it)) {
        rt_release_unlocked(rt);
        return USH_ERR_NO_MEMORY;
    }
    if (timespec_reached(deadline)) {
        free(it);
        rt_capture_req_free(req);
        rt_release_unlocked(rt);
        return USH_ERR_TIMEOUT;
    }

    pthread_mutex_lock(&rt->mu);
    if (rt->stop || rt->worker_failed || !rt->drawable || timespec_reached(deadline)) {
        ush_status fail_st = (rt->stop || rt->worker_failed || !rt->drawable) ? USH_ERR_UNAVAILABLE : USH_ERR_TIMEOUT;
        uint32_t rem = --rt->refs;
        pthread_mutex_unlock(&rt->mu);
        free(it);
        rt_capture_req_free(req);
        if (rem == 0U) {
            destroy_rt_sync_and_free(rt);
        }
        return fail_st;
    }

    if (blur != NULL && (blur->geometry_gen != rt->snap_geometry_gen || blur->present_gen != rt->present_gen)) {
        pthread_mutex_unlock(&rt->mu);
        free(it);
        rt_capture_req_free(req);
        rt_release_unlocked(rt);
        return USH_ERR_UNAVAILABLE;
    }
    cancel_live_captures_locked(rt, USH_ERR_UNAVAILABLE, false);
    req->frame->geometry_gen = rt->snap_geometry_gen;
    req->frame->target_pixel_w = rt->snap_pixel_w;
    req->frame->target_pixel_h = rt->snap_pixel_h;
    req->serial = ++rt->next_capture_serial;
    req->seq = ++rt->next_frame_seq;
    req->present_gen = rt->present_gen;
    req->frame->seq = req->seq;
    req->frame->present_gen = req->present_gen;
    rt->active_capture_serial = req->serial;
    req->next_live = rt->caps_head;
    rt->caps_head = req;
    rt_stream_append_locked(rt, it);
    pthread_cond_broadcast(&rt->cap_cv);
    pthread_cond_signal(&rt->cv);

    ush_status st = rt_capture_wait_locked(rt, req, deadline, out_rgba, out_w, out_h);
    req->caller_waiting = false;
    bool free_now = req->worker_done;
    if (free_now) {
        rt_cap_unlink_locked(rt, req);
    }
    uint32_t rem = --rt->refs;
    pthread_mutex_unlock(&rt->mu);

    if (free_now) {
        rt_capture_req_free(req);
    }
    if (rem == 0U) {
        destroy_rt_sync_and_free(rt);
    }
    return st;
}

ush_status ush_rt_wait_idle_timeout(ush_render_thread *rt, uint64_t timeout_ns) {
    if (ush_rt_is_worker_thread(rt)) {
        return USH_ERR_DENIED;
    }
    pthread_mutex_lock(&rt->mu);
    if (timeout_ns == 0U) {
        bool idle = rt->stop || rt_is_idle_locked(rt);
        pthread_mutex_unlock(&rt->mu);
        return idle ? USH_OK : USH_ERR_TIMEOUT;
    }
    struct timespec deadline = {0};
    clock_gettime(CLOCK_MONOTONIC, &deadline);
    ush_host_add_ns_to_timespec(&deadline, timeout_ns);
    while (!rt->stop && !rt_is_idle_locked(rt)) {
        int rc = pthread_cond_timedwait(&rt->idle_cv, &rt->mu, &deadline);
        if (rc == ETIMEDOUT) {
            break;
        }
    }
    bool done = rt->stop || rt_is_idle_locked(rt);
    pthread_mutex_unlock(&rt->mu);
    return done ? USH_OK : USH_ERR_TIMEOUT;
}

static ush_status push_op_item(ush_render_thread *rt, rt_item *it) {
    pthread_mutex_lock(&rt->mu);
    if (rt->stop || rt->worker_failed) {
        pthread_mutex_unlock(&rt->mu);
        rt_item_free(it);
        return USH_ERR_UNAVAILABLE;
    }
    rt_stream_append_locked(rt, it);
    pthread_cond_signal(&rt->cv);
    pthread_mutex_unlock(&rt->mu);
    return USH_OK;
}

static bool rt_upload_would_exceed_locked(const ush_render_thread *rt, size_t bytes) {
    if (rt->pending_upload_count >= rt->max_pending_uploads) {
        return true;
    }
    if (rt->pending_upload_bytes > rt->max_pending_upload_bytes ||
        bytes > rt->max_pending_upload_bytes - rt->pending_upload_bytes) {
        return true;
    }
    return false;
}

ush_status ush_rt_set_image(ush_render_thread *rt, uint32_t slot, int w, int h_px, const uint8_t *rgba) {
    size_t bytes = (size_t)w * (size_t)h_px * 4U;
    pthread_mutex_lock(&rt->mu);
    if (rt->stop || rt->worker_failed) {
        pthread_mutex_unlock(&rt->mu);
        return USH_ERR_UNAVAILABLE;
    }
    if (rt_upload_would_exceed_locked(rt, bytes)) {
        pthread_mutex_unlock(&rt->mu);
        return USH_ERR_BUSY;
    }
    pthread_mutex_unlock(&rt->mu);

    uint8_t *copy = malloc(bytes);
    rt_item *it = calloc(1U, sizeof *it);
    if (copy == NULL || it == NULL) {
        free(copy);
        free(it);
        return USH_ERR_NO_MEMORY;
    }
    memcpy(copy, rgba, bytes);
    it->kind = RT_ITEM_OP;
    it->op_kind = RT_OP_SET_IMAGE;
    it->data.image.slot = slot;
    it->data.image.w = w;
    it->data.image.h = h_px;
    it->data.image.bytes = bytes;
    it->data.image.rgba = copy;

    pthread_mutex_lock(&rt->mu);
    if (rt->stop || rt->worker_failed) {
        pthread_mutex_unlock(&rt->mu);
        rt_item_free(it);
        return USH_ERR_UNAVAILABLE;
    }
    if (rt_upload_would_exceed_locked(rt, bytes)) {
        pthread_mutex_unlock(&rt->mu);
        rt_item_free(it);
        return USH_ERR_BUSY;
    }
    rt->pending_upload_count++;
    rt->pending_upload_bytes += bytes;
    rt_stream_append_locked(rt, it);
    pthread_cond_signal(&rt->cv);
    pthread_mutex_unlock(&rt->mu);
    return USH_OK;
}

static void rt_enqueue_retire_boundary(ush_render_thread *rt, uint32_t slot) {
    pthread_mutex_lock(&rt->mu);
    if (rt->stop || rt->worker_failed) {
        pthread_mutex_unlock(&rt->mu);
        return;
    }
    rt_retire_batch *target = rt->stream_tail != NULL ? &rt->stream_tail->after_retire : &rt->head_retire;
    target->count++;
    if (slot == 0U) {
        target->purge = true;
    } else {
        rt_retire_batch_set_slot(target, slot);
    }
    pthread_cond_signal(&rt->cv);
    pthread_mutex_unlock(&rt->mu);
}

void ush_rt_drop_image(ush_render_thread *rt, uint32_t slot) {
    rt_enqueue_retire_boundary(rt, slot);
}

void ush_rt_purge_images(ush_render_thread *rt) {
    rt_enqueue_retire_boundary(rt, 0U);
}

void ush_rt_set_text_optics(ush_render_thread *rt, umber_text_optics optics) {
    rt_item *it = calloc(1U, sizeof *it);
    if (it == NULL) {
        return;
    }
    it->kind = RT_ITEM_OP;
    it->op_kind = RT_OP_SET_TEXT_OPTICS;
    it->data.optics = optics;
    (void)push_op_item(rt, it);
}

void ush_rt_set_glass_policy(ush_render_thread *rt, bool enable_governor, bool gpu_timing, bool manual_override,
                             umber_glass manual_mode, bool force_reset) {
    pthread_mutex_lock(&rt->mu);
    if (rt->stop || rt->worker_failed) {
        pthread_mutex_unlock(&rt->mu);
        return;
    }
    if (rt->stream_tail != NULL && rt->stream_tail->kind == RT_ITEM_OP &&
        rt->stream_tail->op_kind == RT_OP_GLASS_POLICY && rt->stream_tail->after_retire.count == UINT64_C(0)) {
        rt_item *tail = rt->stream_tail;
        tail->data.policy.enable_governor = enable_governor;
        tail->data.policy.gpu_timing = gpu_timing;
        tail->data.policy.manual_override = manual_override;
        tail->data.policy.manual_mode = manual_mode;
        tail->data.policy.force_reset = tail->data.policy.force_reset || force_reset;
        pthread_cond_signal(&rt->cv);
        pthread_mutex_unlock(&rt->mu);
        return;
    }
    rt_item *it = calloc(1U, sizeof *it);
    if (it == NULL) {
        pthread_mutex_unlock(&rt->mu);
        return;
    }
    it->kind = RT_ITEM_OP;
    it->op_kind = RT_OP_GLASS_POLICY;
    it->data.policy.enable_governor = enable_governor;
    it->data.policy.gpu_timing = gpu_timing;
    it->data.policy.manual_override = manual_override;
    it->data.policy.manual_mode = manual_mode;
    it->data.policy.force_reset = force_reset;
    rt_stream_append_locked(rt, it);
    pthread_cond_signal(&rt->cv);
    pthread_mutex_unlock(&rt->mu);
}

ush_rt_ext_vk_handle *ush_rt_prepare_external_vk_close(void) {
    ush_rt_ext_vk_handle *prep = calloc(1U, sizeof *prep);
    rt_item *it = calloc(1U, sizeof *it);
    ush_sdl_teardown *td = calloc(1U, sizeof *td);
    if (prep == NULL || it == NULL || td == NULL) {
        free(prep);
        free(it);
        free(td);
        return NULL;
    }
    it->kind = RT_ITEM_OP;
    it->op_kind = RT_OP_CLOSE_EXT_VK;
    it->data.ext_vk = prep;
    prep->item = it;
    prep->sdl_td = td;
    return prep;
}

void ush_rt_free_prepared_external_vk_close(ush_rt_ext_vk_handle *prep) {
    if (prep == NULL) {
        return;
    }
    free(prep->item);
    free(prep->sdl_td);
    free(prep);
}

bool ush_rt_close_external_vk_bounded(ush_render_thread *rt, ush_rt_ext_vk_handle *prep, umber_target *target,
                                      umber *owned_core, SDL_Window *window, bool sdl_vulkan_loaded,
                                      bool sdl_video_inited, uint64_t timeout_ns, bool *out_sdl_handed_off) {
    if (out_sdl_handed_off != NULL) {
        *out_sdl_handed_off = false;
    }
    if (rt == NULL || prep == NULL || prep->item == NULL || (target == NULL && owned_core == NULL)) {
        return false;
    }
    pthread_mutex_lock(&rt->mu);
    if (rt->stop) {
        pthread_mutex_unlock(&rt->mu);
        return false;
    }
    prep->target = target;
    prep->owned_core = owned_core;
    prep->done = false;
    prep->caller_waiting = true;
    prep->sdl_handed_off = false;
    if (prep->sdl_td != NULL) {
        prep->sdl_td->window = window;
        prep->sdl_td->sdl_vulkan_loaded = sdl_vulkan_loaded;
        prep->sdl_td->sdl_video_inited = sdl_video_inited;
    }
    rt->refs++;
    rt_stream_append_locked(rt, prep->item);
    pthread_cond_signal(&rt->cv);

    struct timespec deadline = {0};
    clock_gettime(CLOCK_MONOTONIC, &deadline);
    ush_host_add_ns_to_timespec(&deadline, timeout_ns);
    while (!prep->done && !rt->worker_exited) {
        if (timeout_ns == 0U) {
            break;
        }
        int rc = pthread_cond_timedwait(&rt->cap_cv, &rt->mu, &deadline);
        if (rc == ETIMEDOUT) {
            break;
        }
    }
    bool completed = prep->done;
    bool handoff = !completed && (window != NULL || sdl_vulkan_loaded || sdl_video_inited);
    prep->sdl_handed_off = handoff;
    prep->caller_waiting = false;
    uint32_t rem = --rt->refs;
    pthread_mutex_unlock(&rt->mu);

    if (out_sdl_handed_off != NULL) {
        *out_sdl_handed_off = handoff;
    }
    if (completed) {
        free(prep->sdl_td);
        free(prep);
    }
    if (rem == 0U) {
        destroy_rt_sync_and_free(rt);
    }
    return true;
}

void ush_rt_on_geometry_change(ush_render_thread *rt, int pixel_w, int pixel_h, uint64_t geometry_gen) {
    rt_item *dropped = NULL;

    pthread_mutex_lock(&rt->mu);
    rt->snap_pixel_w = pixel_w;
    rt->snap_pixel_h = pixel_h;
    rt->snap_geometry_gen = geometry_gen;
    dropped = rt_stream_detach_frames_locked(rt, true, geometry_gen);
    if (dropped != NULL) {
        rt->stats.stale_frame_drops++;
        if (rt_is_idle_locked(rt)) {
            pthread_cond_broadcast(&rt->idle_cv);
        }
    }
    pthread_mutex_unlock(&rt->mu);

    if (dropped != NULL) {
        free_item_list(dropped);
        invoke_caller_wake(rt, (uint32_t)USH_WAKE_REDRAW, geometry_gen);
    }
}

void ush_rt_note_stale_drop(ush_render_thread *rt, uint64_t geometry_gen) {
    pthread_mutex_lock(&rt->mu);
    rt->stats.stale_frame_drops++;
    pthread_mutex_unlock(&rt->mu);

    invoke_caller_wake(rt, (uint32_t)USH_WAKE_REDRAW, geometry_gen);
}

void ush_rt_note_ui_present(ush_render_thread *rt, bool succeeded) {
    pthread_mutex_lock(&rt->mu);
    rt->stats.last_presented = succeeded;
    if (succeeded) {
        rt->stats.presented_frames++;
    }
    pthread_mutex_unlock(&rt->mu);
}

void ush_rt_set_wake_callback(ush_render_thread *rt, ush_host_wake_fn fn, void *user_data) {
    bool on_worker = ush_rt_is_worker_thread(rt);
    pthread_mutex_lock(&rt->mu);
    rt->wake_fn = fn;
    rt->wake_user_data = user_data;
    if (!on_worker) {
        while (rt->wake_legacy_running) {
            pthread_cond_wait(&rt->wake_cv, &rt->mu);
        }
    }
    pthread_mutex_unlock(&rt->mu);
}

void ush_rt_set_typed_wake_callback(ush_render_thread *rt, ush_host_wake_typed_fn fn, void *user_data) {
    bool on_worker = ush_rt_is_worker_thread(rt);
    pthread_mutex_lock(&rt->mu);
    rt->wake_typed_fn = fn;
    rt->wake_typed_user_data = user_data;
    if (!on_worker) {
        while (rt->wake_typed_running) {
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

void ush_rt_set_drawable(ush_render_thread *rt, bool drawable, uint64_t present_gen) {
    rt_item *dropped = NULL;
    pthread_mutex_lock(&rt->mu);
    if (rt->drawable == drawable && rt->present_gen == present_gen) {
        pthread_mutex_unlock(&rt->mu);
        return;
    }
    rt->drawable = drawable;
    rt->present_gen = present_gen;
    if (!drawable) {
        dropped = rt_stream_detach_frames_locked(rt, false, 0U);
        cancel_live_captures_locked(rt, USH_ERR_UNAVAILABLE, false);
        if (rt_is_idle_locked(rt)) {
            pthread_cond_broadcast(&rt->idle_cv);
        }
    }
    pthread_cond_signal(&rt->cv);
    pthread_mutex_unlock(&rt->mu);
    free_item_list(dropped);
}

uint64_t ush_rt_capture_serial(const ush_render_thread *rt) {
    if (rt == NULL) {
        return 0U;
    }
    ush_render_thread *mut = rt->host->rt;
    pthread_mutex_lock(&mut->mu);
    uint64_t s = mut->next_capture_serial;
    pthread_mutex_unlock(&mut->mu);
    return s;
}

bool ush_rt_wait_capture_serial(ush_render_thread *rt, uint64_t min_serial, uint64_t timeout_ns) {
    if (rt == NULL) {
        return false;
    }
    pthread_mutex_lock(&rt->mu);
    struct timespec deadline = {0};
    clock_gettime(CLOCK_MONOTONIC, &deadline);
    ush_host_add_ns_to_timespec(&deadline, timeout_ns);
    while (!rt->stop && rt->next_capture_serial < min_serial) {
        int rc = pthread_cond_timedwait(&rt->cap_cv, &rt->mu, &deadline);
        if (rc == ETIMEDOUT) {
            break;
        }
    }
    bool reached = rt->next_capture_serial >= min_serial;
    pthread_mutex_unlock(&rt->mu);
    return reached;
}

uint32_t ush_rt_ref_count(const ush_render_thread *rt) {
    if (rt == NULL) {
        return 0U;
    }
    ush_render_thread *mut = rt->host->rt;
    pthread_mutex_lock(&mut->mu);
    uint32_t n = mut->refs;
    pthread_mutex_unlock(&mut->mu);
    return n;
}

size_t ush_rt_live_capture_count(const ush_render_thread *rt) {
    if (rt == NULL) {
        return 0U;
    }
    ush_render_thread *mut = rt->host->rt;
    pthread_mutex_lock(&mut->mu);
    size_t n = 0U;
    for (const rt_capture_req *req = mut->caps_head; req != NULL; req = req->next_live) {
        n++;
    }
    pthread_mutex_unlock(&mut->mu);
    return n;
}

size_t ush_rt_queued_capture_count(const ush_render_thread *rt) {
    if (rt == NULL) {
        return 0U;
    }
    ush_render_thread *mut = rt->host->rt;
    pthread_mutex_lock(&mut->mu);
    size_t n = 0U;
    for (const rt_item *it = mut->stream_head; it != NULL; it = it->next) {
        if (it->kind == RT_ITEM_CAPTURE) {
            n++;
        }
    }
    pthread_mutex_unlock(&mut->mu);
    return n;
}

bool ush_rt_has_pending_retry(const ush_render_thread *rt) {
    if (rt == NULL) {
        return false;
    }
    ush_render_thread *mut = rt->host->rt;
    pthread_mutex_lock(&mut->mu);
    bool retry = mut->pending_is_retry || mut->redraw_needed;
    pthread_mutex_unlock(&mut->mu);
    return retry;
}

bool ush_rt_take_redraw_needed(ush_render_thread *rt) {
    if (rt == NULL) {
        return false;
    }
    pthread_mutex_lock(&rt->mu);
    bool needed = rt->redraw_needed;
    rt->redraw_needed = false;
    pthread_mutex_unlock(&rt->mu);
    return needed;
}

bool ush_rt_has_worker_failure(const ush_render_thread *rt) {
    if (rt == NULL) {
        return false;
    }
    ush_render_thread *mut = rt->host->rt;
    pthread_mutex_lock(&mut->mu);
    bool pending = mut->worker_failure_pending;
    pthread_mutex_unlock(&mut->mu);
    return pending;
}

bool ush_rt_take_worker_failure(ush_render_thread *rt, char *out_error, size_t error_cap, bool *out_backend_lost,
                                bool *out_surface_lost) {
    pthread_mutex_lock(&rt->mu);
    if (!rt->worker_failure_pending) {
        pthread_mutex_unlock(&rt->mu);
        return false;
    }
    if (out_error != NULL && error_cap > 0U) {
        (void)snprintf(out_error, error_cap, "%s", rt->worker_error);
    }
    if (out_backend_lost != NULL) {
        *out_backend_lost = rt->worker_backend_lost;
    }
    if (out_surface_lost != NULL) {
        *out_surface_lost = rt->worker_surface_lost;
    }
    rt->worker_failure_pending = false;
    pthread_mutex_unlock(&rt->mu);
    return true;
}

bool ush_rt_has_image_error(const ush_render_thread *rt) {
    if (rt == NULL) {
        return false;
    }
    ush_render_thread *mut = rt->host->rt;
    pthread_mutex_lock(&mut->mu);
    bool pending = mut->image_error_pending;
    pthread_mutex_unlock(&mut->mu);
    return pending;
}

bool ush_rt_take_image_error(ush_render_thread *rt, uint32_t *out_slot, char *out_error, size_t error_cap) {
    if (rt == NULL) {
        return false;
    }
    pthread_mutex_lock(&rt->mu);
    if (!rt->image_error_pending) {
        pthread_mutex_unlock(&rt->mu);
        return false;
    }
    if (out_slot != NULL) {
        *out_slot = rt->image_error_slot;
    }
    if (out_error != NULL && error_cap > 0U) {
        (void)snprintf(out_error, error_cap, "%s", rt->image_error);
    }
    rt->image_error_pending = false;
    pthread_mutex_unlock(&rt->mu);
    return true;
}

void ush_rt_stats_get(const ush_render_thread *rt, ush_host_stats *out) {
    ush_render_thread *mut = rt->host->rt;
    pthread_mutex_lock(&mut->mu);
    *out = mut->stats;
    out->geometry_gen = load_latest_geometry_gen(mut);
    out->present_gen = mut->present_gen;
    pthread_mutex_unlock(&mut->mu);
}
