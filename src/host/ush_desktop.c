#include <umber-shell/host.h>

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
