#define _POSIX_C_SOURCE 200809L

#include <umber-shell/media.h>

#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

typedef struct cache_entry {
    char *key;
    uint32_t slot;
    uint32_t width;
    uint32_t height;
    size_t bytes;
    uint8_t avg_r;
    uint8_t avg_g;
    uint8_t avg_b;
    uint64_t last_used;
    double loaded_ms;
    bool occupied;
    bool failed;
} cache_entry;

typedef struct decode_job {
    char *key;
    char *path;
    unsigned char *mem_bytes;
    size_t mem_len;
    uint64_t generation;
} decode_job;

typedef struct decode_result {
    char *key;
    unsigned char *rgba;
    uint32_t width;
    uint32_t height;
    uint8_t avg_r;
    uint8_t avg_g;
    uint8_t avg_b;
    bool ok;
    uint64_t generation;
} decode_result;

struct ush_cover_cache {
    uint32_t slot_base;
    uint32_t slot_count;
    size_t max_bytes;
    size_t bytes_used;
    uint32_t max_dim;
    double fade_sec;
    bool sync_decode;
    ush_image_limits decode_limits;

    uint64_t lru_clock;
    cache_entry *entries;
    size_t entry_cap;
    size_t entry_count;
    size_t *hash_slots;
    size_t hash_cap;

    pthread_mutex_t mu;
    pthread_cond_t cv;
    bool sync_inited;
    pthread_t worker;
    bool worker_started;
    bool worker_stop;
    uint64_t invalidation_gen;

    decode_job *pending;
    size_t pending_count;
    size_t pending_cap;
    char *inflight_key;

    decode_result *completed;
    size_t completed_count;
    size_t completed_cap;
};

static char *dup_str(const char *s) {
    size_t len = strlen(s);
    char *copy = malloc(len + 1U);
    if (copy == NULL) {
        return NULL;
    }
    memcpy(copy, s, len + 1U);
    return copy;
}

static uint64_t fnv1a_hash(const char *s) {
    uint64_t h = UINT64_C(14695981039346656037);
    for (size_t i = 0U; s[i] != '\0'; i++) {
        h ^= (uint64_t)(unsigned char)s[i];
        h *= UINT64_C(1099511628211);
    }
    return h;
}

static bool umber_upload_cb(void *userdata, uint32_t slot, uint32_t width, uint32_t height, const unsigned char *rgba) {
    umber *core = userdata;
    if (core == NULL || width > (uint32_t)INT32_MAX || height > (uint32_t)INT32_MAX) {
        return false;
    }
    return umber_image(core, slot, (int)width, (int)height, rgba) != 0;
}

static void umber_drop_cb(void *userdata, uint32_t slot) {
    umber *core = userdata;
    if (core != NULL) {
        umber_image_drop(core, slot);
    }
}

ush_cover_upload_ops ush_cover_upload_ops_from_umber(umber *core) {
    return (ush_cover_upload_ops){
        .upload = umber_upload_cb,
        .drop = umber_drop_cb,
        .userdata = core,
    };
}

ush_cover_cache_config ush_cover_cache_config_default(void) {
    return (ush_cover_cache_config){
        .slot_base = 64U,
        .slot_count = 384U,
        .max_bytes = 64U * 1024U * 1024U,
        .max_dim = 256U,
        .fade_sec = 0.15,
        .sync_decode = false,
        .decode_limits = ush_image_limits_default(),
    };
}

static void free_job(decode_job *j) {
    free(j->key);
    free(j->path);
    free(j->mem_bytes);
    *j = (decode_job){0};
}

static void free_result(decode_result *r) {
    free(r->key);
    free(r->rgba);
    *r = (decode_result){0};
}

