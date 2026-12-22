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
that form when committed). xz -9e: 3.4 MB, 16.3 MB of text; the lift and `longshot-builder dev profile --into` read it as it
is. How to record it again: docs/dev/reference/build.md, "Record the guest profile".

Recorded: 84,695 of the game's 294,510 functions ran in at least one of:

1. 2026-11-23, the new builder (`longshot-builder build --guest-profile generate`, #2286 at 851ee3f6), NVIDIA GeForce
   RTX 3090, Linux, Ryzen 9 7900X, headless: the six scenes of the old hot list, dev.py ab's hyrule-field,
   hyrule-field-adult, market, kakariko, deku-tree and fire-temple, each from the Kokiri start save, the counters
   cleared once in play, then the teleport and 90 s in the scene. 43,333 functions ran.
2. 2026-11-22, the same PC, an earlier build of the new lifter: the same six scenes, boot and loading included. 71,601
   functions ran; every one still matches this build's code.
3. 2026-12-18, main 2843429f (`longshot-builder dev runtime --guest-profile generate`), AMD Radeon RX 9070 XT (driver
   26.12.1), Windows 11, Ryzen 7 5700X3D, 1280x720: a scripted walk through the Debug tab's teleport places, 31 as
   child and 32 as adult (the fields, the towns and each dungeon from its entrance), in seven starts from a save in
   the Market, the counters cleared once in play; in each place 600 frames standing, then three walks with a turn of
   the camera after each. 57,918 functions ran, 13,035 of them in neither recording before.

Of recordings 1 and 2's functions, 212 no longer matched the code the lift reads on main 2843429f (0.66 % of their
counts; 14 of them among the 1,441 hottest). The walk ran 81 of them, which have its counts alone now; the other 131
keep counts that no build uses (0.004 % of all counts).

- Measured with it, the never-run functions at `-O0` then: a first build 124 s against 183 s with them at `-O1` (all
  24 threads); in ten areas, seven of them not in the recording, fps, 1 % lows and the game's CPU time a frame the same
  within 1 %. They are built at `-O1` since, in a form that is cheaper to compile
  (docs/dev/reference/build.md, "Build times").
- Measured with recording 3 added, against recordings 1 and 2 alone (main 2843429f, the PC of recording 3, 1280x720,
  frame rate uncapped, three alternating pairs of 20 s with the camera turning): in the Market fps 103.2 to 104.3,
  106.7 to 109.9 and 104.1 to 104.8, the game's CPU time a frame -4.0, -2.2 and +3.2 %; in the Lost Woods, which
  recordings 1 and 2 did not reach, fps 165.0 to 165.7, 160.6 to 165.1 and 162.5 to 166.2, CPU time +5.0, -5.2 and
  -4.1 %. Within the runs' spread, but for the Lost Woods' fps. In each of the walk's seven starts, 0.8 to 1.0 % of
  the counted blocks ran in functions recordings 1 and 2 never saw and 7.5 to 8.8 % outside their 1,430 hottest
  functions; with recording 3 the hottest are 1,661, the lifted units 402 for 386, and the executable 437.3 MB for
  436.9 MB.
- Not yet: Lake Hylia, and what a walk does not do: fights and bosses, cutscenes, the menus, houses and shops, a
  dungeon past its entrance. Code a recording never ran is built as never-run code (`-O1`, apart from the code
  that runs) until a recording covers it.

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

Recorded (8,355 functions have counts; compiler: LLVM 23.1.5's clang on each, llvm-mingw's on Windows):

- **linux-rtx3090**: 2026-12-22, main 90d2936b, NVIDIA GeForce RTX 3090 (driver 620.70.06, native mesh shaders), CachyOS,
  Ryzen 9 7900X, headless, 1280x720, uncapped, three sessions, the counters cleared once warm in the first scene of each.
  Two over eight scenes of `dev.py ab` (market, hyrule-field, kakariko, kokiri-forest; deku-tree, lake-hylia, lost-woods,
  hyrule-field-adult), about 2 minutes a scene: the game's own upscaler, DLSS, DLAA, and DLSS with ray tracing on Medium.
  One over market, hyrule-field, lost-woods and hyrule-field-adult: FSR 3.1, no upscaler, GSR 2, and FSR 3.1 with ray
  tracing on Medium.
