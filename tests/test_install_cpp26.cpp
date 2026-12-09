#include <umber-shell/common.h>
#include <umber-shell/controls.h>
#include <umber-shell/dsl.h>
#include <umber-shell/media.h>
#include <umber-shell/plat.h>

#include <cassert>
#include <cstdio>
#include <cstring>

int main() {
    assert(std::strcmp(USH_VERSION, "0.1.0") == 0);

    ush_scroll *sc = nullptr;
    assert(ush_scroll_open(&sc) == USH_OK);
    double pos = 0.0;
    assert(ush_scroll_apply_wheel(sc, &pos, 100.0, true, 500.0, 0.0));
    ush_scroll_close(sc);

    ush_portal_config pcfg = {};
    pcfg.disable_dbus = true;
    ush_portal *portal = nullptr;
    assert(ush_portal_open_with_config(&pcfg, &portal) == USH_OK);
    ush_portal_close(portal);

    assert(ush_image_sniff(reinterpret_cast<const unsigned char *>("GIF89a"), 6U) == USH_IMAGE_FORMAT_GIF);

    ush_dsl_doc *doc = nullptr;
    ush_dsl_parse_opts opts = ush_dsl_opts_skin();
    assert(ush_dsl_parse("[material]\nfrost 8px\n", 21U, &opts, &doc, nullptr) == USH_OK);
    ush_dsl_doc_close(doc);

    std::printf("OK: test_install_cpp26 passed\n");
    return 0;
}
