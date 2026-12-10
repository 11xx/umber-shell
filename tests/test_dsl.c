#include <umber-shell/dsl.h>

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void test_colors_and_units(void) {
    uint32_t rgba = 0U;
    bool alpha_only = false;

    assert(ush_dsl_parse_color(ush_text_view_make("#112233", 7U), &rgba, &alpha_only));
    assert(!alpha_only && rgba == ush_rgba_pack(0x11U, 0x22U, 0x33U, 0xFFU));

    assert(ush_dsl_parse_color(ush_text_view_make("#11223380", 9U), &rgba, &alpha_only));
    assert(!alpha_only && rgba == ush_rgba_pack(0x11U, 0x22U, 0x33U, 0x80U));

    assert(ush_dsl_parse_color(ush_text_view_make("#c8", 3U), &rgba, &alpha_only));
    assert(alpha_only && ((rgba >> 24U) & 0xFFU) == 0xC8U);

    assert(ush_dsl_parse_color(ush_text_view_make("rgba(255, 128, 0, 0.5)", 22U), &rgba, &alpha_only));
    assert(!alpha_only && (rgba & 0xFFU) == 255U && ((rgba >> 8U) & 0xFFU) == 128U && ((rgba >> 16U) & 0xFFU) == 0U &&
           abs((int)((rgba >> 24U) & 0xFFU) - 128) <= 1);

    /* OKLCH white (L=1, C=0) and black (L=0, C=0) convert accurately. */
    assert(ush_dsl_parse_color(ush_text_view_make("oklch(1 0 0)", 12U), &rgba, &alpha_only));
    assert(rgba == ush_rgba_pack(255U, 255U, 255U, 255U));
    assert(ush_dsl_parse_color(ush_text_view_make("oklch(0 0 0 / 50%)", 18U), &rgba, &alpha_only));
    assert((rgba & 0xFFFFFFU) == 0U && abs((int)((rgba >> 24U) & 0xFFU) - 128) <= 1);

    double val = 0.0;
    ush_dsl_unit unit = USH_DSL_UNIT_NONE;
    assert(ush_dsl_parse_number(ush_text_view_make("14.5px", 6U), &val, &unit));
    assert(fabs(val - 14.5) < 1e-6 && unit == USH_DSL_UNIT_PX);
    assert(ush_dsl_parse_number(ush_text_view_make("150ms", 5U), &val, &unit));
    assert(fabs(val - 150.0) < 1e-6 && unit == USH_DSL_UNIT_MS);
    assert(ush_dsl_parse_number(ush_text_view_make("90deg", 5U), &val, &unit));
    assert(fabs(val - 90.0) < 1e-6 && unit == USH_DSL_UNIT_DEG);
    assert(ush_dsl_parse_number(ush_text_view_make("45%", 3U), &val, &unit));
    assert(fabs(val - 45.0) < 1e-6 && unit == USH_DSL_UNIT_PCT);
}

static void test_skin_parse_and_roundtrip(void) {
    const char *src = "# Liquid Glass skin sample\n"
                      "[light]\n"
                      "canvas #f2f2f4 # trailing comment\n"
                      "accent oklch(0.62 0.14 45)\n"
                      "glass-tint rgba(255, 255, 255, 0.75)\n"
                      "label \"Liquid \\\"Glass\\\"\"\n"
                      "\n"
                      "[alpha]\n"
                      "pressed #c8\n"
                      "\n"
                      "[material]\n"
                      "sidebar @sidebar.blur\n"
                      "rim-band 12px\n"
                      "\n"
                      "[glass sidebar]\n"
                      "blur 11\n"
                      "saturation 1.4\n"
                      "rim-reach -11\n"
                      "\n"
                      "[override point-card.bare/material:selected]\n"
                      "material-reach 64\n"
                      "material-frost-space exact\n"
                      "shadow colour #00000024 x 0 y 1 blur 6 spread 0\n";

    ush_dsl_parse_opts opts = ush_dsl_opts_skin();
    ush_dsl_doc *doc = NULL;
    ush_dsl_error err = {0};
    assert(ush_dsl_parse(src, strlen(src), &opts, &doc, &err) == USH_OK);
    assert(ush_dsl_section_count(doc) == 5U);

    const ush_dsl_section *light = ush_dsl_find_section(doc, USH_DSL_SEC_NAMED, "light", NULL);
    assert(light != NULL);
    const ush_dsl_entry *e_lbl = ush_dsl_section_find_key(doc, light, "label");
    assert(e_lbl != NULL && e_lbl->token_count == 2U && e_lbl->tokens[1].kind == USH_DSL_VAL_STRING);
    assert(strcmp(e_lbl->tokens[1].text, "Liquid \"Glass\"") == 0);

    const ush_dsl_section *mat = ush_dsl_find_section(doc, USH_DSL_SEC_MATERIAL, "material", NULL);
    assert(mat != NULL);
    const ush_dsl_entry *e_sb = ush_dsl_section_find_key(doc, mat, "sidebar");
    assert(e_sb != NULL && e_sb->tokens[1].kind == USH_DSL_VAL_REF &&
           strcmp(e_sb->tokens[1].text, "@sidebar.blur") == 0);

    const ush_dsl_section *glass = ush_dsl_find_section(doc, USH_DSL_SEC_GLASS, "glass", "sidebar");
    assert(glass != NULL && glass->entry_count == 3U);

    const ush_dsl_section *ov =
        ush_dsl_find_section(doc, USH_DSL_SEC_OVERRIDE, "override", "point-card.bare/material:selected");
    assert(ov != NULL);
    const ush_dsl_entry *e_sh = ush_dsl_section_find_key(doc, ov, "shadow");
    const ush_dsl_token *blur_tok = NULL;
    assert(ush_dsl_entry_find_prop(e_sh, "blur", &blur_tok));
    assert(blur_tok->kind == USH_DSL_VAL_NUMBER && fabs(blur_tok->number - 6.0) < 1e-6);

    /* Canonical round-trip: format -> reparse -> format produces identical bytes. */
    char *fmt1 = NULL;
    size_t len1 = 0U;
    assert(ush_dsl_format(doc, &fmt1, &len1) == USH_OK && len1 > 0U);

    ush_dsl_doc *doc2 = NULL;
    assert(ush_dsl_parse(fmt1, len1, &opts, &doc2, &err) == USH_OK);
    char *fmt2 = NULL;
    size_t len2 = 0U;
    assert(ush_dsl_format(doc2, &fmt2, &len2) == USH_OK);
    assert(len1 == len2 && memcmp(fmt1, fmt2, len1) == 0);

    char small[8];
    assert(ush_dsl_format_buf(doc, small, sizeof small, NULL) == USH_ERR_CAPACITY);

    free(fmt1);
    free(fmt2);
    ush_dsl_doc_close(doc);
    ush_dsl_doc_close(doc2);
}

