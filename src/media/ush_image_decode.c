#include "ush_media_internal.h"

#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <jpeglib.h>
#include <png.h>
#if defined(USH_HAVE_WEBP) && USH_HAVE_WEBP
#include <webp/decode.h>
#endif
#if defined(USH_HAVE_JXL) && USH_HAVE_JXL
#include <dlfcn.h>
#include <jxl/decode.h>
#endif

ush_image_limits ush_image_limits_default(void) {
    return (ush_image_limits){
        .max_width = 16384U,
        .max_height = 16384U,
        .max_pixels = 67108864ULL,
        .max_file_bytes = 64U * 1024U * 1024U,
    };
}

static ush_image_limits effective_limits(const ush_image_limits *in) {
    ush_image_limits def = ush_image_limits_default();
    if (in == NULL) {
        return def;
    }
    if (in->max_width > 0U) {
        def.max_width = in->max_width;
    }
    if (in->max_height > 0U) {
        def.max_height = in->max_height;
    }
    if (in->max_pixels > 0ULL) {
        def.max_pixels = in->max_pixels;
    }
    if (in->max_file_bytes > 0U) {
        def.max_file_bytes = in->max_file_bytes;
    }
    return def;
}

ush_status ush_media_check_dims(uint32_t width, uint32_t height, const ush_image_limits *lim, size_t *out_bytes) {
    if (width == 0U || height == 0U) {
        return USH_ERR_SYNTAX;
    }
    if (width > lim->max_width || height > lim->max_height) {
        return USH_ERR_CAPACITY;
    }
    uint64_t pixels = (uint64_t)width * (uint64_t)height;
    if (pixels > lim->max_pixels) {
        return USH_ERR_CAPACITY;
    }
    if (pixels > (uint64_t)(SIZE_MAX / 4U)) {
        return USH_ERR_OVERFLOW;
    }
    if (out_bytes != NULL) {
        *out_bytes = (size_t)pixels * 4U;
    }
    return USH_OK;
}

ush_image_format ush_image_sniff(const unsigned char *data, size_t len) {
    if (data == NULL || len < 2U) {
        return USH_IMAGE_FORMAT_UNKNOWN;
    }
    if (len >= 8U && data[0] == 0x89U && data[1] == 'P' && data[2] == 'N' && data[3] == 'G' && data[4] == 0x0DU &&
        data[5] == 0x0AU && data[6] == 0x1AU && data[7] == 0x0AU) {
        return USH_IMAGE_FORMAT_PNG;
    }
    if (len >= 3U && data[0] == 0xFFU && data[1] == 0xD8U && data[2] == 0xFFU) {
        return USH_IMAGE_FORMAT_JPEG;
    }
    if (len >= 12U && memcmp(data, "RIFF", 4U) == 0 && memcmp(data + 8U, "WEBP", 4U) == 0) {
        return USH_IMAGE_FORMAT_WEBP;
    }
    if (data[0] == 0xFFU && data[1] == 0x0AU) {
        return USH_IMAGE_FORMAT_JXL;
    }
    if (len >= 12U && data[0] == 0x00U && data[1] == 0x00U && data[2] == 0x00U && data[3] == 0x0CU && data[4] == 'J' &&
        data[5] == 'X' && data[6] == 'L' && data[7] == ' ') {
        return USH_IMAGE_FORMAT_JXL;
    }
    if (len >= 6U && (memcmp(data, "GIF87a", 6U) == 0 || memcmp(data, "GIF89a", 6U) == 0)) {
        return USH_IMAGE_FORMAT_GIF;
    }
    if (data[0] == 'B' && data[1] == 'M') {
        return USH_IMAGE_FORMAT_BMP;
    }
    return USH_IMAGE_FORMAT_UNKNOWN;
}

typedef struct png_mem_reader {
    const unsigned char *data;
    size_t len;
    size_t pos;
} png_mem_reader;

typedef struct png_decode_state {
    png_structp png;
    png_infop info;
    unsigned char *rgba;
    png_bytep *rows;
    ush_status err;
} png_decode_state;

static void png_read_mem_cb(png_structp png, png_bytep out, size_t count) {
    png_mem_reader *r = png_get_io_ptr(png);
    if (r == NULL || count > r->len - r->pos) {
        png_error(png, "truncated png");
    }
    memcpy(out, r->data + r->pos, count);
    r->pos += count;
}

static void png_silent_error(png_structp png, png_const_charp msg) {
    (void)msg;
    longjmp(png_jmpbuf(png), 1);
}

