#include "ush_dsl_internal.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct parser_ctx {
    ush_dsl_doc *doc;
    ush_dsl_parse_opts opts;
    ush_dsl_error *err;
    uint32_t cur_section;
    uint32_t *depth_stack;
    size_t depth_cap;
    int32_t prev_depth;
} parser_ctx;

typedef struct tok_list {
    ush_dsl_token *tokens;
    char **strings;
    size_t count;
    size_t cap;
} tok_list;

ush_dsl_parse_opts ush_dsl_opts_skin(void) {
    return (ush_dsl_parse_opts){
        .flags = USH_DSL_OPT_REJECT_EQUALS | USH_DSL_OPT_ALLOW_SECTIONS | USH_DSL_OPT_REJECT_TABS,
        .indent_width = 2U,
    };
}

ush_dsl_parse_opts ush_dsl_opts_layout(void) {
    return (ush_dsl_parse_opts){
        .flags =
            USH_DSL_OPT_REJECT_EQUALS | USH_DSL_OPT_STRICT_INDENT | USH_DSL_OPT_REJECT_TABS | USH_DSL_OPT_REJECT_EXPR,
        .indent_width = 2U,
    };
}

#if defined(__GNUC__) || defined(__clang__)
#define USH_PRINTF_FMT(fmt_idx, arg_idx) __attribute__((format(printf, fmt_idx, arg_idx)))
#else
#define USH_PRINTF_FMT(fmt_idx, arg_idx)
#endif

static void USH_PRINTF_FMT(4, 5) set_error(ush_dsl_error *err, uint32_t line, uint32_t col, const char *fmt, ...) {
    if (err == NULL) {
        return;
    }
    err->line = line;
    err->column = col;
    va_list ap;
    va_start(ap, fmt);
    (void)vsnprintf(err->message, sizeof err->message, fmt, ap);
    va_end(ap);
}

static void free_tok_list(tok_list *tl) {
    if (tl->strings != NULL) {
        for (size_t i = 0U; i < tl->count; i++) {
            free(tl->strings[i]);
        }
        free(tl->strings);
    }
    free(tl->tokens);
    *tl = (tok_list){0};
}

static ush_status push_tok(tok_list *tl, ush_dsl_token tok, char *owned_str) {
    if (tl->count >= tl->cap) {
        size_t ncap = (tl->cap == 0U) ? 8U : tl->cap * 2U;
        if (ncap > SIZE_MAX / sizeof *tl->tokens || ncap > SIZE_MAX / sizeof *tl->strings) {
            free(owned_str);
            return USH_ERR_OVERFLOW;
        }
        ush_dsl_token *nt = realloc(tl->tokens, ncap * sizeof *nt);
        if (nt == NULL) {
            free(owned_str);
            return USH_ERR_NO_MEMORY;
        }
        tl->tokens = nt;
        char **ns = realloc(tl->strings, ncap * sizeof *ns);
        if (ns == NULL) {
            free(owned_str);
            return USH_ERR_NO_MEMORY;
        }
        tl->strings = ns;
        tl->cap = ncap;
    }
    tok.text = owned_str;
    tl->tokens[tl->count] = tok;
    tl->strings[tl->count] = owned_str;
    tl->count++;
    return USH_OK;
}

