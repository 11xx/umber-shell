#ifndef UMBER_SHELL_PROTOCOL_H
#define UMBER_SHELL_PROTOCOL_H

/* Optional Linux mahaf-protocol/1 server. All calls run on one UI thread.
 * The app and its dispatch callback live through close. Each pump borrows a
 * current, visible tree until dispatch or return. Stable ids use screen/role
 * syntax. Names and descriptions must be safe labels, even on protected nodes.
 * A successful dispatch must drain its input and publish the resulting frame
 * before the next pump, even if the revision is unchanged. A null or empty
 * tree suspends inspection and input. Each inspect result includes revision,
 * which clients can submit on actions to refuse changed frames.
 *
 * Four peers share a round-robin queue. A request line including its LF fits
 * 64 KiB. Idle peers expire after 30 seconds outside rest waits. A frame
 * holds at most 4096 nodes with 1 MiB of text and 1024-byte ids. A reply
 * exceeding 4 MiB fails as unavailable. Events retain the latest 1024 focus,
 * navigation and refusal records. */
#include <umber-shell/access.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ush_protocol ush_protocol;

/* An explicit, absent absolute path inside a private directory owned by the
 * effective user. Only same-user peers can connect. A null dispatch enables
 * observation alone. Failure returns NULL with errno set (ENOSYS if disabled). */
ush_protocol *ush_protocol_open(const char *path, ush_access_dispatch dispatch, void *app);

/* Serve at most one request without blocking. True asks for a fresh frame.
 * Commands carry the full act.* verb, the current revision and physical
 * window coordinates. Successful actions are acknowledged on the next pump. */
bool ush_protocol_pump(ush_protocol *server, const ush_access_tree *tree);

/* Upper bound for a timed event wait, or -1 when the server is absent. */
int ush_protocol_timeout_ms(const ush_protocol *server);

/* Disconnect all clients and remove only the owned socket. Accepts NULL. */
void ush_protocol_close(ush_protocol *server);

#ifdef __cplusplus
}
#endif
#endif
