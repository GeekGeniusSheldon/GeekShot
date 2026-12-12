# The asset patch format (`.lspatch`)

An asset patch is a mod's change to one of the game's files, shipped as the change alone: a binary diff of the
file's **decompressed** bytes against the game's own. A mod ships it as `romfs/<game path>.lspatch`
([files.md](files.md#asset-patches) says how Longshot serves it, [`mod asset`](tools.md#asset) makes one). This page is
the format's specification, for anyone writing another tool or loader that reads or writes it. It is small on
purpose: a reader is an afternoon's work.

Asset patches are the recommended way to ship a changed game file, over a whole file and over the emulators' IPS
patches (`romfs_ext/<path>.ips`, which Longshot also applies, [files.md](files.md#emulator-mods-romfslite-and-romfs_ext)):

- they diff the **decompressed** content, so a small edit is a small patch whatever the compressor did with the rest,
  and they keep working when the compressed file is written anew;
- they name the **original's SHA-256**, so a patch applied to another version of the file (a game update) is refused,
  never turned into a damaged file; IPS has no such check;
- they copy what the diff finds in the original from the player's own file, and store the rest. That rest is the
  author's changes, and can be more: what the diff does not find is stored as added bytes, which can include some unchanged bytes beside an edit (a span
  shorter than the 16 bytes it matches by) or, for a file it finds nothing of (a very short one, or one rewritten
  throughout), the whole result. `mod asset diff` says each patch's size: a patch near the file's own size holds most
  of the file.

## Layout

All integers are **little-endian**. A patch is a head of 100 bytes, then the body.

| Offset | Size | Field |
|---:|---:|---|
| 0 | 8 | magic: `4C 53 50 41 54 43 48 00` (`LSPATCH` and a NUL) |
| 8 | 4 | version: `1` (u32) |
| 12 | 8 | `original_len`: the original's length in bytes (u64) |
| 20 | 8 | `result_len`: the result's length in bytes (u64) |
| 28 | 32 | `original_sha256`: SHA-256 of the original's bytes |
| 60 | 32 | `result_sha256`: SHA-256 of the result's bytes |
| 92 | 8 | `body_len`: the body's length in bytes (u64); the file's length is exactly `100 + body_len` |
| 100 | `body_len` | the body: one zstd frame |

The original and the result are the **plain bytes**: for a file whose RomFS path ends in `.zs` (a zstd frame, many of
the game's made with a dictionary of `Pack/ZsDic.pack.zs`), the decompressed content; for any other file, its bytes.
The game path in the patch's name keeps its `.zs`: `romfs/UI/Title.bntx.zs.lspatch` patches `UI/Title.bntx.zs`.

### The body

The body is a single zstd frame ([RFC 8878](https://www.rfc-editor.org/rfc/rfc8878)) made **without a dictionary**.
A reader must accept any valid frame of that kind: compressed, raw and RLE blocks, with or without the frame content
size, with or without the content checksum (a reader may check it), any window size up to 8 MiB (`WINDOW_MAX`; a frame
asking for a larger window, or a single-segment frame whose content size is larger, is refused: a writer keeps its
window within it). Exactly one frame, and nothing after it: bytes after the frame are refused. Longshot writes it with the fastest level of a standard encoder; a writer may use any level.

Decompressed, the body is:

```text
varint  ops_len        bytes of the op stream
bytes   ops[ops_len]   the op stream
bytes   added[...]     every added byte, in the ops' order, to the body's end
```

The op stream is a sequence of ops, each three varints, the third only when the op copies:

```text
varint  add_len        bytes taken from `added` and appended to the result
varint  copy_len       bytes then copied from the original and appended
varint  copy_step      (only when copy_len > 0) zigzag of: copy_from - last_copy_end
```

- `copy_from` is the offset in the original the copy starts at. `last_copy_end` starts at 0 and becomes
  `copy_from + copy_len` after each copy. Encoding the start as a step from the last copy's end keeps the stream
  small for the common case, a copy that goes on where the last one stopped (step 0).
- A **varint** is LEB128, unsigned: 7 bits a byte, least significant group first, the high bit set on every byte but
  the last. At most 10 bytes; a value must fit in 64 bits.
- **Zigzag** maps a signed 64-bit `n` to `(n << 1) ^ (n >> 63)` (arithmetic shift): 0, -1, 1, -2 ... become 0, 1, 2,
  3 ...; decoded as `(v >> 1) ^ -(v & 1)`.

## Applying

1. Read the head. Refuse it when the magic is not `LSPATCH\0` (not a patch), the version is not 1 (a newer format),
   `original_len` or `result_len` is over 256 MiB (Longshot's limit; another reader may set a lower one, never a
   higher one it cannot allocate), or `100 + body_len` is not the file's length.
2. Check the original: its length is `original_len` and its SHA-256 is `original_sha256`. Otherwise refuse: **the
   patch was made from another version of the file**. Say so to the player; never apply it anyway.
3. Read the body as a stream, never whole: first `ops_len`, refused when it is over `result_len + 64` (a writer keeps
   the ops within it; Longshot's writes a single add of the whole result past it), then the op stream, then each
   add's bytes as its op needs them, straight into the result. A reader then holds the result, the ops and the
   decoder's window, whatever the frame would inflate to.
4. Run the ops from the start of the op stream to its end. For each op: refuse an op whose `add_len` and `copy_len`
   are both 0; append `add_len` bytes of `added` (refuse when fewer are left, or when the result would pass
   `result_len`); then, when `copy_len > 0`, compute `copy_from`, and refuse when it is negative or
   `copy_from + copy_len` is past the original's end, or the result would pass `result_len`; append the copy.
5. Refuse when added bytes are left over, the op stream ends inside an op, or the frame does not end where the body
   does.
6. Check the result: its length is `result_len` and its SHA-256 is `result_sha256`. Otherwise refuse (a damaged patch).
7. Serve the result as the file at the game path: for a `.zs` path, compressed again as a zstd frame the game reads
   (Longshot writes one of raw blocks with its content size, which the game's decoder reads without dictionaries).

A refused patch leaves the file as it would be without it. Every check is required: a patch comes from a mod and is
untrusted.

## Making one

Any diff that produces ops in this form is valid: a reader does not care how the ops were found. Longshot's
(game/crates/content/src/binpatch.rs) is xdelta's approach: it indexes the original by a hash of each aligned
16-byte block, scans the result with a rolling hash of the same width, extends each match forward and backward as far
as the bytes agree, and adds what lies between matches. On a 50 MiB file it makes a patch of a few local edits in
about 0.13 s (163 bytes) and applies it in about 0.08 s, in a release build on a desktop PC.

## A worked example

The original is `hello` (`68 65 6C 6C 6F`), the result `jello` (`6A 65 6C 6C 6F`). A file this short has no 16-byte
block to match, so it is one op that adds all five bytes (a writer could as well add `6A` and copy 4 bytes from offset
1). Longshot's patch, 125 bytes:

```text
4C 53 50 41 54 43 48 00                          magic "LSPATCH\0"
01 00 00 00                                      version 1
05 00 00 00 00 00 00 00                          original_len 5
05 00 00 00 00 00 00 00                          result_len 5
2C F2 4D BA 5F B0 A3 0E 26 E8 3B 2A C5 B9 E2 9E  SHA-256("hello")
1B 16 1E 5C 1F A7 42 5E 73 04 33 62 93 8B 98 24
18 7C 9B CE EB 91 9E 1B 3E 6D 20 FA 50 EC AB F7  SHA-256("jello")
D9 D5 0B 53 43 E8 F9 A3 D9 12 AB B1 39 29 10 2E
19 00 00 00 00 00 00 00                          body_len 25
28 B5 2F FD 04 38 65 00 00 8C 00 00 02 05 00 6A  the body: a zstd frame
65 6C 6C 6F 00 B3 E1 4A D0
```

The body decompresses to 8 bytes, `02 05 00 6A 65 6C 6C 6F`: `ops_len` 2, one op (`add_len` 5, `copy_len` 0, so no
step), then the added bytes `jello`.

## Test vectors

[game/crates/content/vectors/lspatch.json](../../game/crates/content/vectors/lspatch.json) holds made-up files and
their patches, in hex: `apply`, each `original`, `patch` and the `result` it must make; `refuse`, patches a reader must
refuse, each with the kind of error (`not_a_patch`, `version`, `other_original`, `too_large`, `corrupt`). Longshot's
tests check the file against the code (`cargo test -p content the_vectors`); check your reader against it too. A
writer's patches need not be byte for byte Longshot's: check that they apply to make the result.

## Versions

Version 1 is this page. A new version gets a new number in the head; a reader refuses a version it does not know,
and says the patch needs a newer tool.
