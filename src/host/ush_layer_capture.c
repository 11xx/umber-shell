#define _GNU_SOURCE

#include "ush_layer_internal.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

enum {
    USH_CAP_MAX_DIM = 16384,
};

struct ush_layer_capture {
    struct ush_layer_capture *next;
    ush_layer *layer;
    const ush_layer_output *output;
    ush_wl_ext_session_cb ext_sess_cb;
    ush_wl_ext_frame_cb ext_frame_cb;
    ush_wl_wlr_frame_cb wlr_frame_cb;

    ush_layer_capture_protocol protocol;
    ush_layer_capture_state state;
    ush_layer_capture_fn cb;
    void *user_data;

    bool has_region;
    ush_layer_rect region;
    uint32_t out_logical_w;
    uint32_t out_logical_h;
    uint32_t target_w;
    uint32_t target_h;
    uint64_t start_ns;
    uint64_t deadline_ms;
    uint64_t elapsed_us;

    void *ext_source;
    void *ext_session;
    void *ext_frame;
    void *wlr_frame;
    void *wl_buffer;
    uint8_t *shm_pixels;
    size_t shm_size;

    uint32_t buf_w;
    uint32_t buf_h;
    uint32_t buf_stride;
    uint32_t buf_format;
    uint32_t best_format_rank;
    bool has_buf_info;
    bool copy_sent;
    uint32_t transform;
    uint32_t wlr_flags;

    uint8_t *result_pixels;
    uint32_t result_w;
    uint32_t result_h;
    size_t result_stride;
};

static uint64_t mono_ns(void) {
    struct timespec ts = {0};
    (void)clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * UINT64_C(1000000000) + (uint64_t)ts.tv_nsec;
}

static uint64_t mono_ms(void) {
    return mono_ns() / UINT64_C(1000000);
}

static uint32_t shm_format_rank(uint32_t fmt) {
    switch (fmt) {
    case (uint32_t)USH_WL_SHM_FORMAT_XRGB8888:
        return 1U;
    case (uint32_t)USH_WL_SHM_FORMAT_ARGB8888:
        return 2U;
    case (uint32_t)USH_WL_SHM_FORMAT_XBGR8888:
        return 3U;
    case (uint32_t)USH_WL_SHM_FORMAT_ABGR8888:
        return 4U;
    case (uint32_t)USH_WL_SHM_FORMAT_BGRX8888:
        return 5U;
    case (uint32_t)USH_WL_SHM_FORMAT_BGRA8888:
        return 6U;
    case (uint32_t)USH_WL_SHM_FORMAT_RGBX8888:
        return 7U;
    case (uint32_t)USH_WL_SHM_FORMAT_RGBA8888:
        return 8U;
    default:
        return 0U;
    }
}

static uint32_t decode_xrgb(const uint8_t *p, uint32_t fmt) {
    uint32_t raw = 0U;
    memcpy(&raw, p, 4U);
    switch (fmt) {
    case (uint32_t)USH_WL_SHM_FORMAT_XRGB8888:
    case (uint32_t)USH_WL_SHM_FORMAT_ARGB8888:
        return raw | UINT32_C(0xFF000000);
    case (uint32_t)USH_WL_SHM_FORMAT_XBGR8888:
    case (uint32_t)USH_WL_SHM_FORMAT_ABGR8888: {
        uint32_t r = raw & 0xFFU;
        uint32_t g = (raw >> 8U) & 0xFFU;
        uint32_t b = (raw >> 16U) & 0xFFU;
        return UINT32_C(0xFF000000) | (r << 16U) | (g << 8U) | b;
    }
    case (uint32_t)USH_WL_SHM_FORMAT_BGRX8888:
    case (uint32_t)USH_WL_SHM_FORMAT_BGRA8888: {
        uint32_t r = (raw >> 8U) & 0xFFU;
        uint32_t g = (raw >> 16U) & 0xFFU;
        uint32_t b = (raw >> 24U) & 0xFFU;
        return UINT32_C(0xFF000000) | (r << 16U) | (g << 8U) | b;
    }
    case (uint32_t)USH_WL_SHM_FORMAT_RGBX8888:
    case (uint32_t)USH_WL_SHM_FORMAT_RGBA8888: {
        uint32_t b = (raw >> 8U) & 0xFFU;
        uint32_t g = (raw >> 16U) & 0xFFU;
        uint32_t r = (raw >> 24U) & 0xFFU;
        return UINT32_C(0xFF000000) | (r << 16U) | (g << 8U) | b;
    }
    default:
        return UINT32_C(0xFF000000);
    }
}

