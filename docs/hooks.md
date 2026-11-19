# Hook sites

Longshot's own changes to the game's code, and later the mods', are **hook sites**: places in the game's functions,
listed as data in one table per game build, that the lift finds by their instructions and hooks while it writes the C.
This replaces the exact-text patches over the lifted C in `nx2/oot_patches.py`, one feature at a time (the Modding API
plan's M2; the spec's sections 4 and 8).

| What | Where |
|---|---|
| The table, one per supported game build | `game/<build id>/sites.toml` |
| The reader, the resolver and the emitter | `nx2/hooks.py`, called by `nx2/lift.py` in the standalone lift |
| Each site's flag byte and callback slot | `host/game/sites.def` (the list), `host/game/sites.c`, `host/game/sites.h` |
| The checks | `tests/test_hooks.py`, `tests/test_hooks_emit.py`, and each converted feature's own (`tests/test_text_speed.py`) |

The build id is main's 40-digit build id in lower case, as `nx2/lift.py` reads it from the image (the supported dump's is
`e0f3ccfaf50065ae4ea01eb5aeb13b1a45da3348`, `e0f3ccfa` for short). A build with no folder gets no hooks, as today an
unsupported build gets none of the text patches.

## The format

```toml
format = 1
build = "e0f3ccfaf50065ae4ea01eb5aeb13b1a45da3348"   # (the folder's name)

[[site]]
name = "text.letterStep"
doc = "A text pane's letter animation is about to step: its letter count loaded, the letters' time in s0"
function = "f_80b1e140"
at = "after"
offset = 0x74                      # (ldrh w9, [x19, #0x6e]; then cbz w9 to the return)
signature_offset = 0x74
signature = "7940de69 34000009/ff00001f 37200008/fff8001f"   # (ldrh w9, [x19, #0x6e]; cbz w9, *; tbnz w8, #4, *)
shape = "data"
thread = "worker"
args = ["x19:ptr:anim", "w9:u32:letters", "s0:f32:time"]
```

That is the supported build's first site: the Insert menu's Text speed and Text size (`host/oot_text_step.c`).

| Key | What | |
|---|---|---|
| `name` | dot-separated words, each a lower-case letter then letters and digits; its C identifier is the name with `_` for `.` (`text_letterStep`) | required, unique |
| `doc` | one line: what has happened, or is about to, when the site is reached | required |
| `kind` | `code` (found by signature), or `vslot` (below) | `code` |
| `function` | the function's name in this build, `f_` and its address | required |
| `at` | `entry`: a wrapper of the function; `after`: inside it, after the instruction at `offset` | `entry` |
| `offset` | bytes from the function's entry to the instruction the hook follows; `after` only, a multiple of 4 | |
| `signature` | the instruction words that find the site (below) | required |
| `signature_offset` | bytes from the function's entry to the signature's first word, a multiple of 4 | 0 |
| `shape` | `event` (tells), `filter` (may change the outcome; a serial site only) or `data` (a rule applied in C), the spec's 8.2 | required |
| `thread` | `serial` or `worker`: where the site is reached. A filter needs `serial`; say `worker` when not sure | required |
| `args` | `<register>:<type>[:<name>]` for each register the site's subscribers read: `x` registers hold `ptr`, `u64`, `i64`; `w` ones `u32`, `i32`, `u16`, `i16`, `u8`, `i8`, `bool`; `s` ones `f32`; `d` ones `f64` | `[]` |
| `returns` | `void`, or a type: what a filter at an entry may return in x0 or s0 | `void` |
| `module` | `main`, the game's code (the SDK's functions are hooked by symbol: `nx2/entry_hooks.py`) | `main` |

The reader checks the whole table before anything is placed, and stops the lift on the first fault, naming the file, the
site and the rule. Unknown keys are faults, so a misspelt key is not silently left out.

### Signatures

A signature is a few of the function's instruction words, as the CPU reads them (little-endian 32-bit), written as 8 hex
digits each:

- `7940de69`: this exact word;
- `9100?3fd`: `?` masks a nibble;
- `34000009/ff00001f`: a value and a mask, for the fields that are not nibbles: the bits set in the mask must match. A
  branch's target (`cbz`'s imm19: `ff00001f`; `tbz`'s imm14: `fff8001f`; `b`/`bl`'s imm26: `fc000000`) and an `adrp`'s page
  move when the game is rebuilt, so they are masked; the opcode, registers and a load's offset into a structure are what
  identify the place, and stay.

At least one word must be whole (the search starts from it), at most 16. Use as few as find the site exactly once, and put
them where the hook depends on the code: the text speed signature covers the load of the letter count from the control in
x19 and the test of that count, which the callback relies on.

### What a table may hold

The project's rule is that no game file, and nothing made from one, leaves your PC. A table holds what the repository
already holds about the game's code, and no more: function names and offsets (`nx2/oot_patches.py` names some hundred
functions and labels), and a handful of instruction words per site, most of them with their operands masked, which say
which instruction is there (`ldrh w9, [x19, #0x6e]`) as `nx2/oot_patches.py`'s lifted C text and `nx2/oot_fov.py`'s
`WORDS` already do. These words are not enough to run, rebuild or recover any of the game; they are what a patch has to
name to say where it goes. Never copy more of a function into a table than the signature needs, nor data, text, assets or
any other bytes from your dump.

### `vslot` sites (planned)

A virtual method's slot in a vtable, hooked at run time by a host thunk in the slot (the plan's S3). Its address is data
per build, not a signature:

