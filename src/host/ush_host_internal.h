#ifndef USH_HOST_INTERNAL_H
#define USH_HOST_INTERNAL_H

#include "ush_glass_internal.h"

#include <umber-shell/host_testing.h>

#include <pthread.h>
#include <stdatomic.h>
#include <umber/gate.h>

enum {
    USH_HOST_DEFAULT_WIDTH = 1280,
    USH_HOST_DEFAULT_HEIGHT = 800,
    USH_HOST_FRAMES_IN_FLIGHT = 2,
    USH_HOST_PENDING_RECORDS = 4,
    USH_SYNC_SETTLE_RING = 8,
    USH_HOST_RETRY_BACKOFF_NS = 4000000,
    USH_HOST_SKIP_RETRY_LIMIT = 3,
    USH_HOST_ERROR_SIZE = 256,
    USH_EVENT_MAX_COALESCE = 64,
};

#define USH_HOST_DEFAULT_BUDGET_NS UINT64_C(1000000)
#define USH_HOST_PRESENT_WAIT_TIMEOUT_NS UINT64_C(20000000)
#define USH_HOST_DEFAULT_WAIT_IDLE_NS UINT64_C(5000000000)
#define USH_HOST_DEFAULT_CAPTURE_TIMEOUT_NS UINT64_C(5000000000)
#define USH_HOST_DEFAULT_CLOSE_TIMEOUT_NS UINT64_C(2000000000)

typedef struct ush_render_thread ush_render_thread;
typedef struct ush_draw_outcome ush_draw_outcome;
typedef struct ush_rt_ext_vk_handle ush_rt_ext_vk_handle;

typedef int (*ush_present_wait_fn)(void *user_data, umber_target *target, uint32_t max_in_flight, uint64_t timeout_ns);
typedef umber_poll_status (*ush_poll_record_fn)(void *user_data, umber *core, umber_record *record);
typedef void (*ush_draw_exec_fn)(void *user_data, ush_host *h, const umber_frame *frame, uint64_t expected_geometry_gen,
                                 ush_draw_outcome *out);
typedef bool (*ush_present_blit_fn)(void *user_data, SDL_Window *window, const uint8_t *rgba, int w, int h_px);
typedef void (*ush_host_destroyed_fn)(void *user_data);

struct ush_draw_outcome {
    bool ok;
    bool presented;
    bool staged_present;
    bool busy;
    bool skipped;
    bool out_of_date;
    bool retry_needed;
    bool fatal_error;
    bool backend_lost;
    bool surface_lost;
    bool stale_dropped;
    uint64_t stale_latest_gen;
    uint64_t cpu_ns;
    uint64_t gpu_ns;
    uint64_t wall_ns;
    int glass_mode;
    bool budget_overrun;
    char error[USH_HOST_ERROR_SIZE];
};

typedef struct ush_pending_record {
    umber_record record;
    uint32_t lenses;
    uint64_t policy_epoch;
    uint64_t device_generation;
    bool valid;
} ush_pending_record;

typedef struct ush_sync_vk_submit {
    uint64_t frame;
    uint64_t core_id;
} ush_sync_vk_submit;

typedef struct ush_sdl_teardown {
    struct ush_sdl_teardown *next;
    SDL_Window *window;
    SDL_Renderer *renderer;
    SDL_Texture *texture;
    bool sdl_vulkan_loaded;
    bool sdl_video_inited;
} ush_sdl_teardown;

typedef struct ush_present_staging {
    pthread_mutex_t mu;
    bool mu_ready;
    uint8_t *rgba;
    size_t cap;
    int width;
    int height;
    uint64_t geometry_gen;
    uint64_t present_gen;
    bool ready;
} ush_present_staging;

typedef struct ush_blur_stage {
    uint64_t geometry_gen;
    uint64_t present_gen;
    int logical_w;
    int logical_h;
    uint32_t count;
    ush_blur_rect rects[USH_BLUR_MAX_REGIONS];
    ush_glass_state glass;
} ush_blur_stage;

