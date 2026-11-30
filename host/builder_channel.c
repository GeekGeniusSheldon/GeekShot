/* (longshot) The game's channel to its builder: builder_channel.h. Frames over the end(s) the builder passed. */
#include "builder_channel.h"

const char *hos_build_stamp(void);   /* (host/version.c) */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <unistd.h>
#endif

#ifdef _WIN32
static int bc_raw_write(long long fd, const uint8_t *data, size_t n) {
    while (n) {
        DWORD got = 0;
        if (!WriteFile((HANDLE)(intptr_t)fd, data, (DWORD)n, &got, NULL) || got == 0) return -1;
        data += got;
        n -= (size_t)got;
    }
    return 0;
}

/* Exactly n bytes: 1, 0 at the end of the stream before any, -1 on an error or an end in the middle */
static int bc_read_exact(long long fd, uint8_t *data, size_t n) {
    size_t have = 0;
    while (have < n) {
        DWORD got = 0;
        if (!ReadFile((HANDLE)(intptr_t)fd, data + have, (DWORD)(n - have), &got, NULL)) {
            if (GetLastError() != ERROR_BROKEN_PIPE) return -1;
            got = 0;
        }
        if (got == 0) return have == 0 ? 0 : -1;
        have += got;
    }
    return 1;
}
#endif

/* One frame into c->buf: what bc_frame_parse says (f), or 1 at the end of the stream, -2 on an error */
static int bc_recv_frame(bc_channel *c, BcFrame *f) {
#ifdef _WIN32
    /* (a byte stream: the header, then the length it says) */
    int got = bc_read_exact(c->rd, c->buf, BC_HEADER);
    if (got <= 0) return got == 0 ? 1 : -2;
    const uint32_t length = bc_le32(c->buf + 4);
    if (length > BC_PAYLOAD_MAX) return BC_PARSE_OVERSIZE;
    if (length && bc_read_exact(c->rd, c->buf + BC_HEADER, length) != 1) return -2;
    return bc_frame_parse(c->buf, BC_HEADER + length, 0, 1, f);
#else
    /* (one datagram, one frame. Nothing travels beside the builder's messages to this client yet: an fd that came is
       closed) */
    struct iovec io = {c->buf, sizeof c->buf};
    union { struct cmsghdr h; char space[CMSG_SPACE(sizeof(int) * 4)]; } ctl;
    struct msghdr m;
    ssize_t n;
    memset(&m, 0, sizeof m);
    m.msg_iov = &io, m.msg_iovlen = 1, m.msg_control = &ctl, m.msg_controllen = sizeof ctl;
    do n = recvmsg((int)c->rd, &m, MSG_CMSG_CLOEXEC); while (n < 0 && errno == EINTR);
    if (n < 0) return -2;
    for (struct cmsghdr *h = CMSG_FIRSTHDR(&m); h; h = CMSG_NXTHDR(&m, h)) {
        if (h->cmsg_level != SOL_SOCKET || h->cmsg_type != SCM_RIGHTS) continue;
        const int count = (int)((h->cmsg_len - CMSG_LEN(0)) / sizeof(int));
        for (int i = 0; i < count; i++) {
            int one;
            memcpy(&one, CMSG_DATA(h) + i * sizeof(int), sizeof one);
            close(one);
        }
    }
    if (n == 0) return 1;
    return bc_frame_parse(c->buf, (size_t)n, (m.msg_flags & MSG_TRUNC) != 0 || (size_t)n >= sizeof c->buf, 1, f);
#endif
}

/* One frame sent whole: 0, -1 not */
static int bc_send_frame(bc_channel *c, uint16_t flags, const char *payload, size_t n) {
    uint8_t frame[BC_HEADER + BC_PAYLOAD_MAX];
    const size_t len = bc_frame_put(frame, sizeof frame, (uint16_t)BC_JSON, flags, payload, n);
    if (!len) return -1;
#ifdef _WIN32
    return bc_raw_write(c->wr, frame, len);
#else
    for (;;) {
        const ssize_t w = send((int)c->wr, frame, len, MSG_NOSIGNAL);
        if (w < 0 && errno == EINTR) continue;
        return w == (ssize_t)len ? 0 : -1;
    }
#endif
}

/* The end made non-inheritable: 1, 0 when it is no open descriptor or handle (Linux: no SOCK_SEQPACKET socket) */
static int bc_private(long long fd) {
#ifdef _WIN32
    return SetHandleInformation((HANDLE)(intptr_t)fd, HANDLE_FLAG_INHERIT, 0) != 0;
#else
    int flags = fcntl((int)fd, F_GETFD), type = 0;
    socklen_t tn = sizeof type;
    if (flags < 0 || getsockopt((int)fd, SOL_SOCKET, SO_TYPE, &type, &tn) != 0 || type != SOCK_SEQPACKET) return 0;
    return fcntl((int)fd, F_SETFD, flags | FD_CLOEXEC) == 0;
#endif
}

/* What bc_claim found and bc_open has not taken yet: 0 none, 1 the ends below (private), -1 a variable that named no
   usable ends */
static int bc_claimed;
static long long bc_claimed_rd = -1, bc_claimed_wr = -1;