static void hash_rebuild(ush_cover_cache *c) {
    if (c->hash_slots == NULL || c->hash_cap == 0U) {
        return;
    }
    for (size_t i = 0U; i < c->hash_cap; i++) {
        c->hash_slots[i] = SIZE_MAX;
    }
    size_t mask = c->hash_cap - 1U;
    for (size_t i = 0U; i < c->entry_cap; i++) {
        if (!c->entries[i].occupied || c->entries[i].key == NULL) {
            continue;
        }
        size_t pos = (size_t)(fnv1a_hash(c->entries[i].key) & mask);
        while (c->hash_slots[pos] != SIZE_MAX) {
            pos = (pos + 1U) & mask;
        }
        c->hash_slots[pos] = i;
    }
}

static size_t hash_find(const ush_cover_cache *c, const char *key) {
    if (c->hash_slots == NULL || c->hash_cap == 0U || key == NULL) {
        return SIZE_MAX;
    }
    size_t mask = c->hash_cap - 1U;
    size_t pos = (size_t)(fnv1a_hash(key) & mask);
    for (size_t probe = 0U; probe < c->hash_cap; probe++) {
        size_t idx = c->hash_slots[pos];
        if (idx == SIZE_MAX) {
            return SIZE_MAX;
        }
        if (c->entries[idx].occupied && c->entries[idx].key != NULL && strcmp(c->entries[idx].key, key) == 0) {
            return idx;
        }
        pos = (pos + 1U) & mask;
    }
    return SIZE_MAX;
}

static bool decode_and_scale(const decode_job *job, const ush_image_limits *lim, uint32_t max_dim,
                             decode_result *out_res) {
    ush_image img = {0};
    ush_status st = (job->mem_bytes != NULL) ? ush_image_decode_mem(job->mem_bytes, job->mem_len, lim, &img)
                                             : ush_image_decode_file(job->path, lim, &img);
    if (st != USH_OK) {
        return false;
    }
    uint32_t out_w = img.width;
    uint32_t out_h = img.height;
    unsigned char *pixels = img.rgba;
    if (max_dim > 0U && (img.width > max_dim || img.height > max_dim)) {
        uint32_t longest = img.width > img.height ? img.width : img.height;
        out_w = (uint32_t)(((uint64_t)max_dim * (uint64_t)img.width) / (uint64_t)longest);
        out_h = (uint32_t)(((uint64_t)max_dim * (uint64_t)img.height) / (uint64_t)longest);
        if (out_w == 0U) {
            out_w = 1U;
        }
        if (out_h == 0U) {
            out_h = 1U;
        }
        unsigned char *scaled = malloc((size_t)out_w * (size_t)out_h * 4U);
        if (scaled == NULL ||
            ush_image_resample_rgba(img.rgba, img.width, img.height, out_w, out_h, scaled) != USH_OK) {
            free(scaled);
            ush_image_deinit(&img);
            return false;
        }
        free(img.rgba);
        pixels = scaled;
    }

    uint8_t ar = 0U;
    uint8_t ag = 0U;
    uint8_t ab = 0U;
    ush_image_average_rgb(pixels, out_w, out_h, &ar, &ag, &ab);
    out_res->rgba = pixels;
    out_res->width = out_w;
    out_res->height = out_h;
    out_res->avg_r = ar;
    out_res->avg_g = ag;
    out_res->avg_b = ab;
    out_res->ok = true;
    return true;
}

