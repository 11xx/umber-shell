#ifndef UMBER_SHELL_HOST_TESTING_H
#define UMBER_SHELL_HOST_TESTING_H

#include <umber-shell/host.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Simulates a transient skip on the next submitted frame and its automatic retries.
 * Arm on the owner thread. The failed frame requests a redraw. */
void ush_host_test_skip_next_frame(ush_host *h);

/* Simulates one transient present skip on the next drawable Studio frame. */
void ush_studio_window_test_skip_next_frame(ush_studio_window *win);

#ifdef __cplusplus
}
#endif

#endif
