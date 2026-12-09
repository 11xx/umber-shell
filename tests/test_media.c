#define _POSIX_C_SOURCE 200809L

#include <umber-shell/media.h>

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <jpeglib.h>
#include <png.h>
#if defined(USH_HAVE_WEBP) && USH_HAVE_WEBP
#include <webp/encode.h>
#endif
#if defined(USH_HAVE_JXL) && USH_HAVE_JXL
#include <jxl/encode.h>
#endif

typedef struct mem_writer {
    unsigned char *data;
    size_t len;
    size_t cap;
} mem_writer;

static void png_write_mem(png_structp png, png_bytep bytes, size_t count) {
    mem_writer *w = png_get_io_ptr(png);
    if (w->len + count > w->cap) {
        size_t ncap = w->cap == 0U ? 1024U : w->cap * 2U;
        while (ncap < w->len + count) {
            ncap *= 2U;
        }
        unsigned char *grown = realloc(w->data, ncap);
        assert(grown != NULL);
        w->data = grown;
        w->cap = ncap;
    }
    memcpy(w->data + w->len, bytes, count);
    w->len += count;
}

static void png_flush_noop(png_structp png) {
    (void)png;
}

static unsigned char *encode_test_png(uint32_t w, uint32_t h, uint8_t r, uint8_t g, uint8_t b, uint8_t a,
                                      size_t *out_len) {
    mem_writer mw = {0};
    png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    png_infop info = png_create_info_struct(png);
    assert(png != NULL && info != NULL);
    png_set_write_fn(png, &mw, png_write_mem, png_flush_noop);
    png_set_IHDR(png, info, w, h, 8, PNG_COLOR_TYPE_RGBA, PNG_INTERLACE_NONE, PNG_COMPRESSION_TYPE_BASE,
                 PNG_FILTER_TYPE_BASE);
    png_write_info(png, info);
    unsigned char *row = malloc((size_t)w * 4U);
    assert(row != NULL);
    for (uint32_t x = 0U; x < w; x++) {
        row[x * 4U + 0U] = r;
        row[x * 4U + 1U] = g;
        row[x * 4U + 2U] = b;
        row[x * 4U + 3U] = a;
    }
    for (uint32_t y = 0U; y < h; y++) {
        png_write_row(png, row);
    }
    png_write_end(png, NULL);
    png_destroy_write_struct(&png, &info);
    free(row);
    *out_len = mw.len;
    return mw.data;
}

static unsigned char *encode_test_jpeg(uint32_t w, uint32_t h, uint8_t r, uint8_t g, uint8_t b, size_t *out_len) {
    struct jpeg_compress_struct cinfo;
    struct jpeg_error_mgr jerr;
    cinfo.err = jpeg_std_error(&jerr);
    jpeg_create_compress(&cinfo);
    unsigned char *buf = NULL;
    unsigned long sz = 0UL;
    jpeg_mem_dest(&cinfo, &buf, &sz);
    cinfo.image_width = w;
    cinfo.image_height = h;
    cinfo.input_components = 3;
    cinfo.in_color_space = JCS_RGB;
    jpeg_set_defaults(&cinfo);
    jpeg_set_quality(&cinfo, 95, TRUE);
    jpeg_start_compress(&cinfo, TRUE);
    unsigned char *row = malloc((size_t)w * 3U);
    assert(row != NULL);
    for (uint32_t x = 0U; x < w; x++) {
        row[x * 3U + 0U] = r;
        row[x * 3U + 1U] = g;
        row[x * 3U + 2U] = b;
    }
    while (cinfo.next_scanline < cinfo.image_height) {
        JSAMPROW rp = row;
        (void)jpeg_write_scanlines(&cinfo, &rp, 1U);
    }
    jpeg_finish_compress(&cinfo);
    jpeg_destroy_compress(&cinfo);
    free(row);
    *out_len = (size_t)sz;
    return buf;
}

static void write_u16_le(unsigned char *p, uint16_t v) {
    p[0] = (unsigned char)(v & 0xFFU);
    p[1] = (unsigned char)((v >> 8U) & 0xFFU);
}

