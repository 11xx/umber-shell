#define _GNU_SOURCE

#include "ush_layer_internal.h"

#include <errno.h>
#include <limits.h>
#include <math.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#if defined(__GLIBC__)
#include <malloc.h>
#endif

enum {
    USH_CPU_MAX_SLOTS = 3,
    USH_CPU_MAX_DAMAGE = 16,
    USH_CPU_HISTORY_LEN = 4,
    USH_CPU_MAX_DIM = 16384,
};

typedef struct ush_cpu_slot {
    ush_layer_cpu_target *owner;
    void *wl_buffer;
    uint8_t *pixels;
    size_t byte_size;
    size_t stride;
    uint32_t width;
    uint32_t height;
    umber_cpu_format format;
    uint64_t frame_seq;
    bool busy;
    struct ush_cpu_slot *next;
} ush_cpu_slot;

typedef struct ush_cpu_damage_list {
    umber_cpu_rect rects[USH_CPU_MAX_DAMAGE];
    uint32_t count;
    bool full;
} ush_cpu_damage_list;

typedef struct ush_cpu_cmd_snap {
    umber_kind kind;
    float x;
    float y;
    float w;
    float h;
    float radii[4];
    float p[4];
    uint32_t colour;
    uint32_t colour2;
    uint32_t ref;
    uint32_t text_len;
    uint64_t text_hash;
    uint64_t fallback_sig;
    size_t text_off;
    uint32_t glass_reads; /* glass shows the commands before this index; 0 for anything else */
    int32_t clip[4];
    bool has_clip;
    umber_cpu_rect bbox;
} ush_cpu_cmd_snap;

typedef struct ush_cpu_frame_snap {
    ush_cpu_cmd_snap *cmds;
    uint32_t count;
    uint32_t cap;
    char *text;
    size_t text_len;
    size_t text_cap;
    uint8_t *mats;
    size_t mats_bytes;
    uint8_t *pls;
    size_t pls_bytes;
    uint8_t *lenses;
    size_t lenses_bytes;
    uint8_t *studio;
    size_t studio_bytes;
    uint32_t clear;
} ush_cpu_frame_snap;

typedef struct ush_cpu_owned_face {
    char *path;
    uint8_t *data;
    size_t size;
    long index;
    int weight;
    int family;
    int group;
} ush_cpu_owned_face;

struct ush_layer_cpu_target {
    struct ush_layer_cpu_target *next_on_surface;
    ush_layer_surface *surface;
    ush_layer *layer;
    ush_wl_buffer_cb buffer_cb;

    bool transparent;
    bool text_quarter;
    uint32_t scale_override;
    uint32_t active_scale_num;
    uint32_t logical_w;
    uint32_t logical_h;
    uint32_t pixel_w;
    uint32_t pixel_h;
    bool shed;

    umber_cpu *cpu;
    umber *measure_core;
    ush_cpu_owned_face *owned_faces;
    umber_face *face_views;
    int face_count;

    ush_cpu_slot *slots[USH_CPU_MAX_SLOTS];
    ush_cpu_slot *retired_head;

    uint64_t frame_seq;
    ush_cpu_damage_list history[USH_CPU_HISTORY_LEN];
    uint64_t history_seq[USH_CPU_HISTORY_LEN];
    bool has_prev_frame;
    ush_cpu_frame_snap prev;
    ush_cpu_frame_snap curr;
    ush_layer_cpu_stats stats;

    ush_layer_capture *backdrop_cap;
    ush_layer_capture_fn backdrop_cb;
    void *backdrop_user_data;
    ush_layer_capture_state backdrop_state;
    ush_layer_capture_protocol backdrop_protocol;
};

static void on_cpu_buffer_release(void *data, void *buffer) {
    (void)buffer;
    ush_cpu_slot *slot = data;
    slot->busy = false;
    if (slot->owner != NULL) {
        slot->owner->stats.buffers_released++;
    }
}

static void update_slot_counts(ush_layer_cpu_target *t) {
    uint32_t active = 0U;
    for (int i = 0; i < USH_CPU_MAX_SLOTS; i++) {
        if (t->slots[i] != NULL) {
            active++;
        }
    }
    uint32_t retired = 0U;
    for (ush_cpu_slot *s = t->retired_head; s != NULL; s = s->next) {
        retired++;
    }
    t->stats.active_slots = active;
    t->stats.retired_slots = retired;
}

static void slot_destroy(const ush_layer *layer, ush_cpu_slot *slot) {
    if (slot == NULL) {
        return;
    }
    if (slot->wl_buffer != NULL && layer != NULL) {
        (void)layer->wl.proxy_marshal_flags(slot->wl_buffer, USH_WL_BUFFER_DESTROY, NULL, 1U,
                                            USH_WL_MARSHAL_FLAG_DESTROY);
    }
    if (slot->pixels != NULL && slot->byte_size > 0U) {
        (void)munmap(slot->pixels, slot->byte_size);
    }
    free(slot);
}

static void reap_retired_slots(ush_layer_cpu_target *t) {
    ush_cpu_slot **pp = &t->retired_head;
    while (*pp != NULL) {
        ush_cpu_slot *cur = *pp;
        if (!cur->busy) {
            *pp = cur->next;
            slot_destroy(t->layer, cur);
        } else {
            pp = &cur->next;
        }
    }
    update_slot_counts(t);
}

static void destroy_all_slots(ush_layer_cpu_target *t) {
    for (int i = 0; i < USH_CPU_MAX_SLOTS; i++) {
        slot_destroy(t->layer, t->slots[i]);
        t->slots[i] = NULL;
    }
    while (t->retired_head != NULL) {
        ush_cpu_slot *cur = t->retired_head;
        t->retired_head = cur->next;
        slot_destroy(t->layer, cur);
    }
    update_slot_counts(t);
}

static void frame_snap_free(ush_cpu_frame_snap *s) {
    free(s->cmds);
    free(s->text);
    free(s->mats);
    free(s->pls);
    free(s->lenses);
    free(s->studio);
    *s = (ush_cpu_frame_snap){0};
}

static void invalidate_frame_state(ush_layer_cpu_target *t) {
    t->has_prev_frame = false;
    for (int i = 0; i < USH_CPU_MAX_SLOTS; i++) {
        if (t->slots[i] != NULL) {
            t->slots[i]->frame_seq = 0U;
        }
    }
    for (int i = 0; i < USH_CPU_HISTORY_LEN; i++) {
        t->history_seq[i] = 0U;
        t->history[i] = (ush_cpu_damage_list){0};
    }
}

static void link_to_surface(ush_layer_cpu_target *t, ush_layer_surface *surface) {
    t->surface = surface;
    t->layer = surface != NULL ? surface->layer : NULL;
    if (surface != NULL) {
        t->next_on_surface = surface->cpu_targets;
        surface->cpu_targets = t;
    }
}

static void unlink_from_surface(ush_layer_cpu_target *t) {
    if (t->surface == NULL) {
        return;
    }
    for (ush_layer_cpu_target **pp = &t->surface->cpu_targets; *pp != NULL; pp = &(*pp)->next_on_surface) {
        if (*pp == t) {
            *pp = t->next_on_surface;
            break;
        }
    }
    t->next_on_surface = NULL;
    t->surface = NULL;
}

static void drop_backdrop_state(ush_layer_cpu_target *t) {
    if (t->backdrop_cap != NULL) {
        ush_layer_capture_close(t->backdrop_cap);
        t->backdrop_cap = NULL;
    }
    t->backdrop_cb = NULL;
    t->backdrop_user_data = NULL;
    t->backdrop_state = USH_LAYER_CAPTURE_IDLE;
    t->backdrop_protocol = USH_LAYER_CAPTURE_NONE;
    if (t->cpu != NULL) {
        (void)umber_cpu_set_backdrop(t->cpu, NULL);
    }
}

