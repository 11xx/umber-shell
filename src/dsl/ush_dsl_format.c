#include "ush_dsl_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct fmt_buf {
    char *data;
    size_t len;
    size_t cap;
    ush_status err;
} fmt_buf;

static void fb_reserve(fmt_buf *b, size_t extra) {
    if (b->err != USH_OK) {
        return;
    }
    if (extra > SIZE_MAX - b->len - 1U) {
        b->err = USH_ERR_OVERFLOW;
        return;
    }
    size_t need = b->len + extra + 1U;
    if (need <= b->cap) {
        return;
    }
    size_t ncap = (b->cap == 0U) ? 256U : b->cap;
    while (ncap < need) {
        if (ncap > SIZE_MAX / 2U) {
            ncap = need;
            break;
        }
        ncap *= 2U;
    }
    char *grown = realloc(b->data, ncap);
    if (grown == NULL) {
        b->err = USH_ERR_NO_MEMORY;
        return;
    }
    b->data = grown;
    b->cap = ncap;
}

static void fb_bytes(fmt_buf *b, const char *s, size_t len) {
    fb_reserve(b, len);
    if (b->err != USH_OK) {
        return;
    }
    if (len > 0U) {
        memcpy(b->data + b->len, s, len);
        b->len += len;
    }
    b->data[b->len] = '\0';
}

static void fb_str(fmt_buf *b, const char *s) {
    fb_bytes(b, s, strlen(s));
}

static void fb_char(fmt_buf *b, char c) {
    fb_bytes(b, &c, 1U);
}

static void format_quoted(fmt_buf *b, const char *s, size_t len) {
    fb_char(b, '"');
    for (size_t i = 0U; i < len; i++) {
        char c = s[i];
        if (c == '"' || c == '\\') {
            fb_char(b, '\\');
            fb_char(b, c);
        } else if (c == '\n') {
            fb_str(b, "\\n");
        } else if (c == '\t') {
            fb_str(b, "\\t");
        } else if (c == '\r') {
            fb_str(b, "\\r");
        } else {
            fb_char(b, c);
        }
    }
    fb_char(b, '"');
}

static void format_color(fmt_buf *b, const ush_dsl_token *tok) {
    uint32_t r = tok->rgba & 0xFFU;
    uint32_t g = (tok->rgba >> 8U) & 0xFFU;
    uint32_t bl = (tok->rgba >> 16U) & 0xFFU;
    uint32_t a = (tok->rgba >> 24U) & 0xFFU;
    char tmp[16];
    int n = 0;
    if (tok->alpha_only) {
        n = snprintf(tmp, sizeof tmp, "#%02x", a);
    } else if (a == 255U) {
        n = snprintf(tmp, sizeof tmp, "#%02x%02x%02x", r, g, bl);
    } else {
        n = snprintf(tmp, sizeof tmp, "#%02x%02x%02x%02x", r, g, bl, a);
    }
    if (n > 0) {
        fb_bytes(b, tmp, (size_t)n);
    }
}

static void format_token(fmt_buf *b, const ush_dsl_token *tok) {
    switch (tok->kind) {
    case USH_DSL_VAL_STRING:
        format_quoted(b, tok->text, tok->len);
        return;
    case USH_DSL_VAL_COLOR:
        format_color(b, tok);
        return;
    case USH_DSL_VAL_IDENT:
    case USH_DSL_VAL_NUMBER:
    case USH_DSL_VAL_REF:
        fb_bytes(b, tok->text, tok->len);
        return;
    }
}

static void format_section_header(fmt_buf *b, const ush_dsl_section *sec) {
    if (sec->kind == USH_DSL_SEC_ROOT) {
        return;
    }
    fb_char(b, '[');
    fb_str(b, sec->name);
    if (sec->qualifier != NULL && sec->qualifier[0] != '\0') {
        fb_char(b, ' ');
        fb_str(b, sec->qualifier);
    }
    fb_str(b, "]\n");
}

ush_status ush_dsl_format(const ush_dsl_doc *doc, char **out_utf8, size_t *out_len) {
    if (doc == NULL || out_utf8 == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    fmt_buf b = {0};
    fb_reserve(&b, 1U);
    if (b.err != USH_OK) {
        free(b.data);
        return b.err;
    }
    b.data[0] = '\0';

    uint32_t iw = doc->indent_width > 0U ? doc->indent_width : 2U;
    for (size_t si = 0U; si < doc->section_count && b.err == USH_OK; si++) {
        const ush_dsl_section *sec = &doc->sections[si].pub;
        if (si > 0U) {
            fb_char(&b, '\n');
        }
        format_section_header(&b, sec);

        uint32_t idx = sec->first_entry;
        while (idx != USH_DSL_NO_NODE && (size_t)idx < doc->entry_count && b.err == USH_OK) {
            const dsl_owned_entry *e = &doc->entries[idx];
            for (uint32_t sp = 0U; sp < e->pub.depth * iw; sp++) {
                fb_char(&b, ' ');
            }
            for (size_t ti = 0U; ti < e->pub.token_count; ti++) {
                if (ti > 0U) {
                    fb_char(&b, ' ');
                }
                format_token(&b, &e->pub.tokens[ti]);
            }
            fb_char(&b, '\n');
            idx = e->next_in_section;
        }
    }

    if (b.err != USH_OK) {
        free(b.data);
        return b.err;
    }
    *out_utf8 = b.data;
    if (out_len != NULL) {
        *out_len = b.len;
    }
    return USH_OK;
}

ush_status ush_dsl_format_buf(const ush_dsl_doc *doc, char *out_buf, size_t cap, size_t *out_len) {
    if (doc == NULL || out_buf == NULL || cap == 0U) {
        return USH_ERR_INVALID_ARG;
    }
    char *tmp = NULL;
    size_t len = 0U;
    ush_status st = ush_dsl_format(doc, &tmp, &len);
    if (st != USH_OK) {
        return st;
    }
    if (len + 1U > cap) {
        free(tmp);
        return USH_ERR_CAPACITY;
    }
    memcpy(out_buf, tmp, len + 1U);
    free(tmp);
    if (out_len != NULL) {
        *out_len = len;
    }
    return USH_OK;
}