static void write_u32_le(unsigned char *p, uint32_t v) {
    p[0] = (unsigned char)(v & 0xFFU);
    p[1] = (unsigned char)((v >> 8U) & 0xFFU);
    p[2] = (unsigned char)((v >> 16U) & 0xFFU);
    p[3] = (unsigned char)((v >> 24U) & 0xFFU);
}

static void test_image_decoders(void) {
    /* PNG decode + limit enforcement. */
    size_t png_len = 0U;
    unsigned char *png = encode_test_png(16U, 12U, 200U, 100U, 50U, 255U, &png_len);
    assert(ush_image_sniff(png, png_len) == USH_IMAGE_FORMAT_PNG);
    ush_image img = {0};
    assert(ush_image_decode_mem(png, png_len, NULL, &img) == USH_OK);
    assert(img.width == 16U && img.height == 12U && img.format == USH_IMAGE_FORMAT_PNG);
    assert(img.rgba[0] == 200U && img.rgba[1] == 100U && img.rgba[2] == 50U && img.rgba[3] == 255U);
    ush_image_deinit(&img);

    ush_image_limits tight = {.max_width = 8U, .max_height = 8U, .max_pixels = 64ULL};
    assert(ush_image_decode_mem(png, png_len, &tight, &img) == USH_ERR_CAPACITY);
    assert(img.rgba == NULL);

    /* File decode round-trip. */
    char fpath[] = "/tmp/ush-media-test-XXXXXX";
    int fd = mkstemp(fpath);
    assert(fd >= 0);
    assert(write(fd, png, png_len) == (ssize_t)png_len);
    assert(close(fd) == 0);
    assert(ush_image_decode_file(fpath, NULL, &img) == USH_OK);
    assert(img.width == 16U && img.height == 12U && img.rgba[0] == 200U);
    ush_image_deinit(&img);
    (void)unlink(fpath);
    free(png);

    /* JPEG decode + corrupt JPEG rejection (must not exit). */
    size_t jpg_len = 0U;
    unsigned char *jpg = encode_test_jpeg(8U, 8U, 40U, 180U, 220U, &jpg_len);
    assert(ush_image_sniff(jpg, jpg_len) == USH_IMAGE_FORMAT_JPEG);
    assert(ush_image_decode_mem(jpg, jpg_len, NULL, &img) == USH_OK);
    assert(img.width == 8U && img.height == 8U && img.format == USH_IMAGE_FORMAT_JPEG);
    assert(abs((int)img.rgba[0] - 40) <= 6 && abs((int)img.rgba[1] - 180) <= 6 && abs((int)img.rgba[2] - 220) <= 6);
    ush_image_deinit(&img);
    free(jpg);

    const unsigned char bad_jpg[] = {0xFFU, 0xD8U, 0xFFU, 0xE0U, 0x00U, 0x02U, 0x00U, 0x00U};
    assert(ush_image_decode_mem(bad_jpg, sizeof bad_jpg, NULL, &img) == USH_ERR_SYNTAX);

    /* WebP decode when libwebp is enabled. */
#if defined(USH_HAVE_WEBP) && USH_HAVE_WEBP
    unsigned char webp_src[4 * 4 * 4];
    for (size_t i = 0U; i < 16U; i++) {
        webp_src[i * 4U + 0U] = 12U;
        webp_src[i * 4U + 1U] = 144U;
        webp_src[i * 4U + 2U] = 88U;
        webp_src[i * 4U + 3U] = 255U;
    }
    uint8_t *webp_buf = NULL;
    size_t webp_len = WebPEncodeLosslessRGBA(webp_src, 4, 4, 16, &webp_buf);
    assert(webp_len > 0U && webp_buf != NULL);
    assert(ush_image_sniff(webp_buf, webp_len) == USH_IMAGE_FORMAT_WEBP);
    assert(ush_image_decode_mem(webp_buf, webp_len, NULL, &img) == USH_OK);
    assert(img.width == 4U && img.height == 4U && img.rgba[1] == 144U);
    ush_image_deinit(&img);
    WebPFree(webp_buf);
#endif

    /* 2x2 24-bit BMP decode. */
    unsigned char bmp[54 + 16];
    memset(bmp, 0, sizeof bmp);
    bmp[0] = 'B';
    bmp[1] = 'M';
    write_u32_le(bmp + 2, (uint32_t)sizeof bmp);
    write_u32_le(bmp + 10, 54U);
    write_u32_le(bmp + 14, 40U);
    write_u32_le(bmp + 18, 2U);
    write_u32_le(bmp + 22, 2U);
    write_u16_le(bmp + 26, 1U);
    write_u16_le(bmp + 28, 24U);
    bmp[54 + 8 + 0] = 30U;
    bmp[54 + 8 + 1] = 60U;
    bmp[54 + 8 + 2] = 90U;
    assert(ush_image_decode_mem(bmp, sizeof bmp, NULL, &img) == USH_OK);
    assert(img.width == 2U && img.height == 2U && img.format == USH_IMAGE_FORMAT_BMP);
    assert(img.rgba[0] == 90U && img.rgba[1] == 60U && img.rgba[2] == 30U && img.rgba[3] == 255U);
    ush_image_deinit(&img);

    /* JXL decode when libjxl is enabled. */
#if defined(USH_HAVE_JXL) && USH_HAVE_JXL
    JxlEncoder *enc = JxlEncoderCreate(NULL);
    assert(enc != NULL);
    JxlBasicInfo binfo;
    JxlEncoderInitBasicInfo(&binfo);
    binfo.xsize = 4U;
    binfo.ysize = 4U;
    binfo.bits_per_sample = 8U;
    binfo.num_color_channels = 3U;
    binfo.num_extra_channels = 1U;
    binfo.alpha_bits = 8U;
    binfo.uses_original_profile = JXL_TRUE;
    assert(JxlEncoderSetBasicInfo(enc, &binfo) == JXL_ENC_SUCCESS);
    JxlColorEncoding cenc;
    JxlColorEncodingSetToSRGB(&cenc, JXL_FALSE);
    assert(JxlEncoderSetColorEncoding(enc, &cenc) == JXL_ENC_SUCCESS);
    JxlEncoderFrameSettings *fset = JxlEncoderFrameSettingsCreate(enc, NULL);
    assert(JxlEncoderSetFrameLossless(fset, JXL_TRUE) == JXL_ENC_SUCCESS);
    JxlPixelFormat jfmt = {.num_channels = 4U, .data_type = JXL_TYPE_UINT8, .endianness = JXL_NATIVE_ENDIAN};
    unsigned char jxl_src[4 * 4 * 4];
    for (size_t i = 0U; i < 16U; i++) {
        jxl_src[i * 4U + 0U] = 33U;
        jxl_src[i * 4U + 1U] = 77U;
        jxl_src[i * 4U + 2U] = 199U;
        jxl_src[i * 4U + 3U] = 255U;
    }
    assert(JxlEncoderAddImageFrame(fset, &jfmt, jxl_src, sizeof jxl_src) == JXL_ENC_SUCCESS);
    JxlEncoderCloseInput(enc);
    unsigned char jxl_buf[2048];
    uint8_t *next_out = jxl_buf;
    size_t avail_out = sizeof jxl_buf;
    assert(JxlEncoderProcessOutput(enc, &next_out, &avail_out) == JXL_ENC_SUCCESS);
    size_t jxl_len = sizeof jxl_buf - avail_out;
    JxlEncoderDestroy(enc);
    assert(ush_image_sniff(jxl_buf, jxl_len) == USH_IMAGE_FORMAT_JXL);
    assert(ush_image_decode_mem(jxl_buf, jxl_len, NULL, &img) == USH_OK);
    assert(img.width == 4U && img.height == 4U && img.format == USH_IMAGE_FORMAT_JXL);
    assert(img.rgba[0] == 33U && img.rgba[1] == 77U && img.rgba[2] == 199U && img.rgba[3] == 255U);
    ush_image_deinit(&img);
#endif

    /* Corrupt BMP, GIF, and PNG inputs fail cleanly without memory errors. */
    const unsigned char bad_bmp[] = {'B', 'M', 0, 0, 0, 0};
    assert(ush_image_decode_mem(bad_bmp, sizeof bad_bmp, NULL, &img) == USH_ERR_SYNTAX);
    const unsigned char bad_gif[] = {'G', 'I', 'F', '8', '9', 'a', 1, 0, 1, 0, 0, 0, 0, 0x2C, 0};
    assert(ush_image_decode_mem(bad_gif, sizeof bad_gif, NULL, &img) == USH_ERR_SYNTAX);
    const unsigned char bad_png[] = {0x89U, 'P', 'N', 'G', 0x0DU, 0x0AU, 0x1AU, 0x0AU, 0, 0};
    assert(ush_image_decode_mem(bad_png, sizeof bad_png, NULL, &img) == USH_ERR_SYNTAX);

    /* Minimal valid 1x1 GIF89a decode (red pixel). */
    const unsigned char gif1x1[] = {
        'G',   'I',   'F',   '8',   '9',   'a',   0x01U, 0x00U, 0x01U, 0x00U, 0x80U, 0x00U,
        0x00U, 0xFEU, 0x10U, 0x20U, 0x00U, 0x00U, 0x00U, 0x2CU, 0x00U, 0x00U, 0x00U, 0x00U,
        0x01U, 0x00U, 0x01U, 0x00U, 0x00U, 0x02U, 0x02U, 0x44U, 0x01U, 0x00U, 0x3BU,
    };
    assert(ush_image_decode_mem(gif1x1, sizeof gif1x1, NULL, &img) == USH_OK);
    assert(img.width == 1U && img.height == 1U && img.format == USH_IMAGE_FORMAT_GIF);
    assert(img.rgba[0] == 0xFEU && img.rgba[1] == 0x10U && img.rgba[2] == 0x20U && img.rgba[3] == 255U);
    ush_image_deinit(&img);
}