void ush_layer_internal_detach_cpu_targets(ush_layer_surface *surface) {
    if (surface == NULL) {
        return;
    }
    while (surface->cpu_targets != NULL) {
        ush_layer_cpu_target *t = surface->cpu_targets;
        surface->cpu_targets = t->next_on_surface;
        t->next_on_surface = NULL;
        drop_backdrop_state(t);
        destroy_all_slots(t);
        invalidate_frame_state(t);
        t->surface = NULL;
        t->layer = NULL;
    }
}

static void free_owned_faces(ush_layer_cpu_target *t) {
    if (t->owned_faces != NULL) {
        for (int i = 0; i < t->face_count; i++) {
            free(t->owned_faces[i].path);
            free(t->owned_faces[i].data);
        }
        free(t->owned_faces);
        t->owned_faces = NULL;
    }
    free(t->face_views);
    t->face_views = NULL;
    t->face_count = 0;
}

static ush_status copy_faces(ush_layer_cpu_target *t, const umber_face *faces, int count) {
    if (count < 0 || (count > 0 && faces == NULL)) {
        return USH_ERR_INVALID_ARG;
    }
    if (count == 0) {
        return USH_OK;
    }
    if (count > UMBER_MAX_FACES) {
        count = UMBER_MAX_FACES;
    }
    t->owned_faces = calloc((size_t)count, sizeof *t->owned_faces);
    t->face_views = calloc((size_t)count, sizeof *t->face_views);
    if (t->owned_faces == NULL || t->face_views == NULL) {
        free_owned_faces(t);
        return USH_ERR_NO_MEMORY;
    }
    t->face_count = count;
    for (int i = 0; i < count; i++) {
        ush_cpu_owned_face *dst = &t->owned_faces[i];
        dst->index = faces[i].index;
        dst->weight = faces[i].weight;
        dst->family = faces[i].family;
        dst->group = faces[i].group;
        if (faces[i].path != NULL) {
            size_t len = strlen(faces[i].path);
            dst->path = malloc(len + 1U);
            if (dst->path == NULL) {
                free_owned_faces(t);
                return USH_ERR_NO_MEMORY;
            }
            memcpy(dst->path, faces[i].path, len + 1U);
        } else if (faces[i].data != NULL && faces[i].size > 0U) {
            dst->data = malloc(faces[i].size);
            if (dst->data == NULL) {
                free_owned_faces(t);
                return USH_ERR_NO_MEMORY;
            }
            memcpy(dst->data, faces[i].data, faces[i].size);
            dst->size = faces[i].size;
        }
        t->face_views[i] = (umber_face){
            .path = dst->path,
            .data = dst->data,
            .size = dst->size,
            .index = dst->index,
            .weight = dst->weight,
            .family = dst->family,
            .group = dst->group,
        };
    }
    return USH_OK;
}

static ush_status open_rasterizer_and_measure(ush_layer_cpu_target *t) {
    const umber_face *faces = t->face_count > 0 ? t->face_views : NULL;
    char why[256] = "";
    umber_cpu *cpu = umber_cpu_open(faces, t->face_count, why, sizeof why);
    if (cpu == NULL && faces != NULL) {
        cpu = umber_cpu_open(NULL, 0, why, sizeof why);
    }
    if (cpu == NULL) {
        return USH_ERR_IO;
    }
    umber *measure = umber_open(NULL, faces, t->face_count, why, sizeof why);
    if (measure == NULL && faces != NULL) {
        measure = umber_open(NULL, NULL, 0, why, sizeof why);
    }
    if (measure == NULL) {
        umber_cpu_close(cpu);
        return USH_ERR_IO;
    }
    if (t->text_quarter) {
        umber_cpu_set_text_quarter(cpu, true);
        umber_set_text_quarter(measure, true);
    }
    t->cpu = cpu;
    t->measure_core = measure;
    t->shed = false;
    t->stats.shed = false;
    return USH_OK;
}

