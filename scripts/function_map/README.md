# The function map: native rewrites in lifted game code

A treemap of every lifted game function, sized by CPU work or code, coloured by what it does or by rewrite risk, and
outlined by who has it: rewritten natively on `main`, in an open pull request, claimed, or open. It also lists the
busiest open functions as next targets. With it, a team can see which native rewrites exist, avoid working twice on one
function, and pick the next one. `REPORT.md` holds the same as text, for agents and for reading without a browser.

**The map is local only.** It names the game's functions by address, with their sizes and with names read from the
game's strings. It is made from a build of the game, so the [rule with no
exceptions](../../CONTRIBUTING.md#the-rule-with-no-exceptions) applies: never commit, upload, post or attach
`map.json`, `map.data.js`, `REPORT.md`, `claims.json` or a screenshot of the real map. `--demo` makes made-up data
of the same shape, for pictures and tests.

## Make it, open it

You need a full build of the game (`mise run build`), so that the work folder holds `gen/functions.txt` and `image/`;
the game's [code index](../../docs/dev/reference/reverse-engineering.md#the-code-index), which holds the lift's exact
ranges of each function (a minute or two, once, and again when the image changes: the map refuses another image's); and
Tooling beside the checkout for the forge (`../Tooling`, which `mise run setup` clones). Fetch main first: the map reads
`origin/main` with `git show`, never this checkout's files.

```sh
python -I scripts/re.py --builder <longshot-builder> index --image <work>/image --work <work>   # once
git fetch origin main
python -I scripts/function_map/update_map.py                 # about 40 s: reads the forge
python -I scripts/function_map/update_map.py --no-forge      # about 8 s: the pull requests read last time
python -I scripts/function_map/update_map.py --add-targets 25   # also list the 25 busiest open functions as targets
```

It writes `map.html`, `map.data.js`, `map.json`, `REPORT.md` and `cache/` to the development folder's `function-map/`
(`dev.py paths home`; `--out DIR` for another), prints the totals and says what it could not map. Open `map.html`
there (a double-click is fine: the data comes from `map.data.js` beside it). `--work DIR` takes another build's work
folder, `--index FILE` another code index, `--ref` another commit as main. It refuses an output folder inside the checkout. When the forge can't be read
(offline, the sign-in run out), it goes on with the pull requests read last time and says so. Run it again whenever
main, the pull requests or `claims.json` change: the same inputs give the same output.

### Code sizes: original, compiled, rewritten

With the build's linker maps (`--maps DIR`, by default the work folder's `build/`), the *Code sizes* view and
`REPORT.md` compare each function's own code (AArch64, 4 bytes an instruction) with what the lift compiled it to (every
body and cold part, to the next symbol) and, for a function rewritten natively in place of its lifted body
(`lift_direct_<entry>.o`), with its native code. `--rewrite-maps DIR` takes the rewrites from another build's maps, so
a lifted build and one with rewrites compare side by side. Filter by who has a function, what it does, module, CPU work
or a name, and sort by any size or ratio; the table by what it does filters on a click. A rewrite wired through a hook
site keeps its lifted body and has no rewritten size.

### Measured time: overhead, threads and frames

Add sampled runs of the same build to see where the time really goes, game code and everything around it, and on
which thread:

```sh
python -I scripts/function_map/update_map.py --samples RUN... [--maps DIR] [--readobj llvm-readobj]
```

A run is a Windows profiling-mode folder (`HOS_PROFILE=1`) or any folder or file with `HOS_SAMPLE_ALL`'s `all.txt`
([profiling](../../docs/dev/reference/profiling.md)). Its frames are named with the build's linker maps (`--maps`,
default the work folder's `build/`) and sorted with `perf.py cpu`'s categories. A Linux build's runs (a Steam Deck's) take
that build's own ld.lld maps (`longshot-game.map`, `longshot_vk.so.map`) and, to tell glibc's waits from its work, its
exports beside them: `nm -D --defined-only /usr/lib/libc.so.6 > libc.so.6.nm` on that machine. Several runs add up. Each
sample is charged to the function it was in; a thread waiting in the system is off the CPU. The page gets three more views beside
*All functions*:

- **Overhead:** what the samples say limits the frame, then each thread and the time by layer. The verdict: the GPU when
  its time (the run's `vk: GPU time` lines) is over 0.8 of a frame; else a thread on the CPU 90 % of the time or more (a
  pool: on average), which has no time left. Only the game's main and presentation threads, which every frame passes
  through, are named the likely limit then (unless a frame rate cap is); another full thread limits the frame only if the frame waits for it,
  which samples don't show. With none, the page says no limit was found (a frame rate cap, hand-offs between threads or
  a wait outside them can pace the frame) and names the busiest thread and where the frame path waits. Each thread's bar is its time running, by layer, and waiting; a row opens into its layers, busiest functions
  and where it waits most. Below, the time by layer: game code, NVN to Vulkan (the host's NVN bridge and the renderer,
  `gpu/vk`), the Horizon OS (HLE), the lifted-code runtime, the GPU driver, system libraries, the C runtime, each
  opening into its categories and their busiest functions.
- **Frames:** each run's frame times (`presents.csv`, on the sampler's clock) with the median and p99, its slowest
  moments, and what ran in a selection: a frame with the two before it, a stretch, or all the slow frames (over 1.5
  times the median) pooled. Per thread the share of the time it ran there against the whole run (a longer frame gives
  every thread more ms, so a share that grew is the first place to look), per layer and per function
  the CPU ms a frame. Sampling every 5 ms leaves about two samples in a 10 ms frame: one frame alone is rough, which the
  page says; pool the slow frames for numbers. A region can be marked with a note.

- **Hot code:** how much code runs, per thread, and a list of the functions to sort by the code that runs, compiled
  size, the part that runs, sampled code or CPU time. Of a game function the code that runs is an estimate: its compiled code times the
  share of its instructions that ran in the play profile (all of it, not this scene alone). Of any other function it
  is only the 64-byte cache lines samples landed in, far too low; *sampled* is the same for every function. A function that ran but was never
  sampled is missing. All this code shares the caches with the game's data (on the Steam Deck 512 KB of L2 a core and 4 MB
  of L3), so it shows what competes for them. It doesn't count misses: that takes the CPU's own counters (`perf stat`
  on Linux).

**Export report** saves one JSON file that can be sent: the measured time by thread, layer and category, the frames, the hot code, the
PC's specs (CPU, GPU, driver, RAM, OS, Longshot version, switches and settings as the run logged them, without those that
name a file or folder or are free text) and the marked regions. All lifted game code is one row in it, *game code*, as in
`perf.py cpu`'s publishable report ([CPU profile](../../docs/dev/reference/profiling.md#cpu-profile)): no game function's address, name, size or own time
(`shareable` in the script), and an address in a label, a run's name or a note is taken out. **Import report** opens someone else's, so a player on other hardware can send the regions
where their game stutters; which game functions ran there only their own map shows. Someone else's
report can't be marked or exported again: send their file on. A note is free text and goes
into the file otherwise as written, so put nothing from the game in it. Only this file leaves the PC, never the map.

*Box size: CPU (measured)* draws the treemap from the samples instead of the play profile's estimate, and a function's
details show its measured share. REPORT.md gets the same tables. `--readobj` names system DLLs' frames; without it
they are one row per DLL. C++ and Rust names are shown demangled, without their parameters, when `llvm-cxxfilt` is
beside `--readobj` or found as `perf.py` finds it. Time in percent is of one core (threads add up past 100 %), ms is of a frame when every run's
`load.json` gives its frame rate and its samples cover only that window (`sample-window.json` with `cut_ok`, as `run_profile.py --sample-window`
writes it); otherwise only percentages.

### Memory: what takes it

The Memory view has boxes as large as what they hold: first the process's RAM, then the graphics memory.

- **The process** (the game's own heap and pages, programs and libraries, the C and C++ heap, memory mapped for the graphics
  card, other blocks, stacks, files)
  comes from a snapshot, which a normal run doesn't take. While the game plays the scene, with its process id:
  `python -I scripts/function_map/memory_map.py PID RUN_FOLDER/memory.json`. It only reads, from outside, but costs the
  game some time: not inside a run that is timed. Without one the view has the totals alone. What of the game's memory is
  "its heap" goes by the heap's size at the end of the run (the log's lines have no times): when the game changed that size
  after the snapshot, some of its blocks are under the wrong one of "its heap" and "pages it maps itself".
  On Linux, memory whose place the system doesn't tell is a row of its own ("place not known", "the game's or the host's, not
  known"): shared pages in swap, and pages that may be the kernel's one page of zeros.
