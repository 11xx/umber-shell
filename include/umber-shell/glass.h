/* Glass that the compositor draws beneath a transparent surface (umber_glass_v1).
 * Shared by layer.h surfaces and host.h windows; without support an application paints its own background. */
#ifndef UMBER_SHELL_GLASS_H
#define UMBER_SHELL_GLASS_H

#include <umber-shell/common.h>

#include <stdint.h>
#include <umber.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    USH_GLASS_MAX_MATERIALS = 4,
    USH_GLASS_MAX_SHAPES = 32,
};

/* OPTICS is an umber material with lengths in logical units. The compositor lights it with umber's
 * default studio around each shape; emission, fallback colour and the fourth absorption are unused. */
typedef struct ush_glass_material {
    umber_material optics;
    float clear_rim; /* width over which frost and tint fade in from the outline; 0 frosts evenly */
    float clear_tint; /* share of the tint left at the outline of a clear rim, 0 to 1 */
} ush_glass_material;

/* A rounded box in logical surface coordinates, drawn only within the surface. */
typedef struct ush_glass_shape {
    float x, y, width, height;
    float radii[4]; /* top-left, top-right, bottom-right, bottom-left */
    uint32_t material; /* index into ush_glass.materials */
} ush_glass_shape;

/* Everything one surface asks for. Borrowed for the duration of a call. */
typedef struct ush_glass {
    const ush_glass_material *materials;
    uint32_t material_count;
    const ush_glass_shape *shapes;
    uint32_t shape_count;
} ush_glass;

/* Fully transmissive, without studio light, frosted and tinted evenly. */
ush_glass_material ush_glass_material_default(void);

#ifdef __cplusplus
}
#endif

#endif