static void test_resample_and_average(void) {
    /* 4x4 checkerboard of 0 and 200 averages to exact 100 when resampled to 2x2. */
    unsigned char src[4 * 4 * 4];
    for (uint32_t y = 0U; y < 4U; y++) {
        for (uint32_t x = 0U; x < 4U; x++) {
            uint8_t v = ((x + y) & 1U) ? 200U : 0U;
            unsigned char *p = src + ((size_t)y * 4U + (size_t)x) * 4U;
            p[0] = v;
            p[1] = v;
            p[2] = v;
            p[3] = 255U;
        }
    }
    unsigned char dst[2 * 2 * 4];
    assert(ush_image_resample_rgba(src, 4U, 4U, 2U, 2U, dst) == USH_OK);
    for (size_t i = 0U; i < 4U; i++) {
        assert(dst[i * 4U + 0U] == 100U && dst[i * 4U + 3U] == 255U);
    }

    uint8_t ar = 0U;
    uint8_t ag = 0U;
    uint8_t ab = 0U;
    ush_image_average_rgb(dst, 2U, 2U, &ar, &ag, &ab);
    assert(ar == 100U && ag == 100U && ab == 100U);

    /* Non-square 8x4 solid white -> 4x4 square letterboxed (top/bottom transparent bars). */
    unsigned char rect_src[8 * 4 * 4];
    memset(rect_src, 255, sizeof rect_src);
    unsigned char sq_dst[4 * 4 * 4];
    assert(ush_image_resample_square(rect_src, 8U, 4U, 4U, sq_dst) == USH_OK);
    assert(sq_dst[3] == 0U);
    assert(sq_dst[4 * 4 + 3] == 255U && sq_dst[8 * 4 + 3] == 255U);
    assert(sq_dst[12 * 4 + 3] == 0U);
}

