#include "ush_controls_internal.h"

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

ush_status ush_toggle_init(ush_toggle *toggle, uint64_t id, ush_text_view label, bool initial_checked) {
    if (toggle == NULL || (label.data == NULL && label.len > 0U)) {
        return USH_ERR_INVALID_ARG;
    }
    *toggle = (ush_toggle){
        .id = id,
        .label = label,
        .checked = initial_checked,
        .focused = false,
    };
    return USH_OK;
}

void ush_toggle_set_focused(ush_toggle *toggle, bool focused) {
    if (toggle != NULL) {
        toggle->focused = focused;
    }
}

void ush_toggle_set_checked(ush_toggle *toggle, bool checked) {
    if (toggle != NULL) {
        toggle->checked = checked;
    }
}

bool ush_toggle_activate(ush_toggle *toggle) {
    if (toggle == NULL) {
        return false;
    }
    toggle->checked = !toggle->checked;
    return true;
}

bool ush_toggle_handle_key(ush_toggle *toggle, ush_key_event event) {
    if (toggle == NULL || !toggle->focused) {
        return false;
    }
    if ((event.mods & (USH_MOD_CTRL | USH_MOD_ALT | USH_MOD_SUPER)) != 0U) {
        return false;
    }
    if (event.key == USH_KEY_SPACE || event.key == USH_KEY_ENTER) {
        return ush_toggle_activate(toggle);
    }
    return false;
}

bool ush_toggle_handle_pointer(ush_toggle *toggle, ush_rect hit_rect, float px, float py, bool pressed) {
    if (toggle == NULL || !pressed || !ush_rect_contains(hit_rect, px, py)) {
        return false;
    }
    toggle->focused = true;
    return ush_toggle_activate(toggle);
}

ush_status ush_select_init(ush_select *select, uint64_t id, ush_text_view label, const ush_text_view *options,
                           size_t option_count, size_t initial_index) {
    if (select == NULL || options == NULL || option_count == 0U || initial_index >= option_count ||
        (label.data == NULL && label.len > 0U)) {
        return USH_ERR_INVALID_ARG;
    }
    for (size_t i = 0U; i < option_count; i++) {
        if (options[i].data == NULL && options[i].len > 0U) {
            return USH_ERR_INVALID_ARG;
        }
    }
    *select = (ush_select){
        .id = id,
        .label = label,
        .options = options,
        .option_count = option_count,
        .selected_index = initial_index,
        .highlighted_index = initial_index,
        .expanded = false,
        .focused = false,
        .popover_flipped = false,
    };
    return USH_OK;
}

void ush_select_set_focused(ush_select *select, bool focused) {
    if (select != NULL) {
        select->focused = focused;
    }
}

void ush_select_set_expanded(ush_select *select, bool expanded) {
    if (select == NULL) {
        return;
    }
    select->expanded = expanded;
    if (expanded) {
        select->highlighted_index = select->selected_index;
    }
}

ush_status ush_select_place_popover(ush_select *select, ush_rect trigger, ush_rect viewport, float item_height,
                                    float padding_y, float gap, ush_rect *out_popover) {
    if (select == NULL || out_popover == NULL || select->option_count == 0U) {
        return USH_ERR_INVALID_ARG;
    }
    if (!isfinite(item_height) || item_height <= 0.0f || !isfinite(padding_y) || padding_y < 0.0f || !isfinite(gap) ||
        gap < 0.0f || viewport.width <= 0.0f || viewport.height <= 0.0f) {
        return USH_ERR_INVALID_ARG;
    }

    float desired_h = (float)select->option_count * item_height + padding_y * 2.0f;
    float below_y = trigger.y + trigger.height + gap;
    float vp_bottom = viewport.y + viewport.height;
    float space_below = vp_bottom - below_y;
    float space_above = (trigger.y - gap) - viewport.y;

    bool flip = (desired_h > space_below) && (space_above > space_below);
    float avail_h = flip ? space_above : space_below;
    if (avail_h < 0.0f) {
        avail_h = 0.0f;
    }
    float final_h = desired_h <= avail_h ? desired_h : avail_h;
    float final_y = flip ? (trigger.y - gap - final_h) : below_y;
    if (final_y < viewport.y) {
        final_y = viewport.y;
    }

    float final_w = trigger.width <= viewport.width ? trigger.width : viewport.width;
    float final_x = trigger.x;
    if (final_x + final_w > viewport.x + viewport.width) {
        final_x = viewport.x + viewport.width - final_w;
    }
    if (final_x < viewport.x) {
        final_x = viewport.x;
    }

    select->popover_flipped = flip;
    *out_popover = (ush_rect){
        .x = final_x,
        .y = final_y,
        .width = final_w,
        .height = final_h,
    };
    return USH_OK;
}

