#include "ush_dsl_internal.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

static const double USH_PI = 3.14159265358979323846;

bool ush_dsl_ascii_eq_ci(const char *a, const char *b) {
    if (a == NULL || b == NULL) {
        return false;
    }
    while (*a != '\0' && *b != '\0') {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) {
            return false;
        }
        a++;
        b++;
    }
    return *a == *b;
}

bool ush_dsl_ascii_eq_ci_n(const char *a, size_t alen, const char *b) {
    if (a == NULL || b == NULL) {
        return false;
    }
    size_t blen = strlen(b);
    if (alen != blen) {
        return false;
    }
    for (size_t i = 0U; i < alen; i++) {
        if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i])) {
            return false;
        }
    }
    return true;
}

char *ush_dsl_strndup(const char *s, size_t len) {
    if (len == SIZE_MAX) {
        return NULL;
    }
    char *copy = malloc(len + 1U);
    if (copy == NULL) {
        return NULL;
    }
    if (len > 0U && s != NULL) {
        memcpy(copy, s, len);
    }
    copy[len] = '\0';
    return copy;
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return 10 + (c - 'a');
    }
    if (c >= 'A' && c <= 'F') {
        return 10 + (c - 'A');
    }
    return -1;
}

bool ush_dsl_is_hex_color_token(const char *s, size_t len) {
    if (s == NULL || len < 3U || s[0] != '#') {
        return false;
    }
    size_t digits = len - 1U;
    if (digits != 2U && digits != 3U && digits != 4U && digits != 6U && digits != 8U) {
        return false;
    }
    for (size_t i = 1U; i < len; i++) {
        if (hex_val(s[i]) < 0) {
            return false;
        }
    }
    return true;
}

static uint8_t clamp_u8(double v) {
    if (!isfinite(v) || v <= 0.0) {
        return 0U;
    }
    if (v >= 255.0) {
        return 255U;
    }
    return (uint8_t)lround(v);
}

static uint8_t linear_to_srgb_u8(double c) {
    if (!isfinite(c) || c <= 0.0) {
        return 0U;
    }
    if (c >= 1.0) {
        return 255U;
    }
    double s = (c <= 0.0031308) ? (12.92 * c) : (1.055 * pow(c, 1.0 / 2.4) - 0.055);
    return clamp_u8(s * 255.0);
}

static bool parse_double_slice(const char *s, size_t len, double *out) {
    if (s == NULL || len == 0U || len >= 64U) {
        return false;
    }
    char buf[64];
    memcpy(buf, s, len);
    buf[len] = '\0';
    errno = 0;
    char *end = NULL;
    double v = strtod(buf, &end);
    if (end != buf + len || errno == ERANGE || !isfinite(v)) {
        return false;
    }
    *out = v;
    return true;
}

static bool parse_hex_color(ush_text_view text, uint32_t *out_rgba, bool *out_alpha_only) {
    if (!ush_dsl_is_hex_color_token(text.data, text.len)) {
        return false;
    }
    size_t n = text.len - 1U;
    int d[8];
    for (size_t i = 0U; i < n; i++) {
        d[i] = hex_val(text.data[1U + i]);
    }
    uint8_t r = 0U;
    uint8_t g = 0U;
    uint8_t b = 0U;
    uint8_t a = 255U;
    bool alpha_only = false;

    if (n == 2U) {
        a = (uint8_t)((d[0] << 4) | d[1]);
        alpha_only = true;
    } else if (n == 3U || n == 4U) {
        r = (uint8_t)((d[0] << 4) | d[0]);
        g = (uint8_t)((d[1] << 4) | d[1]);
        b = (uint8_t)((d[2] << 4) | d[2]);
        if (n == 4U) {
            a = (uint8_t)((d[3] << 4) | d[3]);
        }
    } else {
        r = (uint8_t)((d[0] << 4) | d[1]);
        g = (uint8_t)((d[2] << 4) | d[3]);
        b = (uint8_t)((d[4] << 4) | d[5]);
        if (n == 8U) {
            a = (uint8_t)((d[6] << 4) | d[7]);
        }
    }
    *out_rgba = ush_rgba_pack(r, g, b, a);
    if (out_alpha_only != NULL) {
        *out_alpha_only = alpha_only;
    }
    return true;
}

static size_t split_func_args(const char *body, size_t len, ush_text_view out_args[5]) {
    size_t count = 0U;
    size_t i = 0U;
    while (i < len) {
        while (i < len && (isspace((unsigned char)body[i]) || body[i] == ',' || body[i] == '/')) {
            i++;
        }
        if (i >= len) {
            break;
        }
        if (count >= 5U) {
            return 0U;
        }
        size_t start = i;
        while (i < len && !isspace((unsigned char)body[i]) && body[i] != ',' && body[i] != '/') {
            i++;
        }
        out_args[count++] = ush_text_view_make(body + start, i - start);
    }
    return count;
}