- **The renderer's pools** come from the last `vk: budget:` line of the run's log, each with its highest over the run
  ([what each pool is](../../docs/dev/reference/architecture.md#memory-budget)). When the pools count more than the driver
  does, the view says by how much.
- **The system** (the game's RAM and the RAM the system had to spare) is there when the run's `load.json` has
  `window_memory`: `rss_mb` and `avail_mb`, medians over the measured window, and `window_s`. `scripts/perf.py report`
  writes them from the run's `cpu.csv` (a `HOS_PROFILE=1` run, [the profiling mode](../../docs/dev/reference/profiling.md#the-profiling-mode)).

`--memory RUN` takes another run of the same build than `--samples`' for this view, with that run's PC and settings above it
(what its own files say of them).

How the process's RAM and the renderer's pools go together, on a GPU without memory of its own (the Steam Deck's) too, where
both are the same RAM:

- **Linux** counts the driver's buffers (`/dev/dri` and `dmabuf:` mappings) as 0 in a process's RAM, so their rows are left
  out, and nearly all the renderer's pools are such buffers: they come on top of the process box (about 2.4 GB on the Steam
  Deck in the Market). Already in it are only *imports* and *retired imports* (the game's own memory) and *capture staging
  spares*, *capture table* and *retired records* (Longshot's own): don't add those.
- **Windows:** the process box has the imports in it, and of the driver's buffers those mapped into the process (*Mapped for
  the graphics card*). Windows' own working set leaves those out, so the box is larger than it by them (832 MB in the Market).
  Buffers that are not mapped are left out, and one that is mapped can be on the card itself: the two overlap, so don't add
  them up.

"Other memory taken in blocks" has sizes but no names: Windows doesn't record who took a block.
An exported report has the view too, without the name of any file it maps (programs and libraries too) or that a program gave a block of memory.

`--demo --out DIR` writes made-up data instead (no build, no forge): every function, name and number is invented.
The pictures in this feature's pull request come from it.

## Claims: claims.json

`claims.json` beside the map is hand-edited and applied after everything automatic. Made on the first run, it holds
its own help:

```json
"f_8173b340": {"status": "claimed", "dev": "name", "note": "collision cluster"},
"f_81a20b40-f_81a24000": {"status": "claimed", "dev": "name"},
"f_857774e0": {"status": "target", "note": "next target: 2.2 % of CPU work, risk 11"},
"f_81b47080": {"status": "unclaimed"}
```

A key is a function (`f_…`, `0x…` or bare hex; an address inside a function means that function) or a range (every
function whose entry is in it, end excluded). `status`: `done`, `pr`, `claimed`, `target` (a listed next target,
still counted as open) or `unclaimed` (drops what the map found); optional `dev`, `pr`, `switch`, `note`.
`--add-targets N` replaces the `target` entries with the N busiest open functions of low or medium risk (0 removes
them). A `target` on a function the map has as rewritten, in a pull request or claimed is left out, and said.

## For agents

Read `REPORT.md`: who has what (by status, developer and pull request), the open pull requests, CPU work by rewrite
risk and by kind, the next targets with the reasons for their risk, and what the map can't see. `map.json` has every
function: parallel arrays (`addr`, `size`, `cpu`, `risk`, `kind`, `lib`, `module`, `unit`, the `f_*` instruction
counts), `name` and `status` keyed by index, `prs` and `meta`. Before rewriting a function, check its status there and
on the forge, and claim it in `claims.json`.

To see what limits the frame now, make a few sampled runs of the build you are looking at
([profiling](../../docs/dev/reference/profiling.md)) and build the map with `--samples <run folder>...` (above; *Frames*
needs each run folder's `presents.csv`, a bare `all.txt` gives the rest): `REPORT.md` gets what
limits the frame, each thread's time and waits, and per run the slow frames and the thread that grew in them;
`map.html` shows the same in *Overhead*, *Frames* and *Hot code*. Both stay on your PC.

## Reading the map

- **Top:** how much of the game's CPU work and code is rewritten, in a pull request, claimed or still open.
- **Colour by** what it does (kind), rewrite risk, or who has it. Outlines always show status: solid green is
  rewritten on main, dashed amber is in an open pull request, dotted violet is claimed. Striped boxes are many small
  functions folded together: click one to open it.
- **Size by** CPU work (functions the profile never ran have no area) or code size.
- **Filters:** status, *Hide functions below* a CPU share, rewrite risk, developer, and find (`f_81b47080`, a hex
  prefix, `#3317`, a developer, a library). **Group by** module, library, kind, status, risk, lift unit or 1 MB block.
  Click a group to zoom; Esc or right-click goes up; a click on a function keeps its details in the side panel.
- **Side panel:** the key, *Next targets* (the busiest open functions up to a chosen risk; click one to find it),
  *Pull requests* (click to show only that one's functions), *About* (where the data comes from). With `--samples`,
  the *Overhead*, *Frames* and *Hot code* views sit beside *All functions*; in *Overhead* every part of a row explains itself when
  pointed at. **Tour** walks through the page in a few steps; **Dark** (or **Light**) switches the theme, which starts
  as the system's and is remembered where the browser allows it.

## Rewrite risk

A rough 0-100 per function from its own instructions (`risk_of` in the script):

| Points | For |
|---|---|
| up to 30 | size: 10 × log10(instructions / 20) |
| up to 20 | share of float and vector instructions (results must match the game bit for bit) |
| 10 | reads or sets FPCR/FPSR |
| 20 | atomics, exclusives, acquire/release or barriers (thread ordering) |
| up to 15 | indirect calls (BLR: virtual calls back into lifted code) |
| up to 10 | calls out (BL) |
| 15 | system calls (SVC) |

Low is under 25, medium 25-49, high from 50. It knows nothing of what callers expect or of memory layout: read the
code before trusting it. Rewrites on main for scale: cloth bend 29, zstd frames 33, cloth capsule 51, occlusion
raster 60.

## Where each piece comes from

| Data | Source |
|---|---|
| Memory | `memory.json` (`memory_map.py`), the run's `game.log`, `load.json` |
| Functions, sizes, lift units | the work folder's `gen/functions.txt` |
| Compiled and rewritten sizes | the linker maps (`--maps`, `--rewrite-maps`): each `f_<entry>` symbol's code, wrapped bodies and cold parts with it, and all code of `lift_direct_<entry>.o` |
| Modules, SDK names, HLE'd imports | `image/image.json` |
| Names | `__PRETTY_FUNCTION__` strings a function uses (when at most two functions use the string), SDK exports, site and location names in `game/sites/sites.toml` |
| Kind | the strings each function references (ADRP+ADD pairs in `image/image.bin`, keywords per kind, source paths weigh more), SDK namespaces, site names, a library's kind; then guessed from neighbours of the same kind (one source file's functions sit together) |
| Library | the `.c`/`.cpp` paths a function references, spread to neighbours of the same library |
| Rewrite risk, "called from" | each function's instructions in `image/image.bin`, in the ranges the lift found (the code index's `runs`, pieces away from the entry included; a function the index hasn't as in `functions.txt` is taken for one range, and the map says how many) |
| CPU work | `assets/profiles/guest.profile.xz`: block counts × block lengths, executed guest instructions, charged to the function the profile lists the block under; a block ends at its first branch, the function's next block in the profile or the end of the range it is in. The map says so when the profile was recorded on another game build than the work folder's, and how many of its blocks are in no code of their function here (an ExeFS mod's change) |
| Rewritten on main | `sites.toml` rows for this build's game build id (the main module's, in `image/image.json`) of the native switches (`MAIN_SITES` in the script; for the cloth the sites its crate's `ENGINE` table registers, so a hook that only adjusts the game doesn't count), `ENTRY_HOOK_SYM` lines in `host/*.c`, the HLE'd imports (`HOS_NATIVE_SYNC_FAST` for nn::os sync) |
| Open pull requests | forge searches (`PR_QUERIES`) whose titles say native, then each one's diff (`[[site]]` rows it adds or moves for this game build, `ENTRY_HOOK_SYM` lines added to `.c` files outside `tests/`, `SW(` lines naming `f_` addresses that are new to the switch) and description rows naming `f_` addresses; a function several stacked pull requests name goes to the lowest number. Diffs are cached by head commit in `cache/`. |

A pull request the map saw open is credited by itself once its sites reach main, for the sites whose `doc` there says the
host can do the work ("non-zero has done it", "non-zero, the host did …"). Work merged before that needs a
`MAIN_SITES` row (a site's whole name) or a `claims.json` entry.

## What it can't see

- **Kinds are mostly guesses:** the game module has no symbols. About a third of the code stays "unknown".
- **CPU work is not time:** it is executed instructions in the committed play profile's scenes, not sampled CPU time.
  For time, `--samples` above. Samples come from one scene and one machine; a function's measured share counts only
  the time it was the innermost frame, not the functions it calls. In a function an ExeFS
  mod changed, the profile's counts are of the code it was recorded with: its CPU work is an estimate.
- **HLE'd imports that are never lifted** (host code answers them) are not on the map.
- **A partial rewrite counts as the whole function** (its note gives the range). An instruction two functions
  share (a common tail) counts for each, as the lift makes it for each.
- **A pull request is seen through what its diff and description name:** one that hooks functions some other way
  shows fewer, one whose title doesn't say native is not read, and a description row naming a function it leaves
  alone counts it. A pull request that changed after the map last read it and merged before the next read
  is credited from the diff read last (the forge gives no diff of a merged pull request): `claims.json` corrects it. Correct odd ones in `claims.json`. Unpublished work shows only when claimed there.
