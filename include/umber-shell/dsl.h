#ifndef UMBER_SHELL_DSL_H
#define UMBER_SHELL_DSL_H

/*
 * umber-shell declarative `.skin`, `.layout`, and `.keybindings` DSL parser
 * and canonical formatter (`libush_dsl.a`).
 *
 * Standing defaults (in addition to `common.h`):
 * - All parsed documents are owned by an opaque `ush_dsl_doc *` released via
 *   `ush_dsl_doc_close`. Returned section, entry, and token pointers are
 *   borrowed views valid for the lifetime of the `ush_dsl_doc`.
 * - Colors decode to straight 8-bit RGBA (red low, alpha high) matching
 *   `umber`. Supported syntaxes: `#aa` (alpha-only), `#rgb`, `#rgba`,
 *   `#rrggbb`, `#rrggbbaa`, `rgb(...)`, `rgba(...)`, and `oklch(...)`.
 * - Parser errors populate optional `ush_dsl_error *out_err` with 1-based line
 *   and column numbers while leaving `*out_doc` unchanged.
 */

#include <umber-shell/common.h>

#ifdef __cplusplus
extern "C" {
#endif

#define USH_DSL_NO_NODE UINT32_MAX

#define USH_DSL_OPT_REJECT_EQUALS (UINT32_C(1) << 0)
#define USH_DSL_OPT_ALLOW_SECTIONS (UINT32_C(1) << 1)
#define USH_DSL_OPT_STRICT_INDENT (UINT32_C(1) << 2)
#define USH_DSL_OPT_REJECT_TABS (UINT32_C(1) << 3)
#define USH_DSL_OPT_REJECT_EXPR (UINT32_C(1) << 4)

typedef struct ush_dsl_doc ush_dsl_doc;

typedef enum ush_dsl_section_kind {
    USH_DSL_SEC_ROOT = 0,
    USH_DSL_SEC_NAMED,
    USH_DSL_SEC_GLASS,
    USH_DSL_SEC_MATERIAL,
    USH_DSL_SEC_OVERRIDE,
} ush_dsl_section_kind;

enum {
    USH_DSL_SEC_KIND_COUNT = USH_DSL_SEC_OVERRIDE + 1,
};

typedef enum ush_dsl_value_kind {
    USH_DSL_VAL_IDENT = 0,
    USH_DSL_VAL_STRING,
    USH_DSL_VAL_NUMBER,
    USH_DSL_VAL_COLOR,
    USH_DSL_VAL_REF,
} ush_dsl_value_kind;

enum {
    USH_DSL_VAL_KIND_COUNT = USH_DSL_VAL_REF + 1,
};

typedef enum ush_dsl_unit {
    USH_DSL_UNIT_NONE = 0,
    USH_DSL_UNIT_PX,
    USH_DSL_UNIT_PCT,
    USH_DSL_UNIT_SEC,
    USH_DSL_UNIT_MS,
    USH_DSL_UNIT_DEG,
    USH_DSL_UNIT_REM,
    USH_DSL_UNIT_EM,
} ush_dsl_unit;

enum {
    USH_DSL_UNIT_COUNT = USH_DSL_UNIT_EM + 1,
};

typedef struct ush_dsl_token {
    ush_dsl_value_kind kind;
    const char *text;
    size_t len;
    double number;
    ush_dsl_unit unit;
    uint32_t rgba;
    bool alpha_only;
} ush_dsl_token;

typedef struct ush_dsl_entry {
    uint32_t line;
    uint32_t depth;
    uint32_t section_index;
    uint32_t parent;
    uint32_t first_child;
    uint32_t next_sibling;
    const ush_dsl_token *tokens;
    size_t token_count;
} ush_dsl_entry;

typedef struct ush_dsl_section {
    ush_dsl_section_kind kind;
    uint32_t line;
    const char *name;
    const char *qualifier;
    uint32_t first_entry;
    uint32_t entry_count;
} ush_dsl_section;

typedef struct ush_dsl_parse_opts {
    uint32_t flags;
    uint32_t indent_width;
} ush_dsl_parse_opts;

typedef struct ush_dsl_error {
    uint32_t line;
    uint32_t column;
    char message[160];
} ush_dsl_error;

/* Option presets for `.skin` and `.layout` / `.keybindings` files. */
ush_dsl_parse_opts ush_dsl_opts_skin(void);
ush_dsl_parse_opts ush_dsl_opts_layout(void);

/* Parses declarative DSL text into a new document; out_err is nullable. */
ush_status ush_dsl_parse(const char *src, size_t len, const ush_dsl_parse_opts *opts, ush_dsl_doc **out_doc,
                         ush_dsl_error *out_err);
void ush_dsl_doc_close(ush_dsl_doc *doc);

/* Document inspection and lookup queries. */
size_t ush_dsl_section_count(const ush_dsl_doc *doc);
const ush_dsl_section *ush_dsl_section_at(const ush_dsl_doc *doc, size_t index);
const ush_dsl_section *ush_dsl_find_section(const ush_dsl_doc *doc, ush_dsl_section_kind kind, const char *name,
                                            const char *qualifier);

size_t ush_dsl_entry_count(const ush_dsl_doc *doc);
const ush_dsl_entry *ush_dsl_entry_at(const ush_dsl_doc *doc, uint32_t entry_idx);
const ush_dsl_entry *ush_dsl_section_find_key(const ush_dsl_doc *doc, const ush_dsl_section *sec, const char *key);
bool ush_dsl_entry_find_prop(const ush_dsl_entry *entry, const char *prop_name, const ush_dsl_token **out_val);

/* Deterministic canonical formatter (caller frees *out_utf8 from ush_dsl_format). */
ush_status ush_dsl_format(const ush_dsl_doc *doc, char **out_utf8, size_t *out_len);
ush_status ush_dsl_format_buf(const ush_dsl_doc *doc, char *out_buf, size_t cap, size_t *out_len);

/* Standalone value decoders for colors, unit numbers, and booleans. */
bool ush_dsl_parse_color(ush_text_view text, uint32_t *out_rgba, bool *out_alpha_only);
bool ush_dsl_parse_number(ush_text_view text, double *out_val, ush_dsl_unit *out_unit);
bool ush_dsl_parse_bool(ush_text_view text, bool *out_val);
const char *ush_dsl_unit_name(ush_dsl_unit unit);

#ifdef __cplusplus
}
#endif

#endif
