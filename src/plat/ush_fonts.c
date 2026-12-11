#define _POSIX_C_SOURCE 200809L

#include "ush_plat_internal.h"

#include <stdlib.h>
#include <string.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_MULTIPLE_MASTERS_H
#include FT_TRUETYPE_TABLES_H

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

enum { FALLBACK_PATHS = 4, GLYPH_SAMPLES = 3 };

typedef struct font_role {
    ush_font_family family;
    uint32_t script;
    const char *query;
    FT_ULong glyphs[GLYPH_SAMPLES];
    const char *regular[FALLBACK_PATHS];
    const char *bold[FALLBACK_PATHS];
    bool color;
} font_role;

static const font_role font_roles[] = {
    {
        .family = USH_FONT_FAMILY_SANS,
        .script = USH_SCRIPT_BASE,
        .query = "sans-serif",
        .glyphs = {0x41, 0x61, 0x30},
        .regular = {"/usr/share/fonts/noto/NotoSans-Regular.ttf", "/usr/share/fonts/TTF/DejaVuSans.ttf",
                    "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
                    "/usr/share/fonts/liberation/LiberationSans-Regular.ttf"},
        .bold = {"/usr/share/fonts/noto/NotoSans-Bold.ttf", "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf",
                 "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
                 "/usr/share/fonts/liberation/LiberationSans-Bold.ttf"},
    },
    {
        .family = USH_FONT_FAMILY_MONO,
        .script = USH_SCRIPT_BASE,
        .query = "monospace",
        .glyphs = {0x41, 0x61, 0x30},
        .regular = {"/usr/share/fonts/TTF/DejaVuSansMono.ttf", "/usr/share/fonts/noto/NotoSansMono-Regular.ttf",
                    "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf"},
        .bold = {"/usr/share/fonts/TTF/DejaVuSansMono-Bold.ttf", "/usr/share/fonts/noto/NotoSansMono-Bold.ttf",
                 "/usr/share/fonts/truetype/dejavu/DejaVuSansMono-Bold.ttf"},
    },
    {
        .family = USH_FONT_FAMILY_CJK,
        .script = USH_SCRIPT_CJK,
        .query = "sans-serif",
        .glyphs = {0x4e00, 0x3042, 0xac00},
        .regular = {"/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc",
                    "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
                    "/usr/share/fonts/OTF/NotoSansCJK-Regular.ttc"},
        .bold = {"/usr/share/fonts/noto-cjk/NotoSansCJK-Bold.ttc",
                 "/usr/share/fonts/opentype/noto/NotoSansCJK-Bold.ttc", "/usr/share/fonts/OTF/NotoSansCJK-Bold.ttc"},
    },
    {
        .family = USH_FONT_FAMILY_THAI,
        .script = USH_SCRIPT_THAI,
        .query = "Noto Sans Thai",
        .glyphs = {0xe01, 0xe34, 0xe48},
        .regular = {"/usr/share/fonts/noto/NotoSansThai-Regular.ttf"},
        .bold = {"/usr/share/fonts/noto/NotoSansThai-Bold.ttf"},
    },
    {
        .family = USH_FONT_FAMILY_ARABIC,
        .script = USH_SCRIPT_ARABIC,
        .query = "Noto Sans Arabic",
        .glyphs = {0x628, 0x64e, 0x64a},
        .regular = {"/usr/share/fonts/noto/NotoSansArabic-Regular.ttf"},
        .bold = {"/usr/share/fonts/noto/NotoSansArabic-Bold.ttf"},
    },
    {
        .family = USH_FONT_FAMILY_DEVANAGARI,
        .script = USH_SCRIPT_DEVANAGARI,
        .query = "Noto Sans Devanagari",
        .glyphs = {0x915, 0x94d, 0x93f},
        .regular = {"/usr/share/fonts/noto/NotoSansDevanagari-Regular.ttf"},
        .bold = {"/usr/share/fonts/noto/NotoSansDevanagari-Bold.ttf"},
    },
    {
        .family = USH_FONT_FAMILY_HEBREW,
        .script = USH_SCRIPT_HEBREW,
        .query = "Noto Sans Hebrew",
        .glyphs = {0x5d0, 0x5b0, 0x5ea},
        .regular = {"/usr/share/fonts/noto/NotoSansHebrew-Regular.ttf"},
        .bold = {"/usr/share/fonts/noto/NotoSansHebrew-Bold.ttf"},
    },
    {
        .family = USH_FONT_FAMILY_SYMBOLS,
        .script = USH_SCRIPT_SYMBOLS,
        .query = "Noto Sans Symbols",
        .glyphs = {0x2192, 0x2605},
        .regular = {"/usr/share/fonts/noto/NotoSansSymbols-Regular.ttf"},
    },
    {
        .family = USH_FONT_FAMILY_SYMBOLS2,
        .script = USH_SCRIPT_SYMBOLS,
        .query = "Noto Sans Symbols 2",
        .glyphs = {0x2708, 0x1f5a5},
        .regular = {"/usr/share/fonts/noto/NotoSansSymbols2-Regular.ttf"},
    },
    {
        .family = USH_FONT_FAMILY_EMOJI,
        .script = USH_SCRIPT_EMOJI,
        .query = "emoji",
        .glyphs = {0x1f600, 0x1f680},
        .regular = {"/usr/share/fonts/noto/NotoColorEmoji.ttf", "/usr/share/fonts/truetype/noto/NotoColorEmoji.ttf"},
        .color = true,
    },
};