static void release_protocol_objects(ush_layer_capture *cap) {
    const ush_wl_api *wl = cap->layer != NULL ? &cap->layer->wl : NULL;
    if (wl != NULL) {
        if (cap->ext_frame != NULL) {
            (void)wl->proxy_marshal_flags(cap->ext_frame, USH_EXT_COPY_FRAME_DESTROY, NULL, 1U,
                                          USH_WL_MARSHAL_FLAG_DESTROY);
            cap->ext_frame = NULL;
        }
        if (cap->ext_session != NULL) {
            (void)wl->proxy_marshal_flags(cap->ext_session, USH_EXT_COPY_SESSION_DESTROY, NULL, 1U,
                                          USH_WL_MARSHAL_FLAG_DESTROY);
            cap->ext_session = NULL;
        }
        if (cap->ext_source != NULL) {
            (void)wl->proxy_marshal_flags(cap->ext_source, USH_EXT_CAPTURE_SRC_DESTROY, NULL, 1U,
                                          USH_WL_MARSHAL_FLAG_DESTROY);
            cap->ext_source = NULL;
        }
        if (cap->wlr_frame != NULL) {
            (void)wl->proxy_marshal_flags(cap->wlr_frame, USH_WLR_SCREENCOPY_FRAME_DESTROY, NULL,
                                          wl->proxy_get_version(cap->wlr_frame), USH_WL_MARSHAL_FLAG_DESTROY);
            cap->wlr_frame = NULL;
        }
        if (cap->wl_buffer != NULL) {
            (void)wl->proxy_marshal_flags(cap->wl_buffer, USH_WL_BUFFER_DESTROY, NULL, 1U, USH_WL_MARSHAL_FLAG_DESTROY);
            cap->wl_buffer = NULL;
        }
    }
    if (cap->shm_pixels != NULL && cap->shm_size > 0U) {
        (void)munmap(cap->shm_pixels, cap->shm_size);
        cap->shm_pixels = NULL;
        cap->shm_size = 0U;
    }
}

static void fill_result(const ush_layer_capture *cap, ush_layer_capture_result *out) {
    *out = (ush_layer_capture_result){
        .state = cap->state,
        .protocol = cap->protocol,
        .pixels = cap->state == USH_LAYER_CAPTURE_READY ? cap->result_pixels : NULL,
        .width = cap->state == USH_LAYER_CAPTURE_READY ? cap->result_w : 0U,
        .height = cap->state == USH_LAYER_CAPTURE_READY ? cap->result_h : 0U,
        .stride = cap->state == USH_LAYER_CAPTURE_READY ? cap->result_stride : 0U,
        .format = UMBER_CPU_FORMAT_XRGB8888,
        .elapsed_us = cap->elapsed_us,
    };
}

static void finish_capture(ush_layer_capture *cap, ush_layer_capture_state st) {
    if (cap->state != USH_LAYER_CAPTURE_PENDING) {
        return;
    }
    uint64_t now = mono_ns();
    cap->elapsed_us = now >= cap->start_ns ? (now - cap->start_ns) / UINT64_C(1000) : 0U;
    cap->state = st;
    release_protocol_objects(cap);
    ush_layer_capture_fn cb = cap->cb;
    void *ud = cap->user_data;
    if (cb != NULL) {
        ush_layer_capture_result res = {0};
        fill_result(cap, &res);
        cb(ud, &res);
    }
}

