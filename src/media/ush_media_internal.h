#ifndef UMBER_SHELL_MEDIA_INTERNAL_H
#define UMBER_SHELL_MEDIA_INTERNAL_H

#include <umber-shell/media.h>

ush_status ush_media_check_dims(uint32_t width, uint32_t height, const ush_image_limits *lim, size_t *out_bytes);
ush_status ush_media_decode_bmp(const unsigned char *data, size_t len, const ush_image_limits *lim, ush_image *out);
ush_status ush_media_decode_gif(const unsigned char *data, size_t len, const ush_image_limits *lim, ush_image *out);

#endif
