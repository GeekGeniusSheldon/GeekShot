# hos-audio-dsp

The audio renderer's mixing loops on host code (`HOS_NATIVE_AUDIO_DSP`, on by default): the kernels `host/nn_audio.c`
calls in place of its own C loops. Each gives its C loop's bits exactly (the same operations in the same order; the
game's C is built with no contraction), so a run with the switch at 0 sounds as one with it on, the mixer's state is the
same fields either way, and `HOS_AB` may flip it between two frames. With 0 the mixer runs its C loops alone, which
stay in `host/nn_audio.c` as they were.

It owns no state: the voices, mixes, filters and limiter stay the mixer's, and each call takes and gives back what its
loop reads and writes.

## Main parts

- `src/voice.rs`: a voice's run, the output samples that take their source frames from one wave buffer, in one call.
  `Run::steps` steps the position as the C does and says how many source frames the run takes; those, and no others,
  are read from the wave buffer and decoded into a line (`sample` for PCM16, `Adpcm`), and each channel's samples are
  read from the line (`Run::interpolate`). A step of exactly 1 (a 48 kHz sound at its own pitch) keeps no steps
  (`unit`): its span is worked out from the first sample and the line is read straight through, a flat loop. Any other
  step is a `plan` (the position carried as the sum, so a step is one add), written into `Steps`. Nothing is cleared
  before it is written: the steps, the line and the ADPCM bytes are `MaybeUninit`, read as far as they were written.
  The mixer steps the samples at a wave buffer's ends itself, and the formats a run does not take (PCM8, float, ADPCM
  of more than one channel).
