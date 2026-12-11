#include <umber-shell/host.h>

#include <stdlib.h>
#include <string.h>

ush_status ush_desktop_prepare(const ush_desktop_app *app) {
    if (SDL_WasInit(SDL_INIT_VIDEO) != 0U) {
        return USH_ERR_BUSY;
    }
    if (app != NULL) {
        if (app->name == NULL || app->name[0] == '\0' || app->id == NULL || app->id[0] == '\0') {
            return USH_ERR_INVALID_ARG;
        }
        if (!SDL_SetAppMetadata(app->name, app->version, app->id) ||
            (app->type != NULL && !SDL_SetAppMetadataProperty(SDL_PROP_APP_METADATA_TYPE_STRING, app->type))) {
            return USH_ERR_UNAVAILABLE;
        }
    }
    if (SDL_GetHint(SDL_HINT_VIDEO_ALLOW_SCREENSAVER) == NULL &&
        !SDL_SetHintWithPriority(SDL_HINT_VIDEO_ALLOW_SCREENSAVER, "1", SDL_HINT_DEFAULT)) {
        return USH_ERR_UNAVAILABLE;
    }
    return USH_OK;
}

bool ush_desktop_show_raise(SDL_Window *window) {
    if (window == NULL || !SDL_ShowWindow(window)) {
        return false;
    }
    if ((SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED) != 0U && !SDL_RestoreWindow(window)) {
        return false;
    }
    return SDL_RaiseWindow(window);
}

void ush_drop_batch_cancel(ush_drop_batch *batch) {
    if (batch == NULL) {
        return;
    }
    for (size_t i = 0U; i < batch->count; i++) {
        free(batch->paths[i]);
    }
    *batch = (ush_drop_batch){.window_id = batch->window_id};
}

static bool append_file(ush_drop_batch *batch, const char *path) {
    if (batch->count >= USH_DROP_MAX_FILES || path == NULL || path[0] == '\0') {
        return false;
    }
    size_t len = 0U;
    while (len < USH_DROP_MAX_PATH_BYTES && path[len] != '\0') {
        len++;
    }
    if (len == USH_DROP_MAX_PATH_BYTES) {
        return false;
    }
    char *copy = malloc(len + 1U);
    if (copy == NULL) {
        return false;
    }
    memcpy(copy, path, len + 1U);
    batch->paths[batch->count++] = copy;
    return true;
}

ush_drop_result ush_drop_batch_event(ush_drop_batch *batch, const SDL_Event *event) {
    if (batch == NULL || event == NULL || batch->window_id == 0U ||
        (event->type != SDL_EVENT_DROP_BEGIN && event->type != SDL_EVENT_DROP_FILE &&
         event->type != SDL_EVENT_DROP_COMPLETE) ||
        event->drop.windowID != batch->window_id) {
        return USH_DROP_IGNORED;
    }
    if (event->type == SDL_EVENT_DROP_BEGIN) {
        ush_drop_batch_cancel(batch);
        batch->collecting = true;
        return USH_DROP_PENDING;
    }
    if (!batch->collecting) {
        return USH_DROP_IGNORED;
    }
    if (event->type == SDL_EVENT_DROP_FILE) {
        if (!batch->rejected && !append_file(batch, event->drop.data)) {
            batch->rejected = true;
        }
        return USH_DROP_PENDING;
    }
    batch->collecting = false;
    if (batch->rejected || batch->count == 0U) {
        ush_drop_result result = batch->rejected ? USH_DROP_REJECTED : USH_DROP_CANCELLED;
        ush_drop_batch_cancel(batch);
        return result;
    }
    return USH_DROP_COMPLETE;
}