static void png_silent_warning(png_structp png, png_const_charp msg) {
    (void)png;
    (void)msg;
}

static ush_status decode_png(const unsigned char *data, size_t len, const ush_image_limits *lim, ush_image *out) {
    png_decode_state st = {.err = USH_ERR_SYNTAX};
    png_mem_reader reader = {.data = data, .len = len, .pos = 0U};

    st.png = png_create_read_struct(PNG_LIBPNG_VER_STRING, NULL, png_silent_error, png_silent_warning);
    if (st.png == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    st.info = png_create_info_struct(st.png);
    if (st.info == NULL) {
        png_destroy_read_struct(&st.png, NULL, NULL);
        return USH_ERR_NO_MEMORY;
    }
    if (setjmp(png_jmpbuf(st.png))) {
        free(st.rows);
        free(st.rgba);
        png_destroy_read_struct(&st.png, &st.info, NULL);
        return st.err;
    }

    png_set_read_fn(st.png, &reader, png_read_mem_cb);
    png_read_info(st.png, st.info);

    uint32_t w = (uint32_t)png_get_image_width(st.png, st.info);
    uint32_t h = (uint32_t)png_get_image_height(st.png, st.info);
    size_t bytes = 0U;
    ush_status dim_st = ush_media_check_dims(w, h, lim, &bytes);
    if (dim_st != USH_OK) {
        st.err = dim_st;
        png_error(st.png, "limits");
    }

    int color_type = png_get_color_type(st.png, st.info);
    int bit_depth = png_get_bit_depth(st.png, st.info);
    if (bit_depth == 16) {
        png_set_strip_16(st.png);
    }
    if (color_type == PNG_COLOR_TYPE_PALETTE) {
        png_set_palette_to_rgb(st.png);
    }
    if (color_type == PNG_COLOR_TYPE_GRAY && bit_depth < 8) {
        png_set_expand_gray_1_2_4_to_8(st.png);
    }
    if (png_get_valid(st.png, st.info, PNG_INFO_tRNS)) {
        png_set_tRNS_to_alpha(st.png);
    }
    if (color_type == PNG_COLOR_TYPE_GRAY || color_type == PNG_COLOR_TYPE_GRAY_ALPHA) {
        png_set_gray_to_rgb(st.png);
    }
    if (color_type == PNG_COLOR_TYPE_RGB || color_type == PNG_COLOR_TYPE_GRAY || color_type == PNG_COLOR_TYPE_PALETTE) {
        png_set_filler(st.png, 0xFFU, PNG_FILLER_AFTER);
    }
    png_read_update_info(st.png, st.info);

    st.rgba = malloc(bytes);
    st.rows = malloc((size_t)h * sizeof *st.rows);
    if (st.rgba == NULL || st.rows == NULL) {
        st.err = USH_ERR_NO_MEMORY;
        png_error(st.png, "oom");
    }
    for (uint32_t y = 0U; y < h; y++) {
        st.rows[y] = st.rgba + (size_t)y * (size_t)w * 4U;
    }
    png_read_image(st.png, st.rows);
    png_read_end(st.png, NULL);

    free(st.rows);
    png_destroy_read_struct(&st.png, &st.info, NULL);
    *out = (ush_image){.rgba = st.rgba, .width = w, .height = h, .format = USH_IMAGE_FORMAT_PNG};
    return USH_OK;
}

typedef struct jpeg_err_mgr {
    struct jpeg_error_mgr pub;
    jmp_buf env;
    ush_status status;
    unsigned char *rgba;
    unsigned char *scanline;
} jpeg_err_mgr;

static void jpeg_fatal_exit(j_common_ptr cinfo) {
    jpeg_err_mgr *mgr = (jpeg_err_mgr *)cinfo->err;
    longjmp(mgr->env, 1);
}

static void jpeg_silent_msg(j_common_ptr cinfo) {
    (void)cinfo;
}

static ush_status decode_jpeg(const unsigned char *data, size_t len, const ush_image_limits *lim, ush_image *out) {
    struct jpeg_decompress_struct cinfo;
    jpeg_err_mgr jerr = {.status = USH_ERR_SYNTAX};

    cinfo.err = jpeg_std_error(&jerr.pub);
    jerr.pub.error_exit = jpeg_fatal_exit;
    jerr.pub.output_message = jpeg_silent_msg;

    if (setjmp(jerr.env)) {
        free(jerr.scanline);
        free(jerr.rgba);
        jpeg_destroy_decompress(&cinfo);
        return jerr.status;
    }

    jpeg_create_decompress(&cinfo);
    jpeg_mem_src(&cinfo, data, (unsigned long)len);
    if (jpeg_read_header(&cinfo, TRUE) != JPEG_HEADER_OK) {
        jpeg_destroy_decompress(&cinfo);
        return USH_ERR_SYNTAX;
    }
    cinfo.out_color_space = JCS_RGB;
    (void)jpeg_start_decompress(&cinfo);

    uint32_t w = (uint32_t)cinfo.output_width;
    uint32_t h = (uint32_t)cinfo.output_height;
    size_t bytes = 0U;
    ush_status dim_st = ush_media_check_dims(w, h, lim, &bytes);
    if (dim_st != USH_OK || cinfo.output_components != 3) {
        jerr.status = (dim_st != USH_OK) ? dim_st : USH_ERR_SYNTAX;
        longjmp(jerr.env, 1);
    }

    jerr.rgba = malloc(bytes);
    jerr.scanline = malloc((size_t)w * 3U);
    if (jerr.rgba == NULL || jerr.scanline == NULL) {
        jerr.status = USH_ERR_NO_MEMORY;
        longjmp(jerr.env, 1);
    }

    while (cinfo.output_scanline < cinfo.output_height) {
        uint32_t row_idx = (uint32_t)cinfo.output_scanline;
        JSAMPROW row_ptr = jerr.scanline;
        if (jpeg_read_scanlines(&cinfo, &row_ptr, 1U) != 1U) {
            jerr.status = USH_ERR_SYNTAX;
            longjmp(jerr.env, 1);
        }
        unsigned char *dst = jerr.rgba + (size_t)row_idx * (size_t)w * 4U;
        for (uint32_t x = 0U; x < w; x++) {
            dst[x * 4U + 0U] = jerr.scanline[x * 3U + 0U];
            dst[x * 4U + 1U] = jerr.scanline[x * 3U + 1U];
            dst[x * 4U + 2U] = jerr.scanline[x * 3U + 2U];
            dst[x * 4U + 3U] = 255U;
        }
    }

    (void)jpeg_finish_decompress(&cinfo);
    jpeg_destroy_decompress(&cinfo);
    free(jerr.scanline);
    *out = (ush_image){.rgba = jerr.rgba, .width = w, .height = h, .format = USH_IMAGE_FORMAT_JPEG};
    return USH_OK;
}

#if defined(USH_HAVE_WEBP) && USH_HAVE_WEBP
static ush_status decode_webp(const unsigned char *data, size_t len, const ush_image_limits *lim, ush_image *out) {
    int iw = 0;
    int ih = 0;
    if (!WebPGetInfo(data, len, &iw, &ih) || iw <= 0 || ih <= 0) {
        return USH_ERR_SYNTAX;
    }
    uint32_t w = (uint32_t)iw;
    uint32_t h = (uint32_t)ih;
    size_t bytes = 0U;
    ush_status dim_st = ush_media_check_dims(w, h, lim, &bytes);
    if (dim_st != USH_OK) {
        return dim_st;
    }
    if ((size_t)w > (size_t)(INT32_MAX / 4)) {
        return USH_ERR_OVERFLOW;
    }
    unsigned char *rgba = malloc(bytes);
    if (rgba == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    if (WebPDecodeRGBAInto(data, len, rgba, bytes, (int)(w * 4U)) == NULL) {
        free(rgba);
        return USH_ERR_SYNTAX;
    }
    *out = (ush_image){.rgba = rgba, .width = w, .height = h, .format = USH_IMAGE_FORMAT_WEBP};
    return USH_OK;
}
#endif

#if defined(USH_HAVE_JXL) && USH_HAVE_JXL
#ifndef USH_JXL_SONAME
#define USH_JXL_SONAME "libjxl.so"
#endif

typedef struct ush_jxl_api {
    void *handle;
    bool ready;
    JxlDecoder *(*decoder_create)(const JxlMemoryManager *);
    void (*decoder_destroy)(JxlDecoder *);
    JxlDecoderStatus (*subscribe_events)(JxlDecoder *, int);
    JxlDecoderStatus (*set_input)(JxlDecoder *, const uint8_t *, size_t);
    void (*close_input)(JxlDecoder *);
    JxlDecoderStatus (*process_input)(JxlDecoder *);
    JxlDecoderStatus (*get_basic_info)(const JxlDecoder *, JxlBasicInfo *);
    JxlDecoderStatus (*image_out_buffer_size)(const JxlDecoder *, const JxlPixelFormat *, size_t *);
    JxlDecoderStatus (*set_image_out_buffer)(JxlDecoder *, const JxlPixelFormat *, void *, size_t);
} ush_jxl_api;

static bool ush_jxl_bind_sym(void *handle, const char *name, void *fn_slot, size_t fn_size) {
    void *sym = dlsym(handle, name);
    if (sym == NULL) {
        return false;
    }
    memcpy(fn_slot, &sym, fn_size);
    return true;
}

static bool ush_jxl_open(ush_jxl_api *api) {
    void *h = dlopen(USH_JXL_SONAME, RTLD_LAZY | RTLD_LOCAL);
    if (h == NULL) {
        return false;
    }
    *api = (ush_jxl_api){.handle = h, .ready = false};
    bool ok = ush_jxl_bind_sym(h, "JxlDecoderCreate", &api->decoder_create, sizeof(api->decoder_create)) &&
              ush_jxl_bind_sym(h, "JxlDecoderDestroy", &api->decoder_destroy, sizeof(api->decoder_destroy)) &&
              ush_jxl_bind_sym(h, "JxlDecoderSubscribeEvents", &api->subscribe_events, sizeof(api->subscribe_events)) &&
              ush_jxl_bind_sym(h, "JxlDecoderSetInput", &api->set_input, sizeof(api->set_input)) &&
              ush_jxl_bind_sym(h, "JxlDecoderCloseInput", &api->close_input, sizeof(api->close_input)) &&
              ush_jxl_bind_sym(h, "JxlDecoderProcessInput", &api->process_input, sizeof(api->process_input)) &&
              ush_jxl_bind_sym(h, "JxlDecoderGetBasicInfo", &api->get_basic_info, sizeof(api->get_basic_info)) &&
              ush_jxl_bind_sym(h, "JxlDecoderImageOutBufferSize", &api->image_out_buffer_size,
                               sizeof(api->image_out_buffer_size)) &&
              ush_jxl_bind_sym(h, "JxlDecoderSetImageOutBuffer", &api->set_image_out_buffer,
                               sizeof(api->set_image_out_buffer));
    if (!ok) {
        (void)dlclose(h);
        api->handle = NULL;
        return false;
    }
    api->ready = true;
    return true;
}

static ush_status decode_jxl(const unsigned char *data, size_t len, const ush_image_limits *lim, ush_image *out) {
    ush_jxl_api api;
    if (!ush_jxl_open(&api)) {
        return USH_ERR_UNAVAILABLE;
    }
    const ush_jxl_api *jxl = &api;
    JxlDecoder *dec = jxl->decoder_create(NULL);
    if (dec == NULL) {
        (void)dlclose(api.handle);
        return USH_ERR_NO_MEMORY;
    }
    if (jxl->subscribe_events(dec, JXL_DEC_BASIC_INFO | JXL_DEC_FULL_IMAGE) != JXL_DEC_SUCCESS ||
        jxl->set_input(dec, data, len) != JXL_DEC_SUCCESS) {
        jxl->decoder_destroy(dec);
        (void)dlclose(api.handle);
        return USH_ERR_SYNTAX;
    }
    jxl->close_input(dec);

    JxlBasicInfo info;
    JxlPixelFormat fmt = {
        .num_channels = 4U, .data_type = JXL_TYPE_UINT8, .endianness = JXL_NATIVE_ENDIAN, .align = 0U};
    unsigned char *rgba = NULL;
    uint32_t w = 0U;
    uint32_t h = 0U;
    ush_status st = USH_ERR_SYNTAX;

    for (;;) {
        JxlDecoderStatus ds = jxl->process_input(dec);
        if (ds == JXL_DEC_BASIC_INFO) {
            if (jxl->get_basic_info(dec, &info) != JXL_DEC_SUCCESS) {
                st = USH_ERR_SYNTAX;
                break;
            }
            w = info.xsize;
            h = info.ysize;
            size_t bytes = 0U;
            st = ush_media_check_dims(w, h, lim, &bytes);
            if (st != USH_OK) {
                break;
            }
        } else if (ds == JXL_DEC_NEED_IMAGE_OUT_BUFFER) {
            size_t out_bytes = 0U;
            if (jxl->image_out_buffer_size(dec, &fmt, &out_bytes) != JXL_DEC_SUCCESS ||
                out_bytes != (size_t)w * (size_t)h * 4U) {
                st = USH_ERR_SYNTAX;
                break;
            }
            rgba = malloc(out_bytes);
            if (rgba == NULL) {
                st = USH_ERR_NO_MEMORY;
                break;
            }
            if (jxl->set_image_out_buffer(dec, &fmt, rgba, out_bytes) != JXL_DEC_SUCCESS) {
                st = USH_ERR_SYNTAX;
                break;
            }
        } else if (ds == JXL_DEC_FULL_IMAGE) {
            st = (rgba != NULL) ? USH_OK : USH_ERR_SYNTAX;
            break;
        } else {
            st = USH_ERR_SYNTAX;
            break;
        }
    }

    jxl->decoder_destroy(dec);
    (void)dlclose(api.handle);
    if (st != USH_OK) {
        free(rgba);
        return st;
    }
    *out = (ush_image){.rgba = rgba, .width = w, .height = h, .format = USH_IMAGE_FORMAT_JXL};
    return USH_OK;
}
#endif

ush_status ush_image_decode_mem(const unsigned char *data, size_t len, const ush_image_limits *limits, ush_image *out) {
    if (data == NULL || len == 0U || out == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    ush_image_limits lim = effective_limits(limits);
    if (len > lim.max_file_bytes) {
        return USH_ERR_CAPACITY;
    }
    ush_image_format fmt = ush_image_sniff(data, len);
    switch (fmt) {
    case USH_IMAGE_FORMAT_PNG:
        return decode_png(data, len, &lim, out);
    case USH_IMAGE_FORMAT_JPEG:
        return decode_jpeg(data, len, &lim, out);
    case USH_IMAGE_FORMAT_WEBP:
#if defined(USH_HAVE_WEBP) && USH_HAVE_WEBP
        return decode_webp(data, len, &lim, out);
#else
        return USH_ERR_UNAVAILABLE;
#endif
    case USH_IMAGE_FORMAT_JXL:
#if defined(USH_HAVE_JXL) && USH_HAVE_JXL
        return decode_jxl(data, len, &lim, out);
#else
        return USH_ERR_UNAVAILABLE;
#endif
    case USH_IMAGE_FORMAT_BMP:
        return ush_media_decode_bmp(data, len, &lim, out);
    case USH_IMAGE_FORMAT_GIF:
        return ush_media_decode_gif(data, len, &lim, out);
    case USH_IMAGE_FORMAT_UNKNOWN:
        return USH_ERR_SYNTAX;
    }
    return USH_ERR_SYNTAX;
}

ush_status ush_image_decode_file(const char *path, const ush_image_limits *limits, ush_image *out) {
    if (path == NULL || path[0] == '\0' || out == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    ush_image_limits lim = effective_limits(limits);
    FILE *fp = fopen(path, "rb");
    if (fp == NULL) {
        return USH_ERR_IO;
    }
    unsigned char *buf = NULL;
    size_t len = 0U;
    size_t cap = 0U;
    unsigned char chunk[8192];
    for (;;) {
        size_t rd = fread(chunk, 1U, sizeof chunk, fp);
        if (rd > 0U) {
            if (rd > lim.max_file_bytes || len > lim.max_file_bytes - rd) {
                free(buf);
                (void)fclose(fp);
                return USH_ERR_CAPACITY;
            }
            if (len + rd > cap) {
                size_t ncap = (cap == 0U) ? 8192U : cap;
                while (ncap < len + rd) {
                    if (ncap > SIZE_MAX / 2U) {
                        ncap = len + rd;
                        break;
                    }
                    ncap *= 2U;
                }
                unsigned char *grown = realloc(buf, ncap);
                if (grown == NULL) {
                    free(buf);
                    (void)fclose(fp);
                    return USH_ERR_NO_MEMORY;
                }
                buf = grown;
                cap = ncap;
            }
            memcpy(buf + len, chunk, rd);
            len += rd;
        }
        if (rd < sizeof chunk) {
            break;
        }
    }
    bool io_err = ferror(fp) != 0;
    (void)fclose(fp);
    if (io_err || len == 0U) {
        free(buf);
        return io_err ? USH_ERR_IO : USH_ERR_SYNTAX;
    }
    ush_status st = ush_image_decode_mem(buf, len, &lim, out);
    free(buf);
    return st;
}

void ush_image_deinit(ush_image *img) {
    if (img == NULL) {
        return;
    }
    free(img->rgba);
    *img = (ush_image){0};
}