static ush_status add_section(ush_dsl_doc *doc, ush_dsl_section_kind kind, uint32_t line, const char *name,
                              size_t name_len, const char *qual, size_t qual_len, uint32_t *out_idx) {
    if (doc->section_count >= (size_t)UINT32_MAX - 1U) {
        return USH_ERR_CAPACITY;
    }
    if (doc->section_count >= doc->section_cap) {
        size_t ncap = (doc->section_cap == 0U) ? 8U : doc->section_cap * 2U;
        if (ncap > SIZE_MAX / sizeof *doc->sections) {
            return USH_ERR_OVERFLOW;
        }
        dsl_owned_section *ns = realloc(doc->sections, ncap * sizeof *ns);
        if (ns == NULL) {
            return USH_ERR_NO_MEMORY;
        }
        doc->sections = ns;
        doc->section_cap = ncap;
    }
    char *n_copy = ush_dsl_strndup(name != NULL ? name : "", name_len);
    char *q_copy = ush_dsl_strndup(qual != NULL ? qual : "", qual_len);
    if (n_copy == NULL || q_copy == NULL) {
        free(n_copy);
        free(q_copy);
        return USH_ERR_NO_MEMORY;
    }
    uint32_t idx = (uint32_t)doc->section_count;
    doc->sections[idx] = (dsl_owned_section){
        .pub =
            {
                .kind = kind,
                .line = line,
                .name = n_copy,
                .qualifier = q_copy,
                .first_entry = USH_DSL_NO_NODE,
                .entry_count = 0U,
            },
        .owned_name = n_copy,
        .owned_qualifier = q_copy,
        .last_entry = USH_DSL_NO_NODE,
    };
    doc->section_count++;
    *out_idx = idx;
    return USH_OK;
}

static ush_status ensure_root_section(parser_ctx *ctx, uint32_t line) {
    if (ctx->cur_section != USH_DSL_NO_NODE) {
        return USH_OK;
    }
    return add_section(ctx->doc, USH_DSL_SEC_ROOT, line, "", 0U, "", 0U, &ctx->cur_section);
}

static ush_status parse_section_header(parser_ctx *ctx, const char *s, size_t len, uint32_t line, uint32_t col) {
    if ((ctx->opts.flags & USH_DSL_OPT_ALLOW_SECTIONS) == 0U) {
        set_error(ctx->err, line, col, "section headers are not allowed in this grammar");
        return USH_ERR_SYNTAX;
    }
    if (len < 3U || s[len - 1U] != ']') {
        set_error(ctx->err, line, col, "unterminated section header");
        return USH_ERR_SYNTAX;
    }
    size_t inner_s = 1U;
    size_t inner_e = len - 1U;
    while (inner_s < inner_e && isspace((unsigned char)s[inner_s])) {
        inner_s++;
    }
    while (inner_e > inner_s && isspace((unsigned char)s[inner_e - 1U])) {
        inner_e--;
    }
    if (inner_s >= inner_e) {
        set_error(ctx->err, line, col, "empty section header");
        return USH_ERR_SYNTAX;
    }

    size_t name_s = inner_s;
    size_t name_e = inner_s;
    while (name_e < inner_e && !isspace((unsigned char)s[name_e])) {
        name_e++;
    }
    size_t qual_s = name_e;
    while (qual_s < inner_e && isspace((unsigned char)s[qual_s])) {
        qual_s++;
    }
    size_t qual_len = inner_e - qual_s;
    size_t name_len = name_e - name_s;

    ush_dsl_section_kind kind = USH_DSL_SEC_NAMED;
    if (ush_dsl_ascii_eq_ci_n(s + name_s, name_len, "glass")) {
        if (qual_len == 0U) {
            set_error(ctx->err, line, col, "[glass] section requires a name");
            return USH_ERR_SYNTAX;
        }
        kind = USH_DSL_SEC_GLASS;
    } else if (ush_dsl_ascii_eq_ci_n(s + name_s, name_len, "material")) {
        kind = USH_DSL_SEC_MATERIAL;
    } else if (ush_dsl_ascii_eq_ci_n(s + name_s, name_len, "override")) {
        if (qual_len == 0U) {
            set_error(ctx->err, line, col, "[override] section requires a target");
            return USH_ERR_SYNTAX;
        }
        kind = USH_DSL_SEC_OVERRIDE;
    }

    ctx->prev_depth = -1;
    for (size_t d = 0U; d < ctx->depth_cap; d++) {
        ctx->depth_stack[d] = USH_DSL_NO_NODE;
    }
    return add_section(ctx->doc, kind, line, s + name_s, name_len, s + qual_s, qual_len, &ctx->cur_section);
}

