#include <umber-shell/common.h>
#include <umber-shell/controls.h>
#include <umber-shell/dsl.h>
#include <umber-shell/media.h>
#include <umber-shell/plat.h>

#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void) {
    assert(strcmp(USH_VERSION, "0.1.0") == 0);
    assert(strcmp(ush_status_name(USH_OK), "ok") == 0);

    ush_selection *sel = NULL;
    assert(ush_selection_open(&sel) == USH_OK);
    assert(ush_selection_click(sel, 0U, 5U, USH_MOD_NONE) == USH_OK);
    ush_selection_close(sel);

    char hex[65];
    ush_sha256_hex((const unsigned char *)"", 0U, hex);
    assert(strcmp(hex, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855") == 0);

    assert(ush_image_sniff((const unsigned char *)"BM", 2U) == USH_IMAGE_FORMAT_BMP);

    ush_dsl_doc *doc = NULL;
    ush_dsl_parse_opts opts = ush_dsl_opts_skin();
    assert(ush_dsl_parse("[light]\nink #1c1c1e\n", 20U, &opts, &doc, NULL) == USH_OK);
    ush_dsl_doc_close(doc);

    printf("OK: test_install_c11 passed\n");
    return 0;
}