- **windows-rtx4070-super**: 2026-12-16, NVIDIA GeForce RTX 4070 SUPER (driver 621.24), Windows 11, Ryzen 9 9900X, Threaded
  rendering on, child Link, two recordings played by hand: main 2c0f02e6, 10 minutes at 3440x1440 with DLAA, DLSS and no
  upscaler, ray tracing with all its effects, some and none, in the Market, Hyrule Field, Kakariko, Kokiri Forest, the
  Deku Tree, Zora's Domain and Lake Hylia; main 73d9745b, 9.4 minutes at 2560x1440 with the same upscalers, no ray
  tracing, the same places but Lake Hylia, and Death Mountain Trail, for what had changed between the two (`draw`,
  `build_descriptors`, `replay`).
- **windows-rtx3080**: 2026-12-22, main 2c147526 with the renderer changes merged after it, up to c584be81, NVIDIA GeForce
  RTX 3080 10 GB (driver 621.47, native mesh shaders), Windows 11, Ryzen 9 3900X, in a window, 2560x1440, uncapped, V-Sync
  off, Threaded rendering at Auto, played by a script: Link running and the camera turning, two games, the counters cleared
  once warm in the first scene of each. As a child in the Market, Hyrule Field, Kakariko, Kokiri Forest, the Deku Tree,
  Zora's River and the Lost Woods; as an adult in Hyrule Field, Kakariko, Lake Hylia, Goron City, the Fire Temple and the
  Water Temple. In each scene 25 s of each: the game's own upscaler, DLSS, DLAA, FSR 3.1, GSR 2, no upscaler, MAKO, DLSS
  with Dynamic resolution, DLSS with ray tracing on Medium, and FSR 3.1 with its frame generation at 2x.
- **steam-deck**: 2026-12-22, main 90d2936b, Steam Deck (LCD), Van Gogh APU, Mesa RADV 26.2.0-devel (no VRAM mirrors, mesh
  shaders as compute), SteamOS: the game's benchmark (the Market, Hyrule Field, Zora's Domain) at the Deck's own settings,
  3 passes, the counters cleared when pass 2 started.
- **linux-rx580**: 2026-12-22, main 90d2936b, AMD Radeon RX 580 8 GB (RADV POLARIS10, Mesa 26.2.6, no mesh shaders: the
  compute fallback), CachyOS, i7-9700K, headless, 1920x1080, uncapped, three sessions as the RTX 3090's: the same eight
  scenes with the game's own upscaler (about 1 minute a scene), then market, hyrule-field, lost-woods and
  hyrule-field-adult with FSR 3.1, no upscaler and GSR 2.

- Measured on the RTX 3090 PC against the profile before it (recordings of 2026-12-16 and 12-17), the same game program and
  only the renderer differing (main 90d2936b, headless, 1280x720, resolution 67 %, uncapped, three alternating pairs of
  60 s): in the Market fps 156.7 to 152.1, 134.5 to 163.2 and 153.1 to 168.4, within the runs' spread; in Hyrule Field
  216.8 to 219.3, 217.6 to 218.3 and 214.8 to 218.0 (median +0.7 %), its 1 % lows within the runs' spread.
- Measured on the RTX 3080 PC, with windows-rtx3080 in the profile against the same profile without it, only the renderer
  differing (in a window, 1280x720, resolution 67 %, uncapped, two alternating pairs of 60 s): in the Market fps 85.8 to
  86.7 and 87.2 to 86.9, no difference; in Hyrule Field 113.7 to 114.3 and 112.9 to 114.0 (median +0.7 %).
- Not yet: AMD and Intel GPUs on Windows, RDNA cards, FSR 4, XeSS, DLSS frame generation.
