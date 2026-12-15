/* (longshot) macOS-only parts of the control bridge's Unix transport. */
#pragma once
#if defined(__APPLE__)
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/un.h>

/* After read EOF: the peer's receiving side is gone too. Sends no bytes and cannot raise SIGPIPE. */
int hos_darwin_control_closed(int fd);
#endif
