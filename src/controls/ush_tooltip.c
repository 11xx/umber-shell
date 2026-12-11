#include <umber-shell/controls.h>

ush_tooltip_config ush_tooltip_config_default(void) {
    return (ush_tooltip_config){.show_delay_ms = 500U, .warm_window_ms = 300U, .hide_delay_ms = 100U};
}

void ush_tooltip_init(ush_tooltip *tt, const ush_tooltip_config *config) {
    if (tt != NULL) {
        *tt = (ush_tooltip){.config = config != NULL ? *config : ush_tooltip_config_default()};
    }
}

static void expire_hide_delay(ush_tooltip *tt, uint64_t now_ms) {
    if (tt->key == 0U &&
        (tt->config.reduced_motion || (now_ms >= tt->left_ms && now_ms - tt->left_ms >= tt->config.hide_delay_ms))) {
        tt->visible_key = 0U;
    }
}

static void update_tooltip(ush_tooltip *tt, uint64_t now_ms) {
    expire_hide_delay(tt, now_ms);
    if (tt->key != 0U && now_ms >= tt->entered_ms && now_ms - tt->entered_ms >= tt->config.show_delay_ms) {
        tt->visible_key = tt->key;
    }
}

bool ush_tooltip_pointer_move(ush_tooltip *tt, uint64_t key, uint64_t now_ms) {
    if (tt == NULL) {
        return false;
    }
    uint64_t previous = tt->visible_key;
    if (key == tt->key) {
        update_tooltip(tt, now_ms);
        return previous != tt->visible_key;
    }
    expire_hide_delay(tt, now_ms);
    if (tt->key != 0U && tt->key == tt->visible_key) {
        tt->left_ms = now_ms;
        tt->warm = true;
    }
    tt->key = key;
    tt->entered_ms = now_ms;
    if (key != 0U) {
        bool handoff = tt->warm && tt->config.warm_window_ms > 0U && now_ms >= tt->left_ms &&
                       now_ms - tt->left_ms <= tt->config.warm_window_ms;
        tt->visible_key = handoff || tt->visible_key == key ? key : 0U;
    }
    update_tooltip(tt, now_ms);
    return previous != tt->visible_key;
}

bool ush_tooltip_pointer_enter(ush_tooltip *tt, uint64_t key, uint64_t now_ms) {
    return ush_tooltip_pointer_move(tt, key, now_ms);
}

bool ush_tooltip_pointer_leave(ush_tooltip *tt, uint64_t now_ms) {
    return ush_tooltip_pointer_move(tt, 0U, now_ms);
}

bool ush_tooltip_revalidate(ush_tooltip *tt, bool key_still_present, uint64_t now_ms) {
    if (tt == NULL) {
        return false;
    }
    uint64_t previous = tt->visible_key;
    if (!key_still_present) {
        tt->key = 0U;
        tt->visible_key = 0U;
        tt->warm = false;
    } else {
        update_tooltip(tt, now_ms);
    }
    return previous != tt->visible_key;
}