static bool face_has_glyphs(FT_Face face, const font_role *role) {
    if ((role->color && !FT_HAS_COLOR(face)) || FT_Select_Charmap(face, FT_ENCODING_UNICODE) != 0) {
        return false;
    }
    for (size_t i = 0U; i < GLYPH_SAMPLES && role->glyphs[i] != 0U; i++) {
        if (FT_Get_Char_Index(face, role->glyphs[i]) == 0U) {
            return false;
        }
    }
    return true;
}

static long select_named_weight(FT_Library ft, FT_Face face, long index, int requested, int *weight) {
    if (!FT_HAS_MULTIPLE_MASTERS(face)) {
        return index;
    }
    FT_MM_Var *axes = NULL;
    if (FT_Get_MM_Var(face, &axes) != 0) {
        return index;
    }
    FT_UInt weight_axis = axes->num_axis;
    for (FT_UInt a = 0U; a < axes->num_axis; a++) {
        if (axes->axis[a].tag == FT_MAKE_TAG('w', 'g', 'h', 't')) {
            weight_axis = a;
            break;
        }
    }

    if (weight_axis < axes->num_axis) {
        FT_UInt named_index = (FT_UInt)((index >> 16) & 0x7fffL);
        if (named_index > 0U && named_index <= axes->num_namedstyles) {
            *weight = (int)(axes->namedstyle[named_index - 1U].coords[weight_axis] / 65536L);
        } else {
            *weight = (int)(axes->axis[weight_axis].def / 65536L);
        }
        int distance = abs(*weight - requested);
        for (FT_UInt n = 0U; n < axes->num_namedstyles && n < 0x7fffU; n++) {
            bool weight_only = true;
            for (FT_UInt a = 0U; a < axes->num_axis; a++) {
                if (a != weight_axis && axes->namedstyle[n].coords[a] != axes->axis[a].def) {
                    weight_only = false;
                    break;
                }
            }
            int candidate = (int)(axes->namedstyle[n].coords[weight_axis] / 65536L);
            int diff = abs(candidate - requested);
            if (weight_only && diff < distance) {
                distance = diff;
                *weight = candidate;
                index = ((long)(n + 1U) << 16) | (index & 0xffffL);
            }
        }
    }
    (void)FT_Done_MM_Var(ft, axes);
    return index;
}

static bool inspect_font(FT_Library ft, const font_role *role, const char *path, long *index, int requested,
                         int *actual_weight) {
    FT_Face face = NULL;
    if (path == NULL || FT_New_Face(ft, path, *index, &face) != 0) {
        return false;
    }
    bool valid = face_has_glyphs(face, role);
    if (valid) {
        const TT_OS2 *os2 = FT_Get_Sfnt_Table(face, FT_SFNT_OS2);
        *actual_weight = os2 != NULL && os2->usWeightClass > 0U ? (int)os2->usWeightClass : 400;
        *index = select_named_weight(ft, face, *index, requested, actual_weight);
    }
    (void)FT_Done_Face(face);
    return valid;
}