static void test_layout_nesting_and_errors(void) {
    const char *layout = "layout classic\n"
                         "  chrome\n"
                         "    menu yes\n"
                         "    player-bar\n"
                         "      height 62px\n"
                         "  tabs\n"
                         "    tab library\n"
                         "      panel tracks\n";

    ush_dsl_parse_opts opts = ush_dsl_opts_layout();
    ush_dsl_doc *doc = NULL;
    ush_dsl_error err = {0};
    assert(ush_dsl_parse(layout, strlen(layout), &opts, &doc, &err) == USH_OK);
    assert(ush_dsl_entry_count(doc) == 8U);

    const ush_dsl_entry *root = ush_dsl_entry_at(doc, 0U);
    assert(root != NULL && root->depth == 0U && root->parent == USH_DSL_NO_NODE && root->first_child == 1U);
    const ush_dsl_entry *chrome = ush_dsl_entry_at(doc, 1U);
    assert(chrome != NULL && chrome->parent == 0U && chrome->next_sibling == 5U);
    const ush_dsl_entry *height = ush_dsl_entry_at(doc, 4U);
    assert(height != NULL && height->depth == 3U && height->parent == 3U);

    char *formatted = NULL;
    size_t flen = 0U;
    assert(ush_dsl_format(doc, &formatted, &flen) == USH_OK);
    assert(strcmp(formatted, layout) == 0);
    free(formatted);
    ush_dsl_doc_close(doc);

    /* Error cases leave out_doc untouched and fill line diagnostics. */
    ush_dsl_doc *sentinel = NULL;
    const char *bad_eq = "[light]\ncanvas = #ffffff\n";
    ush_dsl_parse_opts sopts = ush_dsl_opts_skin();
    assert(ush_dsl_parse(bad_eq, strlen(bad_eq), &sopts, &sentinel, &err) == USH_ERR_SYNTAX);
    assert(sentinel == NULL && err.line == 2U);

    const char *bad_tab = "layout classic\n\tchrome\n";
    assert(ush_dsl_parse(bad_tab, strlen(bad_tab), &opts, &sentinel, &err) == USH_ERR_SYNTAX);
    assert(err.line == 2U);

    const char *bad_jump = "layout classic\n    skipped\n";
    assert(ush_dsl_parse(bad_jump, strlen(bad_jump), &opts, &sentinel, &err) == USH_ERR_SYNTAX);
    assert(err.line == 2U);

    const char *bad_expr = "layout classic\n  chrome { bad }\n";
    assert(ush_dsl_parse(bad_expr, strlen(bad_expr), &opts, &sentinel, &err) == USH_ERR_SYNTAX);
    assert(err.line == 2U);
}

static void test_indented_sections_and_null_err(void) {
    const char *indented = "[navigation]\n"
                           "  profile default\n"
                           "  bind open-queue 1\n"
                           "[explorer]\n"
                           "  profile dired_hjkl\n"
                           "  bind move-down j n\n"
                           "    child-prop yes\n";
    ush_dsl_parse_opts opts = ush_dsl_opts_skin();
    ush_dsl_doc *doc = NULL;
    assert(ush_dsl_parse(indented, strlen(indented), &opts, &doc, NULL) == USH_OK);
    assert(ush_dsl_section_count(doc) == 2U);
    assert(ush_dsl_entry_count(doc) == 5U);
    assert(ush_dsl_entry_at(doc, 0U)->parent == USH_DSL_NO_NODE);
    assert(ush_dsl_entry_at(doc, 1U)->parent == USH_DSL_NO_NODE);
    assert(ush_dsl_entry_at(doc, 2U)->parent == USH_DSL_NO_NODE);
    assert(ush_dsl_entry_at(doc, 3U)->parent == USH_DSL_NO_NODE);
    assert(ush_dsl_entry_at(doc, 4U)->parent == 3U);
    ush_dsl_doc_close(doc);

    ush_dsl_doc *bad = NULL;
    const char *bad_eq = "[navigation]\n  profile = default\n";
    assert(ush_dsl_parse(bad_eq, strlen(bad_eq), &opts, &bad, NULL) == USH_ERR_SYNTAX);
    assert(bad == NULL);
}

int main(void) {
    test_colors_and_units();
    test_skin_parse_and_roundtrip();
    test_layout_nesting_and_errors();
    test_indented_sections_and_null_err();
    printf("OK: test_dsl passed\n");
    return 0;
}