- `src/lib.rs`: the flat loops. `mix_ramp`, `mix_gain`, `mix_gain2` (a buffer into another under a gain), `silent` (a
  channel of zeros, which the mixer then leaves out of the mixes; it stops at the first sixteen samples with a sound
  in them), `biquad` (a voice's or a splitter route's filter), `biquad_q14`, `to_pcm32`, `from_pcm32` (a mix's biquad
  filter effect and the effects' edges), `limit` and `to_s16` (the light limiter and the PCM16 for the device).
- `src/tier.rs`: the CPU's level, asked once (`is_x86_feature_detected!`) and kept in an atomic, a load a call:
  x86-64 alone (and every other architecture), SSE4.1 and AVX2 + FMA, and its name for the mixer's
  log. See [CPU levels](#cpu-levels).
- `src/ffi.rs`: the C side, `hos_audio_dsp_*` (`host/audio_dsp.h`): the only `unsafe` but `voice.rs`'s unwritten
  room. Each function is compiled once a level (`tiered!`) and a call takes the build for the CPU it runs on.
  `VoiceRun`'s size and offsets are asserted here and in the header (112 bytes), and a test reads the header's
  numbers. Slices are made of the mixer's own buffers; a voice's output frame, which the mixer does not clear, is
  borrowed as `MaybeUninit` and only written; the game's wave data is never borrowed, but loaded through its
  pointer, each byte once, the frames a run takes alone. Those loads are plain ones, as the C loops' are: the data
  must stay mapped, written and unchanged from the game's `AppendWaveBuffer` until the wave buffer is released
  (`nn::audio`'s rule for the game). Nothing here makes a write during a run safe, on either side of the switch.

The mixer's side (`host/nn_audio.c`): at its first frame it says once which loops run, `audio: native DSP kernels
active (tier: avx2, HOS_NATIVE_AUDIO_DSP=unset)` or `audio: C reference DSP active (HOS_NATIVE_AUDIO_DSP=0)`. A voice
whose run comes to fewer than 4 samples is stepped by the C for the rest of that frame (it had a call a sample, 240 a
frame), and the sample after a run is stepped with no call. A channel's silence is looked for only once a buffer has
a volume for it, and once for all of a splitter's unfiltered destinations.

Not here, and why: the reverb's and the delay's lines and the I3DL2 reverb stay in C. They are recurrences over their
own state in fixed point, with nothing for a flat loop to gain, and their states are C structures with their own
memory. An enabled filter whose coefficients pass the signal through is still run: its state takes the signal's signed
zeros, so leaving it out would not be the same bits.

## CPU levels

A release carries the game's Rust as one archive for every CPU, compiled at Rust's baseline (x86-64, SSE2), while its
C is compiled for x86-64-v3. So each exported kernel is compiled three times from the one source, and a call takes the
highest level the CPU has:

| level | the CPU has | CPUs |
| --- | --- | --- |
| 1, the baseline | x86-64 alone, or it is not an x86-64 | every CPU |
| 2 | `sse4.1` | x86-64-v2: Nehalem, Bulldozer, Jaguar and later |
| 3 | and `avx2`, `fma` | x86-64-v3: Haswell and later, Zen and later (the Steam Deck) |

A CPU with AVX-512 takes level 3: no machine here could test a build for it, and level 3's whole gain over the baseline
is about half a microsecond an audio frame.

A build is a `#[target_feature]` function with the kernel inlined whole into it (the kernels and the run's parts are
`#[inline(always)]` for that), called only for a level the CPU has reported. `hos_audio_dsp_tier_name` is the level's
name; `hos_audio_dsp_tier_cap` holds the kernels to a lower one, for the fixture to compare and time each (the game
never asks). Every level gives the same bits: the
operations are IEEE's at any width, and none joins a multiply to an add (Rust contracts nothing unless `mul_add` is
written, and the library's assembly has no fused instruction at any level). `all_supported_isa_tiers_match_baseline`
holds every level the CPU has to the baseline, kernel by kernel, through the functions the C calls.

What a level changes, a frame of 240 samples in ns (the release build of
`cargo test -p hos-audio-dsp --release -- --ignored timing --nocapture`, run alone on one core at high priority;
the Ryzen below, which has levels 1 to 3):

| kernel | level 1 | level 2 | level 3 |
| --- | --- | --- | --- |
| `mix_ramp` | 37 | 37 | 26 |
| `mix_gain` | 22 | 19 | 14 |
| `mix_gain2` | 22 | 27 | 15 |
| `silent`, a channel of zeros | 14 | 12 | 7 |
| `biquad` | 697 | 697 | 697 |
| `biquad_q14` | 1322 | 1252 | 1152 |
| `to_pcm32` | 411 | 189 | 170 |
| `from_pcm32` | 17 | 18 | 12 |
| `limit`, 6 channels | 1575 | 1263 | 1055 |
| `to_s16`, 6 channels | 809 | 828 | 665 |
| a run, ADPCM mono at 32 kHz | 1212 | 1125 | 1180 |
| a run, PCM16 mono at 48 kHz (a step of 1) | 467 | 456 | 450 |
| a run, PCM16 stereo at 44.1 kHz | 1543 | 1511 | 1523 |

The flat loops gain from the width, `to_pcm32` from SSE4.1's rounding (the baseline calls `rintf` a sample), and the
voice's filter, a recurrence, nothing. It is compiled a level all the same: one rule for every export. A run's time is
its stepping and its ADPCM decoder, which wait on their own last result at any width; the run at a step of 1 has no
stepping (it was 1007 ns with a plan).

## Used by / uses

Used by `host/nn_audio.c`, through `longshot-rs` (the game's one static library). Uses `core`, and `std` for the CPU's
features alone.

## Tests

```
# Correctness (default, fast):
cargo test -p hos-audio-dsp
mise run test -- -R audio_native_dsp    # host/tests/audio/native_dsp.c: the mixer, C loops against the kernels

# Opt-in timing benchmarks:
cargo test -p hos-audio-dsp --release -- --ignored timing --nocapture
build/tests/<...>/audio_native_dsp --bench     # the check's executable, run by hand: the C loops and each level timed
```

The first holds each kernel to its C loop written out a sample at a time in Rust: steps below, at and above 1 and 40 000
made-up ones, every channel count, wave buffers that end within a frame, zero gains, clipping, values that are not
numbers, denormals, and a ramp and a decoder broken on purpose, which must not pass.

The second is the mixer itself: `host/nn_audio.c` from its constants to `render_frame`'s end compiled around authored
voices, run with the switch off, on and flipped every frame, and with the kernels held to each level below the CPU's,
every PCM sample and the state after every frame compared; ten changes that break it (its cut's mutants) must each fail. Among the voices:
ADPCM with a header, coefficients and a history no encoder writes (the sum passes 32 bits, and the C's wraps as the
kernel's does; a build with the sanitizer's traps passes it), through a loop's context; a wave buffer of one frame
that loops. It counts the calls (no voice asked about a sample at a time, a channel's silence looked for once) and
reads the log's line. The fixture runs without the shell's `HOS_` switches. With `--bench`, it also times a frame of
64 voices on the C loops and on the kernels at each level the CPU has, in turn, on a monotonic clock, and prints the
medians and every round.

The numbers below were taken with each side built at a CPU level of its own (the C's `-march`, the kernels'
`-C target-cpu`; the check builds both at their defaults). A release
compiles the C for x86-64-v3 and carries its Rust at Rust's baseline (`scripts/longshot_builder.py`), so the pairing
players run is the first below; a build from the checkout gives the Rust the C's level (the builder's `rust.rs`), the
second, where "held to the baseline" is a build for v3 too. 2026-12-10, a Ryzen 7 5700X3D (levels 1 to 3), Windows,
llvm-mingw 20261104's clang, Rust 1.99.1, us for a frame of 64 voices, the median of 5 rounds:

| built as | the C loops | the kernels held to the baseline | to SSE4.1 | at AVX2, the CPU's level | |
| --- | --- | --- | --- | --- | --- |
| a release: `--c-march x86-64-v3 --rust-cpu x86-64` | 220.9 | 116.9 | 118.3 | 106.6 | 2.07x |
| both at v3: `--march x86-64-v3` | 231.4 | 112.0 | 112.4 | 108.3 | 2.14x |

| built as | the C loops, each round | the kernels at the CPU's level, each round |
| --- | --- | --- |
| a release | 245.5 240.4 220.9 217.6 219.7 | 111.7 106.3 106.6 106.0 122.0 |
| both at v3 | 230.8 228.3 232.5 243.1 231.4 | 108.3 107.2 110.7 124.1 107.6 |

The PC was shared with another session's compiler while these were taken, which a fixture at the test's low priority
shows at once (the queue's `timing` runs of the release pairing read 110 to 168 us on the kernels with the C at 229 to
305). So the release row is the fixture this test builds, run alone on one core at high priority, in turn with the
same fixture of the two states before it, five times each; the v3 row is a quiet `timing` run of the queue (a second
read 230.8 and 108.4).

| the kernels' median, us, as a release | each of five runs | the least |
| --- | --- | --- |
| before (the helpers of a run out of line, no levels, every room cleared) | 157.4 148.6 156.1 151.5 156.7 | 148.6 |
| a run's helpers inlined, a build a level | 157.6 114.6 119.3 119.8 119.1 | 114.6 |
| and nothing cleared, a step of 1 flat, the stepping's branch kept, PCM16 mono read wide | 128.2 106.6 106.6 109.6 109.8 | 106.6 |

The C loops' medians in the same runs were 215 to 235 us but for two runs the other compiler reached (259 and 293).

What each change is worth: the inlining is most of the first step (`plan`, `interpolate` and the ADPCM decoder were
calls out of a run), the levels about 10 us of it. The second step is the 3.9 KB a run cleared before writing them (the
steps, the line, the ADPCM bytes), the run at a step of 1, and one branch: with the plan's room unwritten the compiler
made the stepping's carried-or-not choice a select, which puts the comparison on the chain the next sum waits on (132
us; `cold_path` on one arm keeps it a branch, and the fixture's time says if a compiler stops honouring it).

The kernels read a wave buffer's frames only after the steps say which ones the run takes, which costs the first
channel its place inside the stepping loop.
