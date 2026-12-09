#ifndef UMBER_SHELL_DSL_INTERNAL_H
#define UMBER_SHELL_DSL_INTERNAL_H

#include <umber-shell/dsl.h>

typedef struct dsl_owned_entry {
    ush_dsl_entry pub;
    ush_dsl_token *owned_tokens;
    char **owned_strings;
    size_t owned_string_count;
    uint32_t next_in_section;
} dsl_owned_entry;

typedef struct dsl_owned_section {
    ush_dsl_section pub;
    char *owned_name;
    char *owned_qualifier;
    uint32_t last_entry;
} dsl_owned_section;

struct ush_dsl_doc {
    dsl_owned_section *sections;
    size_t section_count;
    size_t section_cap;
    dsl_owned_entry *entries;
    size_t entry_count;
    size_t entry_cap;
    uint32_t indent_width;
};

bool ush_dsl_ascii_eq_ci(const char *a, const char *b);
bool ush_dsl_ascii_eq_ci_n(const char *a, size_t alen, const char *b);
char *ush_dsl_strndup(const char *s, size_t len);
bool ush_dsl_is_hex_color_token(const char *s, size_t len);

#endif