struct ush_host {
    ush_backend_kind requested_backend;
    ush_present_mode present_mode;
    bool offscreen;
    bool resizable;
    bool use_render_thread;
    bool enable_governor;
    bool gpu_timing_enabled;
    uint64_t frame_budget_ns;
    uint32_t max_pending_uploads;
    size_t max_pending_upload_bytes;

    bool sdl_video_inited;
    bool sdl_vulkan_loaded;
    SDL_Window *window;
    SDL_Renderer *sdl_renderer;
    SDL_Texture *sdl_texture;
    int sdl_tex_w;
    int sdl_tex_h;
    bool sdl_renderer_failed;
    ush_sdl_teardown *wsi_teardown;
    ush_see_through *see_through;
    _Atomic ush_see_through_state see_through_state;
    atomic_bool has_glass;
    ush_blur_stage blur;

    pthread_t owner_thread;
    int logical_w;
    int logical_h;
    int pixel_w;
    int pixel_h;
    int draw_pixel_w;
    int draw_pixel_h;
    uint64_t draw_present_gen;
    float scale_x;
    float scale_y;
    float text_scale;
    bool text_scale_reset_pending;
    float viewport_w;
    float viewport_h;
    _Atomic uint64_t geometry_gen;
    _Atomic uint64_t present_gen;
    _Atomic bool drawable_snapshot;
    _Atomic uint32_t wake_flags;
    _Atomic uint64_t image_retire_seq;
    bool drawable;
    uint64_t clock_open_ns;
    uint64_t hidden_since_ns;
    uint64_t hidden_total_ns;
    bool offscreen_hidden;
    bool focused;
    bool cancel_interaction_pending;
    double refresh_hz;

    ush_host_wake_fn wake_fn;
    void *wake_user_data;
    ush_host_wake_typed_fn wake_typed_fn;
    void *wake_typed_user_data;
    ush_present_wait_fn present_wait_fn;
    void *present_wait_user_data;
    uint64_t present_wait_timeout_ns;
    ush_poll_record_fn poll_record_fn;
    void *poll_record_user_data;
    ush_draw_exec_fn draw_exec_fn;
    void *draw_exec_user_data;
    bool test_skip_next_frame;
    ush_present_blit_fn present_blit_fn;
    void *present_blit_user_data;
    ush_host_destroyed_fn destroyed_fn;
    void *destroyed_user_data;
    uint64_t close_timeout_ns;

    umber *measure_core;
    umber_backend *vk_backend;
    umber *vk_core;
    umber_target *vk_target;
    umber_cpu *cpu;
    uint8_t *cpu_rgba;
    size_t cpu_rgba_cap;
    ush_present_staging staging;

    bool vulkan_active;
    bool prepare_cold_frame;
    bool wsi_direct;
    umber_text_optics text_optics;

    ush_pending_record pending_records[USH_HOST_PENDING_RECORDS];
    int pending_head;
    int pending_count;
    umber_record draw_records[2];
    ush_sync_vk_submit sync_vk_submits[USH_SYNC_SETTLE_RING];
    uint32_t sync_vk_submit_head;
    int draw_record_idx;
    umber_record capture_record;
    uint64_t device_generation;

    umber_gate_governor governor;
    uint64_t policy_epoch;
    umber_glass active_glass_mode;
    bool manual_glass_override;
    umber_glass manual_glass_mode;
    bool policy_enable_governor;
    bool policy_gpu_timing;
    bool policy_manual_override;
    umber_glass policy_manual_mode;

    ush_host_stats stats;
    bool sync_last_busy;
    bool sync_redraw_needed;
    bool sync_failure_pending;
    bool sync_backend_lost;
    bool sync_surface_lost;
    char sync_error[USH_HOST_ERROR_SIZE];
    bool sync_slot_live[UMBER_MAX_IMAGES + 1];
    bool sync_image_error_pending;
    uint32_t sync_image_error_slot;
    char sync_image_error[USH_HOST_ERROR_SIZE];
    ush_render_thread *rt;
};