```toml
[[site]]
name = "actor.update"
kind = "vslot"
doc = "..."
vtable = 0x84a2c3b0     # (the vtable's guest address in this build: 8-aligned)
slot = 5                # (the method's index in it)
shape = "event"         # (events and data rules only: the hook runs on the caller's thread)
thread = "worker"
args = ["x0:ptr:actor"]
```

The reader checks these keys today; the lift stops on a `vslot` site with a note that it is not implemented yet (M3's
pool of trampolines does it).

## How a site is placed

At lift time, after the lift has found the game's functions:

1. **Read**: `nx2/hooks.py` reads `game/<build id>/sites.toml` for main's build id. No file, or no sites: nothing is
   placed and the lift writes exactly what it wrote without this step (parity gate 1).
2. **Resolve**: each signature is looked for in main's code as the lift translates it (after the mods' ExeFS patches are
   written into it). It must be found **exactly once**; zero or several places stop the build, naming every such site and
   up to four places. A hook is never placed by guess.
3. **Check against the lift**: the signature's place minus `signature_offset` must be a function the lift found, and the
   one `function` names; an `after` point must be a plain instruction of it (a branch has no "after" inside the function:
   pick the instruction before it and test the branch's condition in the callback, as text speed does with the letter
   count). The host must list the site in `host/game/sites.def`, or the game would not link.
4. **Emit**: the hook is recorded where the lifter's emit picks it up, never by matching lifted text:
   - `at = "entry"`: `Lifter.site_entry`; `install()`'s wrapper of the emit makes it the first line of the function,
     before the lift loads any guest register into a C local. The body is lifted and optimised as without it, locals and
     all.
   - `at = "after"`: the kit's own `Lifter.after`, the C written after an instruction (as the widescreen and field of view
     hooks are). The function keeps its registers in the context (`nx2/guest_locals.py` `keep_spliced`), since the hook
     reads and writes them there. A point inside a loop is reported in the lift's output: the hook runs each time round
     and needs a measurement.

The hook itself:

```c
{ extern volatile uint8_t hos_site_on_text_letterStep; extern A64Fn volatile hos_site_fn_text_letterStep;
  if (hos_site_on_text_letterStep) hos_site_fn_text_letterStep(c); }   /* (nx2/hooks.py: site text.letterStep) */
```

### Why a build stops here

| The lift says | Why | What to do |
|---|---|---|
| `<site>: not found` | this game's code differs at the site: another game version, or a mod's ExeFS patch over that code | turn the mod off; for a new game version, find the site again (below) |
| `<site>: found N times` | the signature is not specific enough in this build | add a word, or unmask a field |
| `its signature finds f_..., the table names f_...` | the signature found a unique place, but in another function | the signature is wrong for this build |
| `... is a cbz, not a plain instruction` | an `after` point on a branch | hook the instruction before it |
| `host/game/sites.def has no HOS_SITE line` | the host has no flag and slot for the site | add the line |
| `vslot sites ... not implemented yet` | | take the site out for now |

## Adding a site, or converting a text patch

1. Find the function and the point in the lifted C (`work/sa/gen`) and the instructions there (`capstone` over
   `work/sa/image/image.bin`, or the lifted text's labels).
2. Write the site with a short signature, and check it is unique without a lift:
   `python -I nx2/hooks.py --signature "7940de69 34000009/ff00001f"` (the places, in the image an earlier lift wrote), then
   `python -I nx2/hooks.py` (every site of the table). This reads your image on your PC only.
3. Give the host its line in `host/game/sites.def`: `HOS_SITE_ENGINE(<ident>, "<name>", <callback>)` for an engine
   feature, on from the start; `HOS_SITE(<ident>, "<name>")` for a named hook nothing in the engine uses yet. The callback
   is `void <callback>(Ctx *A64_NOESC c)` and reads and writes the registers `args` names in `c`.
4. Converting a text patch: the callback does what the patch's C did, and the text patch is deleted from
   `nx2/oot_patches.py` in the same change, with its addresses (so `mentioned_addresses()` no longer keeps the function in
   the context for it). If the patch ran after a branch, the site goes on the instruction before the branch and the
   callback tests the branch's condition (`tests/test_text_speed.py` checks the two give the same guest context).
5. The parity gates of the spec's section 16 before the pull request: gate 1 (code parity, `nx2/test_leaf.py` with the
   table), gate 2 (speed, the `measure` skill: no-mods build against `main`, inside the 2% band), gate 3 (behaviour: a
   scripted run through the control bridge on a fixed save, map, position and changed flags as on `main`).

## What a site costs

- **At play**: a dormant site (its flag 0) costs one byte load and a branch the CPU predicts, as a hand patch's test of
  its switch did. A subscribed one adds an indirect call with the context. An entry site leaves the function's body as
  lifted; an `after` site keeps its function's registers in the context, as every text patch did.
- **At build time**: the resolver reads main's code once (63 MB) and searches it once per site with numpy, about 25 ms a
  site (measured on a Ryzen 9 7900X: the text speed site 24 ms; the whole table checked from a lift's image in 0.4 s,
  Python's start and numpy's import included). A slower PC takes a few times that. Forty sites would add about a second to a lift that takes minutes, against the
  per-file and per-function text searches of `nx2/oot_patches.py` each converted feature removes.
- **The lift key** holds every table's hash (`nx2/make_game.py` `lift_key`): a table changed translates the game again,
  the same tables do not, and a change to `host/game/` alone only compiles the host again.

## Not yet

- One callback per site: several subscribers (the mods') and the event queue for worker-thread sites come with the
  script runtime.
- The unsafe tier (a mod's own sites, `builds` addresses, "Rebuild for mods") and the check that refuses a mod's ExeFS
  patch which stops a site resolving (M2 piece 5): today such a patch stops the build, naming the site.
- `vslot` sites.