static void *cover_worker_main(void *arg) {
    ush_cover_cache *c = arg;
    for (;;) {
        decode_job job = {0};
        pthread_mutex_lock(&c->mu);
        while (!c->worker_stop && c->pending_count == 0U) {
            pthread_cond_wait(&c->cv, &c->mu);
        }
        if (c->worker_stop) {
            pthread_mutex_unlock(&c->mu);
            break;
        }
        job = c->pending[0];
        if (c->pending_count > 1U) {
            memmove(&c->pending[0], &c->pending[1], (c->pending_count - 1U) * sizeof *c->pending);
        }
        c->pending_count--;
        free(c->inflight_key);
        c->inflight_key = dup_str(job.key);
        ush_image_limits lim = c->decode_limits;
        uint32_t max_dim = c->max_dim;
        pthread_mutex_unlock(&c->mu);

        decode_result res = {.key = dup_str(job.key), .generation = job.generation};
        if (res.key != NULL) {
            (void)decode_and_scale(&job, &lim, max_dim, &res);
        }
        free_job(&job);

        pthread_mutex_lock(&c->mu);
        free(c->inflight_key);
        c->inflight_key = NULL;
        if (res.key != NULL && !c->worker_stop && res.generation == c->invalidation_gen) {
            if (c->completed_count >= c->completed_cap) {
                size_t ncap = (c->completed_cap == 0U) ? 16U : c->completed_cap * 2U;
                decode_result *grown =
                    (ncap <= SIZE_MAX / sizeof *grown) ? realloc(c->completed, ncap * sizeof *grown) : NULL;
                if (grown != NULL) {
                    c->completed = grown;
                    c->completed_cap = ncap;
                }
            }
            if (c->completed_count < c->completed_cap) {
                c->completed[c->completed_count++] = res;
                res = (decode_result){0};
            }
        }
        pthread_mutex_unlock(&c->mu);
        free_result(&res);
    }
    return NULL;
}

static size_t pick_lru_entry(const ush_cover_cache *c, bool allow_evict_loaded) {
    for (size_t i = 0U; i < c->entry_cap; i++) {
        if (!c->entries[i].occupied) {
            return i;
        }
    }
    size_t best = SIZE_MAX;
    uint64_t oldest = UINT64_MAX;
    for (size_t i = 0U; i < c->entry_cap; i++) {
        if (!allow_evict_loaded && c->entries[i].slot != 0U) {
            continue;
        }
        if (c->entries[i].last_used < oldest) {
            oldest = c->entries[i].last_used;
            best = i;
        }
    }
    return best;
}

static void evict_entry(ush_cover_cache *c, size_t idx, const ush_cover_upload_ops *ops) {
    cache_entry *e = &c->entries[idx];
    if (!e->occupied) {
        return;
    }
    if (e->slot != 0U && ops != NULL && ops->drop != NULL) {
        ops->drop(ops->userdata, e->slot);
    }
    if (c->bytes_used >= e->bytes) {
        c->bytes_used -= e->bytes;
    } else {
        c->bytes_used = 0U;
    }
    free(e->key);
    *e = (cache_entry){0};
    if (c->entry_count > 0U) {
        c->entry_count--;
    }
}

static void enforce_byte_budget(ush_cover_cache *c, size_t incoming_bytes, size_t protected_idx,
                                const ush_cover_upload_ops *ops) {
    while (c->max_bytes > 0U && c->bytes_used + incoming_bytes > c->max_bytes) {
        size_t victim = SIZE_MAX;
        uint64_t oldest = UINT64_MAX;
        for (size_t i = 0U; i < c->entry_cap; i++) {
            if (i == protected_idx || !c->entries[i].occupied || c->entries[i].bytes == 0U) {
                continue;
            }
            if (c->entries[i].last_used < oldest) {
                oldest = c->entries[i].last_used;
                victim = i;
            }
        }
        if (victim == SIZE_MAX) {
            break;
        }
        evict_entry(c, victim, ops);
    }
}