static inline bool ush_host_acquire_video(void) {
    ush_status status = ush_desktop_prepare(NULL);
    return (status == USH_OK || status == USH_ERR_BUSY) && SDL_InitSubSystem(SDL_INIT_VIDEO);
}

uint64_t ush_host_now_ns(void);
void ush_host_add_ns_to_timespec(struct timespec *ts, uint64_t delta_ns);
umber_text_optics ush_host_resolve_text_optics(umber_text_optics optics);
bool ush_host_window_is_hidden(SDL_Window *window);
bool ush_host_can_use_sdl_wsi(void);
ush_present_mode ush_host_resolve_wsi_present_mode(ush_present_mode requested, const char *video_driver,
                                                   const char *backend_desc, const char *cache_id);
bool ush_host_blit_rgba_to_window(SDL_Window *window, const uint8_t *rgba, int w, int h_px);
bool ush_host_ensure_cpu_buf(ush_host *h, int width, int height);
bool ush_host_apply_resize_exec(ush_host *h, int pixel_w, int pixel_h);
void ush_host_apply_optics_exec(ush_host *h, umber_text_optics optics);
void ush_host_apply_glass_policy_exec(ush_host *h, bool enable_governor, bool gpu_timing, bool manual_override,
                                      umber_glass manual_mode, bool force_reset);
bool ush_host_set_image_exec(ush_host *h, uint32_t slot, int width, int height, const uint8_t *rgba, char *out_err,
                             size_t err_cap, bool *out_backend_lost, bool *out_surface_lost);
void ush_host_drop_image_exec(ush_host *h, uint32_t slot);
uint32_t ush_host_raise_wake_flags(ush_host *h, uint32_t flags);
void ush_host_poll_pending_records(ush_host *h, uint64_t *out_gpu_ns, bool *out_overrun);
void ush_host_discard_pending_records(ush_host *h);
bool ush_host_enqueue_pending_record(ush_host *h, const umber_record *rec, uint32_t lenses, uint64_t policy_epoch,
                                     uint64_t device_generation);
void ush_host_draw_frame_exec(ush_host *h, const umber_frame *frame, uint64_t expected_geometry_gen,
                              const ush_blur_stage *blur, ush_draw_outcome *out);
ush_status ush_host_capture_exec(ush_host *h, const umber_frame *frame, int pixel_w, int pixel_h, uint8_t **out_rgba,
                                 int *out_w, int *out_h, const ush_blur_stage *blur, ush_draw_outcome *out_err);
void ush_host_populate_resize_error(ush_host *h, ush_draw_outcome *out);
void ush_host_record_stats_outcome(ush_host_stats *stats, const ush_draw_outcome *out);
void ush_host_close_backend_on_worker(ush_host *h);
void ush_host_destroy_abandoned(ush_host *h, ush_host_destroyed_fn *out_fn, void **out_ud);
void ush_host_note_sync_vulkan_submit(ush_host *h, uint64_t frame, uint64_t core_id);
void ush_host_exec_sdl_teardown(ush_sdl_teardown *td);
bool ush_host_schedule_sdl_teardown(ush_sdl_teardown *td);
void ush_host_drain_pending_sdl_teardowns(void);

void ush_host_set_present_wait_hook(ush_host *h, ush_present_wait_fn fn, void *user_data, uint64_t timeout_ns);
void ush_host_set_poll_record_hook(ush_host *h, ush_poll_record_fn fn, void *user_data);
void ush_host_set_draw_exec_hook(ush_host *h, ush_draw_exec_fn fn, void *user_data);
void ush_host_set_present_blit_hook(ush_host *h, ush_present_blit_fn fn, void *user_data);
void ush_host_set_destroyed_hook(ush_host *h, ush_host_destroyed_fn fn, void *user_data);
void ush_host_set_close_timeout(ush_host *h, uint64_t timeout_ns);
void ush_studio_window_set_wsi_direct_for_test(ush_studio_window *win, bool wsi_direct);

