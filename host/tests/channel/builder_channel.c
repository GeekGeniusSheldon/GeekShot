/* The game's end of its channel to the builder (host/builder_channel.c, docs/dev/reference/build.md): the variable's value,
   and the ends claimed on a real SOCK_SEQPACKET pair (close-on-exec, the variable taken out) or Windows' real pipes (not
   inheritable), handed over once. The frames are the game's client's (builder_link.rs) and its tests'. */
#include "builder_channel.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

static void the_variable(void) {
    long long r = 0, w = 0;
    assert(bc_parse_env("5,6", &r, &w) == 2 && r == 5 && w == 6);
    assert(bc_parse_env("12345678,0", &r, &w) == 2 && r == 12345678 && w == 0);
    assert(bc_parse_env("5", &r, &w) == 1 && r == 5 && w == 5);
    assert(!bc_parse_env(NULL, &r, &w) && !bc_parse_env("", &r, &w));
    assert(!bc_parse_env("5,", &r, &w) && !bc_parse_env(",6", &r, &w) && !bc_parse_env("5,6,7", &r, &w));
    assert(!bc_parse_env("a,6", &r, &w) && !bc_parse_env("5, 6", &r, &w) && !bc_parse_env("-1,6", &r, &w));
    assert(!bc_parse_env("99999999999999999999999,6", &r, &w));
}

#ifdef _WIN32
static int inheritable(HANDLE h) {
    DWORD flags = 0;
    return GetHandleInformation(h, &flags) && (flags & HANDLE_FLAG_INHERIT);
}

static void put(const char *value) { _putenv_s(LONGSHOT_BUILDER_CHANNEL, value ? value : ""); }

static void ends(char *value, size_t cap, HANDLE rd, HANDLE wr) {
    snprintf(value, cap, "%lld,%lld", (long long)(intptr_t)rd, (long long)(intptr_t)wr);
}

/* What is no channel: nothing changed, or -1 and the variable taken out */
static void not_a_channel(void) {
    HANDLE rd, wr;
    char value[64];
    long long r = -1, w = -1;
    put(NULL);
    assert(bc_take(&r, &w) == 0 && r == -1);
    put("junk");
    assert(bc_take(&r, &w) == -1 && !getenv(LONGSHOT_BUILDER_CHANNEL));
    put("5");
    assert(bc_take(&r, &w) == -1 && "one number: Linux's socket, not Windows' pipes");
    assert(CreatePipe(&rd, &wr, NULL, 0));
    ends(value, sizeof value, rd, wr);
    CloseHandle(rd), CloseHandle(wr);
    put(value);
    assert(bc_take(&r, &w) == -1 && "handles that are not open");
    assert(r == -1 && w == -1);
}

/* bc_claim at the start: both ends private (not inherited by what the game starts) and the variable gone before
   anything is started; bc_take later hands them over, once */
static void claimed_at_the_start(void) {
    SECURITY_ATTRIBUTES sa = {sizeof sa, NULL, TRUE};   /* (the game's ends as the builder leaves them: inheritable) */
    HANDLE rd, wr;
    char value[64];
    long long r = -1, w = -1;
    assert(CreatePipe(&rd, &wr, &sa, 0) && inheritable(rd) && inheritable(wr));
    ends(value, sizeof value, rd, wr);
    put(value);
    assert(bc_claim() == 1);
    assert(!inheritable(rd) && !inheritable(wr) && !getenv(LONGSHOT_BUILDER_CHANNEL));
    assert(bc_claim() == 1 && "claimed: the same answer again");
    assert(bc_take(&r, &w) == 1 && r == (long long)(intptr_t)rd && w == (long long)(intptr_t)wr);
    assert(bc_take(&r, &w) == 0 && "taken: no second owner of the same end");
    CloseHandle(rd), CloseHandle(wr);
}
#else
static int cloexec(int fd) { return (fcntl(fd, F_GETFD) & FD_CLOEXEC) != 0; }

static void pair(int sv[2]) {
    assert(socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sv) == 0);
    /* (the game's end as the builder leaves it: inheritable) */
    fcntl(sv[1], F_SETFD, 0);
}

/* What is no channel: nothing changed, or -1 and the variable taken out */
static void not_a_channel(void) {
    int p[2];
    char value[32];
    long long r = -1, w = -1;
    unsetenv(LONGSHOT_BUILDER_CHANNEL);
    assert(bc_take(&r, &w) == 0 && r == -1);
    setenv(LONGSHOT_BUILDER_CHANNEL, "junk", 1);
    assert(bc_take(&r, &w) == -1 && !getenv(LONGSHOT_BUILDER_CHANNEL));
    setenv(LONGSHOT_BUILDER_CHANNEL, "1000", 1);
    assert(bc_take(&r, &w) == -1 && "a descriptor that is not open");
    setenv(LONGSHOT_BUILDER_CHANNEL, "5,6", 1);
    assert(bc_take(&r, &w) == -1 && "two numbers: Windows' pipes, not Linux's socket");
    assert(pipe(p) == 0);
    snprintf(value, sizeof value, "%d", p[0]);
    setenv(LONGSHOT_BUILDER_CHANNEL, value, 1);
    assert(bc_take(&r, &w) == -1 && "a pipe is not the socket");
    close(p[0]), close(p[1]);
    assert(r == -1 && w == -1);
}

/* bc_claim at the start: the end private and the variable gone before anything is started; bc_take later hands it
   over, once */
static void claimed_at_the_start(void) {
    int sv[2];
    char value[32];
    long long r = -1, w = -1;
    pair(sv);
    snprintf(value, sizeof value, "%d", sv[1]);
    setenv(LONGSHOT_BUILDER_CHANNEL, value, 1);
    assert(bc_claim() == 1);
    assert(cloexec(sv[1]) && !getenv(LONGSHOT_BUILDER_CHANNEL));
    assert(bc_claim() == 1 && "claimed: the same answer again");
    assert(bc_take(&r, &w) == 1 && r == sv[1] && w == sv[1]);
    assert(bc_take(&r, &w) == 0 && "taken: no second owner of the same end");
    close(sv[0]), close(sv[1]);
}
#endif

int main(void) {
    the_variable();
    not_a_channel();
    claimed_at_the_start();
    return 0;
}
