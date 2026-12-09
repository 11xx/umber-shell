#include "ush_media_internal.h"

#include <stdlib.h>
#include <string.h>

static uint16_t rd_u16_le(const unsigned char *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8U));
}

static uint32_t rd_u32_le(const unsigned char *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8U) | ((uint32_t)p[2] << 16U) | ((uint32_t)p[3] << 24U);
}

static int32_t rd_i32_le(const unsigned char *p) {
    uint32_t u = rd_u32_le(p);
    int32_t v = 0;
    memcpy(&v, &u, sizeof v);
    return v;
}

static uint8_t extract_channel(uint32_t px, uint32_t mask) {
    if (mask == 0U) {
        return 0U;
    }
    unsigned shift = 0U;
    while ((mask & 1U) == 0U) {
        mask >>= 1U;
        shift++;
    }
    uint32_t v = (px >> shift) & mask;
    return (uint8_t)((v * 255U + mask / 2U) / mask);
}

static bool bmp_decode_row(const unsigned char *srow, unsigned char *drow, uint32_t w, uint16_t bpp,
                           const unsigned char *pal, uint32_t pal_count, uint32_t r_mask, uint32_t g_mask,
                           uint32_t b_mask, uint32_t a_mask) {
    for (uint32_t x = 0U; x < w; x++) {
        unsigned char *d = drow + (size_t)x * 4U;
        if (bpp == 8U) {
            uint32_t idx = srow[x];
            if (idx >= pal_count) {
                return false;
            }
            d[0] = pal[idx * 4U + 2U];
            d[1] = pal[idx * 4U + 1U];
            d[2] = pal[idx * 4U + 0U];
            d[3] = 255U;
        } else if (bpp == 24U) {
            d[0] = srow[x * 3U + 2U];
            d[1] = srow[x * 3U + 1U];
            d[2] = srow[x * 3U + 0U];
            d[3] = 255U;
        } else {
            uint32_t px = rd_u32_le(srow + (size_t)x * 4U);
            d[0] = extract_channel(px, r_mask);
            d[1] = extract_channel(px, g_mask);
            d[2] = extract_channel(px, b_mask);
            d[3] = a_mask != 0U ? extract_channel(px, a_mask) : 255U;
        }
    }
    return true;
}