typedef struct mock_gpu_pool {
    uint32_t upload_calls;
    uint32_t drop_calls;
    bool slot_live[128];
} mock_gpu_pool;

static bool mock_upload(void *userdata, uint32_t slot, uint32_t w, uint32_t h, const unsigned char *rgba) {
    mock_gpu_pool *pool = userdata;
    assert(w > 0U && h > 0U && rgba != NULL);
    pool->upload_calls++;
    if (slot < 128U) {
        pool->slot_live[slot] = true;
    }
    return true;
}

static void mock_drop(void *userdata, uint32_t slot) {
    mock_gpu_pool *pool = userdata;
    pool->drop_calls++;
    if (slot < 128U) {
        pool->slot_live[slot] = false;
    }
}

static void sleep_ms(long ms) {
    struct timespec ts = {.tv_sec = ms / 1000L, .tv_nsec = (ms % 1000L) * 1000000L};
    (void)nanosleep(&ts, NULL);
}

static void test_cover_cache_async_and_lru(void) {
    /* Byte-budgeted 2-image LRU pool (each 16x16 RGBA = 1024 bytes, max_bytes = 2048). */
    ush_cover_cache_config cfg = ush_cover_cache_config_default();
    cfg.slot_base = 64U;
    cfg.slot_count = 4U;
    cfg.max_bytes = 2048U;
    cfg.max_dim = 16U;
    cfg.fade_sec = 0.20;
    cfg.sync_decode = false;

    ush_cover_cache *cache = NULL;
    assert(ush_cover_cache_open(&cfg, &cache) == USH_OK);

    mock_gpu_pool pool = {0};
    ush_cover_upload_ops ops = {.upload = mock_upload, .drop = mock_drop, .userdata = &pool};

    size_t p1_len = 0U;
    size_t p2_len = 0U;
    size_t p3_len = 0U;
    unsigned char *p1 = encode_test_png(32U, 32U, 240U, 20U, 20U, 255U, &p1_len);
    unsigned char *p2 = encode_test_png(32U, 32U, 20U, 240U, 20U, 255U, &p2_len);
    unsigned char *p3 = encode_test_png(32U, 32U, 20U, 20U, 240U, 255U, &p3_len);

    ush_cover_lookup lk = {0};
    assert(ush_cover_cache_request_mem(cache, "a", p1, p1_len, &ops, 1000.0, &lk) == USH_OK && !lk.ready);
    assert(ush_cover_cache_request_mem(cache, "b", p2, p2_len, &ops, 1000.0, &lk) == USH_OK && !lk.ready);

    /* Wait for background pthread worker, then pump with budget 1 per frame. */
    uint32_t total_up = 0U;
    for (int iter = 0; iter < 200 && total_up < 2U; iter++) {
        uint32_t up = 0U;
        if (ush_cover_cache_pump(cache, &ops, 1U, 1050.0 + (double)iter, &up)) {
            assert(up == 1U);
            total_up += up;
        } else {
            sleep_ms(5L);
        }
    }
    assert(total_up == 2U);
    assert(ush_cover_cache_bytes_used(cache) == 2048U);

    /* Touch "a" so "b" becomes LRU, verify cross-fade alpha progression. */
    assert(ush_cover_cache_request_mem(cache, "a", p1, p1_len, &ops, 1150.0, &lk) == USH_OK);
    assert(lk.ready && lk.width == 16U && lk.height == 16U && lk.avg_r == 240U);
    assert(lk.fade_alpha > 0.0f && lk.fade_alpha <= 1.0f);
    assert(fabsf(ush_cover_fade_alpha(1000.0, 1200.0, 0.20) - 1.0f) < 1e-6f);
    assert(fabsf(ush_cover_fade_alpha(1000.0, 1000.0, 0.20)) < 1e-6f);

    /* Switch to sync decode for "c" -> triggers byte-budget eviction of "b". */
    ush_cover_cache_set_sync_decode(cache, true);
    assert(ush_cover_cache_request_mem(cache, "c", p3, p3_len, &ops, 1300.0, &lk) == USH_OK);
    assert(lk.ready && lk.avg_b == 240U);
    assert(ush_cover_cache_bytes_used(cache) <= 2048U);
    assert(pool.drop_calls >= 1U);

    ush_cover_cache_invalidate(cache, NULL, &ops);
    assert(ush_cover_cache_entry_count(cache) == 0U && ush_cover_cache_bytes_used(cache) == 0U);

    free(p1);
    free(p2);
    free(p3);
    ush_cover_cache_close(cache);
}

int main(void) {
    test_image_decoders();
    test_resample_and_average();
    test_cover_cache_async_and_lru();
    printf("OK: test_media passed\n");
    return 0;
}
