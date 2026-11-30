"""The game's side of its channel to the builder (host/builder_channel.{h,c}; docs/dev/reference/build.md, "The game's
channel to its builder"): the framing by behaviour (a request's text, the BC_JSON frames and their runs, the variable's
value), the open on a real SOCK_SEQPACKET socket pair (the end made close-on-exec so nothing the game starts has it, the
variable taken out of the environment, hello sent and its answer checked, a message longer than a frame both ways), and
the constants the builder's side (build_core::channel, build_core::frame, build_driver::channel) shares. Linux's I/O; Windows' branches are compiled by scripts/check_host_compile.py. No game or GPU.

python -I -B tests/test_builder_channel.py [--cc gcc]
"""
import argparse
import re
import subprocess
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cc", "gcc"]

ROOT = Path(__file__).resolve().parents[1]

CHANNEL_TEST = r"""
#include "builder_channel.h"
#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static void request_messages(void) {
    char out[128];
    assert(bc_format_request(out, sizeof out, 7, "profile", NULL) > 0);
    assert(!strcmp(out, "{\"id\":7,\"op\":\"profile\",\"args\":{}}"));
    assert(bc_format_request(out, sizeof out, 12345678901ULL, "set_mods", "{\"mods\":[]}") > 0);
    assert(!strcmp(out, "{\"id\":12345678901,\"op\":\"set_mods\",\"args\":{\"mods\":[]}}"));
    assert(bc_format_request(out, sizeof out, 0, "a", NULL) > 0 && strstr(out, "\"id\":0,"));
    /* (an op that is no name, an op too long, a request that does not fit) */
    assert(!bc_format_request(out, sizeof out, 1, "", NULL) && !bc_format_request(out, sizeof out, 1, NULL, NULL));
    assert(!bc_format_request(out, sizeof out, 1, "Upper", NULL) && !bc_format_request(out, sizeof out, 1, "a\"b", NULL));
    assert(!bc_format_request(out, sizeof out, 1, "../x", NULL));
    assert(!bc_format_request(out, sizeof out, 1, "abcdefghijklmnopqrstuvwxyz0123456", NULL));
    assert(!bc_format_request(out, 20, 1, "profile", NULL));
}

static size_t raw(uint8_t *b, unsigned type, unsigned flags, unsigned len, size_t body) {
    b[0] = (uint8_t)type, b[1] = (uint8_t)(type >> 8), b[2] = (uint8_t)flags, b[3] = (uint8_t)(flags >> 8);
    bc_put32(b + 4, len);
    memset(b + 8, 'x', body);
    return 8 + body;
}

/* The same vectors as build_core::frame's tests (the_builder_channel_takes_its_one_type_with_more_alone, and the run) */
static void frames(void) {
    static uint8_t b[BC_HEADER + BC_PAYLOAD_MAX + 64];
    BcFrame f;
    size_t n = raw(b, BC_JSON, 0, 2, 2);
    assert(bc_frame_parse(b, n, 0, 0, &f) == BC_PARSE_OK && f.length == 2 && f.payload == b + 8);
    assert(bc_frame_parse(b, n, 0, 1, &f) == BC_PARSE_TYPE && "a request where a reply is wanted");
    n = raw(b, BC_JSON | BC_REPLY, BC_MORE, 1, 1);
    assert(bc_frame_parse(b, n, 0, 1, &f) == BC_PARSE_OK && f.flags == BC_MORE);
    n = raw(b, BC_JSON, 2, 0, 0);
    assert(bc_frame_parse(b, n, 0, 0, &f) == BC_PARSE_FLAGS);
    n = raw(b, 4, 0, 0, 0);   /* (another connection's type) */
    assert(bc_frame_parse(b, n, 0, 0, &f) == BC_PARSE_TYPE);
    n = raw(b, BC_JSON, 0, 2, 2);
    assert(bc_frame_parse(b, n, 1, 0, &f) == BC_PARSE_OVERSIZE);
    assert(bc_frame_parse(b, 9, 0, 0, &f) == BC_PARSE_LENGTH);
    assert(bc_frame_parse(b, 7, 0, 0, &f) == BC_PARSE_SHORT);
    n = raw(b, BC_JSON, 0, BC_PAYLOAD_MAX + 1, 4);
    assert(bc_frame_parse(b, n, 0, 0, &f) == BC_PARSE_OVERSIZE);
    /* (a run joined: "ab" then "c"; one that does not fit) */
    char msg[8];
    size_t len = 0;
    uint8_t p1[] = {'a', 'b'}, p2[] = {'c'};
    BcFrame m1 = {BC_JSON, BC_MORE, 2, p1}, m2 = {BC_JSON, 0, 1, p2};
    assert(bc_join(msg, &len, sizeof msg, &m1) == 0 && bc_join(msg, &len, sizeof msg, &m2) == 1 && !strcmp(msg, "abc"));
    len = 0;
    assert(bc_join(msg, &len, 3, &m1) == 0 && bc_join(msg, &len, 3, &m2) == -1);
}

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

static int cloexec(int fd) { return (fcntl(fd, F_GETFD) & FD_CLOEXEC) != 0; }

/* The builder's side of a pair: a message said (as its frames, BC_REPLY set), a message the game sent read whole */
static void say(int sock, const char *msg) {
    size_t n = strlen(msg);
    do {
        uint8_t frame[BC_HEADER + BC_PAYLOAD_MAX];
        const size_t part = n > BC_PAYLOAD_MAX ? BC_PAYLOAD_MAX : n;
        const size_t len = bc_frame_put(frame, sizeof frame, BC_JSON | BC_REPLY, n > part ? BC_MORE : 0, msg, part);
        assert(len && send(sock, frame, len, 0) == (ssize_t)len);
        msg += part, n -= part;
    } while (n);
}
static int heard(int sock, char *msg, size_t cap) {
    static uint8_t buf[BC_HEADER + BC_PAYLOAD_MAX + 1];
    size_t len = 0;
    for (;;) {
        BcFrame f;
        const ssize_t n = recv(sock, buf, sizeof buf, 0);
        if (n <= 0) return 0;
        assert(bc_frame_parse(buf, (size_t)n, 0, 0, &f) == BC_PARSE_OK);
        const int j = bc_join(msg, &len, cap, &f);
        if (j) return j;
    }
}
static void pair(int sv[2]) {
    assert(socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sv) == 0);
    /* (the game's end as the builder leaves it: inheritable) */
    fcntl(sv[1], F_SETFD, 0);
}

static void open_on_a_socket_pair(void) {
    int sv[2], p[2];
    char value[64], msg[256];
    static bc_channel ch;
    unsigned long long id = 0;
    pair(sv);
    /* (what the builder would have said: its answer to hello, an event, then an answer to the first request) */
    say(sv[0], "{\"id\":1,\"ok\":true,\"result\":{\"v\":1,\"builder\":\"x\",\"ops\":[\"hello\"]}}");
    say(sv[0], "{\"event\":\"profile_changed\"}");
    say(sv[0], "{\"id\":2,\"ok\":true,\"result\":{}}");
    snprintf(value, sizeof value, "%d", sv[1]);
    /* (none: not a channel, nothing changed) */
    unsetenv(LONGSHOT_BUILDER_CHANNEL);
    assert(bc_open(&ch) == 0);
    setenv(LONGSHOT_BUILDER_CHANNEL, "junk", 1);
    assert(bc_open(&ch) == -1);
    setenv(LONGSHOT_BUILDER_CHANNEL, "1000", 1);
    assert(bc_open(&ch) == -1 && "a descriptor that is not open");
    setenv(LONGSHOT_BUILDER_CHANNEL, "5,6", 1);
    assert(bc_open(&ch) == -1 && "two numbers: Windows' pipes, not Linux's socket");
    assert(pipe(p) == 0);
    snprintf(msg, sizeof msg, "%d", p[0]);
    setenv(LONGSHOT_BUILDER_CHANNEL, msg, 1);
    assert(bc_open(&ch) == -1 && "a pipe is not the socket");
    close(p[0]), close(p[1]);
    setenv(LONGSHOT_BUILDER_CHANNEL, value, 1);
    assert(bc_open(&ch) == 1);
    /* (the end close-on-exec: nothing the game starts has it; the variable gone from the environment) */
    assert(cloexec(sv[1]) && ch.rd == sv[1] && ch.wr == sv[1]);
    assert(!getenv(LONGSHOT_BUILDER_CHANNEL));
    /* (hello went out, one frame) */
    assert(heard(sv[0], msg, sizeof msg) == 1 && !strcmp(msg, "{\"id\":1,\"op\":\"hello\",\"v\":1,\"stamp\":\"\"}"));   /* (version.c with no stamp) */
    /* (the event, then a request and the answer behind it) */
    assert(bc_read_message(&ch, msg, sizeof msg) == 1 && !strcmp(msg, "{\"event\":\"profile_changed\"}"));
    assert(bc_request(&ch, "profile", NULL, &id) == 1 && id == 2);
    assert(heard(sv[0], msg, sizeof msg) == 1 && !strncmp(msg, "{\"id\":2,\"op\":\"profile\"", 20));
    assert(bc_read_message(&ch, msg, sizeof msg) == 1 && strstr(msg, "\"id\":2"));
    assert(bc_request(&ch, "Bad Op", NULL, &id) == -1);
    /* (a message longer than a frame both ways: a run of three, joined) */
    static char big[2 * BC_PAYLOAD_MAX + 100], back[sizeof big];
    memset(big, 'y', sizeof big - 1);
    big[sizeof big - 1] = 0;
    assert(bc_send(&ch, big) == 1 && heard(sv[0], back, sizeof back) == 1 && !strcmp(back, big));
    say(sv[0], big);
    assert(bc_read_message(&ch, back, sizeof back) == 1 && !strcmp(back, big));
    /* (a frame that breaks the rules: a request where a reply is wanted) */
    {
        uint8_t frame[16];
        const size_t len = bc_frame_put(frame, sizeof frame, BC_JSON, 0, "{}", 2);
        assert(send(sv[0], frame, len, 0) == (ssize_t)len);
        assert(bc_read_message(&ch, msg, sizeof msg) == -1);
    }
    /* (the builder's end closed: the end of the stream; and a write to it is an error, not a signal) */
    close(sv[0]);
    assert(bc_read_message(&ch, msg, sizeof msg) == 0);
    assert(bc_request(&ch, "profile", NULL, NULL) == -1);
    bc_close(&ch);
    assert(ch.rd == -1 && ch.wr == -1);
}

/* bc_claim at the start: the end private and the variable gone before anything is started; bc_open later takes it.
   An event before the answer to hello is skipped, not taken for it. */
static void claimed_at_the_start(void) {
    int sv[2];
    char value[64], msg[256];
    static bc_channel ch;
    pair(sv);
    say(sv[0], "{\"event\":\"profile_changed\"}");
    say(sv[0], "{\"id\":1,\"ok\":true,\"result\":{\"v\":1}}");
    snprintf(value, sizeof value, "%d", sv[1]);
    setenv(LONGSHOT_BUILDER_CHANNEL, value, 1);
    assert(bc_claim() == 1);
    assert(cloexec(sv[1]) && !getenv(LONGSHOT_BUILDER_CHANNEL));
    assert(bc_open(&ch) == 1);
    assert(heard(sv[0], msg, sizeof msg) == 1 && !strncmp(msg, "{\"id\":1,\"op\":\"hello\"", 20));
    /* (taken: no second channel from the same end) */
    static bc_channel again;
    assert(bc_open(&again) == 0);
    /* (a message too long for the caller's room: -1, and the channel is no use after it) */
    static char big[2 * BC_PAYLOAD_MAX + 100];
    memset(big, 'y', sizeof big - 1);
    say(sv[0], big);
    assert(bc_read_message(&ch, msg, sizeof msg) == -1);
    close(sv[0]);
    bc_close(&ch);
}

/* The menu's Restart now through the builder (host/hos_relaunch.c, game_restart_via_builder): restart_to_apply sent
   after hello, the builder's yes taken (an event before it skipped), the channel closed; no channel: 0, nothing sent;
   a builder that says no or closes: -1. */
static int restart_with(const char *const *said, char sent[2][256]) {
    int sv[2];
    char value[64];
    pair(sv);
    for (; *said; said++) say(sv[0], *said);
    shutdown(sv[0], SHUT_WR);
    snprintf(value, sizeof value, "%d", sv[1]);
    setenv(LONGSHOT_BUILDER_CHANNEL, value, 1);
    assert(bc_claim() == 1 && bc_has_channel());
    const int r = bc_restart_to_apply();
    assert(!bc_has_channel() && "taken");
    sent[0][0] = sent[1][0] = 0;
    for (int i = 0; i < 2; i++)
        if (heard(sv[0], sent[i], 256) != 1) break;
    close(sv[0]);
    return r;
}

static void restart_to_apply(void) {
    char sent[2][256];
    const char *hello = "{\"id\":1,\"ok\":true,\"result\":{\"v\":1}}";
    unsetenv(LONGSHOT_BUILDER_CHANNEL);
    assert(!bc_has_channel() && bc_restart_to_apply() == 0);
    const char *yes[] = {hello, "{\"event\":\"profile_changed\"}", "{\"id\":2,\"ok\":true,\"result\":{}}", NULL};
    assert(restart_with(yes, sent) == 1);
    assert(!strncmp(sent[0], "{\"id\":1,\"op\":\"hello\"", 20) && !strcmp(sent[1], "{\"id\":2,\"op\":\"restart_to_apply\",\"args\":{}}"));
    const char *no[] = {hello, "{\"id\":2,\"ok\":false,\"code\":\"x\",\"text\":\"no\"}", NULL};
    assert(restart_with(no, sent) == -1);
    const char *closed[] = {hello, NULL};
    assert(restart_with(closed, sent) == -1 && "closed before its answer");
    const char *other[] = {hello, "{\"id\":21,\"ok\":true,\"result\":{}}", NULL};
    assert(restart_with(other, sent) == -1 && "another request's answer");
}

int main(void) {
    request_messages();
    frames();
    the_variable();
    open_on_a_socket_pair();
    claimed_at_the_start();
    restart_to_apply();
    puts("builder channel: ok");
    return 0;
}
"""