static bool alloc_capture_shm(ush_layer_capture *cap, uint32_t w, uint32_t h, uint32_t stride, uint32_t fmt) {
    if (cap->layer == NULL || cap->layer->shm == NULL || w == 0U || h == 0U || w > (uint32_t)USH_CAP_MAX_DIM ||
        h > (uint32_t)USH_CAP_MAX_DIM) {
        return false;
    }
    uint64_t min_stride = (uint64_t)w * 4U;
    uint64_t eff_stride = stride >= min_stride ? (uint64_t)stride : min_stride;
    uint64_t size64 = eff_stride * (uint64_t)h;
    if (size64 == 0U || size64 > (uint64_t)INT32_MAX || eff_stride > (uint64_t)INT32_MAX) {
        return false;
    }
    int fd = memfd_create("ush-layer-capture", MFD_CLOEXEC);
    if (fd < 0) {
        return false;
    }
    if (ftruncate(fd, (off_t)size64) < 0) {
        close(fd);
        return false;
    }
    void *mapped = mmap(NULL, (size_t)size64, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (mapped == MAP_FAILED) {
        close(fd);
        return false;
    }
    const ush_wl_api *wl = &cap->layer->wl;
    void *pool = wl->proxy_marshal_flags(cap->layer->shm, USH_WL_SHM_CREATE_POOL, wl->shm_pool_iface, 1U, 0U, NULL, fd,
                                         (int32_t)size64);
    close(fd);
    if (pool == NULL) {
        (void)munmap(mapped, (size_t)size64);
        return false;
    }
    void *buf = wl->proxy_marshal_flags(pool, USH_WL_SHM_POOL_CREATE_BUFFER, wl->buffer_iface, 1U, 0U, NULL, 0,
                                        (int32_t)w, (int32_t)h, (int32_t)eff_stride, fmt);
    (void)wl->proxy_marshal_flags(pool, USH_WL_SHM_POOL_DESTROY, NULL, 1U, USH_WL_MARSHAL_FLAG_DESTROY);
    if (buf == NULL) {
        (void)munmap(mapped, (size_t)size64);
        return false;
    }
    cap->wl_buffer = buf;
    cap->shm_pixels = mapped;
    cap->shm_size = (size_t)size64;
    cap->buf_stride = (uint32_t)eff_stride;
    return true;
}

static uint32_t sample_oriented_pixel(const ush_layer_capture *cap, uint32_t ox, uint32_t oy, bool y_invert) {
    uint32_t bx = ox;
    uint32_t by = oy;
    uint32_t bw = cap->buf_w;
    uint32_t bh = cap->buf_h;
    switch (cap->transform & 7U) {
    case 1U:
        bx = oy;
        by = bh - 1U - ox;
        break;
    case 2U:
        bx = bw - 1U - ox;
        by = bh - 1U - oy;
        break;
    case 3U:
        bx = bw - 1U - oy;
        by = ox;
        break;
    case 4U:
        bx = bw - 1U - ox;
        by = oy;
        break;
    case 5U:
        bx = oy;
        by = ox;
        break;
    case 6U:
        bx = ox;
        by = bh - 1U - oy;
        break;
    case 7U:
        bx = bw - 1U - oy;
        by = bh - 1U - ox;
        break;
    default:
        break;
    }
    if (y_invert) {
        by = bh - 1U - by;
    }
    const uint8_t *p = cap->shm_pixels + (size_t)by * (size_t)cap->buf_stride + (size_t)bx * 4U;
    return decode_xrgb(p, cap->buf_format);
}

static uint32_t scale_coord_round(int32_t logical, uint32_t buf_dim, uint32_t out_logical) {
    if (logical <= 0 || out_logical == 0U) {
        return 0U;
    }
    uint64_t v = ((uint64_t)(uint32_t)logical * (uint64_t)buf_dim + (uint64_t)out_logical / 2U) / (uint64_t)out_logical;
    return v > (uint64_t)buf_dim ? buf_dim : (uint32_t)v;
}

static void compute_crop_rect(const ush_layer_capture *cap, uint32_t src_w, uint32_t src_h, uint32_t *out_x0,
                              uint32_t *out_y0, uint32_t *out_w, uint32_t *out_h) {
    if (cap->protocol != USH_LAYER_CAPTURE_EXT_IMAGE_COPY || !cap->has_region || cap->out_logical_w == 0U ||
        cap->out_logical_h == 0U) {
        *out_x0 = 0U;
        *out_y0 = 0U;
        *out_w = src_w;
        *out_h = src_h;
        return;
    }
    int64_t rx1 = (int64_t)cap->region.x + (int64_t)cap->region.width;
    int64_t ry1 = (int64_t)cap->region.y + (int64_t)cap->region.height;
    int32_t rx1_c = rx1 > (int64_t)INT32_MAX ? INT32_MAX : (rx1 < 0 ? 0 : (int32_t)rx1);
    int32_t ry1_c = ry1 > (int64_t)INT32_MAX ? INT32_MAX : (ry1 < 0 ? 0 : (int32_t)ry1);
    uint32_t x0 = scale_coord_round(cap->region.x, src_w, cap->out_logical_w);
    uint32_t y0 = scale_coord_round(cap->region.y, src_h, cap->out_logical_h);
    uint32_t x1 = scale_coord_round(rx1_c, src_w, cap->out_logical_w);
    uint32_t y1 = scale_coord_round(ry1_c, src_h, cap->out_logical_h);
    if (x1 <= x0) {
        x1 = x0 < src_w ? x0 + 1U : src_w;
    }
    if (y1 <= y0) {
        y1 = y0 < src_h ? y0 + 1U : src_h;
    }
    *out_x0 = x0;
    *out_y0 = y0;
    *out_w = x1 - x0;
    *out_h = y1 - y0;
}

static uint32_t bilerp_xrgb(uint32_t c00, uint32_t c10, uint32_t c01, uint32_t c11, uint32_t wx, uint32_t wy) {
    uint32_t ix = 256U - wx;
    uint32_t iy = 256U - wy;
    uint32_t out = UINT32_C(0xFF000000);
    for (uint32_t shift = 0U; shift <= 16U; shift += 8U) {
        uint32_t v00 = (c00 >> shift) & 0xFFU;
        uint32_t v10 = (c10 >> shift) & 0xFFU;
        uint32_t v01 = (c01 >> shift) & 0xFFU;
        uint32_t v11 = (c11 >> shift) & 0xFFU;
        uint32_t top = v00 * ix + v10 * wx;
        uint32_t bot = v01 * ix + v11 * wx;
        uint32_t val = (top * iy + bot * wy + 32768U) >> 16U;
        if (val > 255U) {
            val = 255U;
        }
        out |= val << shift;
    }
    return out;
}

static bool extract_pixels(ush_layer_capture *cap) {
    if (cap->shm_pixels == NULL || cap->buf_w == 0U || cap->buf_h == 0U) {
        return false;
    }
    bool swapped = (cap->transform & 1U) != 0U;
    uint32_t src_w = swapped ? cap->buf_h : cap->buf_w;
    uint32_t src_h = swapped ? cap->buf_w : cap->buf_h;
    uint32_t cx0 = 0U;
    uint32_t cy0 = 0U;
    uint32_t cw = 0U;
    uint32_t ch = 0U;
    compute_crop_rect(cap, src_w, src_h, &cx0, &cy0, &cw, &ch);
    uint32_t dst_w = cap->target_w != 0U ? cap->target_w : cw;
    uint32_t dst_h = cap->target_h != 0U ? cap->target_h : ch;
    if (dst_w == 0U || dst_h == 0U || dst_w > (uint32_t)USH_CAP_MAX_DIM || dst_h > (uint32_t)USH_CAP_MAX_DIM) {
        return false;
    }
    size_t dst_stride = (size_t)dst_w * 4U;
    uint8_t *out = malloc(dst_stride * (size_t)dst_h);
    if (out == NULL) {
        return false;
    }
    bool y_invert = (cap->wlr_flags & (uint32_t)USH_WLR_SCREENCOPY_FLAG_Y_INVERT) != 0U;
    bool direct_xrgb = (cap->transform & 7U) == 0U && !y_invert &&
                       (cap->buf_format == (uint32_t)USH_WL_SHM_FORMAT_XRGB8888 ||
                        cap->buf_format == (uint32_t)USH_WL_SHM_FORMAT_ARGB8888);
    if (cw == dst_w && ch == dst_h && direct_xrgb) {
        for (uint32_t y = 0U; y < dst_h; y++) {
            const uint8_t *src_row = cap->shm_pixels + (size_t)(cy0 + y) * (size_t)cap->buf_stride + (size_t)cx0 * 4U;
            uint8_t *dst_row = out + (size_t)y * dst_stride;
            for (uint32_t x = 0U; x < dst_w; x++) {
                uint32_t px = 0U;
                memcpy(&px, src_row + (size_t)x * 4U, 4U);
                px |= UINT32_C(0xFF000000);
                memcpy(dst_row + (size_t)x * 4U, &px, 4U);
            }
        }
    } else if (cw == dst_w && ch == dst_h) {
        for (uint32_t y = 0U; y < dst_h; y++) {
            uint8_t *dst_row = out + (size_t)y * dst_stride;
            for (uint32_t x = 0U; x < dst_w; x++) {
                uint32_t px = sample_oriented_pixel(cap, cx0 + x, cy0 + y, y_invert);
                memcpy(dst_row + (size_t)x * 4U, &px, 4U);
            }
        }
    } else {
        for (uint32_t y = 0U; y < dst_h; y++) {
            uint64_t fy = (((uint64_t)y * 2U + 1U) * (uint64_t)ch * 128U) / (uint64_t)dst_h;
            uint64_t sy_fp = fy > 128U ? fy - 128U : 0U;
            uint32_t sy0 = (uint32_t)(sy_fp >> 8U);
            uint32_t wy = (uint32_t)(sy_fp & 0xFFU);
            if (sy0 >= ch - 1U) {
                sy0 = ch - 1U;
                wy = 0U;
            }
            uint32_t sy1 = sy0 + 1U < ch ? sy0 + 1U : ch - 1U;
            uint8_t *dst_row = out + (size_t)y * dst_stride;
            for (uint32_t x = 0U; x < dst_w; x++) {
                uint64_t fx = (((uint64_t)x * 2U + 1U) * (uint64_t)cw * 128U) / (uint64_t)dst_w;
                uint64_t sx_fp = fx > 128U ? fx - 128U : 0U;
                uint32_t sx0 = (uint32_t)(sx_fp >> 8U);
                uint32_t wx = (uint32_t)(sx_fp & 0xFFU);
                if (sx0 >= cw - 1U) {
                    sx0 = cw - 1U;
                    wx = 0U;
                }
                uint32_t sx1 = sx0 + 1U < cw ? sx0 + 1U : cw - 1U;
                uint32_t c00 = sample_oriented_pixel(cap, cx0 + sx0, cy0 + sy0, y_invert);
                uint32_t c10 = sample_oriented_pixel(cap, cx0 + sx1, cy0 + sy0, y_invert);
                uint32_t c01 = sample_oriented_pixel(cap, cx0 + sx0, cy0 + sy1, y_invert);
                uint32_t c11 = sample_oriented_pixel(cap, cx0 + sx1, cy0 + sy1, y_invert);
                uint32_t px = bilerp_xrgb(c00, c10, c01, c11, wx, wy);
                memcpy(dst_row + (size_t)x * 4U, &px, 4U);
            }
        }
    }
    free(cap->result_pixels);
    cap->result_pixels = out;
    cap->result_w = dst_w;
    cap->result_h = dst_h;
    cap->result_stride = dst_stride;
    return true;
}

static void on_ext_frame_transform(void *data, void *frame, uint32_t transform) {
    (void)frame;
    ush_layer_capture *cap = data;
    cap->transform = transform;
}

static void on_ext_frame_damage(void *data, void *frame, int32_t x, int32_t y, int32_t w, int32_t h) {
    (void)data;
    (void)frame;
    (void)x;
    (void)y;
    (void)w;
    (void)h;
}

static void on_ext_frame_presentation_time(void *data, void *frame, uint32_t hi, uint32_t lo, uint32_t nsec) {
    (void)data;
    (void)frame;
    (void)hi;
    (void)lo;
    (void)nsec;
}

static void on_ext_frame_ready(void *data, void *frame) {
    (void)frame;
    ush_layer_capture *cap = data;
    if (cap->state != USH_LAYER_CAPTURE_PENDING) {
        return;
    }
    finish_capture(cap, extract_pixels(cap) ? USH_LAYER_CAPTURE_READY : USH_LAYER_CAPTURE_FAILED);
}

static void on_ext_frame_failed(void *data, void *frame, uint32_t reason) {
    (void)frame;
    (void)reason;
    ush_layer_capture *cap = data;
    finish_capture(cap, USH_LAYER_CAPTURE_FAILED);
}

static void on_ext_session_buffer_size(void *data, void *session, uint32_t width, uint32_t height) {
    (void)session;
    ush_layer_capture *cap = data;
    cap->buf_w = width;
    cap->buf_h = height;
}

static void on_ext_session_shm_format(void *data, void *session, uint32_t format) {
    (void)session;
    ush_layer_capture *cap = data;
    uint32_t rank = shm_format_rank(format);
    if (rank != 0U && (cap->best_format_rank == 0U || rank < cap->best_format_rank)) {
        cap->best_format_rank = rank;
        cap->buf_format = format;
    }
}

static void on_ext_session_dmabuf_device(void *data, void *session, void *device) {
    (void)data;
    (void)session;
    (void)device;
}

static void on_ext_session_dmabuf_format(void *data, void *session, uint32_t format, void *modifiers) {
    (void)data;
    (void)session;
    (void)format;
    (void)modifiers;
}

static void on_ext_session_done(void *data, void *session) {
    ush_layer_capture *cap = data;
    if (cap->state != USH_LAYER_CAPTURE_PENDING || cap->copy_sent) {
        return;
    }
    if (cap->buf_w == 0U || cap->buf_h == 0U || cap->best_format_rank == 0U) {
        finish_capture(cap, USH_LAYER_CAPTURE_FAILED);
        return;
    }
    if (!alloc_capture_shm(cap, cap->buf_w, cap->buf_h, cap->buf_w * 4U, cap->buf_format)) {
        finish_capture(cap, USH_LAYER_CAPTURE_FAILED);
        return;
    }
    const ush_wl_api *wl = &cap->layer->wl;
    cap->ext_frame = wl->proxy_marshal_flags(session, USH_EXT_COPY_SESSION_CREATE_FRAME,
                                             &cap->layer->proto.ext_frame_iface, 1U, 0U, NULL);
    if (cap->ext_frame == NULL || ush_layer_internal_add_listener(wl, cap->ext_frame, &cap->ext_frame_cb, cap) < 0) {
        finish_capture(cap, USH_LAYER_CAPTURE_FAILED);
        return;
    }
    (void)wl->proxy_marshal_flags(cap->ext_frame, USH_EXT_COPY_FRAME_ATTACH_BUFFER, NULL, 1U, 0U, cap->wl_buffer);
    (void)wl->proxy_marshal_flags(cap->ext_frame, USH_EXT_COPY_FRAME_DAMAGE_BUFFER, NULL, 1U, 0U, 0, 0,
                                  (int32_t)cap->buf_w, (int32_t)cap->buf_h);
    (void)wl->proxy_marshal_flags(cap->ext_frame, USH_EXT_COPY_FRAME_CAPTURE, NULL, 1U, 0U);
    cap->copy_sent = true;
    (void)ush_layer_flush(cap->layer);
}

static void on_ext_session_stopped(void *data, void *session) {
    (void)session;
    ush_layer_capture *cap = data;
    finish_capture(cap, USH_LAYER_CAPTURE_FAILED);
}

static void submit_wlr_copy(ush_layer_capture *cap) {
    if (cap->state != USH_LAYER_CAPTURE_PENDING || cap->copy_sent || !cap->has_buf_info) {
        return;
    }
    if (shm_format_rank(cap->buf_format) == 0U ||
        !alloc_capture_shm(cap, cap->buf_w, cap->buf_h, cap->buf_stride, cap->buf_format)) {
        finish_capture(cap, USH_LAYER_CAPTURE_FAILED);
        return;
    }
    const ush_wl_api *wl = &cap->layer->wl;
    (void)wl->proxy_marshal_flags(cap->wlr_frame, USH_WLR_SCREENCOPY_FRAME_COPY, NULL,
                                  wl->proxy_get_version(cap->wlr_frame), 0U, cap->wl_buffer);
    cap->copy_sent = true;
    (void)ush_layer_flush(cap->layer);
}

static void on_wlr_buffer(void *data, void *frame, uint32_t format, uint32_t width, uint32_t height, uint32_t stride) {
    ush_layer_capture *cap = data;
    uint32_t rank = shm_format_rank(format);
    if (rank != 0U && (cap->best_format_rank == 0U || rank < cap->best_format_rank)) {
        cap->best_format_rank = rank;
        cap->buf_format = format;
        cap->buf_w = width;
        cap->buf_h = height;
        cap->buf_stride = stride;
        cap->has_buf_info = true;
    }
    if (cap->layer != NULL && cap->layer->wl.proxy_get_version(frame) < 3U) {
        submit_wlr_copy(cap);
    }
}

static void on_wlr_flags(void *data, void *frame, uint32_t flags) {
    (void)frame;
    ush_layer_capture *cap = data;
    cap->wlr_flags = flags;
}

static void on_wlr_ready(void *data, void *frame, uint32_t hi, uint32_t lo, uint32_t nsec) {
    (void)frame;
    (void)hi;
    (void)lo;
    (void)nsec;
    ush_layer_capture *cap = data;
    if (cap->state != USH_LAYER_CAPTURE_PENDING) {
        return;
    }
    finish_capture(cap, extract_pixels(cap) ? USH_LAYER_CAPTURE_READY : USH_LAYER_CAPTURE_FAILED);
}

static void on_wlr_failed(void *data, void *frame) {
    (void)frame;
    ush_layer_capture *cap = data;
    finish_capture(cap, USH_LAYER_CAPTURE_FAILED);
}

static void on_wlr_damage(void *data, void *frame, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)data;
    (void)frame;
    (void)x;
    (void)y;
    (void)w;
    (void)h;
}

