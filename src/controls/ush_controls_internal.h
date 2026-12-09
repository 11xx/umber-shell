#ifndef UMBER_SHELL_CONTROLS_INTERNAL_H
#define UMBER_SHELL_CONTROLS_INTERNAL_H

#include <umber-shell/controls.h>

ush_status ush_controls_validate_utf8_single_line(const char *s, size_t len);
uint32_t ush_controls_count_graphemes(const char *s, size_t len);
uint32_t ush_controls_grapheme_index_at(const char *s, size_t len, size_t byte_offset);

#endif