static bool commit_decoded_result(ush_cover_cache *c, const decode_result *res, const ush_cover_upload_ops *ops,
                                  double now_ms) {
    c->lru_clock++;
    size_t existing = hash_find(c, res->key);
    size_t target = (existing != SIZE_MAX) ? existing : pick_lru_entry(c, res->ok);
    if (target == SIZE_MAX) {
        return false;
    }
    if (c->entries[target].occupied) {
        evict_entry(c, target, ops);
    }

    size_t img_bytes = res->ok ? ((size_t)res->width * (size_t)res->height * 4U) : 0U;
    if (res->ok) {
        enforce_byte_budget(c, img_bytes, target, ops);
    }

    char *kcopy = dup_str(res->key);
    if (kcopy == NULL) {
        hash_rebuild(c);
        return false;
    }

    uint32_t slot = c->slot_base + (uint32_t)target;
    bool uploaded = false;
    if (res->ok && res->rgba != NULL) {
        uploaded = (ops == NULL || ops->upload == NULL)
                       ? true
                       : ops->upload(ops->userdata, slot, res->width, res->height, res->rgba);
    }

    c->entries[target] = (cache_entry){
        .key = kcopy,
        .slot = uploaded ? slot : 0U,
        .width = uploaded ? res->width : 0U,
        .height = uploaded ? res->height : 0U,
        .bytes = uploaded ? img_bytes : 0U,
        .avg_r = res->avg_r,
        .avg_g = res->avg_g,
        .avg_b = res->avg_b,
        .last_used = c->lru_clock,
        .loaded_ms = now_ms,
        .occupied = true,
        .failed = !uploaded,
    };
    c->entry_count++;
    c->bytes_used += c->entries[target].bytes;
    hash_rebuild(c);
    return uploaded;
}

static ush_status enqueue_async_job(ush_cover_cache *c, const char *key, const char *path, const unsigned char *bytes,
                                    size_t len) {
    pthread_mutex_lock(&c->mu);
    if (!c->worker_started) {
        if (pthread_create(&c->worker, NULL, cover_worker_main, c) == 0) {
            c->worker_started = true;
        } else {
            pthread_mutex_unlock(&c->mu);
            return USH_ERR_IO;
        }
    }
    if (c->inflight_key != NULL && strcmp(c->inflight_key, key) == 0) {
        pthread_mutex_unlock(&c->mu);
        return USH_OK;
    }
    for (size_t i = 0U; i < c->pending_count; i++) {
        if (strcmp(c->pending[i].key, key) == 0) {
            pthread_mutex_unlock(&c->mu);
            return USH_OK;
        }
    }
    for (size_t i = 0U; i < c->completed_count; i++) {
        if (strcmp(c->completed[i].key, key) == 0) {
            pthread_mutex_unlock(&c->mu);
            return USH_OK;
        }
    }

    if (c->pending_count >= c->pending_cap) {
        size_t ncap = (c->pending_cap == 0U) ? 16U : c->pending_cap * 2U;
        if (ncap > SIZE_MAX / sizeof *c->pending) {
            pthread_mutex_unlock(&c->mu);
            return USH_ERR_OVERFLOW;
        }
        decode_job *grown = realloc(c->pending, ncap * sizeof *grown);
        if (grown == NULL) {
            pthread_mutex_unlock(&c->mu);
            return USH_ERR_NO_MEMORY;
        }
        c->pending = grown;
        c->pending_cap = ncap;
    }

    decode_job job = {.key = dup_str(key), .generation = c->invalidation_gen};
    if (path != NULL) {
        job.path = dup_str(path);
    } else if (bytes != NULL && len > 0U) {
        job.mem_bytes = malloc(len);
        if (job.mem_bytes != NULL) {
            memcpy(job.mem_bytes, bytes, len);
            job.mem_len = len;
        }
    }
    if (job.key == NULL || (path != NULL && job.path == NULL) || (bytes != NULL && len > 0U && job.mem_bytes == NULL)) {
        free_job(&job);
        pthread_mutex_unlock(&c->mu);
        return USH_ERR_NO_MEMORY;
    }
    c->pending[c->pending_count++] = job;
    pthread_cond_signal(&c->cv);
    pthread_mutex_unlock(&c->mu);
    return USH_OK;
}

