#ifndef UMBER_SHELL_ATSPI_H
#define UMBER_SHELL_ATSPI_H

/* Linux AT-SPI export for one application tree. Link libush_plat with
 * libsystemd. Builds without sd-bus or atspi-2 headers expose inert stubs.
 *
 * Open once, pump on each bus wake and close before disposing of app.
 * The application owns focus, modality, visibility and revision checks.
 * Expose only reachable controls. Use a public label for each editor.
 * Editor descriptions and all node values stay outside the service.
 * GrabFocus and DoAction dispatch act.focus and act.activate respectively.
 * An object path survives a continuous ID, role and action set. Hidden
 * objects retire their paths, even when the same ID returns.
 *
 * make test-atspi exercises a disposable registry with python-dbus,
 * PyGObject, the Atspi typelib and dbus-run-session.
 */
#include <umber-shell/access.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ush_atspi ush_atspi;

/* All calls and dispatch run on the UI thread. Returns NULL if the bus or
 * build support is unavailable. Do not reenter the bridge from dispatch. */
ush_atspi *ush_atspi_open(ush_access_dispatch dispatch, void *app);

/* Pump while dormant to detect the registry starting. Build and publish
 * snapshots only while active. Opening does not start accessibility services. */
bool ush_atspi_active(const ush_atspi *bridge);

/* Copies a visible, parent-first snapshot under the application root. Use unique
 * stable IDs, public labels and window-relative bounds. NULL or invalid input
 * withdraws all children. Publish changes before pumping, including after dispatch. */
bool ush_atspi_publish(ush_atspi *bridge, const ush_access_tree *tree);

/* Screen position of the window, where available. Defaults to (0,0). */
void ush_atspi_set_origin(ush_atspi *bridge, int32_t x, int32_t y);

/* Watch for readability (-1 if disconnected). Recheck this borrowed fd after pumping.
 * Pump at most one action and a bounded batch of messages. True requests
 * a prompt follow-up turn. Refresh the snapshot before that turn. */
int ush_atspi_fd(const ush_atspi *bridge);
bool ush_atspi_pump(ush_atspi *bridge);
void ush_atspi_close(ush_atspi *bridge);

#ifdef __cplusplus
}
#endif
#endif