#if defined(USH_HAVE_FONTCONFIG) && USH_HAVE_FONTCONFIG
static FcPattern *make_font_query(const font_role *role, const char *family, int weight) {
    FcPattern *pattern = FcPatternCreate();
    FcCharSet *set = FcCharSetCreate();
    bool ok = pattern != NULL && set != NULL;
    for (size_t i = 0U; ok && i < GLYPH_SAMPLES && role->glyphs[i] != 0U; i++) {
        ok = FcCharSetAddChar(set, (FcChar32)role->glyphs[i]) != FcFalse;
    }
    ok = ok && FcPatternAddString(pattern, FC_FAMILY, (const FcChar8 *)family) &&
         FcPatternAddDouble(pattern, FC_WEIGHT, FcWeightFromOpenTypeDouble(weight)) &&
         FcPatternAddCharSet(pattern, FC_CHARSET, set);
    if (ok && role->family == USH_FONT_FAMILY_MONO) {
        ok = FcPatternAddInteger(pattern, FC_SPACING, FC_MONO) != FcFalse;
    }
    if (ok && role->color) {
        ok = FcPatternAddBool(pattern, FC_COLOR, FcTrue) != FcFalse;
    }
    if (set != NULL) {
        FcCharSetDestroy(set);
    }
    if (!ok && pattern != NULL) {
        FcPatternDestroy(pattern);
        pattern = NULL;
    }
    return pattern;
}