ush_status ush_cover_cache_open(const ush_cover_cache_config *cfg, ush_cover_cache **out) {
    if (out == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    ush_cover_cache_config eff = cfg != NULL ? *cfg : ush_cover_cache_config_default();
    if (eff.slot_base == 0U || eff.slot_count == 0U) {
        return USH_ERR_INVALID_ARG;
    }
    if (eff.max_bytes == 0U) {
        eff.max_bytes = 64U * 1024U * 1024U;
    }
    if (eff.max_dim == 0U) {
        eff.max_dim = 256U;
    }
    if (!isfinite(eff.fade_sec) || eff.fade_sec <= 0.0) {
        eff.fade_sec = 0.15;
    }

    size_t hash_cap = 16U;
    while (hash_cap < (size_t)eff.slot_count * 2U) {
        if (hash_cap > SIZE_MAX / 2U) {
            return USH_ERR_OVERFLOW;
        }
        hash_cap *= 2U;
    }
    size_t slot_n = eff.slot_count;
    if (slot_n > SIZE_MAX / sizeof(cache_entry) || hash_cap > SIZE_MAX / sizeof(size_t)) {
        return USH_ERR_OVERFLOW;
    }

    ush_cover_cache *c = calloc(1U, sizeof *c);
    if (c == NULL) {
        return USH_ERR_NO_MEMORY;
    }
    c->slot_base = eff.slot_base;
    c->slot_count = eff.slot_count;
    c->max_bytes = eff.max_bytes;
    c->max_dim = eff.max_dim;
    c->fade_sec = eff.fade_sec;
    c->sync_decode = eff.sync_decode;
    c->decode_limits = eff.decode_limits;
    c->entry_cap = eff.slot_count;
    c->hash_cap = hash_cap;

    c->entries = calloc(c->entry_cap, sizeof *c->entries);
    c->hash_slots = malloc(c->hash_cap * sizeof *c->hash_slots);
    if (c->entries == NULL || c->hash_slots == NULL) {
        ush_cover_cache_close(c);
        return USH_ERR_NO_MEMORY;
    }
    if (pthread_mutex_init(&c->mu, NULL) != 0) {
        ush_cover_cache_close(c);
        return USH_ERR_IO;
    }
    if (pthread_cond_init(&c->cv, NULL) != 0) {
        (void)pthread_mutex_destroy(&c->mu);
        ush_cover_cache_close(c);
        return USH_ERR_IO;
    }
    c->sync_inited = true;
    hash_rebuild(c);
    *out = c;
    return USH_OK;
}

void ush_cover_cache_close(ush_cover_cache *cache) {
    if (cache == NULL) {
        return;
    }
    if (cache->sync_inited) {
        pthread_mutex_lock(&cache->mu);
        cache->worker_stop = true;
        bool need_join = cache->worker_started;
        pthread_cond_broadcast(&cache->cv);
        pthread_mutex_unlock(&cache->mu);
        if (need_join) {
            (void)pthread_join(cache->worker, NULL);
        }
        for (size_t i = 0U; i < cache->pending_count; i++) {
            free_job(&cache->pending[i]);
        }
        for (size_t i = 0U; i < cache->completed_count; i++) {
            free_result(&cache->completed[i]);
        }
        free(cache->pending);
        free(cache->completed);
        free(cache->inflight_key);
        (void)pthread_cond_destroy(&cache->cv);
        (void)pthread_mutex_destroy(&cache->mu);
    }
    if (cache->entries != NULL) {
        for (size_t i = 0U; i < cache->entry_cap; i++) {
            free(cache->entries[i].key);
        }
        free(cache->entries);
    }
    free(cache->hash_slots);
    free(cache);
}

void ush_cover_cache_set_sync_decode(ush_cover_cache *cache, bool sync_decode) {
    if (cache != NULL) {
        cache->sync_decode = sync_decode;
    }
}

static ush_status request_common(ush_cover_cache *c, const char *key, const char *path, const unsigned char *bytes,
                                 size_t len, const ush_cover_upload_ops *ops, double now_ms, ush_cover_lookup *out) {
    if (c == NULL || key == NULL || key[0] == '\0' || out == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    if (path == NULL && (bytes == NULL || len == 0U)) {
        return USH_ERR_INVALID_ARG;
    }
    c->lru_clock++;
    size_t found = hash_find(c, key);
    if (found != SIZE_MAX) {
        cache_entry *e = &c->entries[found];
        e->last_used = c->lru_clock;
        *out = (ush_cover_lookup){
            .ready = !e->failed && e->slot != 0U,
            .failed = e->failed,
            .slot = e->slot,
            .width = e->width,
            .height = e->height,
            .avg_r = e->avg_r,
            .avg_g = e->avg_g,
            .avg_b = e->avg_b,
            .fade_alpha = e->failed ? 0.0f : ush_cover_fade_alpha(e->loaded_ms, now_ms, c->fade_sec),
        };
        return USH_OK;
    }

    if (!c->sync_decode) {
        ush_status st = enqueue_async_job(c, key, path, bytes, len);
        if (st != USH_OK) {
            return st;
        }
        *out = (ush_cover_lookup){0};
        return USH_OK;
    }

    decode_job job = {
        .key = dup_str(key),
        .path = path != NULL ? dup_str(path) : NULL,
        .mem_bytes = NULL,
        .mem_len = 0U,
    };
    if (bytes != NULL && len > 0U) {
        job.mem_bytes = malloc(len);
        if (job.mem_bytes != NULL) {
            memcpy(job.mem_bytes, bytes, len);
            job.mem_len = len;
        }
    }
    if (job.key == NULL || (path != NULL && job.path == NULL) || (bytes != NULL && len > 0U && job.mem_bytes == NULL)) {
        free_job(&job);
        return USH_ERR_NO_MEMORY;
    }
    decode_result res = {.key = dup_str(key)};
    if (res.key == NULL) {
        free_job(&job);
        return USH_ERR_NO_MEMORY;
    }
    (void)decode_and_scale(&job, &c->decode_limits, c->max_dim, &res);
    free_job(&job);
    (void)commit_decoded_result(c, &res, ops, now_ms);
    free_result(&res);

    size_t idx = hash_find(c, key);
    if (idx != SIZE_MAX) {
        const cache_entry *e = &c->entries[idx];
        *out = (ush_cover_lookup){
            .ready = !e->failed && e->slot != 0U,
            .failed = e->failed,
            .slot = e->slot,
            .width = e->width,
            .height = e->height,
            .avg_r = e->avg_r,
            .avg_g = e->avg_g,
            .avg_b = e->avg_b,
            .fade_alpha = e->failed ? 0.0f : ush_cover_fade_alpha(e->loaded_ms, now_ms, c->fade_sec),
        };
    } else {
        *out = (ush_cover_lookup){.failed = true};
    }
    return USH_OK;
}

ush_status ush_cover_cache_request_file(ush_cover_cache *cache, const char *key, const char *file_path,
                                        const ush_cover_upload_ops *ops, double now_ms, ush_cover_lookup *out) {
    if (file_path == NULL || file_path[0] == '\0') {
        return USH_ERR_INVALID_ARG;
    }
    return request_common(cache, key, file_path, NULL, 0U, ops, now_ms, out);
}

ush_status ush_cover_cache_request_mem(ush_cover_cache *cache, const char *key, const unsigned char *bytes, size_t len,
                                       const ush_cover_upload_ops *ops, double now_ms, ush_cover_lookup *out) {
    return request_common(cache, key, NULL, bytes, len, ops, now_ms, out);
}

bool ush_cover_cache_pump(ush_cover_cache *cache, const ush_cover_upload_ops *ops, uint32_t max_uploads_per_frame,
                          double now_ms, uint32_t *out_uploaded) {
    if (out_uploaded != NULL) {
        *out_uploaded = 0U;
    }
    if (cache == NULL || !cache->sync_inited) {
        return false;
    }
    uint32_t budget = max_uploads_per_frame > 0U ? max_uploads_per_frame : 8U;
    uint32_t uploaded = 0U;
    while (budget > 0U) {
        decode_result res = {0};
        bool have = false;
        pthread_mutex_lock(&cache->mu);
        while (cache->completed_count > 0U) {
            res = cache->completed[0];
            if (cache->completed_count > 1U) {
                memmove(&cache->completed[0], &cache->completed[1],
                        (cache->completed_count - 1U) * sizeof *cache->completed);
            }
            cache->completed_count--;
            if (res.generation != cache->invalidation_gen) {
                free_result(&res);
                continue;
            }
            have = true;
            break;
        }
        pthread_mutex_unlock(&cache->mu);
        if (!have) {
            break;
        }
        if (commit_decoded_result(cache, &res, ops, now_ms)) {
            uploaded++;
            budget--;
        }
        free_result(&res);
    }
    if (out_uploaded != NULL) {
        *out_uploaded = uploaded;
    }
    return uploaded > 0U;
}

bool ush_cover_cache_pump_umber(ush_cover_cache *cache, umber *core, uint32_t max_uploads_per_frame, double now_ms,
                                uint32_t *out_uploaded) {
    ush_cover_upload_ops ops = ush_cover_upload_ops_from_umber(core);
    return ush_cover_cache_pump(cache, &ops, max_uploads_per_frame, now_ms, out_uploaded);
}

bool ush_cover_cache_has_pending(ush_cover_cache *cache) {
    if (cache == NULL || !cache->sync_inited) {
        return false;
    }
    pthread_mutex_lock(&cache->mu);
    bool busy = cache->pending_count > 0U || cache->completed_count > 0U || cache->inflight_key != NULL;
    pthread_mutex_unlock(&cache->mu);
    return busy;
}

void ush_cover_cache_invalidate(ush_cover_cache *cache, const char *key, const ush_cover_upload_ops *ops) {
    if (cache == NULL) {
        return;
    }
    bool all = (key == NULL || key[0] == '\0');
    for (size_t i = 0U; i < cache->entry_cap; i++) {
        if (!cache->entries[i].occupied) {
            continue;
        }
        if (all || strcmp(cache->entries[i].key, key) == 0) {
            evict_entry(cache, i, ops);
        }
    }
    hash_rebuild(cache);

    if (cache->sync_inited) {
        pthread_mutex_lock(&cache->mu);
        cache->invalidation_gen++;
        size_t pw = 0U;
        for (size_t i = 0U; i < cache->pending_count; i++) {
            bool drop = all || strcmp(cache->pending[i].key, key) == 0;
            if (drop) {
                free_job(&cache->pending[i]);
            } else {
                cache->pending[i].generation = cache->invalidation_gen;
                cache->pending[pw++] = cache->pending[i];
            }
        }
        cache->pending_count = pw;

        size_t cw = 0U;
        for (size_t i = 0U; i < cache->completed_count; i++) {
            bool drop = all || strcmp(cache->completed[i].key, key) == 0;
            if (drop) {
                free_result(&cache->completed[i]);
            } else {
                cache->completed[i].generation = cache->invalidation_gen;
                cache->completed[cw++] = cache->completed[i];
            }
        }
        cache->completed_count = cw;
        pthread_mutex_unlock(&cache->mu);
    }
}

size_t ush_cover_cache_bytes_used(const ush_cover_cache *cache) {
    return cache != NULL ? cache->bytes_used : 0U;
}

size_t ush_cover_cache_entry_count(const ush_cover_cache *cache) {
    return cache != NULL ? cache->entry_count : 0U;
}

float ush_cover_fade_alpha(double loaded_ms, double now_ms, double fade_sec) {
    if (!isfinite(fade_sec) || fade_sec <= 0.0) {
        return 1.0f;
    }
    double dt = (now_ms - loaded_ms) / 1000.0;
    if (!isfinite(dt) || dt <= 0.0) {
        return 0.0f;
    }
    if (dt >= fade_sec) {
        return 1.0f;
    }
    double t = dt / fade_sec;
    double inv = 1.0 - t;
    return (float)(1.0 - inv * inv * inv);
}
