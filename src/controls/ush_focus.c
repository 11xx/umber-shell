#include <umber-shell/controls.h>

void ush_focus_modality_on_key(ush_focus_modality *fm) {
    if (fm != NULL) {
        fm->keyboard = true;
    }
}

void ush_focus_modality_on_pointer(ush_focus_modality *fm) {
    if (fm != NULL) {
        fm->keyboard = false;
    }
}

bool ush_focus_modality_show_ring(const ush_focus_modality *fm, bool is_text_input) {
    return fm != NULL && (is_text_input || fm->keyboard);
}
