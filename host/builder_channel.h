/* (longshot) The game's side of its channel to the builder that started it (docs/dev/reference/build.md, "The game's
   channel to its builder"; builder/crates/build-core/src/channel.rs gives the ends, build-driver/src/channel.rs serves them).

   One link, whose game end the builder passes to this process alone: Linux, one AF_UNIX SOCK_SEQPACKET socket of a pair,
   LONGSHOT_BUILDER_CHANNEL "<fd>"; Windows, two anonymous pipes, one each way, "<read>,<write>" (the handle values of the
   builder's replies and of this process's requests). Every message is a frame of build_core::frame's format (below: an 8-byte
   header, at most BC_PAYLOAD_MAX bytes): type BC_JSON, the game's requests plain and the builder's replies and events
   with BC_REPLY set, the payload one JSON message (a line's text, no newline). A message over BC_PAYLOAD_MAX goes
   as a run of frames, each but the last with BC_MORE in its flags, joined up to BC_LINE_MAX. Linux: one datagram is one
   frame, and an fd may travel beside it (SCM_RIGHTS; this client takes none and closes what comes). Windows: the pipes
   are byte streams, a frame read as its header then its payload. A request {"id":N,"op":"name","args":{...}}, a reply
   {"id":N,"ok":true,"result":...} or {"id":N,"ok":false,"code":"...","text":"..."}, and events {"event":"..."} unasked.
   The first request is hello.
   bc_claim, at the game's start (hos_main.c, right after the hand-over has read the variable), makes the ends
   close-on-exec (non-inheritable on Windows) and takes the variable out of the environment, so nothing this process
   starts has them; bc_open later opens the ends it kept. The builder answers what it is typed to answer and nothing else; every
   reply and event is data from another program, checked by what reads it.

   The menu's Restart now uses it when a mod's code waits for a build (bc_restart_to_apply: host/hos_relaunch.c asks the
   game, game/game.h game_restart_via_builder). The pure parts below are plain C: tests/test_builder_channel.py builds them with
   builder_channel.c on Linux. */
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* ---- the frames (build_core::frame: an 8-byte header, little-endian u16 type, u16 flags, u32 length, then at most
   BC_PAYLOAD_MAX bytes; a reply's type has BC_REPLY set) ---- */
#define BC_HEADER 8u
#define BC_PAYLOAD_MAX (16u << 10)
#define BC_REPLY 0x8000u
enum {   /* (what bc_frame_parse says of a frame: build_core::frame::ParseError) */
    BC_PARSE_OK = 0,
    BC_PARSE_SHORT = -1,      /* less than a header */
    BC_PARSE_OVERSIZE = -2,   /* a length over BC_PAYLOAD_MAX, or a datagram cut */
    BC_PARSE_LENGTH = -3,     /* the length is not what came */
    BC_PARSE_FLAGS = -4,      /* flags other than BC_MORE */
    BC_PARSE_TYPE = -5,       /* not BC_JSON, or a request where a reply is wanted (or the other way) */
};
typedef struct {
    uint16_t type, flags;
    uint32_t length;
    const uint8_t *payload;
} BcFrame;
static inline uint32_t bc_le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static inline void bc_put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v, p[1] = (uint8_t)(v >> 8), p[2] = (uint8_t)(v >> 16), p[3] = (uint8_t)(v >> 24); }
/* a frame of type and flags into out (cap): its size, 0 when the payload is over the limit or out too small */
static inline size_t bc_frame_put(uint8_t *out, size_t cap, uint16_t type, uint16_t flags, const void *payload, size_t n) {
    if (n > BC_PAYLOAD_MAX || cap < BC_HEADER + n) return 0;
    out[0] = (uint8_t)type, out[1] = (uint8_t)(type >> 8), out[2] = (uint8_t)flags, out[3] = (uint8_t)(flags >> 8);
    bc_put32(out + 4, (uint32_t)n);
    if (n) memcpy(out + BC_HEADER, payload, n);
    return BC_HEADER + n;
}

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define LONGSHOT_BUILDER_CHANNEL "LONGSHOT_BUILDER_CHANNEL"
/* The protocol's version (build_driver::channel::VERSION) and the most bytes of a message (LINE_MAX, all its frames') */
#define BC_PROTOCOL 1
#define BC_LINE_MAX (1u << 20)
/* The builder channel's one frame type (build_core::frame::BUILDER_JSON): outside the types of the builder's other
   connections (game/crates/longshot-game builder_link/slots.rs, 1 to 13), and the flag of a frame whose message goes on in the next one (build_core::frame::MORE) */