static ush_cpu_slot *slot_create(ush_layer_cpu_target *t, uint32_t w, uint32_t h, umber_cpu_format fmt) {
    if (t->layer == NULL || t->layer->shm == NULL || w == 0U || h == 0U || w > (uint32_t)USH_CPU_MAX_DIM ||
        h > (uint32_t)USH_CPU_MAX_DIM) {
        return NULL;
    }
    uint64_t stride64 = (uint64_t)w * 4U;
    uint64_t size64 = stride64 * (uint64_t)h;
    if (size64 == 0U || size64 > (uint64_t)INT32_MAX) {
        return NULL;
    }
    int fd = memfd_create("ush-layer-cpu", MFD_CLOEXEC);
    if (fd < 0) {
        return NULL;
    }
    if (ftruncate(fd, (off_t)size64) < 0) {
        close(fd);
        return NULL;
    }
    void *mapped = mmap(NULL, (size_t)size64, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (mapped == MAP_FAILED) {
        close(fd);
        return NULL;
    }
    const ush_wl_api *wl = &t->layer->wl;
    void *pool = wl->proxy_marshal_flags(t->layer->shm, USH_WL_SHM_CREATE_POOL, wl->shm_pool_iface, 1U, 0U, NULL, fd,
                                         (int32_t)size64);
    close(fd);
    if (pool == NULL) {
        (void)munmap(mapped, (size_t)size64);
        return NULL;
    }
    uint32_t wl_fmt =
        fmt == UMBER_CPU_FORMAT_XRGB8888 ? (uint32_t)USH_WL_SHM_FORMAT_XRGB8888 : (uint32_t)USH_WL_SHM_FORMAT_ARGB8888;
    void *buf = wl->proxy_marshal_flags(pool, USH_WL_SHM_POOL_CREATE_BUFFER, wl->buffer_iface, 1U, 0U, NULL, 0,
                                        (int32_t)w, (int32_t)h, (int32_t)stride64, wl_fmt);
    (void)wl->proxy_marshal_flags(pool, USH_WL_SHM_POOL_DESTROY, NULL, 1U, USH_WL_MARSHAL_FLAG_DESTROY);
    if (buf == NULL) {
        (void)munmap(mapped, (size_t)size64);
        return NULL;
    }
    ush_cpu_slot *slot = calloc(1U, sizeof *slot);
    if (slot == NULL) {
        (void)wl->proxy_marshal_flags(buf, USH_WL_BUFFER_DESTROY, NULL, 1U, USH_WL_MARSHAL_FLAG_DESTROY);
        (void)munmap(mapped, (size_t)size64);
        return NULL;
    }
    slot->owner = t;
    slot->wl_buffer = buf;
    slot->pixels = mapped;
    slot->byte_size = (size_t)size64;
    slot->stride = (size_t)stride64;
    slot->width = w;
    slot->height = h;
    slot->format = fmt;
    if (ush_layer_internal_add_listener(wl, buf, &t->buffer_cb, slot) < 0) {
        slot_destroy(t->layer, slot);
        return NULL;
    }
    t->stats.buffers_created++;
    return slot;
}

static ush_cpu_slot *acquire_slot(ush_layer_cpu_target *t, uint32_t w, uint32_t h, umber_cpu_format fmt) {
    reap_retired_slots(t);
    int best_reuse = -1;
    for (int i = 0; i < USH_CPU_MAX_SLOTS; i++) {
        ush_cpu_slot *cur = t->slots[i];
        if (cur != NULL && !cur->busy && cur->width == w && cur->height == h && cur->format == fmt) {
            if (best_reuse < 0 || cur->frame_seq > t->slots[best_reuse]->frame_seq) {
                best_reuse = i;
            }
        }
    }
    if (best_reuse >= 0) {
        t->stats.buffers_reused++;
        update_slot_counts(t);
        return t->slots[best_reuse];
    }
    for (int i = 0; i < USH_CPU_MAX_SLOTS; i++) {
        ush_cpu_slot *cur = t->slots[i];
        if (cur == NULL || !cur->busy) {
            slot_destroy(t->layer, cur);
            t->slots[i] = slot_create(t, w, h, fmt);
            update_slot_counts(t);
            return t->slots[i];
        }
    }
    int oldest = 0;
    for (int i = 1; i < USH_CPU_MAX_SLOTS; i++) {
        if (t->slots[i]->frame_seq < t->slots[oldest]->frame_seq) {
            oldest = i;
        }
    }
    ush_cpu_slot *old = t->slots[oldest];
    old->next = t->retired_head;
    t->retired_head = old;
    t->slots[oldest] = slot_create(t, w, h, fmt);
    update_slot_counts(t);
    return t->slots[oldest];
}

static bool clamp_rect(umber_cpu_rect in, uint32_t pw, uint32_t ph, umber_cpu_rect *out) {
    if (in.w <= 0 || in.h <= 0) {
        return false;
    }
    int64_t x0 = (int64_t)in.x;
    int64_t y0 = (int64_t)in.y;
    int64_t x1 = x0 + (int64_t)in.w;
    int64_t y1 = y0 + (int64_t)in.h;
    if (x1 <= 0 || y1 <= 0 || x0 >= (int64_t)pw || y0 >= (int64_t)ph) {
        return false;
    }
    if (x0 < 0) {
        x0 = 0;
    }
    if (y0 < 0) {
        y0 = 0;
    }
    if (x1 > (int64_t)pw) {
        x1 = (int64_t)pw;
    }
    if (y1 > (int64_t)ph) {
        y1 = (int64_t)ph;
    }
    if (x0 >= x1 || y0 >= y1) {
        return false;
    }
    *out = (umber_cpu_rect){.x = (int32_t)x0, .y = (int32_t)y0, .w = (int32_t)(x1 - x0), .h = (int32_t)(y1 - y0)};
    return true;
}

static umber_cpu_rect rect_union(umber_cpu_rect a, umber_cpu_rect b) {
    int64_t x0 = a.x < b.x ? a.x : b.x;
    int64_t y0 = a.y < b.y ? a.y : b.y;
    int64_t ax1 = (int64_t)a.x + (int64_t)a.w;
    int64_t ay1 = (int64_t)a.y + (int64_t)a.h;
    int64_t bx1 = (int64_t)b.x + (int64_t)b.w;
    int64_t by1 = (int64_t)b.y + (int64_t)b.h;
    int64_t x1 = ax1 > bx1 ? ax1 : bx1;
    int64_t y1 = ay1 > by1 ? ay1 : by1;
    return (umber_cpu_rect){.x = (int32_t)x0, .y = (int32_t)y0, .w = (int32_t)(x1 - x0), .h = (int32_t)(y1 - y0)};
}

static bool rect_touches(umber_cpu_rect a, umber_cpu_rect b) {
    int64_t ax1 = (int64_t)a.x + (int64_t)a.w;
    int64_t ay1 = (int64_t)a.y + (int64_t)a.h;
    int64_t bx1 = (int64_t)b.x + (int64_t)b.w;
    int64_t by1 = (int64_t)b.y + (int64_t)b.h;
    return (int64_t)a.x <= bx1 && (int64_t)b.x <= ax1 && (int64_t)a.y <= by1 && (int64_t)b.y <= ay1;
}

static uint64_t rect_area(umber_cpu_rect r) {
    return (r.w > 0 && r.h > 0) ? (uint64_t)r.w * (uint64_t)r.h : 0U;
}

static void damage_add_rect(ush_cpu_damage_list *list, umber_cpu_rect raw, uint32_t pw, uint32_t ph) {
    if (list->full) {
        return;
    }
    umber_cpu_rect r = {0};
    if (!clamp_rect(raw, pw, ph, &r)) {
        return;
    }
    bool merged = true;
    while (merged) {
        merged = false;
        for (uint32_t i = 0U; i < list->count; i++) {
            if (rect_touches(list->rects[i], r)) {
                r = rect_union(list->rects[i], r);
                list->rects[i] = list->rects[list->count - 1U];
                list->count--;
                merged = true;
                break;
            }
        }
    }
    if (list->count < (uint32_t)USH_CPU_MAX_DAMAGE) {
        list->rects[list->count++] = r;
    } else {
        uint32_t best_i = 0U;
        uint64_t best_cost = UINT64_MAX;
        for (uint32_t i = 0U; i < list->count; i++) {
            umber_cpu_rect u = rect_union(list->rects[i], r);
            uint64_t cost = rect_area(u) - rect_area(list->rects[i]);
            if (cost < best_cost) {
                best_cost = cost;
                best_i = i;
            }
        }
        list->rects[best_i] = rect_union(list->rects[best_i], r);
    }
    uint64_t total = 0U;
    for (uint32_t i = 0U; i < list->count; i++) {
        total += rect_area(list->rects[i]);
    }
    uint64_t full_area = (uint64_t)pw * (uint64_t)ph;
    if (full_area > 0U && total * 4U >= full_area * 3U) {
        list->full = true;
        list->count = 0U;
    }
}

static uint64_t fnv1a_bytes(const char *s, size_t n) {
    uint64_t h = UINT64_C(14695981039346656037);
    for (size_t i = 0U; i < n; i++) {
        h ^= (uint64_t)(unsigned char)s[i];
        h *= UINT64_C(1099511628211);
    }
    return h;
}

static umber_cpu_rect compute_cmd_bbox(const umber_command *cmd, bool has_clip, const int32_t clip[4],
                                       bool text_quarter, uint32_t pw, uint32_t ph) {
    umber_cpu_rect full = {.x = 0, .y = 0, .w = (int32_t)pw, .h = (int32_t)ph};
    umber_cpu_rect empty = {0};
    if (cmd->kind == UMBER_LENS || cmd->kind == UMBER_TURN) {
        return full;
    }
    if (!isfinite(cmd->x) || !isfinite(cmd->y) || !isfinite(cmd->w) || !isfinite(cmd->h)) {
        return empty;
    }
    double fx0 = (double)cmd->x - 1.0;
    double fy0 = (double)cmd->y - 1.0;
    double fx1 = (double)cmd->x + (double)cmd->w + 1.0;
    double fy1 = (double)cmd->y + (double)cmd->h + 1.0;
    if (cmd->kind == UMBER_SHADOW) {
        float blur = isfinite(cmd->p[0]) && cmd->p[0] > 0.0f ? cmd->p[0] : 1.0f;
        double pad = ceil((double)blur * 0.5 * 2.5) + 1.0;
        fx0 = (double)cmd->x - pad;
        fy0 = (double)cmd->y - pad;
        fx1 = (double)cmd->x + (double)cmd->w + pad;
        fy1 = (double)cmd->y + (double)cmd->h + pad;
    } else if (cmd->kind == UMBER_TEXT) {
        if (cmd->text == NULL || cmd->length == 0U) {
            return empty;
        }
        if (text_quarter) {
            double px = isfinite(cmd->p[0]) ? fmin(fmax((double)cmd->p[0], 6.0), 256.0) : 14.0;
            double pad_y = px * 2.0 + 4.0;
            fx0 = 0.0;
            fx1 = (double)pw;
            fy0 = (double)cmd->y - pad_y;
            fy1 = (double)cmd->y + (double)cmd->h + pad_y;
        }
    } else if (cmd->w <= 0.0f || cmd->h <= 0.0f) {
        return empty;
    }
    int64_t x0 = (int64_t)floor(fx0);
    int64_t y0 = (int64_t)floor(fy0);
    int64_t x1 = (int64_t)ceil(fx1);
    int64_t y1 = (int64_t)ceil(fy1);
    if (has_clip) {
        int64_t cx0 = (int64_t)clip[0];
        int64_t cy0 = (int64_t)clip[1];
        int64_t cx1 = cx0 + (int64_t)clip[2];
        int64_t cy1 = cy0 + (int64_t)clip[3];
        if (cx0 > x0) {
            x0 = cx0;
        }
        if (cy0 > y0) {
            y0 = cy0;
        }
        if (cx1 < x1) {
            x1 = cx1;
        }
        if (cy1 < y1) {
            y1 = cy1;
        }
    }
    if (x0 < 0) {
        x0 = 0;
    }
    if (y0 < 0) {
        y0 = 0;
    }
    if (x1 > (int64_t)pw) {
        x1 = (int64_t)pw;
    }
    if (y1 > (int64_t)ph) {
        y1 = (int64_t)ph;
    }
    if (x0 >= x1 || y0 >= y1) {
        return empty;
    }
    return (umber_cpu_rect){.x = (int32_t)x0, .y = (int32_t)y0, .w = (int32_t)(x1 - x0), .h = (int32_t)(y1 - y0)};
}

static bool copy_aux_blob(uint8_t **dst, size_t *dst_bytes, const void *src, size_t bytes) {
    if (bytes > 0U) {
        uint8_t *buf = realloc(*dst, bytes);
        if (buf == NULL) {
            return false;
        }
        memcpy(buf, src, bytes);
        *dst = buf;
    }
    *dst_bytes = bytes;
    return true;
}

static bool snapshot_aux_tables(ush_cpu_frame_snap *dst, const umber_frame *frame) {
    size_t mbytes = (frame->materials != NULL && frame->material_count > 0U)
                        ? (size_t)frame->material_count * sizeof(umber_material)
                        : 0U;
    size_t pbytes = (frame->placements != NULL && frame->placement_count > 0U)
                        ? (size_t)frame->placement_count * sizeof(umber_material_placement)
                        : 0U;
    size_t lbytes =
        (frame->lenses != NULL && frame->lens_count > 0U) ? (size_t)frame->lens_count * sizeof(umber_lens) : 0U;
    size_t sbytes = frame->studio != NULL ? sizeof(umber_studio) : 0U;
    return copy_aux_blob(&dst->mats, &dst->mats_bytes, frame->materials, mbytes) &&
           copy_aux_blob(&dst->pls, &dst->pls_bytes, frame->placements, pbytes) &&
           copy_aux_blob(&dst->lenses, &dst->lenses_bytes, frame->lenses, lbytes) &&
           copy_aux_blob(&dst->studio, &dst->studio_bytes, frame->studio, sbytes);
}

static void mark_fallbacks_and_glass(ush_cpu_frame_snap *dst, const umber_frame *frame) {
    for (uint32_t i = 0U; i < frame->count; i++) {
        const umber_command *cmd = &frame->commands[i];
        uint32_t fb = 0U;
        if (cmd->kind == UMBER_MATERIAL && frame->placements != NULL && cmd->ref < frame->placement_count) {
            const umber_material_placement *pl = &frame->placements[cmd->ref];
            fb = pl->fallbacks;
            if (frame->materials != NULL && pl->material < frame->material_count) {
                float tr = frame->materials[pl->material].transmission;
                if (isfinite(tr) && tr > 0.0f) {
                    dst->cmds[i].glass_reads = pl->backdrop;
                }
            }
        } else if (cmd->kind == UMBER_LENS && frame->lenses != NULL && cmd->ref < frame->lens_count) {
            fb = frame->lenses[cmd->ref].fallbacks;
            dst->cmds[i].glass_reads = frame->lenses[cmd->ref].backdrop;
        }
        if (fb == 0U) {
            continue;
        }
        uint32_t rem = frame->count - i - 1U;
        uint32_t end = fb >= rem ? frame->count : i + 1U + fb;
        uint64_t tag = (((uint64_t)cmd->kind << 32) | (uint64_t)cmd->ref) ^ UINT64_C(0x9E3779B97F4A7C15);
        tag ^= dst->cmds[i].fallback_sig * UINT64_C(0xBF58476D1CE4E5B9);
        for (uint32_t j = i + 1U; j < end; j++) {
            uint64_t sig = dst->cmds[j].fallback_sig * UINT64_C(0x100000001B3) ^ tag;
            dst->cmds[j].fallback_sig = sig == 0U ? 1U : sig;
        }
    }
}

static bool build_frame_snapshot(ush_cpu_frame_snap *dst, const umber_frame *frame, bool text_quarter, uint32_t pw,
                                 uint32_t ph) {
    dst->count = 0U;
    dst->text_len = 0U;
    dst->clear = frame->clear;
    if (!snapshot_aux_tables(dst, frame)) {
        return false;
    }
    if (frame->count > dst->cap) {
        ush_cpu_cmd_snap *grown = realloc(dst->cmds, (size_t)frame->count * sizeof *grown);
        if (grown == NULL) {
            return false;
        }
        dst->cmds = grown;
        dst->cap = frame->count;
    }
    for (uint32_t i = 0U; i < frame->count; i++) {
        const umber_command *cmd = &frame->commands[i];
        ush_cpu_cmd_snap *s = &dst->cmds[i];
        *s = (ush_cpu_cmd_snap){
            .kind = cmd->kind,
            .x = cmd->x,
            .y = cmd->y,
            .w = cmd->w,
            .h = cmd->h,
            .colour = cmd->colour,
            .colour2 = cmd->colour2,
            .ref = cmd->ref,
        };
        memcpy(s->radii, cmd->radii, sizeof s->radii);
        memcpy(s->p, cmd->p, sizeof s->p);
        if (cmd->clip > 0U && frame->clips != NULL && (uint32_t)cmd->clip <= frame->clip_count) {
            s->has_clip = true;
            memcpy(s->clip, &frame->clips[(size_t)(cmd->clip - 1U) * 4U], sizeof s->clip);
        }
        if (cmd->kind == UMBER_TEXT && cmd->text != NULL && cmd->length > 0U) {
            size_t need = dst->text_len + (size_t)cmd->length;
            if (need > dst->text_cap) {
                size_t ncap = dst->text_cap == 0U ? 1024U : dst->text_cap;
                while (ncap < need) {
                    ncap *= 2U;
                }
                char *gt = realloc(dst->text, ncap);
                if (gt == NULL) {
                    return false;
                }
                dst->text = gt;
                dst->text_cap = ncap;
            }
            s->text_off = dst->text_len;
            s->text_len = cmd->length;
            s->text_hash = fnv1a_bytes(cmd->text, (size_t)cmd->length);
            memcpy(dst->text + dst->text_len, cmd->text, (size_t)cmd->length);
            dst->text_len = need;
        }
        s->bbox = compute_cmd_bbox(cmd, s->has_clip, s->clip, text_quarter, pw, ph);
    }
    mark_fallbacks_and_glass(dst, frame);
    dst->count = frame->count;
    return true;
}

static bool cmd_snap_equal(const ush_cpu_frame_snap *pa, const ush_cpu_cmd_snap *a, const ush_cpu_frame_snap *pb,
                           const ush_cpu_cmd_snap *b) {
    if (a->kind != b->kind || a->colour != b->colour || a->colour2 != b->colour2 || a->ref != b->ref ||
        a->has_clip != b->has_clip || a->text_len != b->text_len || a->text_hash != b->text_hash ||
        a->fallback_sig != b->fallback_sig) {
        return false;
    }
    if (memcmp(&a->x, &b->x, sizeof a->x) != 0 || memcmp(&a->y, &b->y, sizeof a->y) != 0 ||
        memcmp(&a->w, &b->w, sizeof a->w) != 0 || memcmp(&a->h, &b->h, sizeof a->h) != 0 ||
        memcmp(a->radii, b->radii, sizeof a->radii) != 0 || memcmp(a->p, b->p, sizeof a->p) != 0) {
        return false;
    }
    if (a->has_clip && memcmp(a->clip, b->clip, sizeof a->clip) != 0) {
        return false;
    }
    if (a->text_len > 0U && memcmp(pa->text + a->text_off, pb->text + b->text_off, (size_t)a->text_len) != 0) {
        return false;
    }
    return true;
}

static uint64_t cpu_now_ns(void) {
    struct timespec ts = {0};
    (void)clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * UINT64_C(1000000000) + (uint64_t)ts.tv_nsec;
}

/* Glass shows what lies beneath it, so a change from command FIRST on also changes every glass that reads it.
 * Such glass counts as redrawn whole: how far it bends is the renderer's business. */
static void damage_glass_over(const ush_cpu_frame_snap *curr, uint32_t first, uint32_t pw, uint32_t ph,
                              ush_cpu_damage_list *out) {
    for (uint32_t i = 0U; i < curr->count && out->count > 0U; i++) {
        if (curr->cmds[i].glass_reads > first) {
            damage_add_rect(out, curr->cmds[i].bbox, pw, ph);
        }
    }
}

static void diff_frame_snaps(const ush_cpu_frame_snap *prev, const ush_cpu_frame_snap *curr, uint32_t pw, uint32_t ph,
                             ush_cpu_damage_list *out) {
    *out = (ush_cpu_damage_list){0};
    if (prev->clear != curr->clear || prev->mats_bytes != curr->mats_bytes || prev->pls_bytes != curr->pls_bytes ||
        prev->lenses_bytes != curr->lenses_bytes || prev->studio_bytes != curr->studio_bytes ||
        (prev->mats_bytes > 0U && memcmp(prev->mats, curr->mats, prev->mats_bytes) != 0) ||
        (prev->pls_bytes > 0U && memcmp(prev->pls, curr->pls, prev->pls_bytes) != 0) ||
        (prev->lenses_bytes > 0U && memcmp(prev->lenses, curr->lenses, prev->lenses_bytes) != 0) ||
        (prev->studio_bytes > 0U && memcmp(prev->studio, curr->studio, prev->studio_bytes) != 0)) {
        out->full = true;
        return;
    }
    uint32_t p = 0U;
    uint32_t c = 0U;
    uint32_t pe = prev->count;
    uint32_t ce = curr->count;
    while (p < pe && c < ce && cmd_snap_equal(prev, &prev->cmds[p], curr, &curr->cmds[c])) {
        p++;
        c++;
    }
    const uint32_t first = c;
    while (pe > p && ce > c && cmd_snap_equal(prev, &prev->cmds[pe - 1U], curr, &curr->cmds[ce - 1U])) {
        pe--;
        ce--;
    }
    enum { RESYNC_MAX = 16 };
    while (p < pe && c < ce) {
        if (cmd_snap_equal(prev, &prev->cmds[p], curr, &curr->cmds[c])) {
            p++;
            c++;
            continue;
        }
        uint32_t ins = 0U;
        uint32_t del = 0U;
        for (uint32_t d = 1U; d <= (uint32_t)RESYNC_MAX; d++) {
            if (c + d < ce && cmd_snap_equal(prev, &prev->cmds[p], curr, &curr->cmds[c + d])) {
                ins = d;
                break;
            }
            if (p + d < pe && cmd_snap_equal(prev, &prev->cmds[p + d], curr, &curr->cmds[c])) {
                del = d;
                break;
            }
        }
        if (ins > 0U) {
            for (uint32_t k = 0U; k < ins; k++) {
                damage_add_rect(out, curr->cmds[c + k].bbox, pw, ph);
                if (out->full) {
                    return;
                }
            }
            c += ins;
        } else if (del > 0U) {
            for (uint32_t k = 0U; k < del; k++) {
                damage_add_rect(out, prev->cmds[p + k].bbox, pw, ph);
                if (out->full) {
                    return;
                }
            }
            p += del;
        } else {
            damage_add_rect(out, prev->cmds[p].bbox, pw, ph);
            damage_add_rect(out, curr->cmds[c].bbox, pw, ph);
            if (out->full) {
                return;
            }
            p++;
            c++;
        }
    }
    for (; p < pe; p++) {
        damage_add_rect(out, prev->cmds[p].bbox, pw, ph);
        if (out->full) {
            return;
        }
    }
    for (; c < ce; c++) {
        damage_add_rect(out, curr->cmds[c].bbox, pw, ph);
        if (out->full) {
            return;
        }
    }
    damage_glass_over(curr, first, pw, ph, out);
}

static void accumulate_raster_damage(const ush_layer_cpu_target *t, const ush_cpu_slot *slot,
                                     const ush_cpu_damage_list *frame_dmg, uint64_t next_seq, uint32_t pw, uint32_t ph,
                                     ush_cpu_damage_list *out) {
    *out = (ush_cpu_damage_list){0};
    if (frame_dmg->full || slot->frame_seq == 0U || next_seq <= slot->frame_seq ||
        (next_seq - slot->frame_seq) > (uint64_t)USH_CPU_HISTORY_LEN) {
        out->full = true;
        return;
    }
    for (uint64_t seq = slot->frame_seq + 1U; seq < next_seq; seq++) {
        size_t idx = (size_t)(seq % (uint64_t)USH_CPU_HISTORY_LEN);
        if (t->history_seq[idx] != seq || t->history[idx].full) {
            out->full = true;
            return;
        }
        for (uint32_t i = 0U; i < t->history[idx].count; i++) {
            damage_add_rect(out, t->history[idx].rects[i], pw, ph);
            if (out->full) {
                return;
            }
        }
    }
    for (uint32_t i = 0U; i < frame_dmg->count; i++) {
        damage_add_rect(out, frame_dmg->rects[i], pw, ph);
        if (out->full) {
            return;
        }
    }
}

static void emit_surface_damage(const ush_layer_cpu_target *t, const ush_cpu_damage_list *dmg) {
    const ush_wl_api *wl = &t->layer->wl;
    void *wl_surf = t->surface->wl_surface;
    uint32_t sver = wl->proxy_get_version(wl_surf);
    if (dmg->full) {
        if (sver >= 4U) {
            (void)wl->proxy_marshal_flags(wl_surf, USH_WL_SURFACE_DAMAGE_BUFFER, NULL, sver, 0U, 0, 0,
                                          (int32_t)t->pixel_w, (int32_t)t->pixel_h);
        } else {
            (void)wl->proxy_marshal_flags(wl_surf, USH_WL_SURFACE_DAMAGE, NULL, sver, 0U, 0, 0, (int32_t)t->logical_w,
                                          (int32_t)t->logical_h);
        }
        return;
    }
    uint32_t sn = t->active_scale_num != 0U ? t->active_scale_num : (uint32_t)USH_LAYER_SCALE_UNIT;
    for (uint32_t i = 0U; i < dmg->count; i++) {
        umber_cpu_rect r = dmg->rects[i];
        if (sver >= 4U) {
            (void)wl->proxy_marshal_flags(wl_surf, USH_WL_SURFACE_DAMAGE_BUFFER, NULL, sver, 0U, r.x, r.y, r.w, r.h);
        } else {
            int64_t lx0 = ((int64_t)r.x * (int64_t)USH_LAYER_SCALE_UNIT) / (int64_t)sn;
            int64_t ly0 = ((int64_t)r.y * (int64_t)USH_LAYER_SCALE_UNIT) / (int64_t)sn;
            int64_t lx1 =
                (((int64_t)r.x + (int64_t)r.w) * (int64_t)USH_LAYER_SCALE_UNIT + (int64_t)sn - 1) / (int64_t)sn;
            int64_t ly1 =
                (((int64_t)r.y + (int64_t)r.h) * (int64_t)USH_LAYER_SCALE_UNIT + (int64_t)sn - 1) / (int64_t)sn;
            (void)wl->proxy_marshal_flags(wl_surf, USH_WL_SURFACE_DAMAGE, NULL, sver, 0U, (int32_t)lx0, (int32_t)ly0,
                                          (int32_t)(lx1 - lx0), (int32_t)(ly1 - ly0));
        }
    }
}

static ush_status sync_surface_geometry(ush_layer_cpu_target *t, bool *out_changed) {
    uint32_t lw = 0U;
    uint32_t lh = 0U;
    ush_layer_surface_logical_size(t->surface, &lw, &lh);
    uint32_t sn = t->scale_override != 0U ? t->scale_override : ush_layer_surface_scale_num(t->surface);
    uint32_t pw = ush_layer_scale_pixels(lw, sn);
    uint32_t ph = ush_layer_scale_pixels(lh, sn);
    if (lw == 0U || lh == 0U || pw == 0U || ph == 0U) {
        return USH_ERR_INVALID_ARG;
    }
    bool changed =
        pw != t->pixel_w || ph != t->pixel_h || lw != t->logical_w || lh != t->logical_h || sn != t->active_scale_num;
    t->logical_w = lw;
    t->logical_h = lh;
    t->pixel_w = pw;
    t->pixel_h = ph;
    t->active_scale_num = sn;
    t->stats.pixel_width = pw;
    t->stats.pixel_height = ph;
    t->stats.scale_num = sn;
    if (changed) {
        invalidate_frame_state(t);
    }
    if (out_changed != NULL) {
        *out_changed = changed;
    }
    return USH_OK;
}

static uint64_t damage_list_pixels(const ush_layer_cpu_target *t, const ush_cpu_damage_list *dmg) {
    if (dmg->full) {
        return (uint64_t)t->pixel_w * (uint64_t)t->pixel_h;
    }
    uint64_t area = 0U;
    for (uint32_t i = 0U; i < dmg->count; i++) {
        area += rect_area(dmg->rects[i]);
    }
    return area;
}

static void record_damage_stats(ush_layer_cpu_target *t, const ush_cpu_damage_list *frame_dmg,
                                const ush_cpu_damage_list *raster_dmg) {
    t->stats.last_damage_count = frame_dmg->full ? 1U : frame_dmg->count;
    t->stats.last_damage_pixels = damage_list_pixels(t, frame_dmg);
    t->stats.last_raster_damage_pixels = damage_list_pixels(t, raster_dmg);
}

ush_layer_cpu_config ush_layer_cpu_config_default(void) {
    return (ush_layer_cpu_config){
        .faces = NULL,
        .face_count = 0,
        .transparent = true,
        .text_quarter = false,
        .scale_num = 0U,
    };
}

ush_status ush_layer_surface_open_cpu_target(ush_layer_surface *surface, const ush_layer_cpu_config *cfg,
                                             ush_layer_cpu_target **out_target) {
    if (surface == NULL || out_target == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    if (!ush_layer_has_shm(surface->layer)) {
        return USH_ERR_UNAVAILABLE;
    }
    ush_layer_cpu_config eff = cfg != NULL ? *cfg : ush_layer_cpu_config_default();
    if (eff.face_count < 0 || (eff.face_count > 0 && eff.faces == NULL)) {
        return USH_ERR_INVALID_ARG;
    }
    ush_layer_cpu_target *t = calloc(1U, sizeof *t);
    if (t == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    t->buffer_cb.release = on_cpu_buffer_release;
    t->transparent = eff.transparent;
    t->text_quarter = eff.text_quarter;
    t->scale_override = eff.scale_num;
    ush_status st = copy_faces(t, eff.faces, eff.face_count);
    if (st != USH_OK) {
        free(t);
        return st;
    }
    st = open_rasterizer_and_measure(t);
    if (st != USH_OK) {
        free_owned_faces(t);
        free(t);
        return st;
    }
    link_to_surface(t, surface);
    (void)sync_surface_geometry(t, NULL);
    *out_target = t;
    return USH_OK;
}

ush_status ush_layer_cpu_target_resize(ush_layer_cpu_target *target, uint32_t scale_num) {
    if (target == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    target->scale_override = scale_num;
    if (target->surface == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    bool changed = false;
    ush_status st = sync_surface_geometry(target, &changed);
    if (st != USH_OK) {
        return st;
    }
    if (changed) {
        reap_retired_slots(target);
        for (int i = 0; i < USH_CPU_MAX_SLOTS; i++) {
            ush_cpu_slot *cur = target->slots[i];
            if (cur != NULL && !cur->busy && (cur->width != target->pixel_w || cur->height != target->pixel_h)) {
                slot_destroy(target->layer, cur);
                target->slots[i] = NULL;
            }
        }
        update_slot_counts(target);
    }
    return USH_OK;
}

static ush_status compute_frame_damage(ush_layer_cpu_target *t, const umber_frame *frame, const umber_cpu_rect *damage,
                                       uint32_t damage_count, bool *out_snap_ok, ush_cpu_damage_list *out_dmg) {
    *out_snap_ok = build_frame_snapshot(&t->curr, frame, t->text_quarter, t->pixel_w, t->pixel_h);
    *out_dmg = (ush_cpu_damage_list){0};
    if (damage != NULL && damage_count > 0U) {
        if (!t->has_prev_frame) {
            out_dmg->full = true;
            return USH_OK;
        }
        for (uint32_t i = 0U; i < damage_count; i++) {
            damage_add_rect(out_dmg, damage[i], t->pixel_w, t->pixel_h);
        }
        return USH_OK;
    }
    if (!t->has_prev_frame || !(*out_snap_ok)) {
        out_dmg->full = true;
        return USH_OK;
    }
    diff_frame_snaps(&t->prev, &t->curr, t->pixel_w, t->pixel_h, out_dmg);
    return USH_OK;
}

ush_status ush_layer_cpu_target_draw_damaged(ush_layer_cpu_target *target, const umber_frame *frame,
                                             const umber_cpu_rect *damage, uint32_t damage_count) {
    if (target == NULL || frame == NULL || (frame->count > 0U && frame->commands == NULL) ||
        (damage_count > 0U && damage == NULL)) {
        return USH_ERR_INVALID_ARG;
    }
    if (target->surface == NULL || target->layer == NULL || !ush_layer_has_shm(target->layer)) {
        return USH_ERR_UNAVAILABLE;
    }
    if (target->shed) {
        ush_status rst = ush_layer_cpu_target_restore(target, NULL);
        if (rst != USH_OK) {
            return rst;
        }
    }
    if (target->backdrop_cap != NULL) {
        ush_layer_capture_check_timeout(target->backdrop_cap, 0U);
    }
    ush_status st = sync_surface_geometry(target, NULL);
    if (st != USH_OK) {
        return st;
    }
    bool snap_ok = false;
    ush_cpu_damage_list frame_dmg = {0};
    uint64_t t_diff0 = cpu_now_ns();
    (void)compute_frame_damage(target, frame, damage, damage_count, &snap_ok, &frame_dmg);
    target->stats.last_diff_ns = cpu_now_ns() - t_diff0;
    bool geom_commit = ush_layer_internal_surface_needs_commit(target->surface);
    if (!frame_dmg.full && frame_dmg.count == 0U && !geom_commit) {
        target->stats.frames_skipped_unchanged++;
        target->stats.last_damage_count = 0U;
        target->stats.last_damage_pixels = 0U;
        target->stats.last_raster_damage_pixels = 0U;
        target->stats.last_draw_ns = 0U;
        return target->surface->blur_staged || target->surface->glass.staged ? ush_layer_surface_commit(target->surface)
                                                                             : USH_OK;
    }
    if (!frame_dmg.full && frame_dmg.count == 0U && geom_commit) {
        frame_dmg.full = true;
    }
    umber_cpu_format fmt = target->transparent ? UMBER_CPU_FORMAT_ARGB8888 : UMBER_CPU_FORMAT_XRGB8888;
    ush_cpu_slot *slot = acquire_slot(target, target->pixel_w, target->pixel_h, fmt);
    if (slot == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    uint64_t next_seq = target->frame_seq + 1U;
    ush_cpu_damage_list raster_dmg = {0};
    accumulate_raster_damage(target, slot, &frame_dmg, next_seq, target->pixel_w, target->pixel_h, &raster_dmg);
    umber_cpu_target ct = {
        .pixels = slot->pixels,
        .width = (int)target->pixel_w,
        .height = (int)target->pixel_h,
        .stride = slot->stride,
        .format = fmt,
    };
    uint64_t t_draw0 = cpu_now_ns();
    bool ok = raster_dmg.full ? umber_cpu_draw_target(target->cpu, frame, &ct)
                              : umber_cpu_draw_damaged(target->cpu, frame, &ct, raster_dmg.rects, raster_dmg.count);
    uint64_t draw_ns = cpu_now_ns() - t_draw0;
    if (!ok) {
        return USH_ERR_IO;
    }
    target->stats.last_draw_ns = draw_ns;
    target->stats.total_draw_ns += draw_ns;
    const ush_wl_api *wl = &target->layer->wl;
    void *wl_surf = target->surface->wl_surface;
    uint32_t sver = wl->proxy_get_version(wl_surf);
    ush_layer_internal_surface_stage_present(target->surface, target->logical_w, target->logical_h,
                                             target->active_scale_num);
    (void)wl->proxy_marshal_flags(wl_surf, USH_WL_SURFACE_ATTACH, NULL, sver, 0U, slot->wl_buffer, 0, 0);
    emit_surface_damage(target, &frame_dmg);
    (void)wl->proxy_marshal_flags(wl_surf, USH_WL_SURFACE_COMMIT, NULL, sver, 0U);
    target->surface->blur_staged = false;
    target->surface->glass.staged = false;
    if (ush_layer_flush(target->layer) == USH_ERR_IO) {
        return USH_ERR_IO;
    }
    slot->busy = true;
    slot->frame_seq = next_seq;
    target->frame_seq = next_seq;
    size_t hidx = (size_t)(next_seq % (uint64_t)USH_CPU_HISTORY_LEN);
    target->history[hidx] = frame_dmg;
    target->history_seq[hidx] = next_seq;
    if (snap_ok) {
        ush_cpu_frame_snap tmp = target->prev;
        target->prev = target->curr;
        target->curr = tmp;
        target->has_prev_frame = true;
    } else {
        target->has_prev_frame = false;
    }
    target->stats.frames_drawn++;
    if (raster_dmg.full) {
        target->stats.full_redraws++;
    } else {
        target->stats.partial_redraws++;
    }
    record_damage_stats(target, &frame_dmg, &raster_dmg);
    return USH_OK;
}

ush_status ush_layer_cpu_target_draw(ush_layer_cpu_target *target, const umber_frame *frame) {
    return ush_layer_cpu_target_draw_damaged(target, frame, NULL, 0U);
}

void ush_layer_cpu_target_invalidate(ush_layer_cpu_target *target) {
    if (target != NULL) {
        invalidate_frame_state(target);
    }
}

void ush_layer_cpu_target_shed(ush_layer_cpu_target *target) {
    if (target == NULL) {
        return;
    }
    drop_backdrop_state(target);
    destroy_all_slots(target);
    invalidate_frame_state(target);
    frame_snap_free(&target->prev);
    frame_snap_free(&target->curr);
    umber_cpu_close(target->cpu);
    target->cpu = NULL;
    umber_close(target->measure_core);
    target->measure_core = NULL;
    target->pixel_w = 0U;
    target->pixel_h = 0U;
    target->logical_w = 0U;
    target->logical_h = 0U;
    target->active_scale_num = 0U;
    target->shed = true;
    target->stats.shed = true;
    target->stats.pixel_width = 0U;
    target->stats.pixel_height = 0U;
    target->stats.scale_num = 0U;
#if defined(__GLIBC__)
    (void)malloc_trim(0);
#endif
}

ush_status ush_layer_cpu_target_restore(ush_layer_cpu_target *target, ush_layer_surface *surface) {
    if (target == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    if (surface != NULL && surface != target->surface) {
        if (!ush_layer_has_shm(surface->layer)) {
            return USH_ERR_UNAVAILABLE;
        }
        destroy_all_slots(target);
        invalidate_frame_state(target);
        unlink_from_surface(target);
        link_to_surface(target, surface);
    }
    if (target->surface == NULL || !ush_layer_has_shm(target->layer)) {
        return USH_ERR_UNAVAILABLE;
    }
    if (target->shed || target->cpu == NULL || target->measure_core == NULL) {
        umber_cpu_close(target->cpu);
        target->cpu = NULL;
        umber_close(target->measure_core);
        target->measure_core = NULL;
        ush_status st = open_rasterizer_and_measure(target);
        if (st != USH_OK) {
            return st;
        }
    }
    (void)sync_surface_geometry(target, NULL);
    return USH_OK;
}

bool ush_layer_cpu_target_is_shed(const ush_layer_cpu_target *target) {
    return target == NULL || target->shed;
}

umber *ush_layer_cpu_target_measure_core(ush_layer_cpu_target *target) {
    return target != NULL ? target->measure_core : NULL;
}

umber_cpu *ush_layer_cpu_target_cpu(ush_layer_cpu_target *target) {
    return target != NULL ? target->cpu : NULL;
}

void ush_layer_cpu_target_stats(const ush_layer_cpu_target *target, ush_layer_cpu_stats *out_stats) {
    if (out_stats == NULL) {
        return;
    }
    if (target == NULL) {
        *out_stats = (ush_layer_cpu_stats){0};
        return;
    }
    *out_stats = target->stats;
}

static void on_target_backdrop_done(void *user_data, const ush_layer_capture_result *res) {
    ush_layer_cpu_target *t = user_data;
    t->backdrop_state = res->state;
    t->backdrop_protocol = res->protocol;
    if (res->state == USH_LAYER_CAPTURE_READY && t->cpu != NULL && !t->shed && res->pixels != NULL) {
        umber_cpu_backdrop bd = {
            .pixels = res->pixels,
            .width = (int)res->width,
            .height = (int)res->height,
            .stride = res->stride,
            .format = res->format,
            .x = 0,
            .y = 0,
        };
        if (umber_cpu_set_backdrop(t->cpu, &bd)) {
            invalidate_frame_state(t);
            if (t->surface != NULL) {
                ush_layer_surface_mark_dirty(t->surface);
            }
        } else {
            t->backdrop_state = USH_LAYER_CAPTURE_FAILED;
        }
    }
    ush_layer_capture_fn cb = t->backdrop_cb;
    void *ud = t->backdrop_user_data;
    if (cb != NULL) {
        cb(ud, res);
    }
}

ush_status ush_layer_cpu_target_capture_backdrop_region(ush_layer_cpu_target *target,
                                                        const ush_layer_capture_config *cfg, ush_layer_capture_fn cb,
                                                        void *user_data) {
    if (target == NULL || cfg == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    if (target->surface == NULL || target->layer == NULL || !ush_layer_has_capture(target->layer)) {
        return USH_ERR_UNAVAILABLE;
    }
    if (target->shed) {
        ush_status rst = ush_layer_cpu_target_restore(target, NULL);
        if (rst != USH_OK) {
            return rst;
        }
    }
    ush_status gst = sync_surface_geometry(target, NULL);
    if (gst != USH_OK) {
        return gst;
    }
    if (target->backdrop_cap != NULL) {
        ush_layer_capture_close(target->backdrop_cap);
        target->backdrop_cap = NULL;
    }
    ush_layer_capture_config eff = *cfg;
    if (eff.output_name == NULL || eff.output_name[0] == '\0') {
        eff.output_name = ush_layer_surface_output_name(target->surface);
    }
    if (eff.target_width == 0U && eff.target_height == 0U) {
        eff.target_width = target->pixel_w;
        eff.target_height = target->pixel_h;
    }
    target->backdrop_cb = cb;
    target->backdrop_user_data = user_data;
    target->backdrop_state = USH_LAYER_CAPTURE_PENDING;
    target->backdrop_protocol = USH_LAYER_CAPTURE_NONE;
    ush_status st =
        ush_layer_capture_start(target->layer, &eff, on_target_backdrop_done, target, &target->backdrop_cap);
    if (st != USH_OK) {
        target->backdrop_cb = NULL;
        target->backdrop_user_data = NULL;
        target->backdrop_state = USH_LAYER_CAPTURE_FAILED;
        return st;
    }
    ush_layer_capture_result cur = {0};
    (void)ush_layer_capture_result_get(target->backdrop_cap, &cur);
    target->backdrop_protocol = cur.protocol;
    return USH_OK;
}

ush_status ush_layer_cpu_target_capture_backdrop(ush_layer_cpu_target *target, uint32_t timeout_ms,
                                                 ush_layer_capture_fn cb, void *user_data) {
    if (target == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    if (target->surface == NULL || target->layer == NULL || !ush_layer_has_capture(target->layer)) {
        return USH_ERR_UNAVAILABLE;
    }
    ush_layer_capture_config cfg = ush_layer_capture_config_default();
    cfg.output_name = ush_layer_surface_output_name(target->surface);
    cfg.timeout_ms = timeout_ms;
    ush_layer_rect rect = {0};
    if (ush_layer_surface_logical_rect(target->surface, &rect)) {
        cfg.region = rect;
    }
    return ush_layer_cpu_target_capture_backdrop_region(target, &cfg, cb, user_data);
}

int ush_layer_cpu_target_backdrop_timeout_ms(const ush_layer_cpu_target *target, uint64_t now_ms) {
    if (target == NULL || target->backdrop_cap == NULL) {
        return -1;
    }
    return ush_layer_capture_timeout_ms(target->backdrop_cap, now_ms);
}

void ush_layer_cpu_target_check_backdrop_timeout(ush_layer_cpu_target *target, uint64_t now_ms) {
    if (target != NULL && target->backdrop_cap != NULL) {
        ush_layer_capture_check_timeout(target->backdrop_cap, now_ms);
    }
}

static uint64_t cpu_mono_ms(void) {
    struct timespec ts = {0};
    (void)clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * UINT64_C(1000) + (uint64_t)ts.tv_nsec / UINT64_C(1000000);
}

ush_status ush_layer_cpu_target_wait_backdrop(ush_layer_cpu_target *target, uint32_t max_wait_ms) {
    if (target == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    if (target->backdrop_state == USH_LAYER_CAPTURE_READY) {
        return USH_OK;
    }
    if (target->backdrop_cap == NULL || target->layer == NULL || target->backdrop_state != USH_LAYER_CAPTURE_PENDING) {
        return USH_ERR_UNAVAILABLE;
    }
    uint64_t deadline = cpu_mono_ms() + (uint64_t)max_wait_ms;
    while (target->backdrop_cap != NULL && target->backdrop_state == USH_LAYER_CAPTURE_PENDING) {
        uint64_t now = cpu_mono_ms();
        ush_layer_capture_check_timeout(target->backdrop_cap, now);
        if (target->backdrop_state != USH_LAYER_CAPTURE_PENDING) {
            break;
        }
        int cap_rem = ush_layer_capture_timeout_ms(target->backdrop_cap, now);
        int wait_rem = now >= deadline ? 0 : (int)(deadline - now);
        int step = (cap_rem >= 0 && cap_rem < wait_rem) ? cap_rem : wait_rem;
        if (ush_layer_prepare_read(target->layer) == USH_OK) {
            if (ush_layer_flush(target->layer) == USH_ERR_IO) {
                ush_layer_cancel_read(target->layer);
                return USH_ERR_IO;
            }
            struct pollfd pfd = {.fd = ush_layer_display_fd(target->layer), .events = POLLIN};
            int pr = poll(&pfd, 1U, step);
            if (pr > 0) {
                if (ush_layer_read_events(target->layer) != USH_OK) {
                    return USH_ERR_IO;
                }
            } else {
                ush_layer_cancel_read(target->layer);
                if (pr < 0 && errno != EINTR) {
                    return USH_ERR_IO;
                }
            }
        }
        if (ush_layer_dispatch(target->layer) != USH_OK) {
            return USH_ERR_IO;
        }
        if (target->backdrop_state == USH_LAYER_CAPTURE_PENDING && cpu_mono_ms() >= deadline) {
            ush_layer_capture_check_timeout(target->backdrop_cap, cpu_mono_ms());
            break;
        }
    }
    if (target->backdrop_state == USH_LAYER_CAPTURE_READY) {
        return USH_OK;
    }
    if (target->backdrop_state == USH_LAYER_CAPTURE_PENDING || target->backdrop_state == USH_LAYER_CAPTURE_TIMED_OUT) {
        return USH_ERR_TIMEOUT;
    }
    return USH_ERR_IO;
}

ush_layer_capture_state ush_layer_cpu_target_backdrop_state(const ush_layer_cpu_target *target) {
    return target != NULL ? target->backdrop_state : USH_LAYER_CAPTURE_IDLE;
}

ush_layer_capture_protocol ush_layer_cpu_target_backdrop_protocol(const ush_layer_cpu_target *target) {
    return target != NULL ? target->backdrop_protocol : USH_LAYER_CAPTURE_NONE;
}

bool ush_layer_cpu_target_has_backdrop(const ush_layer_cpu_target *target) {
    return target != NULL && target->cpu != NULL && !target->shed && umber_cpu_has_backdrop(target->cpu);
}

void ush_layer_cpu_target_clear_backdrop(ush_layer_cpu_target *target) {
    if (target == NULL) {
        return;
    }
    drop_backdrop_state(target);
    invalidate_frame_state(target);
}

void ush_layer_cpu_target_close(ush_layer_cpu_target *target) {
    if (target == NULL) {
        return;
    }
    drop_backdrop_state(target);
    destroy_all_slots(target);
    unlink_from_surface(target);
    frame_snap_free(&target->prev);
    frame_snap_free(&target->curr);
    umber_cpu_close(target->cpu);
    umber_close(target->measure_core);
    free_owned_faces(target);
    free(target);
}
