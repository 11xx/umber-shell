#ifndef USH_HOST_INTERNAL_H
#define USH_HOST_INTERNAL_H

#include <umber-shell/host.h>

#include <pthread.h>
#include <stdatomic.h>
#include <umber/gate.h>

enum {
    USH_HOST_DEFAULT_WIDTH = 1280,
    USH_HOST_DEFAULT_HEIGHT = 800,
    USH_HOST_FRAMES_IN_FLIGHT = 2,
    USH_HOST_RETRY_BACKOFF_NS = 4000000,
};

#define USH_HOST_DEFAULT_BUDGET_NS UINT64_C(1000000)
#define USH_HOST_PRESENT_WAIT_TIMEOUT_NS UINT64_C(20000000)

typedef struct ush_render_thread ush_render_thread;
typedef int (*ush_present_wait_fn)(void *user_data, umber_target *target, uint32_t max_in_flight, uint64_t timeout_ns);

typedef struct ush_draw_outcome {
    bool ok;
    bool presented;
    bool busy;
    bool stale_dropped;
    uint64_t stale_latest_gen;
    uint64_t cpu_ns;
    uint64_t gpu_ns;
    uint64_t wall_ns;
    int glass_mode;
    bool budget_overrun;
} ush_draw_outcome;

struct ush_host {
    ush_backend_kind requested_backend;
    ush_present_mode present_mode;
    bool offscreen;
    bool resizable;
    bool use_render_thread;
    bool enable_governor;
    uint64_t frame_budget_ns;

    bool sdl_video_inited;
    bool sdl_vulkan_loaded;
    SDL_Window *window;

    int logical_w;
    int logical_h;
    int pixel_w;
    int pixel_h;
    int draw_pixel_w;
    int draw_pixel_h;
    float scale_x;
    float scale_y;
    float text_scale;
    bool text_scale_reset_pending;
    float viewport_w;
    float viewport_h;
    _Atomic uint64_t geometry_gen;
    uint64_t present_gen;
    bool drawable;

    ush_host_wake_fn wake_fn;
    void *wake_user_data;
    ush_present_wait_fn present_wait_fn;
    void *present_wait_user_data;
    uint64_t present_wait_timeout_ns;

    umber *measure_core;
    umber_backend *vk_backend;
    umber *vk_core;
    umber_target *vk_target;
    umber_cpu *cpu;
    uint8_t *cpu_rgba;
    size_t cpu_rgba_cap;

    bool vulkan_active;
    bool wsi_direct;
    umber_text_optics text_optics;

    umber_record records[USH_HOST_FRAMES_IN_FLIGHT];
    bool record_pending[USH_HOST_FRAMES_IN_FLIGHT];
    uint32_t record_lenses[USH_HOST_FRAMES_IN_FLIGHT];
    uint64_t record_policy_epoch[USH_HOST_FRAMES_IN_FLIGHT];
    int record_next;

    umber_gate_governor governor;
    uint64_t policy_epoch;
    umber_glass active_glass_mode;
    bool manual_glass_override;
    umber_glass manual_glass_mode;
    bool policy_enable_governor;
    bool policy_manual_override;
    umber_glass policy_manual_mode;

    ush_host_stats stats;
    bool sync_last_busy;
    ush_render_thread *rt;
};

uint64_t ush_host_now_ns(void);
umber_text_optics ush_host_resolve_text_optics(umber_text_optics optics);
bool ush_host_window_is_hidden(SDL_Window *window);
bool ush_host_can_use_sdl_wsi(void);
void ush_host_blit_rgba_to_window(SDL_Window *window, const uint8_t *rgba, int w, int h_px);
bool ush_host_ensure_cpu_buf(ush_host *h, int width, int height);
bool ush_host_apply_resize_exec(ush_host *h, int pixel_w, int pixel_h);
void ush_host_apply_optics_exec(ush_host *h, umber_text_optics optics);
void ush_host_apply_glass_policy_exec(ush_host *h, bool enable_governor, bool manual_override, umber_glass manual_mode,
                                      bool force_reset);
bool ush_host_set_image_exec(ush_host *h, uint32_t slot, int width, int height, const uint8_t *rgba);
void ush_host_drop_image_exec(ush_host *h, uint32_t slot);
void ush_host_finish_pending_records(ush_host *h);
void ush_host_draw_frame_exec(ush_host *h, const umber_frame *frame, uint64_t expected_geometry_gen,
                              ush_draw_outcome *out);
void ush_host_record_stats_outcome(ush_host_stats *stats, const ush_draw_outcome *out);
void ush_host_set_present_wait_hook(ush_host *h, ush_present_wait_fn fn, void *user_data, uint64_t timeout_ns);

ush_status ush_rt_open(ush_host *h, ush_render_thread **out);
void ush_rt_close(ush_render_thread *rt);
bool ush_rt_is_worker_thread(const ush_render_thread *rt);
ush_status ush_rt_submit_frame(ush_render_thread *rt, const umber_frame *frame, int pixel_w, int pixel_h,
                               uint64_t geometry_gen);
ush_status ush_rt_wait_idle(ush_render_thread *rt);
ush_status ush_rt_set_image(ush_render_thread *rt, uint32_t slot, int width, int height, const uint8_t *rgba);
void ush_rt_drop_image(ush_render_thread *rt, uint32_t slot);
void ush_rt_set_text_optics(ush_render_thread *rt, umber_text_optics optics);
void ush_rt_set_glass_policy(ush_render_thread *rt, bool enable_governor, bool manual_override, umber_glass manual_mode,
                             bool force_reset);
void ush_rt_on_geometry_change(ush_render_thread *rt, uint64_t geometry_gen);
void ush_rt_note_stale_drop(ush_render_thread *rt, uint64_t geometry_gen);
void ush_rt_set_wake_callback(ush_render_thread *rt, ush_host_wake_fn fn, void *user_data);
void ush_rt_set_present_wait_hook(ush_render_thread *rt, ush_present_wait_fn fn, void *user_data, uint64_t timeout_ns);
void ush_rt_set_drawable(ush_render_thread *rt, bool drawable);
bool ush_rt_has_pending_retry(const ush_render_thread *rt);
void ush_rt_stats_get(const ush_render_thread *rt, ush_host_stats *out);

#endif