def sources():
    """The game's constants are the builder's"""
    header = (ROOT / "host" / "builder_channel.h").read_text(encoding="utf-8")
    core = (ROOT / "builder" / "crates" / "build-core" / "src" / "channel.rs").read_text(encoding="utf-8")
    driver = (ROOT / "builder" / "crates" / "build-driver" / "src" / "channel.rs").read_text(encoding="utf-8")
    name = re.search(r'#define LONGSHOT_BUILDER_CHANNEL "([A-Z_]+)"', header).group(1)
    if f'pub const ENV: &str = "{name}";' not in core:
        raise SystemExit("build_core::channel::ENV is not host/builder_channel.h's LONGSHOT_BUILDER_CHANNEL")
    version = re.search(r"#define BC_PROTOCOL (\d+)", header).group(1)
    if f"pub const VERSION: u64 = {version};" not in core or "pub const VERSION: u64 = build_core::channel::VERSION;" not in driver:
        raise SystemExit("build_core::channel::VERSION (build_driver's) is not host/builder_channel.h's BC_PROTOCOL")
    if "pub const LINE_MAX: usize = frame::MESSAGE_MAX;" not in driver or "#define BC_LINE_MAX (1u << 20)" not in header:
        raise SystemExit("the longest message is not the same on both sides")
    frame = (ROOT / "builder" / "crates" / "build-core" / "src" / "frame.rs").read_text(encoding="utf-8")
    for c, r in (("BC_JSON", "BUILDER_JSON"), ("BC_MORE", "MORE")):
        ours = re.search(rf"#define {c} (0x[0-9a-f]+|\d+)u", header).group(1)
        theirs = re.search(rf"pub const {r}: u16 = (0x[0-9a-f]+|\d+);", frame).group(1)
        if int(ours, 0) != int(theirs, 0):
            raise SystemExit(f"build_core::frame::{r} is not host/builder_channel.h's {c}")
    if "pub const MESSAGE_MAX: usize = 1 << 20;" not in frame:
        raise SystemExit("build_core::frame::MESSAGE_MAX is not BC_LINE_MAX")
    main = (ROOT / "host" / "hos_main.c").read_text(encoding="utf-8")
    # (refused by name from host/env_own.h's path list, written from build_core::env_own)
    own = (ROOT / "host" / "env_own.h").read_text(encoding="utf-8")
    by_name = own[own.index("hos_env_path_by_name[] = {"):]
    by_name = by_name[:by_name.index("};")]
    if ('"LONGSHOT_BUILDER_CHANNEL",' not in by_name or '#include "env_own.h"' not in main
            or "for (const char *const *n = hos_env_path_by_name; *n; n++) names_file |= !strcmp(name, *n);" not in main):
        raise SystemExit("hos_main.c: longshot_env.txt may set LONGSHOT_BUILDER_CHANNEL (it must refuse it)")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default="gcc")
    args = parser.parse_args()
    sources()
    scratch = ROOT / "target" / "test-scratch"
    scratch.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="builder-channel-", dir=scratch) as tmp:
        src, exe = Path(tmp) / "channel_test.c", Path(tmp) / "channel-test"
        src.write_text(CHANNEL_TEST, encoding="utf-8")
        subprocess.run([args.cc, "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-I", str(ROOT / "host"), str(src),
                        str(ROOT / "host" / "builder_channel.c"), str(ROOT / "host" / "version.c"), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
    print("PASS: the game's channel to its builder")


if __name__ == "__main__":
    main()