static bool parse_chan_value(ush_text_view tok, double scale_100pct, double *out) {
    if (tok.len > 1U && tok.data[tok.len - 1U] == '%') {
        double pct = 0.0;
        if (!parse_double_slice(tok.data, tok.len - 1U, &pct)) {
            return false;
        }
        *out = (pct / 100.0) * scale_100pct;
        return true;
    }
    return parse_double_slice(tok.data, tok.len, out);
}

static bool parse_rgb_func(ush_text_view body, bool require_alpha, uint32_t *out_rgba) {
    ush_text_view args[5];
    size_t n = split_func_args(body.data, body.len, args);
    if (n != 3U && n != 4U) {
        return false;
    }
    if (require_alpha && n != 4U) {
        return false;
    }
    double ch[4] = {0.0, 0.0, 0.0, 1.0};
    for (size_t i = 0U; i < 3U; i++) {
        if (!parse_chan_value(args[i], 255.0, &ch[i])) {
            return false;
        }
    }
    if (n == 4U && !parse_chan_value(args[3], 1.0, &ch[3])) {
        return false;
    }
    *out_rgba = ush_rgba_pack(clamp_u8(ch[0]), clamp_u8(ch[1]), clamp_u8(ch[2]), clamp_u8(ch[3] * 255.0));
    return true;
}

static bool parse_oklch_func(ush_text_view body, uint32_t *out_rgba) {
    ush_text_view args[5];
    size_t n = split_func_args(body.data, body.len, args);
    if (n != 3U && n != 4U) {
        return false;
    }
    double l_val = 0.0;
    double c_val = 0.0;
    double h_rad = 0.0;
    double alpha = 1.0;
    if (!parse_chan_value(args[0], 1.0, &l_val) || !parse_double_slice(args[1].data, args[1].len, &c_val)) {
        return false;
    }
    ush_text_view htok = args[2];
    double h_num = 0.0;
    if (htok.len > 3U && ush_dsl_ascii_eq_ci_n(htok.data + htok.len - 3U, 3U, "deg")) {
        if (!parse_double_slice(htok.data, htok.len - 3U, &h_num)) {
            return false;
        }
        h_rad = h_num * (USH_PI / 180.0);
    } else if (htok.len > 3U && ush_dsl_ascii_eq_ci_n(htok.data + htok.len - 3U, 3U, "rad")) {
        if (!parse_double_slice(htok.data, htok.len - 3U, &h_rad)) {
            return false;
        }
    } else if (htok.len > 4U && ush_dsl_ascii_eq_ci_n(htok.data + htok.len - 4U, 4U, "turn")) {
        if (!parse_double_slice(htok.data, htok.len - 4U, &h_num)) {
            return false;
        }
        h_rad = h_num * (2.0 * USH_PI);
    } else {
        if (!parse_double_slice(htok.data, htok.len, &h_num)) {
            return false;
        }
        h_rad = h_num * (USH_PI / 180.0);
    }
    if (n == 4U && !parse_chan_value(args[3], 1.0, &alpha)) {
        return false;
    }

    double a = c_val * cos(h_rad);
    double b = c_val * sin(h_rad);
    double l_ = l_val + 0.3963377774 * a + 0.2158037573 * b;
    double m_ = l_val - 0.1055613458 * a - 0.0638541728 * b;
    double s_ = l_val - 0.0894841775 * a - 1.2914855480 * b;
    double l3 = l_ * l_ * l_;
    double m3 = m_ * m_ * m_;
    double s3 = s_ * s_ * s_;

    double r_lin = +4.0767416621 * l3 - 3.3077115913 * m3 + 0.2309699292 * s3;
    double g_lin = -1.2684380046 * l3 + 2.6097574011 * m3 - 0.3413193965 * s3;
    double b_lin = -0.0041960863 * l3 - 0.7034186147 * m3 + 1.7076147010 * s3;

    *out_rgba = ush_rgba_pack(linear_to_srgb_u8(r_lin), linear_to_srgb_u8(g_lin), linear_to_srgb_u8(b_lin),
                              clamp_u8(alpha * 255.0));
    return true;
}

bool ush_dsl_parse_color(ush_text_view text, uint32_t *out_rgba, bool *out_alpha_only) {
    if (text.data == NULL || text.len == 0U || out_rgba == NULL) {
        return false;
    }
    if (text.data[0] == '#') {
        return parse_hex_color(text, out_rgba, out_alpha_only);
    }
    if (text.data[text.len - 1U] != ')') {
        return false;
    }
    uint32_t rgba = 0U;
    bool ok = false;
    if (text.len > 5U && ush_dsl_ascii_eq_ci_n(text.data, 4U, "rgb(")) {
        ok = parse_rgb_func(ush_text_view_make(text.data + 4U, text.len - 5U), false, &rgba);
    } else if (text.len > 6U && ush_dsl_ascii_eq_ci_n(text.data, 5U, "rgba(")) {
        ok = parse_rgb_func(ush_text_view_make(text.data + 5U, text.len - 6U), true, &rgba);
    } else if (text.len > 7U && ush_dsl_ascii_eq_ci_n(text.data, 6U, "oklch(")) {
        ok = parse_oklch_func(ush_text_view_make(text.data + 6U, text.len - 7U), &rgba);
    }
    if (!ok) {
        return false;
    }
    *out_rgba = rgba;
    if (out_alpha_only != NULL) {
        *out_alpha_only = false;
    }
    return true;
}

