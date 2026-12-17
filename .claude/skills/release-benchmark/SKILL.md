---
name: release-benchmark
description: Compare the latest stable release against current main (or two other releases) in the game, the numbers a release's What's new quotes - fps, 1% low, p99 - at 1080p (CPU-bound) and 4K (GPU-bound), in several areas, from release builds. Use when asked to benchmark a release, compare stable against main or a nightly, or get the numbers for a release page.
---

# Benchmark a release against main

Both sides are **release builds**: each built by its release's own builder (`longshot-builder`, or the AppImage of a
release from before it), the way a player's launcher builds it, never a dev pack. Ask before the runs (they run the game). Nothing built leaves the PC.

## 1. The two builds

1. The tags: the newest `v*` stable, and main's newest `nightly-<n>-<hash>` (on main's head, or say which commit).
2. Download each release's builder, `longshot-builder-<tag>-linux-x64` (`Longshot-<tag>-x86_64.AppImage` for a release
   from before it), and `SHA256SUMS` into a folder of its own a side, `<dir>/<side>/`, on a disk (never `/tmp`);
   `sha256sum -c --ignore-missing SHA256SUMS`, then rename the builder `longshot-builder`: the bench starts a game
   folder through the `longshot-builder` up to two folders above it, so each side runs through its own release's.
3. Build each through the queue, as the launcher does: into a profile, the game folder `<dir>/<side>/builds/default`.
   `longshot-builder` reads a .nup's romfs in place (keep the .nup where it is). `--accept-licenses nvidia` builds DLSS
   in, as a player on an NVIDIA GPU has it; leave it out on other GPUs:

   ```sh
   python -I scripts/dev.py queue run rel-<side>-build --mode build --desc "release bench <tag> build" -- \
       <dir>/<side>/longshot-builder build --profile <dir>/<side>/profile --builds-dir <dir>/<side>/builds \
       --game <your .nup> --language en-US --accept-licenses nvidia --compile-shaders most
   ```

   An AppImage, beside an existing game folder of the same dump so the 25 GB romfs is hard-linked:

   ```sh
   python -I scripts/dev.py queue run rel-<side>-build --mode build -- <AppImage> --cli --nup <your .nup> \
       --out <dir>/game-<side> --work <dir>/work-<side> --language en-US --romfs-from <a game folder> --compile-shaders most
   ```

## 2. The runs

One options file per resolution, native, no upscaler, uncapped:

```ini
output_res=1920x1080   ; 3840x2160 for the 4K set
resolution=1
dlss=6
frame_rate_cap=6
vsync=2
frame_generation=0
```

```sh
python -I scripts/release_bench.py --a <dir>/stable/builds/default --b <dir>/main/builds/default \
    --label-a v4.1.0 --label-b nightly-1639 --options <dir>/options-1080p.ini   # then the same with options-4k.ini
```

By default two pairs (A, B, A, B), 45 s in each area, one game session a run visiting Kokiri Forest, the Market and
Hyrule Field. The person may ask for others: `--areas market,hyrule-field,zora-river,goron-city` (the names are
`dev.py ab`'s scenes, `SCENES` in `scripts/devtools/ab.py`), `--seconds 60`, `--pairs 3` (three runs a side). A first
start of each new folder rebuilds its pipeline cache (a few minutes); the area's warm-up waits it out.

**An area must be one the stable can reach.** The bench teleports by the place's index in main's Debug tab list
(`teleport_to` in `game/mods/cheats/mod.toml`); a place added since the stable is not in its list, and a list
reordered since would send it elsewhere. Before the runs, compare the stable's list (`jj file show -r <tag>
game/mods/cheats/mod.toml`) with main's for each area's place and index; when one is missing, ask the person which
area to use in its place. `hyrule-field-market` (Hyrule Field (Market side)) is newer than v4.1.0.

## 3. Report

- `summary.md` per resolution: each area's median fps, the Δ, 1% low and p99. Quote fps as the release notes do
  ("the Market 92.7 → 105.2 fps (+13 %), 1% low 60 → 76").
- A run marked **NOISY** (the queue saw the PC busy while it measured) is left out of the medians: run that side again
  (`--pairs 1`, or the run alone) rather than quote it. Overlapping runs are "within the spread", not a gain.
- Say the PC, GPU, driver, the two tags and commits, and that both are release builds.