static ush_status lex_quoted_string(const char *line, size_t len, size_t *io_pos, uint32_t line_no, uint32_t col_base,
                                    tok_list *tl, ush_dsl_error *err) {
    size_t p = *io_pos + 1U;
    char *buf = malloc(len - *io_pos + 1U);
    if (buf == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    size_t w = 0U;
    bool closed = false;
    while (p < len) {
        char c = line[p++];
        if (c == '"') {
            closed = true;
            break;
        }
        if (c == '\\') {
            if (p >= len) {
                free(buf);
                set_error(err, line_no, col_base + (uint32_t)p, "unterminated string escape");
                return USH_ERR_SYNTAX;
            }
            char esc = line[p++];
            if (esc == 'n') {
                buf[w++] = '\n';
            } else if (esc == 't') {
                buf[w++] = '\t';
            } else if (esc == 'r') {
                buf[w++] = '\r';
            } else if (esc == '"' || esc == '\\') {
                buf[w++] = esc;
            } else {
                free(buf);
                set_error(err, line_no, col_base + (uint32_t)p, "invalid escape sequence");
                return USH_ERR_SYNTAX;
            }
        } else {
            buf[w++] = c;
        }
    }
    if (!closed) {
        free(buf);
        set_error(err, line_no, col_base + (uint32_t)*io_pos + 1U, "unterminated quoted string");
        return USH_ERR_SYNTAX;
    }
    buf[w] = '\0';
    *io_pos = p;
    return push_tok(tl, (ush_dsl_token){.kind = USH_DSL_VAL_STRING, .len = w}, buf);
}

static bool is_color_call_prefix(const char *s, size_t rem) {
    return (rem >= 4U && ush_dsl_ascii_eq_ci_n(s, 4U, "rgb(")) ||
           (rem >= 5U && ush_dsl_ascii_eq_ci_n(s, 5U, "rgba(")) ||
           (rem >= 6U && ush_dsl_ascii_eq_ci_n(s, 6U, "oklch("));
}

static ush_status lex_word_token(const char *line, size_t len, size_t *io_pos, uint32_t line_no, uint32_t col_base,
                                 uint32_t flags, tok_list *tl, ush_dsl_error *err) {
    size_t start = *io_pos;
    size_t end = start;
    if (is_color_call_prefix(line + start, len - start)) {
        while (end < len && line[end] != ')') {
            end++;
        }
        if (end >= len) {
            set_error(err, line_no, col_base + (uint32_t)start + 1U, "unterminated color function");
            return USH_ERR_SYNTAX;
        }
        end++;
    } else {
        while (end < len && !isspace((unsigned char)line[end])) {
            char c = line[end];
            if ((flags & USH_DSL_OPT_REJECT_EQUALS) != 0U && c == '=') {
                set_error(err, line_no, col_base + (uint32_t)end + 1U, "'=' assignment is forbidden");
                return USH_ERR_SYNTAX;
            }
            if ((flags & USH_DSL_OPT_REJECT_EXPR) != 0U &&
                (c == '{' || c == '}' || c == ';' || c == '$' || c == '&' || c == '|')) {
                set_error(err, line_no, col_base + (uint32_t)end + 1U, "imperative syntax is forbidden");
                return USH_ERR_SYNTAX;
            }
            end++;
        }
    }

    size_t tlen = end - start;
    *io_pos = end;
    ush_text_view tv = ush_text_view_make(line + start, tlen);
    char *copy = ush_dsl_strndup(tv.data, tv.len);
    if (copy == NULL) {
        return USH_ERR_NO_MEMORY;
    }

    ush_dsl_token tok = {.kind = USH_DSL_VAL_IDENT, .len = tlen};
    uint32_t rgba = 0U;
    bool alpha_only = false;
    double num = 0.0;
    ush_dsl_unit unit = USH_DSL_UNIT_NONE;

    if (tlen > 1U && tv.data[0] == '@') {
        tok.kind = USH_DSL_VAL_REF;
    } else if (ush_dsl_parse_color(tv, &rgba, &alpha_only)) {
        tok.kind = USH_DSL_VAL_COLOR;
        tok.rgba = rgba;
        tok.alpha_only = alpha_only;
    } else if (ush_dsl_parse_number(tv, &num, &unit)) {
        tok.kind = USH_DSL_VAL_NUMBER;
        tok.number = num;
        tok.unit = unit;
    }
    return push_tok(tl, tok, copy);
}

static ush_status tokenize_line(const char *line, size_t len, uint32_t line_no, uint32_t col_base, uint32_t flags,
                                tok_list *tl, ush_dsl_error *err) {
    size_t p = 0U;
    while (p < len) {
        while (p < len && line[p] == ' ') {
            p++;
        }
        if (p >= len) {
            break;
        }
        if (line[p] == '\t') {
            if ((flags & USH_DSL_OPT_REJECT_TABS) != 0U) {
                set_error(err, line_no, col_base + (uint32_t)p + 1U, "tabs are not allowed");
                return USH_ERR_SYNTAX;
            }
            p++;
            continue;
        }
        if (line[p] == '#') {
            size_t run = p + 1U;
            while (run < len && !isspace((unsigned char)line[run])) {
                run++;
            }
            if (!ush_dsl_is_hex_color_token(line + p, run - p)) {
                break;
            }
        }
        ush_status st = (line[p] == '"') ? lex_quoted_string(line, len, &p, line_no, col_base, tl, err)
                                         : lex_word_token(line, len, &p, line_no, col_base, flags, tl, err);
        if (st != USH_OK) {
            return st;
        }
    }
    return USH_OK;
}

static ush_status append_entry(parser_ctx *ctx, uint32_t line, uint32_t depth, tok_list *tl) {
    ush_status st = ensure_root_section(ctx, line);
    if (st != USH_OK) {
        return st;
    }
    ush_dsl_doc *doc = ctx->doc;
    if (doc->entry_count >= (size_t)UINT32_MAX - 1U) {
        return USH_ERR_CAPACITY;
    }
    if (doc->entry_count >= doc->entry_cap) {
        size_t ncap = (doc->entry_cap == 0U) ? 32U : doc->entry_cap * 2U;
        if (ncap > SIZE_MAX / sizeof *doc->entries) {
            return USH_ERR_OVERFLOW;
        }
        dsl_owned_entry *ne = realloc(doc->entries, ncap * sizeof *ne);
        if (ne == NULL) {
            return USH_ERR_NO_MEMORY;
        }
        doc->entries = ne;
        doc->entry_cap = ncap;
    }
    if ((size_t)depth >= ctx->depth_cap) {
        size_t ncap = (ctx->depth_cap == 0U) ? 16U : ctx->depth_cap;
        while (ncap <= (size_t)depth) {
            if (ncap > SIZE_MAX / 2U) {
                return USH_ERR_OVERFLOW;
            }
            ncap *= 2U;
        }
        if (ncap > SIZE_MAX / sizeof *ctx->depth_stack) {
            return USH_ERR_OVERFLOW;
        }
        uint32_t *ns = realloc(ctx->depth_stack, ncap * sizeof *ns);
        if (ns == NULL) {
            return USH_ERR_NO_MEMORY;
        }
        for (size_t d = ctx->depth_cap; d < ncap; d++) {
            ns[d] = USH_DSL_NO_NODE;
        }
        ctx->depth_stack = ns;
        ctx->depth_cap = ncap;
    }

    uint32_t idx = (uint32_t)doc->entry_count;
    uint32_t parent = USH_DSL_NO_NODE;
    if (depth > 0U && ctx->prev_depth >= (int32_t)(depth - 1U)) {
        uint32_t cand = ctx->depth_stack[depth - 1U];
        if (cand < idx) {
            parent = cand;
        }
    }
    doc->entries[idx] = (dsl_owned_entry){
        .pub =
            {
                .line = line,
                .depth = depth,
                .section_index = ctx->cur_section,
                .parent = parent,
                .first_child = USH_DSL_NO_NODE,
                .next_sibling = USH_DSL_NO_NODE,
                .tokens = tl->tokens,
                .token_count = tl->count,
            },
        .owned_tokens = tl->tokens,
        .owned_strings = tl->strings,
        .owned_string_count = tl->count,
        .next_in_section = USH_DSL_NO_NODE,
    };
    *tl = (tok_list){0};
    doc->entry_count++;

    dsl_owned_section *sec = &doc->sections[ctx->cur_section];
    if (sec->pub.first_entry == USH_DSL_NO_NODE) {
        sec->pub.first_entry = idx;
    } else {
        doc->entries[sec->last_entry].next_in_section = idx;
    }
    sec->last_entry = idx;
    sec->pub.entry_count++;

    if (parent != USH_DSL_NO_NODE) {
        uint32_t *link = &doc->entries[parent].pub.first_child;
        while (*link != USH_DSL_NO_NODE) {
            link = &doc->entries[*link].pub.next_sibling;
        }
        *link = idx;
    }
    ctx->depth_stack[depth] = idx;
    for (size_t d = (size_t)depth + 1U; d < ctx->depth_cap; d++) {
        ctx->depth_stack[d] = USH_DSL_NO_NODE;
    }
    ctx->prev_depth = (int32_t)depth;
    return USH_OK;
}

static ush_status parse_line(parser_ctx *ctx, const char *line, size_t len, uint32_t line_no) {
    size_t i = 0U;
    uint32_t spaces = 0U;
    while (i < len) {
        if (line[i] == ' ') {
            spaces++;
            i++;
        } else if (line[i] == '\t') {
            if ((ctx->opts.flags & USH_DSL_OPT_REJECT_TABS) != 0U) {
                set_error(ctx->err, line_no, (uint32_t)i + 1U, "tabs are not allowed in indentation");
                return USH_ERR_SYNTAX;
            }
            spaces += ctx->opts.indent_width;
            i++;
        } else {
            break;
        }
    }
    if (i >= len || line[i] == '#') {
        return USH_OK;
    }

    size_t trimmed_end = len;
    while (trimmed_end > i && (line[trimmed_end - 1U] == ' ' || line[trimmed_end - 1U] == '\t')) {
        trimmed_end--;
    }
    if (line[i] == '[') {
        if (spaces != 0U) {
            set_error(ctx->err, line_no, 1U, "section header must not be indented");
            return USH_ERR_SYNTAX;
        }
        return parse_section_header(ctx, line + i, trimmed_end - i, line_no, (uint32_t)i + 1U);
    }

    uint32_t iw = ctx->opts.indent_width;
    if ((ctx->opts.flags & USH_DSL_OPT_STRICT_INDENT) != 0U && (spaces % iw) != 0U) {
        set_error(ctx->err, line_no, 1U, "indentation must be a multiple of %u spaces", iw);
        return USH_ERR_SYNTAX;
    }
    uint32_t depth = spaces / iw;
    if ((ctx->opts.flags & USH_DSL_OPT_STRICT_INDENT) != 0U && (int32_t)depth > ctx->prev_depth + 1) {
        set_error(ctx->err, line_no, 1U, "indentation jumped more than one level");
        return USH_ERR_SYNTAX;
    }

    tok_list tl = {0};
    ush_status st = tokenize_line(line + i, trimmed_end - i, line_no, (uint32_t)i, ctx->opts.flags, &tl, ctx->err);
    if (st != USH_OK) {
        free_tok_list(&tl);
        return st;
    }
    if (tl.count == 0U) {
        free_tok_list(&tl);
        return USH_OK;
    }
    st = append_entry(ctx, line_no, depth, &tl);
    free_tok_list(&tl);
    return st;
}

ush_status ush_dsl_parse(const char *src, size_t len, const ush_dsl_parse_opts *opts, ush_dsl_doc **out_doc,
                         ush_dsl_error *out_err) {
    if (out_doc == NULL || (src == NULL && len > 0U)) {
        return USH_ERR_INVALID_ARG;
    }
    ush_dsl_parse_opts eff = opts != NULL ? *opts : ush_dsl_opts_skin();
    if (eff.indent_width == 0U) {
        eff.indent_width = 2U;
    }

    ush_dsl_doc *doc = calloc(1U, sizeof *doc);
    if (doc == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    doc->indent_width = eff.indent_width;

    parser_ctx ctx = {
        .doc = doc,
        .opts = eff,
        .err = out_err,
        .cur_section = USH_DSL_NO_NODE,
        .prev_depth = -1,
    };

    size_t pos = 0U;
    uint32_t line_no = 0U;
    ush_status st = USH_OK;
    while (pos < len && st == USH_OK) {
        line_no++;
        size_t start = pos;
        while (pos < len && src[pos] != '\n') {
            pos++;
        }
        size_t end = pos;
        if (pos < len && src[pos] == '\n') {
            pos++;
        }
        if (end > start && src[end - 1U] == '\r') {
            end--;
        }
        st = parse_line(&ctx, src + start, end - start, line_no);
    }

    free(ctx.depth_stack);
    if (st != USH_OK) {
        ush_dsl_doc_close(doc);
        return st;
    }
    *out_doc = doc;
    return USH_OK;
}

void ush_dsl_doc_close(ush_dsl_doc *doc) {
    if (doc == NULL) {
        return;
    }
    for (size_t i = 0U; i < doc->section_count; i++) {
        free(doc->sections[i].owned_name);
        free(doc->sections[i].owned_qualifier);
    }
    free(doc->sections);
    for (size_t i = 0U; i < doc->entry_count; i++) {
        for (size_t k = 0U; k < doc->entries[i].owned_string_count; k++) {
            free(doc->entries[i].owned_strings[k]);
        }
        free(doc->entries[i].owned_strings);
        free(doc->entries[i].owned_tokens);
    }
    free(doc->entries);
    free(doc);
}

size_t ush_dsl_section_count(const ush_dsl_doc *doc) {
    return doc != NULL ? doc->section_count : 0U;
}

const ush_dsl_section *ush_dsl_section_at(const ush_dsl_doc *doc, size_t index) {
    if (doc == NULL || index >= doc->section_count) {
        return NULL;
    }
    return &doc->sections[index].pub;
}

const ush_dsl_section *ush_dsl_find_section(const ush_dsl_doc *doc, ush_dsl_section_kind kind, const char *name,
                                            const char *qualifier) {
    if (doc == NULL) {
        return NULL;
    }
    for (size_t i = 0U; i < doc->section_count; i++) {
        const ush_dsl_section *s = &doc->sections[i].pub;
        if (s->kind != kind) {
            continue;
        }
        if (name != NULL && !ush_dsl_ascii_eq_ci(s->name, name)) {
            continue;
        }
        if (qualifier != NULL && !ush_dsl_ascii_eq_ci(s->qualifier, qualifier)) {
            continue;
        }
        return s;
    }
    return NULL;
}

size_t ush_dsl_entry_count(const ush_dsl_doc *doc) {
    return doc != NULL ? doc->entry_count : 0U;
}

const ush_dsl_entry *ush_dsl_entry_at(const ush_dsl_doc *doc, uint32_t entry_idx) {
    if (doc == NULL || (size_t)entry_idx >= doc->entry_count) {
        return NULL;
    }
    return &doc->entries[entry_idx].pub;
}

const ush_dsl_entry *ush_dsl_section_find_key(const ush_dsl_doc *doc, const ush_dsl_section *sec, const char *key) {
    if (doc == NULL || sec == NULL || key == NULL) {
        return NULL;
    }
    uint32_t idx = sec->first_entry;
    while (idx != USH_DSL_NO_NODE && (size_t)idx < doc->entry_count) {
        const dsl_owned_entry *e = &doc->entries[idx];
        if (e->pub.token_count > 0U && ush_dsl_ascii_eq_ci(e->pub.tokens[0].text, key)) {
            return &e->pub;
        }
        idx = e->next_in_section;
    }
    return NULL;
}

bool ush_dsl_entry_find_prop(const ush_dsl_entry *entry, const char *prop_name, const ush_dsl_token **out_val) {
    if (entry == NULL || prop_name == NULL || entry->token_count < 3U) {
        return false;
    }
    for (size_t i = 1U; i + 1U < entry->token_count; i += 2U) {
        if (ush_dsl_ascii_eq_ci(entry->tokens[i].text, prop_name)) {
            if (out_val != NULL) {
                *out_val = &entry->tokens[i + 1U];
            }
            return true;
        }
    }
    return false;
}
