#include <umber-shell/media.h>

#include <stdlib.h>
#include <string.h>

typedef struct span_x {
    uint32_t ix0;
    uint32_t ix1;
    uint32_t w0;
    uint32_t w1;
} span_x;

static void build_x_spans(uint32_t src_w, uint32_t dst_w, span_x *spans) {
    if (src_w > dst_w) {
        for (uint32_t x = 0U; x < dst_w; x++) {
            uint64_t x0 = (uint64_t)x * (uint64_t)src_w;
            uint64_t x1 = (uint64_t)(x + 1U) * (uint64_t)src_w;
            uint32_t ix0 = (uint32_t)(x0 / (uint64_t)dst_w);
            uint32_t ix1 = (uint32_t)((x1 - 1U) / (uint64_t)dst_w);
            spans[x].ix0 = ix0;
            spans[x].ix1 = ix1;
            if (ix0 == ix1) {
                spans[x].w0 = src_w;
                spans[x].w1 = 0U;
            } else {
                spans[x].w0 = (uint32_t)((uint64_t)(ix0 + 1U) * (uint64_t)dst_w - x0);
                spans[x].w1 = (uint32_t)(x1 - (uint64_t)ix1 * (uint64_t)dst_w);
            }
        }
    } else {
        for (uint32_t x = 0U; x < dst_w; x++) {
            uint32_t ix = (uint32_t)(((uint64_t)x * (uint64_t)src_w) / (uint64_t)dst_w);
            spans[x].ix0 = ix;
            spans[x].ix1 = ix;
            spans[x].w0 = 1U;
            spans[x].w1 = 0U;
        }
    }
}

static void accumulate_row_rgba(const unsigned char *row, uint32_t dst_w, const span_x *spans, uint64_t wy,
                                uint64_t *acc) {
    uint64_t dw64 = (uint64_t)dst_w;
    uint64_t *a = acc;
    for (uint32_t x = 0U; x < dst_w; x++, a += 4) {
        uint32_t ix0 = spans[x].ix0;
        uint32_t ix1 = spans[x].ix1;
        const unsigned char *p = row + (size_t)ix0 * 4U;
        if (ix0 == ix1) {
            uint64_t w = (uint64_t)spans[x].w0 * wy;
            a[0] += (uint64_t)p[0] * w;
            a[1] += (uint64_t)p[1] * w;
            a[2] += (uint64_t)p[2] * w;
            a[3] += (uint64_t)p[3] * w;
        } else {
            uint64_t w0 = (uint64_t)spans[x].w0;
            uint64_t w1 = (uint64_t)spans[x].w1;
            uint64_t hr = (uint64_t)p[0] * w0;
            uint64_t hg = (uint64_t)p[1] * w0;
            uint64_t hb = (uint64_t)p[2] * w0;
            uint64_t ha = (uint64_t)p[3] * w0;
            uint32_t mid = ix1 - ix0 - 1U;
            if (mid > 0U) {
                uint64_t mr = 0U;
                uint64_t mg = 0U;
                uint64_t mb = 0U;
                uint64_t ma = 0U;
                const unsigned char *q = p + 4;
                for (uint32_t k = 0U; k < mid; k++, q += 4) {
                    mr += q[0];
                    mg += q[1];
                    mb += q[2];
                    ma += q[3];
                }
                hr += mr * dw64;
                hg += mg * dw64;
                hb += mb * dw64;
                ha += ma * dw64;
            }
            const unsigned char *pe = row + (size_t)ix1 * 4U;
            hr += (uint64_t)pe[0] * w1;
            hg += (uint64_t)pe[1] * w1;
            hb += (uint64_t)pe[2] * w1;
            ha += (uint64_t)pe[3] * w1;
            a[0] += hr * wy;
            a[1] += hg * wy;
            a[2] += hb * wy;
            a[3] += ha * wy;
        }
    }
}