static ush_status append_fontconfig(font_builder *b, FT_Library ft, FcConfig *fc, const font_role *role,
                                    const char *family, int weight, int group, bool exact_weight, bool *found_family) {
    FcPattern *pattern = make_font_query(role, family, weight);
    if (pattern == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    (void)FcConfigSubstitute(fc, pattern, FcMatchPattern);
    FcDefaultSubstitute(pattern);
    FcResult result = FcResultNoMatch;
    FcFontSet *sorted = FcFontSort(fc, pattern, FcFalse, NULL, &result);
    ush_status status = USH_OK;
    const FcChar8 *matched_family = NULL;
    for (int i = 0; sorted != NULL && i < sorted->nfont; i++) {
        FcPattern *font = sorted->fonts[i];
        FcChar8 *file = NULL;
        FcChar8 *name = NULL;
        int slant = FC_SLANT_ROMAN;
        (void)FcPatternGetInteger(font, FC_SLANT, 0, &slant);
        FcCharSet *held = NULL;
        FcBool color = FcFalse;
        if (FcPatternGetString(font, FC_FILE, 0, &file) != FcResultMatch ||
            FcPatternGetString(font, FC_FAMILY, 0, &name) != FcResultMatch ||
            (matched_family != NULL && FcStrCmpIgnoreCase(matched_family, name) != 0) ||
            (exact_weight && slant != FC_SLANT_ROMAN) ||
            FcPatternGetCharSet(font, FC_CHARSET, 0, &held) != FcResultMatch ||
            (role->color && (FcPatternGetBool(font, FC_COLOR, 0, &color) != FcResultMatch || color == FcFalse))) {
            continue;
        }
        bool covers = true;
        for (size_t g = 0U; covers && g < GLYPH_SAMPLES && role->glyphs[g] != 0U; g++) {
            covers = FcCharSetHasChar(held, (FcChar32)role->glyphs[g]) != FcFalse;
        }
        int face_index = 0;
        (void)FcPatternGetInteger(font, FC_INDEX, 0, &face_index);
        long index = face_index;
        int actual_weight = 0;
        if (!covers || index < 0L || !inspect_font(ft, role, (const char *)file, &index, weight, &actual_weight)) {
            continue;
        }
        matched_family = name;
        *found_family = true;
        if (!exact_weight || actual_weight == weight) {
            status = builder_append(b, (const char *)file, index, (int)role->family, weight, group, role->script);
            break;
        }
    }
    if (sorted != NULL) {
        FcFontSetDestroy(sorted);
    }
    FcPatternDestroy(pattern);
    return status;
}
#endif

static ush_status append_paths(font_builder *b, FT_Library ft, const font_role *role, const char *const *paths,
                               size_t count, int weight, int group, bool exact_weight) {
    for (size_t i = 0U; i < count && paths[i] != NULL; i++) {
        long index = 0L;
        int actual_weight = 0;
        if (inspect_font(ft, role, paths[i], &index, weight, &actual_weight) &&
            (!exact_weight || actual_weight == weight)) {
            return builder_append(b, paths[i], index, (int)role->family, weight, group, role->script);
        }
    }
    return USH_OK;
}

ush_status ush_fonts_discover(const ush_font_discover_config *cfg, ush_font_set *out) {
    if (out == NULL) {
        return USH_ERR_INVALID_ARG;
    }

    FT_Library ft = NULL;
    if (FT_Init_FreeType(&ft) != 0) {
        return USH_ERR_UNAVAILABLE;
    }
#if defined(USH_HAVE_FONTCONFIG) && USH_HAVE_FONTCONFIG
    FcConfig *fc = cfg == NULL || !cfg->skip_fontconfig ? FcInitLoadConfigAndFonts() : NULL;
#endif
    int group = cfg != NULL ? cfg->group : 0;
    font_builder b = {0};
    size_t sans_regular = SIZE_MAX;
    ush_status status = USH_OK;
    static const int weights[] = {400, 700, 300, 500, 600, 800};
    for (size_t r = 0U; status == USH_OK && r < sizeof font_roles / sizeof font_roles[0]; r++) {
        const font_role *role = &font_roles[r];
        size_t first_face = b.count;
        size_t nweights = role->bold[0] != NULL ? sizeof weights / sizeof weights[0] : 1U;
        for (size_t w = 0U; status == USH_OK && w < nweights; w++) {
            int weight = weights[w];
            bool exact_weight = w >= 2U;
            bool found_family = false;
            size_t before = b.count;
            if (role->family == USH_FONT_FAMILY_SANS && cfg != NULL && weight != 700) {
                status = append_paths(&b, ft, role, &cfg->sans_override_path, 1U, weight, group, exact_weight);
            }
#if defined(USH_HAVE_FONTCONFIG) && USH_HAVE_FONTCONFIG
            if (fc != NULL && status == USH_OK && before == b.count) {
                const char *family = role->query;
                if (cfg != NULL && role->family == USH_FONT_FAMILY_SANS && cfg->sans_family != NULL) {
                    family = cfg->sans_family;
                } else if (cfg != NULL && role->family == USH_FONT_FAMILY_MONO && cfg->mono_family != NULL) {
                    family = cfg->mono_family;
                }
                status = append_fontconfig(&b, ft, fc, role, family, weight, group, exact_weight, &found_family);
            }
#endif
            if (status == USH_OK && before == b.count && !found_family) {
                const char *const *paths = weight == 700 ? role->bold : role->regular;
                status = append_paths(&b, ft, role, paths, FALLBACK_PATHS, weight, group, exact_weight);
            }
            if (status == USH_OK && before == b.count && role->script == USH_SCRIPT_BASE && !exact_weight) {
                size_t fallback = first_face < before ? first_face : sans_regular;
                if (fallback != SIZE_MAX) {
                    const umber_face *face = &b.faces[fallback];
                    status =
                        builder_append(&b, face->path, face->index, (int)role->family, weight, group, role->script);
                }
            }
            if (role->family == USH_FONT_FAMILY_SANS && weight == 400 && b.count > before) {
                sans_regular = before;
            }
        }
    }
#if defined(USH_HAVE_FONTCONFIG) && USH_HAVE_FONTCONFIG
    if (fc != NULL) {
        FcConfigDestroy(fc);
    }
#endif
    (void)FT_Done_FreeType(ft);
    if (status != USH_OK) {
        builder_deinit(&b);
        return status;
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