bool ush_select_handle_key(ush_select *select, ush_key_event event) {
    if (select == NULL || select->option_count == 0U) {
        return false;
    }
    if ((event.mods & (USH_MOD_CTRL | USH_MOD_ALT | USH_MOD_SUPER)) != 0U) {
        return false;
    }
    if (!select->expanded) {
        if (!select->focused) {
            return false;
        }
        if (event.key == USH_KEY_ENTER || event.key == USH_KEY_SPACE || event.key == USH_KEY_DOWN ||
            event.key == USH_KEY_UP) {
            select->expanded = true;
            select->highlighted_index = select->selected_index;
            return true;
        }
        return false;
    }

    switch (event.key) {
    case USH_KEY_DOWN:
        if (select->highlighted_index + 1U < select->option_count) {
            select->highlighted_index++;
        }
        return true;
    case USH_KEY_UP:
        if (select->highlighted_index > 0U) {
            select->highlighted_index--;
        }
        return true;
    case USH_KEY_HOME:
        select->highlighted_index = 0U;
        return true;
    case USH_KEY_END:
        select->highlighted_index = select->option_count - 1U;
        return true;
    case USH_KEY_ENTER:
    case USH_KEY_SPACE:
        select->selected_index = select->highlighted_index;
        select->expanded = false;
        return true;
    case USH_KEY_ESCAPE:
        select->highlighted_index = select->selected_index;
        select->expanded = false;
        return true;
    default:
        return false;
    }
}

bool ush_select_handle_pointer(ush_select *select, ush_rect trigger_rect, ush_rect popover_rect,
                               const ush_rect *option_rects, size_t option_rect_count, float px, float py,
                               bool pressed) {
    if (select == NULL || !pressed || select->option_count == 0U) {
        return false;
    }
    if (!select->expanded) {
        if (ush_rect_contains(trigger_rect, px, py)) {
            select->focused = true;
            select->expanded = true;
            select->highlighted_index = select->selected_index;
            return true;
        }
        return false;
    }

    size_t check_count = option_rect_count < select->option_count ? option_rect_count : select->option_count;
    if (option_rects != NULL) {
        for (size_t i = 0U; i < check_count; i++) {
            if (ush_rect_contains(option_rects[i], px, py)) {
                select->selected_index = i;
                select->highlighted_index = i;
                select->expanded = false;
                return true;
            }
        }
    }
    if (ush_rect_contains(trigger_rect, px, py)) {
        select->expanded = false;
        return true;
    }
    if (!ush_rect_contains(popover_rect, px, py)) {
        select->highlighted_index = select->selected_index;
        select->expanded = false;
        return true;
    }
    return false;
}

static double numeric_canonicalize(const ush_numeric *num, double v) {
    if (num->is_integer) {
        v = floor(v + 0.5);
    }
    if (fabs(v) < 1e-12) {
        v = 0.0;
    }
    return v;
}

static void numeric_format_scalar(const ush_numeric *num, double v, char *buf, size_t cap) {
    v = numeric_canonicalize(num, v);
    if (num->is_integer) {
        (void)snprintf(buf, cap, "%.0f", v);
    } else {
        int prec = num->precision > 6U ? 6 : (int)num->precision;
        (void)snprintf(buf, cap, "%.*f", prec, v);
    }
}

static void numeric_sync_text(ush_numeric *num) {
    numeric_format_scalar(num, num->value, num->text, sizeof num->text);
    num->text_len = (uint32_t)strlen(num->text);
    num->editing = false;
}

static void numeric_set_note(ush_numeric *num, const char *note) {
    int n = snprintf(num->clamp_note, sizeof num->clamp_note, "%s", note);
    if (n < 0) {
        num->clamp_note[0] = '\0';
        num->clamp_note_len = 0U;
        return;
    }
    size_t len = (size_t)n;
    if (len >= sizeof num->clamp_note) {
        len = sizeof num->clamp_note - 1U;
    }
    num->clamp_note_len = (uint32_t)len;
}

static void numeric_clear_note(ush_numeric *num) {
    num->clamped = false;
    num->parse_error = false;
    num->clamp_note[0] = '\0';
    num->clamp_note_len = 0U;
}

