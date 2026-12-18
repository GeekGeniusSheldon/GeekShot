# Play profiles

Profiles the build compiles with, committed so every build of a checkout uses the same ones: the release's builders,
a player's own build (with DLSS or FSR 4 too), and a developer's. No game code or data: the renderer's holds names of
Longshot's own functions, a hash of each one's shape and how often its branches ran; the guest profile holds guest
addresses, a 64-bit hash of each function's instruction words, and counts.

## guest.profile.xz: the lifted game code's

The guest profile (docs/dev/reference/builder.md, "The guest profile"): how often each of the game's functions, blocks
and conditional branches ran, keyed by the function's entry and its code's hash, so a function whose code changed
since (a game update, an ExeFS patch) takes none of its counts. Every build lifts with it: branch weights, the hottest
functions in `lifted_hot_*` units at `-O2`, the ones it never saw run in `lifted_cold_*` units at `-O1`. Its text is
`longshot-guest-profile 1 build <the game's main module's build id>`, then `f <entry> <code hash> <entries>`,
`b <block> <count>` and `t <block> <taken count>` lines: addresses, hashes and counts only (each line checked against
that form when committed). xz -9e: 2.8 MB, 13.8 MB of text; the lift and `longshot-builder dev profile --into` read it as it
is. How to record it again: docs/dev/reference/build.md, "Record the guest profile".

Recorded: 71,741 of the game's 294,518 functions ran in at least one of:

1. 2026-11-23, the new builder (`longshot-builder build --guest-profile generate`, #2286 at 851ee3f6), NVIDIA GeForce
   RTX 3090, Linux, Ryzen 9 7900X, headless: the six scenes of the old hot list, dev.py ab's hyrule-field,
   hyrule-field-adult, market, kakariko, deku-tree and fire-temple, each from the Kokiri start save, the counters
   cleared once in play, then the teleport and 90 s in the scene. 43,333 functions ran.
2. 2026-11-22, the same PC, an earlier build of the new lifter: the same six scenes, boot and loading included. 71,601
   functions ran; every one still matches this build's code.

- Measured with it, the never-run functions at `-O0` then: a first build 124 s against 183 s with them at `-O1` (all
  24 threads); in ten areas, seven of them not in the recording, fps, 1 % lows and the game's CPU time a frame the same
  within 1 %. They are built at `-O1` since, in a form that is cheaper to compile
  (docs/dev/reference/build.md, "Build times").
- Not yet: a Windows recording, the areas past the six scenes. A new area can spend a few % of its work in functions
  the six scenes never ran (4 % for the Deku Tree, against the other five); they are compiled without its
  branch weights until a recording covers them.

## longshot_vk.profdata.xz: the renderer's

The Vulkan back end's play profile (`RX_VK_PGO`; docs/dev/developing.md, "Record the renderer's play profile"),
compressed with xz. longshot-builder unpacks it into the work folder (`longshot_vk.shipped.profdata`) and builds the
renderer's own files with it, unless `RX_VK_PGO` says otherwise (builder/crates/build-compile/src/vk_profile.rs). A
compiler that can't read it builds the renderer without it.

One profile serves every OS and GPU. It is made of one recording a PC, each a file of its own in
`assets/profile_recordings/` (`SHA256SUMS` beside them says of which; no release carries them), and of nothing else: a new
recording takes the place of its PC's old one, whose counts are gone with it (`merge-profile <dir> --publish <name>`;
`--remake` after one was deleted). Functions that never ran are left out (`--sparse`): with a count of 0 they would be
compiled as code that never runs, on GPUs that do run them too.

The OS matters, as counts are found by a function's mangled name and many differ: a 64-bit integer is `y` on Windows and
`m` on Linux, and the C++ library's types have other names. Of ten minutes of play on Windows, a profile recorded on Linux
alone had counts for 45 % by weight; 27 % more it had under the Linux name. A profile of its own for a kind of GPU was
measured on an RTX 4070 SUPER, a Steam Deck and an RX 580: no clear gain over a shared one with that GPU's recording in it.

It ages rather than breaks: a function changed since the recording is compiled as
if there were no profile, the rest keep theirs. Record it again before a release, and when the renderer has changed much.

Recorded (7,131 functions have counts; compiler: LLVM 23.1.5's clang on each, llvm-mingw's on Windows):

- **linux-rtx3090**: 2026-12-16, main 07470d73 with the macOS port's follow-ups (#4159, #4167, #4168, #4169, #4170), NVIDIA
  GeForce RTX 3090 (driver 620.70.06, native mesh shaders), CachyOS: the seven `dev.py ab` scenes (market, hyrule-field,
  kakariko, kokiri-forest, deku-tree, lake-hylia, lost-woods), 1280x720, uncapped, each from the scene's save, the counters
  cleared after the warm-up and written every 15 s (~3 min a scene).
- **windows-rtx4070-super**: 2026-12-16, NVIDIA GeForce RTX 4070 SUPER (driver 621.24), Windows 11, Ryzen 9 9900X, Threaded
  rendering on, child Link, two recordings played by hand: main 2c0f02e6, 10 minutes at 3440x1440 with DLAA, DLSS and no
  upscaler, ray tracing with all its effects, some and none, in the Market, Hyrule Field, Kakariko, Kokiri Forest, the
  Deku Tree, Zora's Domain and Lake Hylia; main 73d9745b, 9.4 minutes at 2560x1440 with the same upscalers, no ray
  tracing, the same places but Lake Hylia, and Death Mountain Trail, for what had changed between the two (`draw`,
  `build_descriptors`, `replay`).
- **steam-deck**: 2026-12-16, main bf188f41, Steam Deck (LCD), Van Gogh APU, Mesa RADV 26.2.0-devel (no VRAM mirrors, mesh
  shaders as compute), SteamOS: the game's benchmark (the Market, Hyrule Field, Zora's Domain) at 1280x800, 10 passes, the
  counters cleared when pass 2 started.
- **linux-rx580**: 2026-12-17, main bf188f41, AMD Radeon RX 580 8 GB (RADV POLARIS10, Mesa 26.2.6, no mesh shaders: the
  compute fallback), CachyOS, i7-9700K: the same benchmark with its 1080p preset, 10 passes, the counters cleared when pass
  2 started.

- Not yet: AMD and Intel GPUs on Windows, RDNA cards, FSR, XeSS, frame generation, adult Link's areas
- The profile before it held recordings of 2026-11-14, 12-06 and 12-16 in one. What only the old ones had weighs 1.3 % of the
  counts, and 3.5 % more were old shapes of functions recorded anew.
