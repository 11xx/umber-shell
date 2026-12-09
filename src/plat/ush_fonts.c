#define _POSIX_C_SOURCE 200809L

#include "ush_plat_internal.h"

#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#if defined(USH_HAVE_FONTCONFIG) && USH_HAVE_FONTCONFIG
#include <fontconfig/fontconfig.h>
#endif

typedef struct font_builder {
    umber_face *faces;
    uint32_t *masks;
    char **paths;
    size_t count;
    size_t cap;
    uint32_t covered;
} font_builder;

typedef struct face_candidate {
    char *owned_path;
    const char *path;
    long index;
} face_candidate;

static bool file_readable(const char *path) {
    return path != NULL && path[0] != '\0' && access(path, R_OK) == 0;
}

static const char *first_readable(const char *const *paths, size_t count) {
    for (size_t i = 0U; i < count; i++) {
        if (file_readable(paths[i])) {
            return paths[i];
        }
    }
    return NULL;
}

static void builder_deinit(font_builder *b) {
    if (b->paths != NULL) {
        for (size_t i = 0U; i < b->count; i++) {
            free(b->paths[i]);
        }
    }
    free(b->faces);
    free(b->masks);
    free(b->paths);
    *b = (font_builder){0};
}

static ush_status builder_append(font_builder *b, const char *path, long index, int family, int weight, int group,
                                 uint32_t script_bit) {
    if (path == NULL || path[0] == '\0') {
        return USH_OK;
    }
    for (size_t i = 0U; i < b->count; i++) {
        if (b->faces[i].group == group && b->faces[i].weight == weight && b->faces[i].index == index &&
            strcmp(b->paths[i], path) == 0) {
            if (b->masks[i] != USH_SCRIPT_BASE) {
                b->masks[i] = (script_bit == USH_SCRIPT_BASE) ? USH_SCRIPT_BASE : (b->masks[i] | script_bit);
            }
            b->covered |= script_bit;
            return USH_OK;
        }
    }
    if (b->count >= b->cap) {
        size_t ncap = (b->cap == 0U) ? 16U : b->cap * 2U;
        if (ncap > SIZE_MAX / sizeof *b->faces || ncap > SIZE_MAX / sizeof *b->masks ||
            ncap > SIZE_MAX / sizeof *b->paths) {
            return USH_ERR_OVERFLOW;
        }
        umber_face *nf = realloc(b->faces, ncap * sizeof *nf);
        if (nf == NULL) {
            return USH_ERR_NO_MEMORY;
        }
        b->faces = nf;
        uint32_t *nm = realloc(b->masks, ncap * sizeof *nm);
        if (nm == NULL) {
            return USH_ERR_NO_MEMORY;
        }
        b->masks = nm;
        char **np = realloc(b->paths, ncap * sizeof *np);
        if (np == NULL) {
            return USH_ERR_NO_MEMORY;
        }
        b->paths = np;
        b->cap = ncap;
    }
    char *copy = ush_plat_strdup(path);
    if (copy == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    b->paths[b->count] = copy;
    b->faces[b->count] = (umber_face){
        .path = copy,
        .data = NULL,
        .size = 0U,
        .index = index,
        .weight = weight,
        .family = family,
        .group = group,
    };
    b->masks[b->count] = script_bit;
    b->covered |= script_bit;
    b->count++;
    return USH_OK;
}

#if defined(USH_HAVE_FONTCONFIG) && USH_HAVE_FONTCONFIG
static bool fc_match_face(FcConfig *cfg, const char *family, const char *lang, bool bold, face_candidate *out) {
    if (cfg == NULL) {
        return false;
    }
    FcPattern *pat = FcPatternCreate();
    if (pat == NULL) {
        return false;
    }
    if (family != NULL && family[0] != '\0') {
        (void)FcPatternAddString(pat, FC_FAMILY, (const FcChar8 *)family);
    }
    if (lang != NULL && lang[0] != '\0') {
        (void)FcPatternAddString(pat, FC_LANG, (const FcChar8 *)lang);
    }
    (void)FcPatternAddInteger(pat, FC_WEIGHT, bold ? FC_WEIGHT_BOLD : FC_WEIGHT_REGULAR);
    (void)FcConfigSubstitute(cfg, pat, FcMatchPattern);
    FcDefaultSubstitute(pat);

    bool found = false;
    FcResult res = FcResultNoMatch;
    FcPattern *match = FcFontMatch(cfg, pat, &res);
    if (match != NULL) {
        FcChar8 *file = NULL;
        int idx = 0;
        if (FcPatternGetString(match, FC_FILE, 0, &file) == FcResultMatch && file != NULL &&
            file_readable((const char *)file)) {
            (void)FcPatternGetInteger(match, FC_INDEX, 0, &idx);
            char *copy = ush_plat_strdup((const char *)file);
            if (copy != NULL) {
                free(out->owned_path);
                out->owned_path = copy;
                out->path = copy;
                out->index = idx >= 0 ? (long)idx : 0L;
                found = true;
            }
        }
        FcPatternDestroy(match);
    }
    FcPatternDestroy(pat);
    return found;
}

static bool fc_match_cjk(FcConfig *cfg, bool bold, face_candidate *out) {
    static const char *const langs[3] = {"ja", "zh-cn", "ko"};
    for (size_t i = 0U; i < 3U; i++) {
        if (fc_match_face(cfg, "sans-serif", langs[i], bold, out)) {
            return true;
        }
    }
    return false;
}
#endif

enum {
    SLOT_SANS_REG = 0,
    SLOT_SANS_BOLD,
    SLOT_MONO_REG,
    SLOT_MONO_BOLD,
    SLOT_CJK_REG,
    SLOT_CJK_BOLD,
    SLOT_THAI_REG,
    SLOT_THAI_BOLD,
    SLOT_ARABIC_REG,
    SLOT_ARABIC_BOLD,
    SLOT_DEVA_REG,
    SLOT_DEVA_BOLD,
    SLOT_HEBREW_REG,
    SLOT_HEBREW_BOLD,
    SLOT_SYM1,
    SLOT_SYM2,
    SLOT_EMOJI,
    SLOT_COUNT,
};

static void seed_fallback_paths(face_candidate slots[SLOT_COUNT], const char *override_path) {
    static const char *const sans_r[] = {
        "/usr/share/fonts/noto/NotoSans-Regular.ttf",
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/liberation/LiberationSans-Regular.ttf",
    };
    static const char *const sans_b[] = {
        "/usr/share/fonts/noto/NotoSans-Bold.ttf",
        "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
        "/usr/share/fonts/liberation/LiberationSans-Bold.ttf",
    };
    static const char *const mono_r[] = {
        "/usr/share/fonts/TTF/DejaVuSansMono.ttf",
        "/usr/share/fonts/noto/NotoSansMono-Regular.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
    };
    static const char *const mono_b[] = {
        "/usr/share/fonts/TTF/DejaVuSansMono-Bold.ttf",
        "/usr/share/fonts/noto/NotoSansMono-Bold.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSansMono-Bold.ttf",
    };
    static const char *const cjk_r[] = {
        "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc",
        "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
        "/usr/share/fonts/OTF/NotoSansCJK-Regular.ttc",
    };
    static const char *const cjk_b[] = {
        "/usr/share/fonts/noto-cjk/NotoSansCJK-Bold.ttc",
        "/usr/share/fonts/opentype/noto/NotoSansCJK-Bold.ttc",
        "/usr/share/fonts/OTF/NotoSansCJK-Bold.ttc",
    };
    static const char *const thai_r[] = {"/usr/share/fonts/noto/NotoSansThai-Regular.ttf"};
    static const char *const thai_b[] = {"/usr/share/fonts/noto/NotoSansThai-Bold.ttf"};
    static const char *const arab_r[] = {"/usr/share/fonts/noto/NotoSansArabic-Regular.ttf"};
    static const char *const arab_b[] = {"/usr/share/fonts/noto/NotoSansArabic-Bold.ttf"};
    static const char *const deva_r[] = {"/usr/share/fonts/noto/NotoSansDevanagari-Regular.ttf"};
    static const char *const deva_b[] = {"/usr/share/fonts/noto/NotoSansDevanagari-Bold.ttf"};
    static const char *const hebr_r[] = {"/usr/share/fonts/noto/NotoSansHebrew-Regular.ttf"};
    static const char *const hebr_b[] = {"/usr/share/fonts/noto/NotoSansHebrew-Bold.ttf"};
    static const char *const sym1[] = {"/usr/share/fonts/noto/NotoSansSymbols-Regular.ttf"};
    static const char *const sym2[] = {"/usr/share/fonts/noto/NotoSansSymbols2-Regular.ttf"};
    static const char *const emoji[] = {
        "/usr/share/fonts/noto/NotoColorEmoji.ttf",
        "/usr/share/fonts/truetype/noto/NotoColorEmoji.ttf",
    };

    slots[SLOT_SANS_REG].path = file_readable(override_path) ? override_path : first_readable(sans_r, 4U);
    slots[SLOT_SANS_BOLD].path = first_readable(sans_b, 4U);
    slots[SLOT_MONO_REG].path = first_readable(mono_r, 3U);
    slots[SLOT_MONO_BOLD].path = first_readable(mono_b, 3U);
    slots[SLOT_CJK_REG].path = first_readable(cjk_r, 3U);
    slots[SLOT_CJK_BOLD].path = first_readable(cjk_b, 3U);
    slots[SLOT_THAI_REG].path = first_readable(thai_r, 1U);
    slots[SLOT_THAI_BOLD].path = first_readable(thai_b, 1U);
    slots[SLOT_ARABIC_REG].path = first_readable(arab_r, 1U);
    slots[SLOT_ARABIC_BOLD].path = first_readable(arab_b, 1U);
    slots[SLOT_DEVA_REG].path = first_readable(deva_r, 1U);
    slots[SLOT_DEVA_BOLD].path = first_readable(deva_b, 1U);
    slots[SLOT_HEBREW_REG].path = first_readable(hebr_r, 1U);
    slots[SLOT_HEBREW_BOLD].path = first_readable(hebr_b, 1U);
    slots[SLOT_SYM1].path = first_readable(sym1, 1U);
    slots[SLOT_SYM2].path = first_readable(sym2, 1U);
    slots[SLOT_EMOJI].path = first_readable(emoji, 2U);
}

static void query_fontconfig_slots(face_candidate slots[SLOT_COUNT], const ush_font_discover_config *cfg) {
#if defined(USH_HAVE_FONTCONFIG) && USH_HAVE_FONTCONFIG
    if (cfg != NULL && cfg->skip_fontconfig) {
        return;
    }
    FcConfig *fc = FcInitLoadConfigAndFonts();
    if (fc == NULL) {
        return;
    }
    const char *sans = (cfg != NULL && cfg->sans_family != NULL) ? cfg->sans_family : "sans-serif";
    const char *mono = (cfg != NULL && cfg->mono_family != NULL) ? cfg->mono_family : "monospace";
    if (slots[SLOT_SANS_REG].path == NULL) {
        (void)fc_match_face(fc, sans, "", false, &slots[SLOT_SANS_REG]);
    }
    if (slots[SLOT_SANS_BOLD].path == NULL) {
        (void)fc_match_face(fc, sans, "", true, &slots[SLOT_SANS_BOLD]);
    }
    if (slots[SLOT_MONO_REG].path == NULL) {
        (void)fc_match_face(fc, mono, "", false, &slots[SLOT_MONO_REG]);
    }
    if (slots[SLOT_MONO_BOLD].path == NULL) {
        (void)fc_match_face(fc, mono, "", true, &slots[SLOT_MONO_BOLD]);
    }
    if (slots[SLOT_CJK_REG].path == NULL) {
        (void)fc_match_cjk(fc, false, &slots[SLOT_CJK_REG]);
    }
    if (slots[SLOT_CJK_BOLD].path == NULL) {
        (void)fc_match_cjk(fc, true, &slots[SLOT_CJK_BOLD]);
    }
    (void)fc_match_face(fc, "sans-serif", "th", false, &slots[SLOT_THAI_REG]);
    (void)fc_match_face(fc, "sans-serif", "th", true, &slots[SLOT_THAI_BOLD]);
    (void)fc_match_face(fc, "sans-serif", "ar", false, &slots[SLOT_ARABIC_REG]);
    (void)fc_match_face(fc, "sans-serif", "ar", true, &slots[SLOT_ARABIC_BOLD]);
    (void)fc_match_face(fc, "sans-serif", "hi", false, &slots[SLOT_DEVA_REG]);
    (void)fc_match_face(fc, "sans-serif", "hi", true, &slots[SLOT_DEVA_BOLD]);
    (void)fc_match_face(fc, "sans-serif", "he", false, &slots[SLOT_HEBREW_REG]);
    (void)fc_match_face(fc, "sans-serif", "he", true, &slots[SLOT_HEBREW_BOLD]);
    if (!fc_match_face(fc, "Noto Sans Symbols", "", false, &slots[SLOT_SYM1]) && slots[SLOT_SYM1].path == NULL) {
        (void)fc_match_face(fc, "DejaVu Sans", "", false, &slots[SLOT_SYM1]);
    }
    (void)fc_match_face(fc, "Noto Sans Symbols 2", "", false, &slots[SLOT_SYM2]);
    (void)fc_match_face(fc, "Noto Color Emoji", "", false, &slots[SLOT_EMOJI]);
    FcConfigDestroy(fc);
#else
    (void)slots;
    (void)cfg;
#endif
}

ush_status ush_fonts_discover(const ush_font_discover_config *cfg, ush_font_set *out) {
    if (out == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    face_candidate slots[SLOT_COUNT];
    memset(slots, 0, sizeof slots);
    seed_fallback_paths(slots, cfg != NULL ? cfg->sans_override_path : NULL);
    query_fontconfig_slots(slots, cfg);

    if (slots[SLOT_SANS_BOLD].path == NULL) {
        slots[SLOT_SANS_BOLD].path = slots[SLOT_SANS_REG].path;
        slots[SLOT_SANS_BOLD].index = slots[SLOT_SANS_REG].index;
    }
    if (slots[SLOT_MONO_REG].path == NULL) {
        slots[SLOT_MONO_REG].path = slots[SLOT_SANS_REG].path;
        slots[SLOT_MONO_REG].index = slots[SLOT_SANS_REG].index;
    }
    if (slots[SLOT_MONO_BOLD].path == NULL) {
        slots[SLOT_MONO_BOLD].path = slots[SLOT_MONO_REG].path;
        slots[SLOT_MONO_BOLD].index = slots[SLOT_MONO_REG].index;
    }

    static const struct {
        int slot;
        int family;
        int weight;
        uint32_t mask;
    } table[SLOT_COUNT] = {
        {SLOT_SANS_REG, USH_FONT_FAMILY_SANS, 400, USH_SCRIPT_BASE},
        {SLOT_SANS_BOLD, USH_FONT_FAMILY_SANS, 700, USH_SCRIPT_BASE},
        {SLOT_MONO_REG, USH_FONT_FAMILY_MONO, 400, USH_SCRIPT_BASE},
        {SLOT_MONO_BOLD, USH_FONT_FAMILY_MONO, 700, USH_SCRIPT_BASE},
        {SLOT_CJK_REG, USH_FONT_FAMILY_CJK, 400, USH_SCRIPT_CJK},
        {SLOT_CJK_BOLD, USH_FONT_FAMILY_CJK, 700, USH_SCRIPT_CJK},
        {SLOT_THAI_REG, USH_FONT_FAMILY_THAI, 400, USH_SCRIPT_THAI},
        {SLOT_THAI_BOLD, USH_FONT_FAMILY_THAI, 700, USH_SCRIPT_THAI},
        {SLOT_ARABIC_REG, USH_FONT_FAMILY_ARABIC, 400, USH_SCRIPT_ARABIC},
        {SLOT_ARABIC_BOLD, USH_FONT_FAMILY_ARABIC, 700, USH_SCRIPT_ARABIC},
        {SLOT_DEVA_REG, USH_FONT_FAMILY_DEVANAGARI, 400, USH_SCRIPT_DEVANAGARI},
        {SLOT_DEVA_BOLD, USH_FONT_FAMILY_DEVANAGARI, 700, USH_SCRIPT_DEVANAGARI},
        {SLOT_HEBREW_REG, USH_FONT_FAMILY_HEBREW, 400, USH_SCRIPT_HEBREW},
        {SLOT_HEBREW_BOLD, USH_FONT_FAMILY_HEBREW, 700, USH_SCRIPT_HEBREW},
        {SLOT_SYM1, USH_FONT_FAMILY_SYMBOLS, 400, USH_SCRIPT_SYMBOLS},
        {SLOT_SYM2, USH_FONT_FAMILY_SYMBOLS2, 400, USH_SCRIPT_SYMBOLS},
        {SLOT_EMOJI, USH_FONT_FAMILY_EMOJI, 400, USH_SCRIPT_EMOJI},
    };

    int group = cfg != NULL ? cfg->group : 0;
    font_builder b = {0};
    ush_status st = USH_OK;
    for (size_t i = 0U; i < SLOT_COUNT && st == USH_OK; i++) {
        const face_candidate *c = &slots[table[i].slot];
        st = builder_append(&b, c->path, c->index, table[i].family, table[i].weight, group, table[i].mask);
    }
    for (size_t i = 0U; i < SLOT_COUNT; i++) {
        free(slots[i].owned_path);
    }
    if (st != USH_OK) {
        builder_deinit(&b);
        return st;
    }

    *out = (ush_font_set){
        .faces = b.faces,
        .script_masks = b.masks,
        .owned_paths = b.paths,
        .count = b.count,
        .covered_scripts = b.covered,
    };
    return USH_OK;
}

void ush_font_set_deinit(ush_font_set *set) {
    if (set == NULL) {
        return;
    }
    if (set->owned_paths != NULL) {
        for (size_t i = 0U; i < set->count; i++) {
            free(set->owned_paths[i]);
        }
    }
    free(set->faces);
    free(set->script_masks);
    free(set->owned_paths);
    *set = (ush_font_set){0};
}