#define BC_JSON 14u
#define BC_MORE 0x0001u
/* How many numbers LONGSHOT_BUILDER_CHANNEL holds: Linux, the socket; Windows, the two pipes' ends */
#ifdef _WIN32
#define BC_ENDS 2
#else
#define BC_ENDS 1
#endif

/* "<a>" or "<a>,<b>": how many numbers (1, *rd and *wr both a; 2, a and b), 0 when it is not that */
static inline int bc_parse_env(const char *value, long long *rd, long long *wr) {
    long long v[2] = {0, 0};
    int part = 0, digits = 0;
    if (!value) return 0;
    for (const char *p = value;; p++) {
        if (*p >= '0' && *p <= '9') {
            if (v[part] > (1LL << 60)) return 0;
            v[part] = v[part] * 10 + (*p - '0');
            digits++;
        } else if (*p == ',' && part == 0 && digits) {
            part = 1;
            digits = 0;
        } else if (*p == '\0' && digits) {
            break;
        } else {
            return 0;
        }
    }
    *rd = v[0];
    *wr = part ? v[1] : v[0];
    return part + 1;
}

/* A request {"id":N,"op":"name","args":ARGS} (args_json NULL: {}) in out, NUL-ended; its length, or 0 when the op is no
   name an op can have (a-z, 0-9, _, 1 to 32) or it does not fit. args_json is not checked: it must be one JSON object. */
static inline size_t bc_format_request(char *out, size_t cap, unsigned long long id, const char *op,
                                       const char *args_json) {
    size_t n = 0, opn = op ? strlen(op) : 0, i;
    static const char head[] = "{\"id\":", mid[] = ",\"op\":\"", args[] = "\",\"args\":";
    char num[24];
    int d = 0;
    if (opn == 0 || opn > 32) return 0;
    for (i = 0; i < opn; i++)
        if (!((op[i] >= 'a' && op[i] <= 'z') || (op[i] >= '0' && op[i] <= '9') || op[i] == '_')) return 0;
    do { num[d++] = (char)('0' + id % 10); id /= 10; } while (id);
    if (!args_json) args_json = "{}";
    if (strlen(head) + (size_t)d + strlen(mid) + opn + strlen(args) + strlen(args_json) + 2 > cap) return 0;
    memcpy(out + n, head, sizeof head - 1), n += sizeof head - 1;
    while (d) out[n++] = num[--d];
    memcpy(out + n, mid, sizeof mid - 1), n += sizeof mid - 1;
    memcpy(out + n, op, opn), n += opn;
    memcpy(out + n, args, sizeof args - 1), n += sizeof args - 1;
    memcpy(out + n, args_json, strlen(args_json)), n += strlen(args_json);
    out[n++] = '}';
    out[n] = '\0';
    return n;
}

/* One frame of the builder's channel (n bytes; truncated: a datagram longer than the buffer), as build_core::frame::parse
   takes a frame but of type BC_JSON alone (with BC_REPLY when replies) and its flags 0 or BC_MORE: a
   BC_PARSE_* (build_core::frame::parse_builder) */