int bc_claim(void) {
    const char *value = getenv(LONGSHOT_BUILDER_CHANNEL);
    long long rd, wr;
    if (!value || !value[0]) return bc_claimed;
    bc_claimed = bc_parse_env(value, &rd, &wr) == BC_ENDS && bc_private(rd) && (rd == wr || bc_private(wr)) ? 1 : -1;
    if (bc_claimed == 1) bc_claimed_rd = rd, bc_claimed_wr = wr;
#ifdef _WIN32
    _putenv_s(LONGSHOT_BUILDER_CHANNEL, "");
#else
    unsetenv(LONGSHOT_BUILDER_CHANNEL);
#endif
    return bc_claimed;
}

static void bc_quiet_sigpipe(void) {
#ifndef _WIN32
    struct sigaction old;
    if (sigaction(SIGPIPE, NULL, &old) == 0 && old.sa_handler == SIG_DFL) signal(SIGPIPE, SIG_IGN);
#endif
}

int bc_open(bc_channel *c) {
    char msg[4096];
    c->rd = c->wr = -1;
    c->id = 0;
    {
        const int claimed = bc_claim();
        bc_claimed = 0;   /* (taken: a later bc_open with no new variable has no channel) */
        if (claimed != 1) return claimed;
    }
    c->rd = bc_claimed_rd;
    c->wr = bc_claimed_wr;
    bc_claimed_rd = bc_claimed_wr = -1;
    bc_quiet_sigpipe();
    {
        /* (with the stamp of the builder that built this game: the one that starts it refuses another's. The define
           holds no quote, backslash or control character: build_compile's stamp_define) */
        char hello[512];
        const char *stamp = hos_build_stamp();
        if (strlen(stamp) > 256) stamp = "";
        snprintf(hello, sizeof hello, "{\"id\":1,\"op\":\"hello\",\"v\":%d,\"stamp\":\"%s\"}", BC_PROTOCOL, stamp);
        c->id = 1;
        if (bc_send(c, hello) != 1) goto closed;
    }
    /* (the builder's answer to hello: ok, and the version this speaks. An event may come before it: skipped) */
    do {
        if (bc_read_message(c, msg, sizeof msg) != 1) goto closed;
    } while (!strncmp(msg, "{\"event\"", 8));
    if (!strstr(msg, "\"id\":1") || !strstr(msg, "\"ok\":true") || !strstr(msg, "\"v\":1")) goto closed;
    return 1;
closed:
    bc_close(c);
    return -1;
}

int bc_send(bc_channel *c, const char *msg) {
    size_t n = strlen(msg);
    if (c->wr < 0 || n > BC_LINE_MAX) return -1;
    /* (a run of frames, each but the last with BC_MORE; an empty message is one empty frame) */
    do {
        const size_t part = n > BC_PAYLOAD_MAX ? BC_PAYLOAD_MAX : n;
        if (bc_send_frame(c, n > part ? BC_MORE : 0, msg, part) != 0) return -1;
        msg += part;
        n -= part;
    } while (n);
    return 1;
}

int bc_request(bc_channel *c, const char *op, const char *args_json, unsigned long long *id) {
    char msg[65536];
    size_t n = bc_format_request(msg, sizeof msg, c->id + 1, op, args_json);
    if (n == 0) return -1;
    c->id++;
    if (id) *id = c->id;
    return bc_send(c, msg);
}

int bc_read_message(bc_channel *c, char *msg, size_t cap) {
    size_t len = 0;
    if (c->rd < 0 || !cap) return -1;
    for (;;) {
        BcFrame f;
        const int r = bc_recv_frame(c, &f);
        if (r == 1) return len ? -1 : 0;   /* (the end in the middle of a message is an error) */
        if (r != BC_PARSE_OK) return -1;
        const int joined = bc_join(msg, &len, cap, &f);
        if (joined != 0) return joined;
    }
}

void bc_close(bc_channel *c) {
#ifdef _WIN32
    if (c->rd >= 0) CloseHandle((HANDLE)(intptr_t)c->rd);
    if (c->wr >= 0 && c->wr != c->rd) CloseHandle((HANDLE)(intptr_t)c->wr);
#else
    if (c->rd >= 0) close((int)c->rd);
    if (c->wr >= 0 && c->wr != c->rd) close((int)c->wr);
#endif
    c->rd = c->wr = -1;
}

int bc_has_channel(void) { return bc_claimed == 1; }

int bc_take(long long *rd, long long *wr) {
    const int claimed = bc_claim();
    bc_claimed = 0;
    if (claimed != 1) return claimed;
    *rd = bc_claimed_rd;
    *wr = bc_claimed_wr;
    bc_claimed_rd = bc_claimed_wr = -1;
    bc_quiet_sigpipe();
    return 1;
}

int bc_restart_to_apply(void) {
    bc_channel c;
    char msg[4096], want[40];
    unsigned long long id = 0;
    int ok = -1;
    const int opened = bc_open(&c);
    if (opened != 1) return opened;
    if (bc_request(&c, "restart_to_apply", NULL, &id) == 1) {
        snprintf(want, sizeof want, "{\"id\":%llu,", id);
        /* (its answer; an event before it skipped) */
        while (bc_read_message(&c, msg, sizeof msg) == 1) {
            if (!strncmp(msg, "{\"event\"", 8)) continue;
            if (!strncmp(msg, want, strlen(want)) && strstr(msg, "\"ok\":true")) ok = 1;
            break;
        }
    }
    bc_close(&c);
    return ok;
}