static void numeric_apply_clamped(ush_numeric *num, double requested) {
    char req_s[32];
    char min_s[32];
    char max_s[32];
    char note[USH_NUMERIC_NOTE_CAP];

    double clean = numeric_canonicalize(num, requested);
    if (clean < num->min_value) {
        numeric_format_scalar(num, clean, req_s, sizeof req_s);
        numeric_format_scalar(num, num->min_value, min_s, sizeof min_s);
        numeric_format_scalar(num, num->max_value, max_s, sizeof max_s);
        num->value = numeric_canonicalize(num, num->min_value);
        num->clamped = true;
        num->parse_error = false;
        if (snprintf(note, sizeof note, "Clamped %s to minimum %s (range %s to %s)", req_s, min_s, min_s, max_s) > 0) {
            numeric_set_note(num, note);
        }
        numeric_sync_text(num);
        return;
    }
    if (clean > num->max_value) {
        numeric_format_scalar(num, clean, req_s, sizeof req_s);
        numeric_format_scalar(num, num->min_value, min_s, sizeof min_s);
        numeric_format_scalar(num, num->max_value, max_s, sizeof max_s);
        num->value = numeric_canonicalize(num, num->max_value);
        num->clamped = true;
        num->parse_error = false;
        if (snprintf(note, sizeof note, "Clamped %s to maximum %s (range %s to %s)", req_s, max_s, min_s, max_s) > 0) {
            numeric_set_note(num, note);
        }
        numeric_sync_text(num);
        return;
    }

    num->value = clean;
    numeric_clear_note(num);
    numeric_sync_text(num);
}

ush_status ush_numeric_init(ush_numeric *numeric, const ush_numeric_config *config) {
    if (numeric == NULL || config == NULL || (config->label.data == NULL && config->label.len > 0U)) {
        return USH_ERR_INVALID_ARG;
    }
    if (!isfinite(config->min_value) || !isfinite(config->max_value) || !isfinite(config->initial_value) ||
        !isfinite(config->step) || config->min_value > config->max_value || config->step <= 0.0) {
        return USH_ERR_INVALID_ARG;
    }
    double fine = config->fine_step > 0.0 && isfinite(config->fine_step) ? config->fine_step : config->step * 0.1;
    double coarse =
        config->coarse_step > 0.0 && isfinite(config->coarse_step) ? config->coarse_step : config->step * 10.0;
    if (config->is_integer && fine < 1.0) {
        fine = 1.0;
    }

    *numeric = (ush_numeric){
        .id = config->id,
        .label = config->label,
        .value = config->min_value,
        .min_value = config->min_value,
        .max_value = config->max_value,
        .step = config->step,
        .fine_step = fine,
        .coarse_step = coarse,
        .precision = config->is_integer ? 0U : (config->precision > 6U ? 6U : config->precision),
        .is_integer = config->is_integer,
        .focused = false,
        .editing = false,
        .clamped = false,
        .parse_error = false,
    };
    numeric_apply_clamped(numeric, config->initial_value);
    return USH_OK;
}

void ush_numeric_set_focused(ush_numeric *numeric, bool focused) {
    if (numeric != NULL) {
        numeric->focused = focused;
    }
}

ush_status ush_numeric_set_value(ush_numeric *numeric, double requested) {
    if (numeric == NULL || !isfinite(requested)) {
        return USH_ERR_INVALID_ARG;
    }
    numeric_apply_clamped(numeric, requested);
    return USH_OK;
}