static ush_status resample_into(const unsigned char *src, uint32_t src_w, uint32_t src_h, uint32_t dst_w,
                                uint32_t dst_h, uint32_t dst_stride, uint32_t left, uint32_t top, unsigned char *out) {
    size_t dw = dst_w;
    if (dw > SIZE_MAX / sizeof(span_x) || dw > (SIZE_MAX / 4U) / sizeof(uint64_t)) {
        return USH_ERR_OVERFLOW;
    }
    span_x *spans = malloc((size_t)dst_w * sizeof *spans);
    uint64_t *acc = malloc((size_t)dst_w * 4U * sizeof *acc);
    if (spans == NULL || acc == NULL) {
        free(spans);
        free(acc);
        return USH_ERR_NO_MEMORY;
    }
    build_x_spans(src_w, dst_w, spans);

    uint64_t w_total = (src_w > dst_w) ? (uint64_t)src_w : 1U;
    uint64_t h_total = (src_h > dst_h) ? (uint64_t)src_h : 1U;
    uint64_t total = w_total * h_total;
    uint64_t half = total / 2U;

    for (uint32_t y = 0U; y < dst_h; y++) {
        uint64_t y0 = (uint64_t)y * (uint64_t)src_h;
        uint64_t y1 = (uint64_t)(y + 1U) * (uint64_t)src_h;
        uint32_t iy0 = (uint32_t)(y0 / (uint64_t)dst_h);
        uint32_t iy1 = (src_h > dst_h) ? (uint32_t)((y1 - 1U) / (uint64_t)dst_h) : iy0;
        memset(acc, 0, (size_t)dst_w * 4U * sizeof *acc);

        for (uint32_t iy = iy0; iy <= iy1; iy++) {
            uint64_t wy = 1U;
            if (src_h > dst_h) {
                uint64_t iylo = (uint64_t)iy * (uint64_t)dst_h;
                uint64_t iyhi = (uint64_t)(iy + 1U) * (uint64_t)dst_h;
                uint64_t lo = y0 > iylo ? y0 : iylo;
                uint64_t hi = y1 < iyhi ? y1 : iyhi;
                wy = hi - lo;
            }
            const unsigned char *row = src + (size_t)iy * (size_t)src_w * 4U;
            accumulate_row_rgba(row, dst_w, spans, wy, acc);
        }

        unsigned char *dst_row = out + ((size_t)(top + y) * (size_t)dst_stride + (size_t)left) * 4U;
        const uint64_t *a = acc;
        unsigned char *d = dst_row;
        for (uint32_t x = 0U; x < dst_w; x++, a += 4, d += 4) {
            d[0] = (unsigned char)((a[0] + half) / total);
            d[1] = (unsigned char)((a[1] + half) / total);
            d[2] = (unsigned char)((a[2] + half) / total);
            d[3] = (unsigned char)((a[3] + half) / total);
        }
    }

    free(spans);
    free(acc);
    return USH_OK;
}

ush_status ush_image_resample_rgba(const unsigned char *src, uint32_t src_w, uint32_t src_h, uint32_t dst_w,
                                   uint32_t dst_h, unsigned char *out_rgba) {
    if (src == NULL || out_rgba == NULL || src_w == 0U || src_h == 0U || dst_w == 0U || dst_h == 0U) {
        return USH_ERR_INVALID_ARG;
    }
    return resample_into(src, src_w, src_h, dst_w, dst_h, dst_w, 0U, 0U, out_rgba);
}

ush_status ush_image_resample_square(const unsigned char *src, uint32_t src_w, uint32_t src_h, uint32_t side,
                                     unsigned char *out_rgba) {
    if (src == NULL || out_rgba == NULL || src_w == 0U || src_h == 0U || side == 0U) {
        return USH_ERR_INVALID_ARG;
    }
    size_t side_sz = side;
    if (side_sz > SIZE_MAX / 4U || side_sz > (SIZE_MAX / 4U) / side_sz) {
        return USH_ERR_OVERFLOW;
    }
    memset(out_rgba, 0, (size_t)side * (size_t)side * 4U);

    uint32_t longest = src_w > src_h ? src_w : src_h;
    uint32_t dw = (uint32_t)(((uint64_t)side * (uint64_t)src_w) / (uint64_t)longest);
    uint32_t dh = (uint32_t)(((uint64_t)side * (uint64_t)src_h) / (uint64_t)longest);
    if (dw == 0U) {
        dw = 1U;
    }
    if (dh == 0U) {
        dh = 1U;
    }
    uint32_t left = (side - dw) / 2U;
    uint32_t top = (side - dh) / 2U;
    return resample_into(src, src_w, src_h, dw, dh, side, left, top, out_rgba);
}

void ush_image_average_rgb(const unsigned char *rgba, uint32_t width, uint32_t height, uint8_t *out_r, uint8_t *out_g,
                           uint8_t *out_b) {
    if (rgba == NULL || width == 0U || height == 0U) {
        if (out_r != NULL) {
            *out_r = 0U;
        }
        if (out_g != NULL) {
            *out_g = 0U;
        }
        if (out_b != NULL) {
            *out_b = 0U;
        }
        return;
    }
    uint64_t sum_r = 0U;
    uint64_t sum_g = 0U;
    uint64_t sum_b = 0U;
    uint64_t weight = 0U;
    size_t pixels = (size_t)width * (size_t)height;
    for (size_t i = 0U; i < pixels; i++) {
        uint64_t a = rgba[i * 4U + 3U];
        if (a == 0U) {
            continue;
        }
        sum_r += (uint64_t)rgba[i * 4U + 0U] * a;
        sum_g += (uint64_t)rgba[i * 4U + 1U] * a;
        sum_b += (uint64_t)rgba[i * 4U + 2U] * a;
        weight += a;
    }
    if (weight == 0U) {
        if (out_r != NULL) {
            *out_r = 0U;
        }
        if (out_g != NULL) {
            *out_g = 0U;
        }
        if (out_b != NULL) {
            *out_b = 0U;
        }
        return;
    }
    if (out_r != NULL) {
        *out_r = (uint8_t)((sum_r + weight / 2U) / weight);
    }
    if (out_g != NULL) {
        *out_g = (uint8_t)((sum_g + weight / 2U) / weight);
    }
    if (out_b != NULL) {
        *out_b = (uint8_t)((sum_b + weight / 2U) / weight);
    }
}
