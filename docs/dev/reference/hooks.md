# Hook sites

Longshot's own changes to the game's code, and later the mods', are **hook sites**: places in the game's functions,
listed as data in one table per game build, that the lift finds by their instructions and hooks while it writes the C.
This replaced the exact-text patches over the lifted C in `nx2/oot_patches.py`, one feature at a time (the Modding API
plan's M2; the spec's sections 4 and 8). No edit inside a function is left there: the last, the preload manager's choice
of a neighbouring map (`preload.choice`, a `before` site), moved on 2026-11-20. What is left is the output size's eight
edits ([Not yet](#not-yet)).

| What | Where |
|---|---|
| The table, one per supported game build | `host/game/sites/<build id>/sites.toml` |
| The reader, the resolver and the emitter | `nx2/hooks.py`, called by `nx2/lift.py` in the standalone lift |
| Each site's flag byte and callback slot | `host/game/sites.def` (the list), `host/game/sites.c`, `host/game/sites.h` |
| The checks | `tests/test_hooks.py`, `tests/test_hooks_emit.py`, and each converted feature's own (`tests/test_text_speed.py`) |
| Skip title screen's (`menu.buttonWait`, `menu.buttonWaitNoDecideAnim`: the enter of the sequence nodes that wait for a screen's button, which tell the screen's name; the title's, the file list's and the check's get A, on every user of the skip: the row, `dev.py ab`, the game's test mode) | `host/oot_autoload.c`, `host/oot_sites.c`; how they were found: the table's comment |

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
| `at` | the form: `entry`, `return`, `after`, `before`, `replace`, `branch`, `allow` or `jump` ([below](#forms)) | `entry` |
| `offset` | bytes from the function's entry to the instruction of the site, a multiple of 4; the forms inside a function only | |
| `to` | `jump` only: bytes from the function's entry to the instruction the jump goes to, in the same function | |
| `guards` | code elsewhere in the function the callback relies on: `[{ offset = <bytes from the entry>, signature = "<words>" }, ...]`, each checked where the site's signature puts the function; one that differs stops the build as a signature not found does | `[]` |
| `can_return` | `entry` only: the callback's non-zero answer returns from the function at once | `false` |
| `rule` | an inline data rule's template ([below](#inline-data-rules)) in place of a callback; `shape = "data"` | |
| `value` | a rule's host value, by name (`host/game/sites.def`'s `HOS_VALUE` lines) | |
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

### Forms

| `at` | Where the hook runs | Emitted by | The function keeps |
|---|---|---|---|
| `entry` | first, before anything of the function; with `can_return`, `if (on && fn(c)) return;` | `Lifter.site_entry`, `hooks.install()`'s wrapper of the emit | its locals: the hook runs before they are loaded |
| `return` | after the function returns, by any way out (each `ret`, a tail call, an indirect jump): the function is lifted as `f_1<address>` under a wrapper `f_<address>` that calls it, then the hook | `Lifter.site_return`, the same wrapper | its locals |
| `after` | after the plain instruction at `offset` | the kit's `Lifter.after` | its registers in the context |
| `before` | before the instruction at `offset`, of any kind, after its label: on every way into it | `Lifter.site_before`, `# (hooks)` lines of `nx2/fastfp.py`'s copy of the kit's emit | its registers in the context |
| `replace` | in place of the plain instruction at `offset` while the site is on, the instruction itself while it is off: `if (on) fn(c); else { <the instruction> }`. A call (`bl`, `blr`) too: the hook sets x30 to the call's return address first, and the callback makes the call itself when it wants it (below) | `Lifter.site_replace`, the same lines | its registers in the context |
| `branch` | before the conditional branch at `offset`: a non-zero answer takes the branch, else its own test runs | `Lifter.site_branch`, the same lines | its registers in the context |
| `allow` | the conditional branch at `offset` taken only when its own test holds and the callback, asked only then, answers non-zero; while the site is off, the branch as the game has it: `if (<its test> && (!on \|\| fn(c))) <its goto>` | `Lifter.site_allow`, the same lines | its registers in the context |
| `jump` | before the instruction at `offset` (as `before`), a non-zero answer jumps to the instruction at `to`, which is made a label | `Lifter.site_jump`, the same lines | its registers in the context, and every flag store (below) |

The callback is `int fn(Ctx *A64_NOESC c)` for every form; only `can_return`, `branch`, `allow` and `jump` read the answer.
A text patch's usual shapes map onto these: a call first in a function is `entry`, `if (host(c)) return;` first is `entry`
with `can_return`, C at each `return;` is `return`, a branch's condition widened (`if (host || cond) goto`) is `branch`,
narrowed (`if (cond && host) goto`) is `allow`, `if (host) goto elsewhere;` is `jump`, a constant or an instruction's result
swapped is `replace` (or `after`, overwriting the result), C on the fall-through of a branch or after a call is `before` the
next instruction when nothing else jumps there (check the lifted C: no label on it), and a call wrapped by the host
(`host(c, the callee)` in its place) is `replace` on the call.

A replaced call: the callback is the call's wrapper. It finds the callee as the guest would: for a `bl`,
`a64_lookup(hos_site_callee)`, the function the lift calls there (past any PLT stub), which the hook stores on the thread
before the callback (`host/game/sites.h`), so the callback names no address of this build's; for a `blr`,
`a64_icall(c, c->x[<n>])`. It calls it with the context; x30 is already the return address. It may also not call it (the call
held), or call it and then change what it returned. A `bl` to a function the lift does not call plainly (no entry, or a
setjmp owner, whose call takes a host setjmp) cannot be replaced: the lift stops.

A callback that names an address of the game's, a global's slot (the time object's at `0x84c9e890`, the cloth's clock at
`0x84d61fc8`) or a function, belongs to the one build whose table names its site: `host/oot_sites.c` keeps those in one block,
named, for build e0f3ccfa. A second build's table brings its own values for them before it can reuse the callbacks. What a
callback reads elsewhere in the function (a register a loop's head loaded, a stack slot written at the entry) the site
checks with `guards`, so code that moved them does not resolve.

A jump's edge is not in the lift's flow analysis (which drops flag stores nothing reads), so a function with a `jump` site
keeps every flag store (`Lifter.site_keep_flags`): the target may read flags set before the site. Its target gets a label in
every function the code is lifted in (each must have it, or the lift stops). A `jump` is the only site before its
instruction; several `before` sites at one instruction run in the table's order, and at a branch a `before` site runs ahead of
its `branch` or `allow`. One `branch` or `allow` per branch. A `jump` back (to an offset at or before its own) is reported as a
loop; a `before` site after a call on an instruction other paths reach (a label) is reported with a warning.

### Who may change the outcome

A site reached on a `worker` thread (the job threads: most of the game's code) runs while other threads run the game,
with no frame phase around it to hand anything over. There, a site that changes the game's outcome, where it goes
(`branch`, `allow`, `jump`, and `entry` with `can_return`) or what an instruction or a call does (`replace`: the callback
does the work in its place), is one of two things:

- **an engine feature's**: a `HOS_SITE_ENGINE` line in `host/game/sites.def`, its callback Longshot's own C, on from the
  start (Disable camera centering's `jump`, a moving floor's carry's `allow`, the zstd decodes' `can_return`, the heap
  retries' replaced calls); or
- **an inline data rule** (below): the compiler's own C over a host value, no callback at all.

Never a callback a mod's service sets (a `HOS_SITE` line, off until `hos_site_set()`). A script mod reaches such a place
only through a data rule (its rules become a table the inline C reads, as `rules.lifeHit` reads the damage rules) or
through a `filter` on the `serial` thread, where its answer can be asked for in order; a worker site gives a mod's
service events to record and hand over at the next acquire phase (the items', the actors'). The reader checks it
(`nx2/hooks.py` `check_site`, with the engine's site names from `host/game/sites.def` when `load()` reads a build's
table): a mod-callback site with one of those forms on a worker thread stops the lift, naming the site. The other forms
(`entry` without `can_return`, `return`, `after`, `before`) run beside the game's code rather than in its place, and are
not checked here; on the `serial` thread any form may be any site's. (The decision of 2026-11-19, for the Modding API spec's 8.2.)

### Inline data rules

A data rule on a hot path should cost what the text patch did, not a call. A site with `rule` is inlined: the compiler's
own C for that template, reading a host value, with no flag and no callback (no `HOS_SITE` line; a `HOS_VALUE` line of the
template's type instead). Off is a value of 0: one load and a predicted branch.

| `rule` | Its `args` | Value | What it does |
|---|---|---|---|
| `mul_f32` | `sN:f32:out`, `sM:f32:in` | `uint32_t`, a float's bits | `out = in * value` when the value is not 0 (after a divide: the divide still runs, its flags as before) |
| `scale_f32` | `sN:f32:out` | `uint32_t`, a float's bits | `out *= value` unless the value is 0 or 1.0 |
| `note_u64` | `xN:...:what` | `uint64_t` | `value = what`: the game tells the host something with a store, no call |

A table names a template and its registers, never C: a mod's rule (later) is the same data. Templates are added to
`RULES` in `nx2/hooks.py` with their first user.

How the host fills a rule, with no lock on the game's side (`host/game/sites.h`):

- a **value** is one word (`HOS_VALUE(<ident>, "<name>", <type>, <symbol>)`, the symbol the feature already owns): the host
  stores it with one atomic store (`hos_value_set`, or the feature's own store), the hook reads it with one load and sees a
  whole value, old or new;
- a **table** (`HOS_TABLE(<ident>, "<name>", <symbol>)`, for rules over many keys: rewards, damage by source) is built
  whole by the host or a mod, never written again, and published with one atomic exchange of the pointer
  (`hos_table_publish`); a hook that loaded the old pointer finishes with the old table, so the old one is retired and
  freed only once no hook can still hold it (below). No template reads a table yet: the first is added with its first
  user, and reads it through `hos_table_enter` / `hos_table_leave`.

#### When a replaced table is freed

There is no point in the game's frame where no game thread can be inside a hook, so a table is not freed at one. The
frame phase `GAME_PHASE_ACQUIRE` (`host/game/phases.h`) is the main thread's alone: the game's background threads (actor
create/delete, loading, placement) run through it, and that the job workers have joined there is not proven (spike S1).
A hook on any of those threads may be between its load of the pointer and its last read of the table at that moment.

Each table counts its readers instead (`hos_table_readers_<ident>`, beside the table's symbol). A rule that reads a table
does, in its inlined C:

```c
const T *t = (const T *)hos_table_enter(&hos_table_readers_<ident>, &<symbol>);   /* count + 1, then the pointer */
/* ... read t; NULL: the rule is off ... */
hos_table_leave(&hos_table_readers_<ident>);                                     /* count - 1 */
```

`hos_table_publish` exchanges the pointer and retires the old table with its table's counter; `hos_tables_reclaim` frees
each retired table whose counter it sees at 0, and keeps the others for its next call. Why that is safe: the enter's add
and load, the publisher's exchange and the reclaim's load of the counter are all sequentially consistent, and the
publisher's exchange comes before the reclaim (the same thread, or ordered by the retirement's lock). When the reclaim
reads 0, either it came before a reader's add in that order, so the exchange did too and the reader's load gets the new
table, or it read the 0 that reader's leave (a release) wrote, after the reader's last read of the old one. A reader can
never be left holding a freed table, and no reader waits for anything.

When it runs: `hos_table_publish` calls it, and the first table ever retired adds it to the acquire phase at order 20 (the
engine's range, 0 to 99), so a retired table goes within a frame of its last reader leaving. With no table replaced,
nothing is added to the phase (parity gate 5). Past 256 tables waiting for their readers, a further old table stays
allocated: a leak, never a free too early.

The cost is on the readers: two atomic adds on a counter all of the table's readers share. A template that reads a table
on a path many threads run at once is measured before it lands, and moves to a per-thread scheme if the shared counter
shows.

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

1. **Read**: `nx2/hooks.py` reads `host/game/sites/<build id>/sites.toml` for main's build id. No file, or no sites: nothing is
   placed and the lift writes exactly what it wrote without this step (parity gate 1).
2. **Resolve**: each signature is looked for in main's code as the lift translates it (after the mods' ExeFS patches are
   written into it). It must be found **exactly once**; zero or several places stop the build, naming every such site and
   up to four places. A hook is never placed by guess.
3. **Check against the lift**: the signature's place minus `signature_offset` must be a function the lift found, and the
   one `function` names; an `after` point must be a plain instruction of it (a branch has no "after" inside the function:
   pick the instruction before it and test the branch's condition in the callback, as text speed does with the letter
   count). The host must list the site in `host/game/sites.def`, or the game would not link.
4. **Emit**: the hook is recorded in the table its form says ([Forms](#forms)), where the lifter's emit picks it up, never
   by matching lifted text. A site inside a function keeps that function's registers in the context (and of any other
   function the same code is lifted in), since the hook reads and writes them there. A point inside a loop is reported in
   the lift's output: the hook runs each time round and needs a measurement.

The hook itself:

```c
{ extern volatile uint8_t hos_site_on_text_letterStep; extern int (*volatile hos_site_fn_text_letterStep)(Ctx *A64_NOESC);
  if (hos_site_on_text_letterStep) hos_site_fn_text_letterStep(c); }   /* (nx2/hooks.py: site text.letterStep) */
```

### Why a build stops here

| The lift says | Why | What to do |
|---|---|---|
| `<site>: not found` | this game's code differs at the site: another game version, or several mods' ExeFS patches together (one alone is refused before the lift, below) | turn the code mods off; for a new game version, find the site again (below) |
| `<site>: found N times` | the signature is not specific enough in this build | add a word, or unmask a field |
| `its signature finds f_..., the table names f_...` | the signature found a unique place, but in another function | the signature is wrong for this build |
| `... is a cbz, not a plain instruction` | the form needs another kind of instruction there | another form (`before`, `branch`), or the instruction before |
| `... no HOS_VALUE line of the rule's type` | the host has no value for the rule, or one of another width | add the line, of the template's type |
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
  its switch did. A subscribed one adds an indirect call with the context. An inline rule costs its value's load and a
  branch, and its arithmetic when on: what the text patch it replaces cost, with no call. `entry` and `return` leave the
  function's body as lifted (a `return` site adds one call, the wrapper's, which the compiler may inline); the forms
  inside a function keep its registers in the context, as every text patch did.
- **At build time**: the resolver reads main's code once (63 MB) and searches it once per site with numpy, about 25 ms a
  site (measured on a Ryzen 9 7900X: the text speed site 24 ms; the whole table checked from a lift's image in 0.4 s,
  Python's start and numpy's import included). A slower PC takes a few times that. Forty sites would add about a second to a lift that takes minutes, against the
  per-file and per-function text searches of `nx2/oot_patches.py` each converted feature removes.
- **The lift key** holds every table's hash (`nx2/make_game.py` `lift_key`): a table changed translates the game again,
  the same tables do not, and a change to `host/game/` alone only compiles the host again.

## The mods' ExeFS patches

A mod's patch file that writes the code a site is found by (its signature's words) or hooked at (the instruction of its
point; a function's first for `entry` and `return`), or that makes its signature match a second place, would stop the
build. It is refused instead, when the build collects the patch files (`nx2/exefs_patches.py` `refuse_site_clashes`, over
`nx2/hooks.py` `patch_clashes`): its kind is `refused`, its note names the site, `exefs_patches.txt` and the Mods tab say
so ("cannot be applied", with the note), and the other files apply. Each file is checked on its own against the code as the
game ships it; files that stop a site only together still stop the lift, whose message says to turn the code mods off.
`patch_clashes(build_id, code, base, [writes, ...])` is the whole check, for any code that collects patch files.

## Not yet

- One callback per site: several subscribers (the mods') and the event queue for worker-thread sites come with the
  API's hook namespaces. The script runtime (`host/modapi/`) is in, but API 0.1 has no namespace that subscribes to a
  site: its events are the acquire phase's `frame` and `update`.
- The unsafe tier (a mod's own sites, `builds` addresses, "Rebuild for mods").
- Templates that read a table: added with their first users.
- C after a call as a form of its own (today `before` the instruction after the call, when nothing else jumps there).
- An operand swapped for one instruction as a form of its own (today a `replace` site whose callback does the
  instruction's work with the host's operand: `anim.loop*`, `steer.rate*`).
- `vslot` sites.
- The output size's edits (`nx2/oot_patches.py` `OUT_EDITS`, eight places the supported build's lift requires): one is a
  store `nx2/oot_wide.py` already has C after (an `after` and a `replace` at one instruction are one or the other, and the
  emit's untagged lines stay the kit's), and the others write guest memory from the host at places the table has no
  form for yet. They stay a text patch until those are settled.