ush_status ush_numeric_step(ush_numeric *numeric, int delta_steps, ush_step_mode mode) {
    if (numeric == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    if (numeric->editing) {
        (void)ush_numeric_commit(numeric);
    }
    double delta = numeric->step;
    if (mode == USH_STEP_FINE) {
        delta = numeric->fine_step;
    } else if (mode == USH_STEP_COARSE) {
        delta = numeric->coarse_step;
    }
    double target = numeric->value + (double)delta_steps * delta;
    if (!isfinite(target)) {
        return USH_ERR_OVERFLOW;
    }
    numeric_apply_clamped(numeric, target);
    return USH_OK;
}

ush_status ush_numeric_set_text(ush_numeric *numeric, const char *utf8, size_t len) {
    if (numeric == NULL || (utf8 == NULL && len > 0U)) {
        return USH_ERR_INVALID_ARG;
    }
    ush_status valid = ush_controls_validate_utf8_single_line(utf8, len);
    if (valid != USH_OK) {
        return valid;
    }
    if (len >= sizeof numeric->text) {
        return USH_ERR_CAPACITY;
    }
    if (len > 0U) {
        memcpy(numeric->text, utf8, len);
    }
    numeric->text[len] = '\0';
    numeric->text_len = (uint32_t)len;
    numeric->editing = true;
    return USH_OK;
}

ush_status ush_numeric_insert_utf8(ush_numeric *numeric, const char *utf8, size_t len) {
    if (numeric == NULL || (utf8 == NULL && len > 0U)) {
        return USH_ERR_INVALID_ARG;
    }
    ush_status valid = ush_controls_validate_utf8_single_line(utf8, len);
    if (valid != USH_OK) {
        return valid;
    }
    if (len >= sizeof numeric->text || (size_t)numeric->text_len >= sizeof numeric->text - len) {
        return USH_ERR_CAPACITY;
    }
    if (len > 0U) {
        memcpy(numeric->text + numeric->text_len, utf8, len);
    }
    numeric->text_len += (uint32_t)len;
    numeric->text[numeric->text_len] = '\0';
    numeric->editing = true;
    return USH_OK;
}

ush_status ush_numeric_backspace(ush_numeric *numeric) {
    if (numeric == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    if (numeric->text_len == 0U) {
        numeric->editing = true;
        return USH_OK;
    }
    size_t prev = umber_grapheme_prev(numeric->text, numeric->text_len, numeric->text_len);
    numeric->text_len = (uint32_t)prev;
    numeric->text[numeric->text_len] = '\0';
    numeric->editing = true;
    return USH_OK;
}

static bool parse_numeric_text(const ush_numeric *num, double *out_val) {
    const char *start = num->text;
    const char *end = num->text + num->text_len;
    while (start < end && (*start == ' ' || *start == '\t')) {
        start++;
    }
    while (end > start && (end[-1] == ' ' || end[-1] == '\t')) {
        end--;
    }
    size_t trimmed_len = (size_t)(end - start);
    if (trimmed_len == 0U || trimmed_len >= USH_NUMERIC_TEXT_CAP) {
        return false;
    }

    char copy[USH_NUMERIC_TEXT_CAP];
    memcpy(copy, start, trimmed_len);
    copy[trimmed_len] = '\0';

    errno = 0;
    char *parse_end = NULL;
    if (num->is_integer) {
        long long parsed = strtoll(copy, &parse_end, 10);
        if (parse_end != copy + trimmed_len || errno == ERANGE) {
            return false;
        }
        *out_val = (double)parsed;
        return true;
    }

    double parsed = strtod(copy, &parse_end);
    if (parse_end != copy + trimmed_len || errno == ERANGE || !isfinite(parsed)) {
        return false;
    }
    *out_val = parsed;
    return true;
}

ush_status ush_numeric_commit(ush_numeric *numeric) {
    if (numeric == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    double parsed = 0.0;
    if (!parse_numeric_text(numeric, &parsed)) {
        char val_s[32];
        char note[USH_NUMERIC_NOTE_CAP];
        numeric_format_scalar(numeric, numeric->value, val_s, sizeof val_s);
        numeric->clamped = false;
        numeric->parse_error = true;
        (void)snprintf(note, sizeof note, "Invalid %s input; restored %s", numeric->is_integer ? "integer" : "number",
                       val_s);
        numeric_set_note(numeric, note);
        numeric_sync_text(numeric);
        return USH_ERR_SYNTAX;
    }
    numeric_apply_clamped(numeric, parsed);
    return USH_OK;
}

void ush_numeric_cancel_edit(ush_numeric *numeric) {
    if (numeric != NULL) {
        numeric_sync_text(numeric);
    }
}

ush_status ush_numeric_handle_key(ush_numeric *numeric, ush_key_event event) {
    if (numeric == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    ush_step_mode mode = USH_STEP_NORMAL;
    if ((event.mods & USH_MOD_SHIFT) != 0U) {
        mode = USH_STEP_COARSE;
    } else if ((event.mods & USH_MOD_ALT) != 0U) {
        mode = USH_STEP_FINE;
    }

    switch (event.key) {
    case USH_KEY_UP:
    case USH_KEY_PLUS:
        return ush_numeric_step(numeric, 1, mode);
    case USH_KEY_DOWN:
    case USH_KEY_MINUS:
        return ush_numeric_step(numeric, -1, mode);
    case USH_KEY_ENTER:
        return ush_numeric_commit(numeric);
    case USH_KEY_ESCAPE:
        ush_numeric_cancel_edit(numeric);
        return USH_OK;
    case USH_KEY_BACKSPACE:
        return ush_numeric_backspace(numeric);
    default:
        return USH_OK;
    }
}

bool ush_numeric_handle_pointer(ush_numeric *numeric, ush_rect field_rect, ush_rect dec_rect, ush_rect inc_rect,
                                float px, float py, bool pressed) {
    if (numeric == NULL || !pressed) {
        return false;
    }
    if (ush_rect_contains(dec_rect, px, py)) {
        numeric->focused = true;
        (void)ush_numeric_step(numeric, -1, USH_STEP_NORMAL);
        return true;
    }
    if (ush_rect_contains(inc_rect, px, py)) {
        numeric->focused = true;
        (void)ush_numeric_step(numeric, 1, USH_STEP_NORMAL);
        return true;
    }
    if (ush_rect_contains(field_rect, px, py)) {
        numeric->focused = true;
        numeric->editing = true;
        return true;
    }
    return false;
}
