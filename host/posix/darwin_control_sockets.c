/* (longshot) macOS Unix sockets for host/control.c. Public API: send(2). */
#if defined(__APPLE__)
#include "darwin_control_sockets.h"
#include <errno.h>

int hos_darwin_control_closed(int fd) {
    /* Darwin poll reports read EOF as POLLHUP even for a half-close, and reports nothing with events=0.
       A zero-byte send tests the remaining direction without adding bytes to the JSON stream. */
    return send(fd, "", 0, MSG_NOSIGNAL | MSG_DONTWAIT) < 0 &&
           errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR;
}
#endif