ush_status ush_rt_open(ush_host *h, ush_render_thread **out);
bool ush_rt_close(ush_render_thread *rt, uint64_t timeout_ns, ush_sdl_teardown *abandoned_wsi_td);
bool ush_rt_is_worker_thread(const ush_render_thread *rt);
ush_status ush_rt_submit_frame(ush_render_thread *rt, const umber_frame *frame, int pixel_w, int pixel_h,
                               uint64_t geometry_gen, const ush_blur_stage *blur, bool test_skip);
ush_status ush_rt_capture_rgba(ush_render_thread *rt, const umber_frame *frame, uint64_t timeout_ns,
                               const struct timespec *deadline, const ush_blur_stage *blur, uint8_t **out_rgba,
                               int *out_w, int *out_h);
ush_status ush_rt_wait_idle_timeout(ush_render_thread *rt, uint64_t timeout_ns);
ush_status ush_rt_set_image(ush_render_thread *rt, uint32_t slot, int width, int height, const uint8_t *rgba);
void ush_rt_drop_image(ush_render_thread *rt, uint32_t slot);
void ush_rt_purge_images(ush_render_thread *rt);
void ush_rt_set_text_optics(ush_render_thread *rt, umber_text_optics optics);
void ush_rt_set_glass_policy(ush_render_thread *rt, bool enable_governor, bool gpu_timing, bool manual_override,
                             umber_glass manual_mode, bool force_reset);
ush_rt_ext_vk_handle *ush_rt_prepare_external_vk_close(void);
void ush_rt_free_prepared_external_vk_close(ush_rt_ext_vk_handle *prep);
bool ush_rt_close_external_vk_bounded(ush_render_thread *rt, ush_rt_ext_vk_handle *prep, umber_target *target,
                                      umber *owned_core, SDL_Window *window, bool sdl_vulkan_loaded,
                                      bool sdl_video_inited, uint64_t timeout_ns, bool *out_sdl_handed_off);
ush_sdl_teardown *ush_rt_take_retired_sdl(ush_render_thread *rt);
void ush_rt_on_geometry_change(ush_render_thread *rt, int pixel_w, int pixel_h, uint64_t geometry_gen);
void ush_rt_note_stale_drop(ush_render_thread *rt, uint64_t geometry_gen);
void ush_rt_note_ui_present(ush_render_thread *rt, bool succeeded);
void ush_rt_set_wake_callback(ush_render_thread *rt, ush_host_wake_fn fn, void *user_data);
void ush_rt_set_typed_wake_callback(ush_render_thread *rt, ush_host_wake_typed_fn fn, void *user_data);
void ush_rt_set_present_wait_hook(ush_render_thread *rt, ush_present_wait_fn fn, void *user_data, uint64_t timeout_ns);
void ush_rt_set_drawable(ush_render_thread *rt, bool drawable, uint64_t present_gen);
uint64_t ush_rt_capture_serial(const ush_render_thread *rt);
bool ush_rt_wait_capture_serial(ush_render_thread *rt, uint64_t min_serial, uint64_t timeout_ns);
uint32_t ush_rt_ref_count(const ush_render_thread *rt);
size_t ush_rt_live_capture_count(const ush_render_thread *rt);
size_t ush_rt_queued_capture_count(const ush_render_thread *rt);
bool ush_rt_has_pending_retry(const ush_render_thread *rt);
bool ush_rt_take_redraw_needed(ush_render_thread *rt);
bool ush_rt_has_worker_failure(const ush_render_thread *rt);
bool ush_rt_take_worker_failure(ush_render_thread *rt, char *out_error, size_t error_cap, bool *out_backend_lost,
                                bool *out_surface_lost);
bool ush_rt_has_image_error(const ush_render_thread *rt);
bool ush_rt_take_image_error(ush_render_thread *rt, uint32_t *out_slot, char *out_error, size_t error_cap);
void ush_rt_stats_get(const ush_render_thread *rt, ush_host_stats *out);

/* Sends packed glass; ush_see_through_set_glass packs and calls it. */
void ush_see_through_send_glass(ush_see_through *st, const ush_glass_state *state);

#endif