static void on_wlr_dmabuf(void *data, void *frame, uint32_t format, uint32_t w, uint32_t h) {
    (void)data;
    (void)frame;
    (void)format;
    (void)w;
    (void)h;
}

static void on_wlr_buffer_done(void *data, void *frame) {
    (void)frame;
    ush_layer_capture *cap = data;
    submit_wlr_copy(cap);
}

static ush_status start_ext_capture(ush_layer_capture *cap, const ush_layer_output *out) {
    ush_layer *layer = cap->layer;
    const ush_wl_api *wl = &layer->wl;
    cap->ext_sess_cb.buffer_size = on_ext_session_buffer_size;
    cap->ext_sess_cb.shm_format = on_ext_session_shm_format;
    cap->ext_sess_cb.dmabuf_device = on_ext_session_dmabuf_device;
    cap->ext_sess_cb.dmabuf_format = on_ext_session_dmabuf_format;
    cap->ext_sess_cb.done = on_ext_session_done;
    cap->ext_sess_cb.stopped = on_ext_session_stopped;
    cap->ext_frame_cb.transform = on_ext_frame_transform;
    cap->ext_frame_cb.damage = on_ext_frame_damage;
    cap->ext_frame_cb.presentation_time = on_ext_frame_presentation_time;
    cap->ext_frame_cb.ready = on_ext_frame_ready;
    cap->ext_frame_cb.failed = on_ext_frame_failed;

    cap->ext_source = wl->proxy_marshal_flags(layer->ext_output_src_mgr, USH_EXT_OUTPUT_SRC_MGR_CREATE_SOURCE,
                                              &layer->proto.ext_src_iface, 1U, 0U, NULL, out->proxy);
    if (cap->ext_source == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    cap->ext_session = wl->proxy_marshal_flags(layer->ext_copy_mgr, USH_EXT_COPY_MGR_CREATE_SESSION,
                                               &layer->proto.ext_sess_iface, 1U, 0U, NULL, cap->ext_source, 0U);
    if (cap->ext_session == NULL || ush_layer_internal_add_listener(wl, cap->ext_session, &cap->ext_sess_cb, cap) < 0) {
        return USH_ERR_IO;
    }
    return USH_OK;
}

static ush_status start_wlr_capture(ush_layer_capture *cap, const ush_layer_output *out) {
    ush_layer *layer = cap->layer;
    const ush_wl_api *wl = &layer->wl;
    cap->wlr_frame_cb.buffer = on_wlr_buffer;
    cap->wlr_frame_cb.flags = on_wlr_flags;
    cap->wlr_frame_cb.ready = on_wlr_ready;
    cap->wlr_frame_cb.failed = on_wlr_failed;
    cap->wlr_frame_cb.damage = on_wlr_damage;
    cap->wlr_frame_cb.linux_dmabuf = on_wlr_dmabuf;
    cap->wlr_frame_cb.buffer_done = on_wlr_buffer_done;

    uint32_t ver = wl->proxy_get_version(layer->wlr_screencopy_mgr);
    if (cap->has_region) {
        cap->wlr_frame = wl->proxy_marshal_flags(
            layer->wlr_screencopy_mgr, USH_WLR_SCREENCOPY_MGR_CAPTURE_OUTPUT_REGION, &layer->proto.wlr_sc_frame_iface,
            ver, 0U, NULL, 0, out->proxy, cap->region.x, cap->region.y, cap->region.width, cap->region.height);
    } else {
        cap->wlr_frame = wl->proxy_marshal_flags(layer->wlr_screencopy_mgr, USH_WLR_SCREENCOPY_MGR_CAPTURE_OUTPUT,
                                                 &layer->proto.wlr_sc_frame_iface, ver, 0U, NULL, 0, out->proxy);
    }
    if (cap->wlr_frame == NULL || ush_layer_internal_add_listener(wl, cap->wlr_frame, &cap->wlr_frame_cb, cap) < 0) {
        return USH_ERR_IO;
    }
    return USH_OK;
}

static const ush_layer_output *resolve_capture_output(const ush_layer *layer, const char *name) {
    if (name != NULL && name[0] != '\0') {
        return ush_layer_internal_find_output_by_name(layer, name);
    }
    return layer->outputs;
}

static bool clamp_region_to_output(ush_layer_rect in, uint32_t ow, uint32_t oh, ush_layer_rect *out) {
    if (in.width <= 0 || in.height <= 0) {
        return false;
    }
    int64_t x0 = in.x;
    int64_t y0 = in.y;
    int64_t x1 = x0 + in.width;
    int64_t y1 = y0 + in.height;
    if (ow > 0U && oh > 0U) {
        if (x0 < 0) {
            x0 = 0;
        }
        if (y0 < 0) {
            y0 = 0;
        }
        if (x1 > (int64_t)ow) {
            x1 = (int64_t)ow;
        }
        if (y1 > (int64_t)oh) {
            y1 = (int64_t)oh;
        }
    }
    if (x1 <= x0 || y1 <= y0) {
        return false;
    }
    *out =
        (ush_layer_rect){.x = (int32_t)x0, .y = (int32_t)y0, .width = (int32_t)(x1 - x0), .height = (int32_t)(y1 - y0)};
    return true;
}

ush_layer_capture_config ush_layer_capture_config_default(void) {
    return (ush_layer_capture_config){
        .output_name = NULL,
        .region = {0, 0, 0, 0},
        .target_width = 0U,
        .target_height = 0U,
        .timeout_ms = (uint32_t)USH_LAYER_CAPTURE_DEFAULT_TIMEOUT_MS,
        .prefer_wlr_screencopy = false,
    };
}

ush_status ush_layer_capture_start(ush_layer *layer, const ush_layer_capture_config *cfg, ush_layer_capture_fn cb,
                                   void *user_data, ush_layer_capture **out) {
    if (layer == NULL || out == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    if (!ush_layer_has_capture(layer)) {
        return USH_ERR_UNAVAILABLE;
    }
    ush_layer_capture_config eff = cfg != NULL ? *cfg : ush_layer_capture_config_default();
    if (eff.target_width > (uint32_t)USH_CAP_MAX_DIM || eff.target_height > (uint32_t)USH_CAP_MAX_DIM ||
        (eff.target_width == 0U) != (eff.target_height == 0U)) {
        return USH_ERR_INVALID_ARG;
    }
    const ush_layer_output *output = resolve_capture_output(layer, eff.output_name);
    if (output == NULL || output->proxy == NULL) {
        return USH_ERR_UNAVAILABLE;
    }
    uint32_t ow = 0U;
    uint32_t oh = 0U;
    (void)ush_layer_internal_output_logical_size(output, &ow, &oh);
    bool has_reg = eff.region.width != 0 || eff.region.height != 0;
    ush_layer_rect reg = {0};
    if (has_reg && !clamp_region_to_output(eff.region, ow, oh, &reg)) {
        return USH_ERR_INVALID_ARG;
    }
    bool have_ext = layer->ext_output_src_mgr != NULL && layer->ext_copy_mgr != NULL;
    bool have_wlr = layer->wlr_screencopy_mgr != NULL;
    ush_layer_capture_protocol proto = USH_LAYER_CAPTURE_NONE;
    if (eff.prefer_wlr_screencopy && have_wlr) {
        proto = USH_LAYER_CAPTURE_WLR_SCREENCOPY;
    } else if (have_ext) {
        proto = USH_LAYER_CAPTURE_EXT_IMAGE_COPY;
    } else if (have_wlr) {
        proto = USH_LAYER_CAPTURE_WLR_SCREENCOPY;
    }
    ush_layer_capture *cap = calloc(1U, sizeof *cap);
    if (cap == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    cap->layer = layer;
    cap->output = output;
    cap->protocol = proto;
    cap->state = USH_LAYER_CAPTURE_PENDING;
    cap->cb = cb;
    cap->user_data = user_data;
    cap->has_region = has_reg;
    cap->region = reg;
    cap->out_logical_w = ow;
    cap->out_logical_h = oh;
    cap->target_w = eff.target_width;
    cap->target_h = eff.target_height;
    cap->start_ns = mono_ns();
    uint32_t tms = eff.timeout_ms != 0U ? eff.timeout_ms : (uint32_t)USH_LAYER_CAPTURE_DEFAULT_TIMEOUT_MS;
    cap->deadline_ms = (cap->start_ns / UINT64_C(1000000)) + (uint64_t)tms;
    cap->next = layer->captures;
    layer->captures = cap;

    ush_status st =
        proto == USH_LAYER_CAPTURE_EXT_IMAGE_COPY ? start_ext_capture(cap, output) : start_wlr_capture(cap, output);
    if (st != USH_OK || ush_layer_flush(layer) == USH_ERR_IO) {
        ush_layer_capture_close(cap);
        return st != USH_OK ? st : USH_ERR_IO;
    }
    *out = cap;
    return USH_OK;
}

int ush_layer_capture_timeout_ms(const ush_layer_capture *capture, uint64_t now_ms) {
    if (capture == NULL || capture->state != USH_LAYER_CAPTURE_PENDING) {
        return -1;
    }
    uint64_t now = now_ms != 0U ? now_ms : mono_ms();
    if (now >= capture->deadline_ms) {
        return 0;
    }
    uint64_t rem = capture->deadline_ms - now;
    return rem > (uint64_t)INT_MAX ? INT_MAX : (int)rem;
}

void ush_layer_capture_check_timeout(ush_layer_capture *capture, uint64_t now_ms) {
    if (capture == NULL || capture->state != USH_LAYER_CAPTURE_PENDING) {
        return;
    }
    uint64_t now = now_ms != 0U ? now_ms : mono_ms();
    if (now >= capture->deadline_ms) {
        finish_capture(capture, USH_LAYER_CAPTURE_TIMED_OUT);
    }
}

ush_layer_capture_state ush_layer_capture_state_get(const ush_layer_capture *capture) {
    return capture != NULL ? capture->state : USH_LAYER_CAPTURE_IDLE;
}

bool ush_layer_capture_result_get(const ush_layer_capture *capture, ush_layer_capture_result *out) {
    if (capture == NULL || out == NULL) {
        return false;
    }
    fill_result(capture, out);
    return capture->state == USH_LAYER_CAPTURE_READY;
}

void ush_layer_capture_close(ush_layer_capture *capture) {
    if (capture == NULL) {
        return;
    }
    if (capture->layer != NULL) {
        for (ush_layer_capture **pp = &capture->layer->captures; *pp != NULL; pp = &(*pp)->next) {
            if (*pp == capture) {
                *pp = capture->next;
                break;
            }
        }
    }
    capture->cb = NULL;
    release_protocol_objects(capture);
    free(capture->result_pixels);
    free(capture);
}

void ush_layer_internal_close_all_captures(ush_layer *layer) {
    if (layer == NULL) {
        return;
    }
    while (layer->captures != NULL) {
        ush_layer_capture_close(layer->captures);
    }
}

void ush_layer_internal_drop_capture_output(ush_layer *layer, const ush_layer_output *output) {
    if (layer == NULL || output == NULL) {
        return;
    }
    ush_layer_capture *cur = layer->captures;
    while (cur != NULL) {
        ush_layer_capture *next = cur->next;
        if (cur->output == output) {
            cur->output = NULL;
            finish_capture(cur, USH_LAYER_CAPTURE_FAILED);
        }
        cur = next;
    }
}
