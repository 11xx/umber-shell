#ifndef UMBER_SHELL_MEDIA_H
#define UMBER_SHELL_MEDIA_H

/*
 * umber-shell image decoding, resampling, and cover cache interface (`libush_media.a`).
 *
 * Standing defaults (in addition to `common.h`):
 * - Decoded pixel buffers are tightly packed straight 8-bit RGBA (4 bytes per
 *   pixel, top-to-bottom row order) allocated on the heap and freed by
 *   `ush_image_deinit`.
 * - Dimension and byte-count limits are enforced before pixel allocations to
 *   prevent decompression bombs; passing NULL `limits` applies safe defaults.
 * - `ush_cover_cache` runs image decoding on a private background pthread when
 *   `sync_decode` is false; public lookup/pump/invalidate calls run on the
 *   owner thread and synchronize with the worker internally.
 * - Cross-fade alpha (`ush_cover_fade_alpha`) uses an ease-out curve in [0, 1].
 */

#include <umber-shell/common.h>
#include <umber.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ush_cover_cache ush_cover_cache;

typedef enum ush_image_format {
    USH_IMAGE_FORMAT_UNKNOWN = 0,
    USH_IMAGE_FORMAT_PNG,
    USH_IMAGE_FORMAT_JPEG,
    USH_IMAGE_FORMAT_WEBP,
    USH_IMAGE_FORMAT_JXL,
    USH_IMAGE_FORMAT_BMP,
    USH_IMAGE_FORMAT_GIF,
} ush_image_format;

enum {
    USH_IMAGE_FORMAT_COUNT = USH_IMAGE_FORMAT_GIF + 1,
};

typedef struct ush_image_limits {
    uint32_t max_width;
    uint32_t max_height;
    uint64_t max_pixels;
    size_t max_file_bytes;
} ush_image_limits;

typedef struct ush_image {
    unsigned char *rgba;
    uint32_t width;
    uint32_t height;
    ush_image_format format;
} ush_image;

typedef struct ush_cover_cache_config {
    uint32_t slot_base;
    uint32_t slot_count;
    size_t max_bytes;
    uint32_t max_dim;
    double fade_sec;
    bool sync_decode;
    ush_image_limits decode_limits;
} ush_cover_cache_config;

typedef struct ush_cover_upload_ops {
    bool (*upload)(void *userdata, uint32_t slot, uint32_t width, uint32_t height, const unsigned char *rgba);
    void (*drop)(void *userdata, uint32_t slot);
    void *userdata;
} ush_cover_upload_ops;

typedef struct ush_cover_lookup {
    bool ready;
    bool failed;
    uint32_t slot;
    uint32_t width;
    uint32_t height;
    uint8_t avg_r;
    uint8_t avg_g;
    uint8_t avg_b;
    float fade_alpha;
} ush_cover_lookup;

/* Hardened multi-format image decoder (PNG, JPEG, WebP, JXL, BMP, GIF). */
ush_image_limits ush_image_limits_default(void);
ush_image_format ush_image_sniff(const unsigned char *data, size_t len);
ush_status ush_image_decode_mem(const unsigned char *data, size_t len, const ush_image_limits *limits, ush_image *out);
ush_status ush_image_decode_file(const char *path, const ush_image_limits *limits, ush_image *out);
void ush_image_deinit(ush_image *img);

/* Exact integer pixel-area overlap downsampler and average RGB tint helper. */
ush_status ush_image_resample_rgba(const unsigned char *src, uint32_t src_w, uint32_t src_h, uint32_t dst_w,
                                   uint32_t dst_h, unsigned char *out_rgba);
ush_status ush_image_resample_square(const unsigned char *src, uint32_t src_w, uint32_t src_h, uint32_t side,
                                     unsigned char *out_rgba);
void ush_image_average_rgb(const unsigned char *rgba, uint32_t width, uint32_t height, uint8_t *out_r, uint8_t *out_g,
                           uint8_t *out_b);

/* Background pthread cover cache with O(1) lookup and byte-budgeted LRU slots. */
ush_cover_cache_config ush_cover_cache_config_default(void);
ush_cover_upload_ops ush_cover_upload_ops_from_umber(umber *core);

ush_status ush_cover_cache_open(const ush_cover_cache_config *cfg, ush_cover_cache **out);
void ush_cover_cache_close(ush_cover_cache *cache);
void ush_cover_cache_set_sync_decode(ush_cover_cache *cache, bool sync_decode);

ush_status ush_cover_cache_request_file(ush_cover_cache *cache, const char *key, const char *file_path,
                                        const ush_cover_upload_ops *ops, double now_ms, ush_cover_lookup *out);
ush_status ush_cover_cache_request_mem(ush_cover_cache *cache, const char *key, const unsigned char *bytes, size_t len,
                                       const ush_cover_upload_ops *ops, double now_ms, ush_cover_lookup *out);

bool ush_cover_cache_pump(ush_cover_cache *cache, const ush_cover_upload_ops *ops, uint32_t max_uploads_per_frame,
                          double now_ms, uint32_t *out_uploaded);
bool ush_cover_cache_pump_umber(ush_cover_cache *cache, umber *core, uint32_t max_uploads_per_frame, double now_ms,
                                uint32_t *out_uploaded);
bool ush_cover_cache_has_pending(ush_cover_cache *cache);

/* Invalidates key (or all entries when key is NULL) and drops evicted slots via ops if non-NULL. */
void ush_cover_cache_invalidate(ush_cover_cache *cache, const char *key, const ush_cover_upload_ops *ops);
size_t ush_cover_cache_bytes_used(const ush_cover_cache *cache);
size_t ush_cover_cache_entry_count(const ush_cover_cache *cache);
float ush_cover_fade_alpha(double loaded_ms, double now_ms, double fade_sec);

#ifdef __cplusplus
}
#endif

#endif