bool ush_dsl_parse_number(ush_text_view text, double *out_val, ush_dsl_unit *out_unit) {
    if (text.data == NULL || text.len == 0U || out_val == NULL) {
        return false;
    }
    size_t i = 0U;
    if (text.data[i] == '+' || text.data[i] == '-') {
        i++;
    }
    bool saw_digit = false;
    bool saw_dot = false;
    while (i < text.len) {
        unsigned char c = (unsigned char)text.data[i];
        if (isdigit(c)) {
            saw_digit = true;
            i++;
        } else if (c == '.' && !saw_dot) {
            saw_dot = true;
            i++;
        } else {
            break;
        }
    }
    if (!saw_digit) {
        return false;
    }
    if (i < text.len && (text.data[i] == 'e' || text.data[i] == 'E')) {
        size_t exp_start = i + 1U;
        if (exp_start < text.len && (text.data[exp_start] == '+' || text.data[exp_start] == '-')) {
            exp_start++;
        }
        size_t exp_end = exp_start;
        while (exp_end < text.len && isdigit((unsigned char)text.data[exp_end])) {
            exp_end++;
        }
        if (exp_end > exp_start) {
            i = exp_end;
        }
    }

    ush_dsl_unit unit = USH_DSL_UNIT_NONE;
    size_t ulen = text.len - i;
    const char *u = text.data + i;
    if (ulen > 0U) {
        if (ush_dsl_ascii_eq_ci_n(u, ulen, "px")) {
            unit = USH_DSL_UNIT_PX;
        } else if (ulen == 1U && u[0] == '%') {
            unit = USH_DSL_UNIT_PCT;
        } else if (ush_dsl_ascii_eq_ci_n(u, ulen, "s")) {
            unit = USH_DSL_UNIT_SEC;
        } else if (ush_dsl_ascii_eq_ci_n(u, ulen, "ms")) {
            unit = USH_DSL_UNIT_MS;
        } else if (ush_dsl_ascii_eq_ci_n(u, ulen, "deg")) {
            unit = USH_DSL_UNIT_DEG;
        } else if (ush_dsl_ascii_eq_ci_n(u, ulen, "rem")) {
            unit = USH_DSL_UNIT_REM;
        } else if (ush_dsl_ascii_eq_ci_n(u, ulen, "em")) {
            unit = USH_DSL_UNIT_EM;
        } else {
            return false;
        }
    }

    double val = 0.0;
    if (!parse_double_slice(text.data, i, &val)) {
        return false;
    }
    *out_val = val;
    if (out_unit != NULL) {
        *out_unit = unit;
    }
    return true;
}

bool ush_dsl_parse_bool(ush_text_view text, bool *out_val) {
    if (text.data == NULL || text.len == 0U || out_val == NULL) {
        return false;
    }
    if (ush_dsl_ascii_eq_ci_n(text.data, text.len, "yes") || ush_dsl_ascii_eq_ci_n(text.data, text.len, "true") ||
        (text.len == 1U && text.data[0] == '1')) {
        *out_val = true;
        return true;
    }
    if (ush_dsl_ascii_eq_ci_n(text.data, text.len, "no") || ush_dsl_ascii_eq_ci_n(text.data, text.len, "false") ||
        (text.len == 1U && text.data[0] == '0')) {
        *out_val = false;
        return true;
    }
    return false;
}

const char *ush_dsl_unit_name(ush_dsl_unit unit) {
    static const char *const names[] = {
        [USH_DSL_UNIT_NONE] = "", [USH_DSL_UNIT_PX] = "px",   [USH_DSL_UNIT_PCT] = "%",   [USH_DSL_UNIT_SEC] = "s",
        [USH_DSL_UNIT_MS] = "ms", [USH_DSL_UNIT_DEG] = "deg", [USH_DSL_UNIT_REM] = "rem", [USH_DSL_UNIT_EM] = "em",
    };
    static_assert(sizeof names / sizeof *names == USH_DSL_UNIT_COUNT, "unit names length");
    switch (unit) {
    case USH_DSL_UNIT_NONE:
    case USH_DSL_UNIT_PX:
    case USH_DSL_UNIT_PCT:
    case USH_DSL_UNIT_SEC:
    case USH_DSL_UNIT_MS:
    case USH_DSL_UNIT_DEG:
    case USH_DSL_UNIT_REM:
    case USH_DSL_UNIT_EM:
        return names[unit];
    }
    return "";
}