ush_status ush_media_decode_bmp(const unsigned char *data, size_t len, const ush_image_limits *lim, ush_image *out) {
    if (len < 54U || data[0] != 'B' || data[1] != 'M') {
        return USH_ERR_SYNTAX;
    }
    uint32_t pix_off = rd_u32_le(data + 10U);
    uint32_t dib_size = rd_u32_le(data + 14U);
    if (dib_size < 40U || 14U + (size_t)dib_size > len || pix_off >= len) {
        return USH_ERR_SYNTAX;
    }
    int32_t raw_w = rd_i32_le(data + 18U);
    int32_t raw_h = rd_i32_le(data + 22U);
    uint16_t planes = rd_u16_le(data + 26U);
    uint16_t bpp = rd_u16_le(data + 28U);
    uint32_t comp = rd_u32_le(data + 30U);
    uint32_t colors_used = rd_u32_le(data + 46U);
    if (raw_w <= 0 || raw_h == 0 || raw_h == INT32_MIN || planes != 1U || (comp != 0U && comp != 3U) ||
        (bpp != 8U && bpp != 24U && bpp != 32U) || (comp == 3U && bpp != 32U)) {
        return USH_ERR_SYNTAX;
    }

    uint32_t w = (uint32_t)raw_w;
    bool top_down = raw_h < 0;
    uint32_t h = top_down ? (uint32_t)(-raw_h) : (uint32_t)raw_h;
    size_t out_bytes = 0U;
    ush_status st = ush_media_check_dims(w, h, lim, &out_bytes);
    if (st != USH_OK) {
        return st;
    }

    uint64_t row_stride64 = (((uint64_t)w * (uint64_t)bpp + 31ULL) / 32ULL) * 4ULL;
    if (row_stride64 > (uint64_t)SIZE_MAX || (uint64_t)h > ((uint64_t)len - (uint64_t)pix_off) / row_stride64) {
        return USH_ERR_SYNTAX;
    }
    size_t row_stride = (size_t)row_stride64;

    const unsigned char *pal = NULL;
    uint32_t pal_count = 0U;
    if (bpp == 8U) {
        pal_count = colors_used == 0U ? 256U : colors_used;
        size_t pal_off = 14U + (size_t)dib_size;
        if (pal_count > 256U || pal_off > len || (size_t)pal_count * 4U > len - pal_off) {
            return USH_ERR_SYNTAX;
        }
        pal = data + pal_off;
    }

    uint32_t r_mask = 0x00FF0000U;
    uint32_t g_mask = 0x0000FF00U;
    uint32_t b_mask = 0x000000FFU;
    uint32_t a_mask = 0xFF000000U;
    if (comp == 3U) {
        size_t moff = (dib_size >= 52U) ? 54U : (14U + (size_t)dib_size);
        if (moff + 12U > len) {
            return USH_ERR_SYNTAX;
        }
        r_mask = rd_u32_le(data + moff + 0U);
        g_mask = rd_u32_le(data + moff + 4U);
        b_mask = rd_u32_le(data + moff + 8U);
        a_mask = (dib_size >= 56U && moff + 16U <= len) ? rd_u32_le(data + moff + 12U) : 0U;
    }

    unsigned char *rgba = malloc(out_bytes);
    if (rgba == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    for (uint32_t y = 0U; y < h; y++) {
        uint32_t sy = top_down ? y : (h - 1U - y);
        const unsigned char *srow = data + pix_off + (size_t)sy * row_stride;
        unsigned char *drow = rgba + (size_t)y * (size_t)w * 4U;
        if (!bmp_decode_row(srow, drow, w, bpp, pal, pal_count, r_mask, g_mask, b_mask, a_mask)) {
            free(rgba);
            return USH_ERR_SYNTAX;
        }
    }
    *out = (ush_image){.rgba = rgba, .width = w, .height = h, .format = USH_IMAGE_FORMAT_BMP};
    return USH_OK;
}

typedef struct gif_substream {
    const unsigned char *data;
    size_t len;
    size_t pos;
    size_t block_rem;
    uint32_t bit_buf;
    unsigned bit_count;
} gif_substream;

static bool gif_next_code(gif_substream *s, unsigned code_size, uint16_t *out_code) {
    while (s->bit_count < code_size) {
        if (s->block_rem == 0U) {
            if (s->pos >= s->len) {
                return false;
            }
            uint8_t bsz = s->data[s->pos++];
            if (bsz == 0U || bsz > s->len - s->pos) {
                return false;
            }
            s->block_rem = bsz;
        }
        s->bit_buf |= (uint32_t)s->data[s->pos++] << s->bit_count;
        s->bit_count += 8U;
        s->block_rem--;
    }
    *out_code = (uint16_t)(s->bit_buf & ((1U << code_size) - 1U));
    s->bit_buf >>= code_size;
    s->bit_count -= code_size;
    return true;
}

static bool gif_lzw_decode(const unsigned char *data, size_t len, size_t pos, uint8_t min_code_size,
                           unsigned char *out_idx, size_t pixel_count) {
    if (min_code_size < 2U || min_code_size > 11U) {
        return false;
    }
    uint16_t clear_code = (uint16_t)(1U << min_code_size);
    uint16_t eoi_code = (uint16_t)(clear_code + 1U);
    uint16_t prefix[4096];
    uint8_t suffix[4096];
    uint8_t stack[4096];
    for (uint16_t i = 0U; i < clear_code; i++) {
        prefix[i] = 0U;
        suffix[i] = (uint8_t)i;
    }

    unsigned code_size = (unsigned)min_code_size + 1U;
    uint16_t next_code = (uint16_t)(eoi_code + 1U);
    uint16_t prev_code = 0xFFFFU;
    uint8_t first_char = 0U;
    size_t written = 0U;
    gif_substream stream = {.data = data, .len = len, .pos = pos};

    while (written < pixel_count) {
        uint16_t code = 0U;
        if (!gif_next_code(&stream, code_size, &code)) {
            return false;
        }
        if (code == clear_code) {
            code_size = (unsigned)min_code_size + 1U;
            next_code = (uint16_t)(eoi_code + 1U);
            prev_code = 0xFFFFU;
            continue;
        }
        if (code == eoi_code) {
            break;
        }
        if (code > next_code || (code == next_code && prev_code == 0xFFFFU)) {
            return false;
        }

        uint16_t cur = code;
        size_t sp = 0U;
        if (cur == next_code) {
            stack[sp++] = first_char;
            cur = prev_code;
        }
        while (cur >= clear_code) {
            if (sp >= sizeof stack) {
                return false;
            }
            stack[sp++] = suffix[cur];
            cur = prefix[cur];
        }
        first_char = suffix[cur];
        stack[sp++] = first_char;

        while (sp > 0U && written < pixel_count) {
            out_idx[written++] = stack[--sp];
        }
        if (prev_code != 0xFFFFU && next_code < 4096U) {
            prefix[next_code] = prev_code;
            suffix[next_code] = first_char;
            next_code++;
            if (next_code == (uint16_t)(1U << code_size) && code_size < 12U) {
                code_size++;
            }
        }
        prev_code = code;
    }
    return written == pixel_count;
}

static bool gif_skip_subblocks(const unsigned char *data, size_t len, size_t *pos) {
    while (*pos < len) {
        uint8_t bsz = data[(*pos)++];
        if (bsz == 0U) {
            return true;
        }
        if (bsz > len - *pos) {
            return false;
        }
        *pos += bsz;
    }
    return false;
}

static void gif_blit_frame(const unsigned char *indices, uint32_t cw, uint32_t ch, uint32_t fx, uint32_t fy,
                           uint32_t fw, uint32_t fh, bool interlaced, const unsigned char *pal, size_t pal_entries,
                           bool has_trans, uint8_t trans_idx, unsigned char *rgba) {
    static const uint32_t pass_start[4] = {0U, 4U, 2U, 1U};
    static const uint32_t pass_step[4] = {8U, 8U, 4U, 2U};
    size_t src_row = 0U;
    int passes = interlaced ? 4 : 1;
    for (int p = 0; p < passes; p++) {
        uint32_t y_init = interlaced ? pass_start[p] : 0U;
        uint32_t y_step = interlaced ? pass_step[p] : 1U;
        for (uint32_t ly = y_init; ly < fh; ly += y_step) {
            uint32_t dy = fy + ly;
            for (uint32_t lx = 0U; lx < fw; lx++) {
                uint8_t idx = indices[src_row * (size_t)fw + (size_t)lx];
                uint32_t dx = fx + lx;
                if (dx >= cw || dy >= ch || (has_trans && idx == trans_idx) || idx >= pal_entries) {
                    continue;
                }
                unsigned char *d = rgba + ((size_t)dy * (size_t)cw + (size_t)dx) * 4U;
                d[0] = pal[(size_t)idx * 3U + 0U];
                d[1] = pal[(size_t)idx * 3U + 1U];
                d[2] = pal[(size_t)idx * 3U + 2U];
                d[3] = 255U;
            }
            src_row++;
        }
    }
}

ush_status ush_media_decode_gif(const unsigned char *data, size_t len, const ush_image_limits *lim, ush_image *out) {
    if (len < 13U || (memcmp(data, "GIF87a", 6U) != 0 && memcmp(data, "GIF89a", 6U) != 0)) {
        return USH_ERR_SYNTAX;
    }
    uint32_t cw = rd_u16_le(data + 6U);
    uint32_t ch = rd_u16_le(data + 8U);
    size_t canvas_bytes = 0U;
    ush_status st = ush_media_check_dims(cw, ch, lim, &canvas_bytes);
    if (st != USH_OK) {
        return st;
    }

    uint8_t gflags = data[10];
    size_t pos = 13U;
    const unsigned char *gct = NULL;
    size_t gct_entries = 0U;
    if ((gflags & 0x80U) != 0U) {
        gct_entries = (size_t)1U << ((gflags & 7U) + 1U);
        if (gct_entries * 3U > len - pos) {
            return USH_ERR_SYNTAX;
        }
        gct = data + pos;
        pos += gct_entries * 3U;
    }

    bool has_trans = false;
    uint8_t trans_idx = 0U;
    while (pos < len) {
        uint8_t intro = data[pos++];
        if (intro == 0x21U) {
            if (pos >= len) {
                return USH_ERR_SYNTAX;
            }
            uint8_t label = data[pos++];
            if (label == 0xF9U && pos + 5U <= len && data[pos] == 4U) {
                has_trans = (data[pos + 1U] & 1U) != 0U;
                trans_idx = data[pos + 4U];
                pos += 5U;
            }
            if (!gif_skip_subblocks(data, len, &pos)) {
                return USH_ERR_SYNTAX;
            }
        } else if (intro == 0x2CU) {
            if (pos + 9U > len) {
                return USH_ERR_SYNTAX;
            }
            uint32_t fx = rd_u16_le(data + pos + 0U);
            uint32_t fy = rd_u16_le(data + pos + 2U);
            uint32_t fw = rd_u16_le(data + pos + 4U);
            uint32_t fh = rd_u16_le(data + pos + 6U);
            uint8_t lflags = data[pos + 8U];
            pos += 9U;
            if (fw == 0U || fh == 0U || fx > cw || fy > ch || fw > cw - fx || fh > ch - fy) {
                return USH_ERR_SYNTAX;
            }
            const unsigned char *pal = gct;
            size_t pal_entries = gct_entries;
            if ((lflags & 0x80U) != 0U) {
                pal_entries = (size_t)1U << ((lflags & 7U) + 1U);
                if (pal_entries * 3U > len - pos) {
                    return USH_ERR_SYNTAX;
                }
                pal = data + pos;
                pos += pal_entries * 3U;
            }
            if (pal == NULL || pos >= len) {
                return USH_ERR_SYNTAX;
            }
            uint8_t min_code_size = data[pos++];
            size_t frame_pixels = (size_t)fw * (size_t)fh;
            unsigned char *indices = malloc(frame_pixels);
            unsigned char *rgba = calloc(1U, canvas_bytes);
            if (indices == NULL || rgba == NULL) {
                free(indices);
                free(rgba);
                return USH_ERR_NO_MEMORY;
            }
            if (!gif_lzw_decode(data, len, pos, min_code_size, indices, frame_pixels)) {
                free(indices);
                free(rgba);
                return USH_ERR_SYNTAX;
            }
            gif_blit_frame(indices, cw, ch, fx, fy, fw, fh, (lflags & 0x40U) != 0U, pal, pal_entries, has_trans,
                           trans_idx, rgba);
            free(indices);
            *out = (ush_image){.rgba = rgba, .width = cw, .height = ch, .format = USH_IMAGE_FORMAT_GIF};
            return USH_OK;
        } else {
            return USH_ERR_SYNTAX;
        }
    }
    return USH_ERR_SYNTAX;
}