static inline int bc_frame_parse(const uint8_t *buf, size_t n, int truncated, int replies, BcFrame *f) {
    memset(f, 0, sizeof *f);
    if (truncated) return BC_PARSE_OVERSIZE;
    if (n < BC_HEADER) return BC_PARSE_SHORT;
    f->type = (uint16_t)(buf[0] | buf[1] << 8);
    f->flags = (uint16_t)(buf[2] | buf[3] << 8);
    f->length = bc_le32(buf + 4);
    if (f->length > BC_PAYLOAD_MAX || n > BC_HEADER + BC_PAYLOAD_MAX) return BC_PARSE_OVERSIZE;
    if (n - BC_HEADER != f->length) return BC_PARSE_LENGTH;
    if (f->flags & ~BC_MORE) return BC_PARSE_FLAGS;
    if (!!(f->type & BC_REPLY) != !!replies || (f->type & ~BC_REPLY) != BC_JSON) return BC_PARSE_TYPE;
    f->payload = buf + BC_HEADER;
    return BC_PARSE_OK;
}

/* A frame's payload added to the message being joined in msg (*len of cap, the room for a NUL kept): 1 when it was the
   last (msg NUL-ended, *len its length), 0 when more is to come, -1 when the message does not fit (or is over
   BC_LINE_MAX: the channel is no use any more) */
static inline int bc_join(char *msg, size_t *len, size_t cap, const BcFrame *f) {
    if (*len + f->length + 1 > cap || *len + f->length > BC_LINE_MAX) return -1;
    if (f->length) memcpy(msg + *len, f->payload, f->length);
    *len += f->length;
    if (f->flags & BC_MORE) return 0;
    msg[*len] = '\0';
    return 1;
}

typedef struct {
    long long rd, wr;      /* the descriptor (Linux: the same socket twice) or the handles (Windows); -1 when closed */
    unsigned long long id; /* the last request's id */
    uint8_t buf[BC_HEADER + BC_PAYLOAD_MAX + 1];
} bc_channel;

/* The channel from LONGSHOT_BUILDER_CHANNEL, hello sent and answered: 1 open; 0 when the game was not started with one
   (nothing is changed); -1 when it is there and not usable (closed, or the builder does not answer hello). Claims the
   ends first (bc_claim) when the start did not, and (Linux) ignores SIGPIPE when nothing
   handles it, so a builder that ended is a write error and not the game's end. */
int bc_open(bc_channel *c);
/* The ends from LONGSHOT_BUILDER_CHANNEL made non-inheritable and kept for bc_open, the variable taken out of the
   environment: 1 claimed, 0 none, -1 not usable ends (Linux: not one SOCK_SEQPACKET socket; Windows: not two handles;
   the variable taken out all the same). With the variable gone, what the last call claimed and bc_open has not yet
   taken. */
int bc_claim(void);
/* One message (a JSON text, no newline), as its frames: 1 sent, -1 not */
int bc_send(bc_channel *c, const char *msg);
/* A request with the next id (in *id when not NULL), formatted and sent: 1, or -1 (and for a bad op or too long args) */
int bc_request(bc_channel *c, const char *op, const char *args_json, unsigned long long *id);
/* The next message (reply or event) into msg (NUL-ended), blocking: 1, 0 at the end of the stream, -1 on an error, a
   frame that breaks the rules or a message too long for cap */
int bc_read_message(bc_channel *c, char *msg, size_t cap);
/* The ends closed */
void bc_close(bc_channel *c);
/* Asks the builder to build the game again and start it (restart_to_apply) over a channel opened for it, then closed: 1
   when it answered yes (the game then exits with 0 and the builder does the rest), 0 when the game has no channel, -1
   when it is no use or the builder said no */
int bc_restart_to_apply(void);
/* Whether the game holds a channel to its builder (bc_claim took one, and no bc_open has used it yet) */
int bc_has_channel(void);
/* The claimed ends handed over to their one owner (the game side's client, game/crates/longshot-game/src/builder_link.rs,
   which says hello and holds the channel for the run: the Mods tab's mod operations and restart_to_apply go through it):
   1 with *rd and *wr set (Linux: the same socket in both, one descriptor to close), 0 when the game has none (or they
   were taken), -1 when the variable named no usable ends. After it, bc_open and bc_restart_to_apply have no channel. */
int bc_take(long long *rd, long long *wr);
