# Replaying one frame on more than one thread

The render thread replays every command buffer of a frame on its own ([the renderer's threads](threads.md)). Where it is
the limit, a frame could go faster with a second thread recording some of a submission's parts. This page is the design
for that, the part of it that is in the code (the part plan and its check), and what is left. The code is
`gpu/vk/vk_replay.cpp`: `apply_state`, `plan_run`, `plan_check`; the test is `gpu/vk/tests/replay/part_plan.cpp`.

## Why one thread now

- A frame's replay is mostly one stream. In the Market (1280x720, uncapped, Ryzen 7 5700X3D and RX 9070 XT) a frame has
  ~2,190 draws, 153 dispatches, ~160 render passes, 6 submits and 14 parts; one submission holds ~80% of the work, so
  replaying submissions side by side gains nothing.
- The render thread was busy 9.5 of 10.3 ms a frame there: ~6 ms of it is draws and dispatches that could be recorded
  anywhere given the state at the start of their part, ~3 ms must stay on one thread (op decode, part hand-over, memory
  sync, registrations, present).
- The game's own chain of jobs is right behind it, at ~9.4 to 10.0 ms a frame. Taking the render thread below that moves
  the limit to the game: two threads would give +3 to 10% there and +12 to 20% in the heaviest views (2,400 draws), for
  about +1 ms of CPU time a frame. A third thread gives nothing more on that PC.

## What was tried before

The segment workers (`RX_VK_PARALLEL`, removed by #1763 on 2026-11-19) walked a big command buffer once for each
segment's start state, then 2 to 6 workers each recorded a segment of 160 draws or more into its own command buffer, and
the render thread submitted them in order. They won where the render thread was the limit (a Ryzen 9 9950X3D, 10.9 to
7.75 ms a frame at 3 threads) and lost on every PC measured uncapped with the workers on (10 to 38%, and 6.4% on this
PC). The reasons, which this design answers one by one:

- the workers took cores from the game's job threads (its draw building 28% slower with 2 workers in a Tracy capture);
- a segment began at an arbitrary place, often inside a render pass, with full barriers on both sides and cold caches;
- the render thread sat idle while the workers recorded;
- the walk had to repeat every side effect the replay makes in stream order, and missed some: 19 faults were fixed in
  it (flashes, black scenes, missing walls, zero index buffers), and some were still open at its removal. No test ever
  compared the segments' recordings with the serial ones.

## How others do it

No emulator or driver we found translates one stream of incremental state on several threads: yuzu and Eden, Ryujinx,
RPCS3, Dolphin, PCSX2, Xenia, Cemu and PPSSPP each run a chain of single threads, with side threads for shaders,
textures and copies. Parallel translation exists where the API resets the state at a list's boundary (D3D12 command
lists: vkd3d-proton records one primary command buffer a list and submits them in order). NVN has no such reset: the
replay has to make its own, with the state at each cut. Several threads recording Vulkan work best as several primary
command buffers submitted in order in one batch, not secondaries (AMD's guide advises against them), and in a few big
pieces rather than many small ones.

## The rules any design keeps

1. Jobs run in the order they were handed over; a submission's parts are submitted in order, and its timeline value is
   signalled by its last part only.
2. A submission reads only its own capture; registrations happen between jobs, never inside one.
3. Whether an event wait is met depends on the signals replayed before it, so where a command buffer stops is decided
   in stream order.
4. The pass hazards look back only within the open pass; a part begins with no pass open.
5. What the replay writes into guest memory or into the renderer's tables in stream order is written once, in stream
   order: counter reports and the render conditions that read them, timestamps, occlusion numbering, small buffer
   clears and copies on the CPU, uniform updates, texture-written and drawn-page marks, image layouts, mirror creation
   and sync.
6. [The CPU saturates first](architecture.md#rules-from-mkw) (rule 7): no thread count goes up by default. A thread
   that takes a core from the game's job chain loses the frame.

## The design: part workers behind a plan

The render thread stays the one thread that runs jobs. For a big command buffer it first walks it with the state alone
(the **part plan**): where its parts end, by `maybe_split`'s own rule (after each draw or dispatch, a part ends if the
game's render pass is not open then and the part holds enough draws and dispatches: 32 for a submission's first part,
then 120, then 240 and 512 during the part plan check. Normal replay uses feedback by default on all GPUs.
With the pass open the limit stays 512, and where parts may
end only before a plain draw, at the next one rendering is not off for: a render condition, render enable off or
rasterizer discard), and the state each part begins with (`NvnState`, the ubo generations kept beside it, and how many
uniform updates come before it). Then one helper thread records the parts the render thread has not taken, each into a
recording slot of its own, and the render thread hands their submits to the recorder in part order, so the GPU sees the
serial order. The side effects of rule 5 stay on the render thread, which records part 0 and makes them as it goes; the
helper only records draws.

- Parts, not arbitrary segments: a part already begins at a pass end, so a helper's part costs no extra pass or barrier.
- The render thread works too: it records the first part while the helper records the next.
- One helper, on a core the game's threads do not use, and only while the render thread is the limit: a frame the game
  bounds pays nothing. Off by default (`RX_VK_PART_HELPERS=1` to try it), and on by default nowhere until it is measured
  there.

Where it loses: any PC where the game's chain, not the render thread, bounds the frame (most PCs with 6 cores or fewer,
and the Steam Deck); there the helper only adds its ~1 ms of CPU time a frame and takes a core's share from the game.
It is for PCs with spare cores and a render thread at the limit.

Two other shapes were weighed. A two-stage pipeline (one thread decodes and keeps the state, another builds descriptors
and pipelines) keeps the order by construction, but a draw's hazards need its program's textures on the first stage, so
only ~3.5 ms of the ~9.5 could move (x1.2 to 1.4 at best). Translating at record time with bindless descriptors would
remove most of the replay, but changes every shader's bindings and is weeks of work.

## The part plan (in the code)

`RX_VK_PART_PLAN=check` plans each command buffer as `replay()` begins it (not while a frame dump is armed: no parts
then), and checks the plan as the replay goes. In mode 5 both use the deterministic ramp during the check, so
the part boundaries can differ from normal feedback. The walks also delay
the replay, so a condition the game did not snap can read memory written in the meantime, as with any slower replay.
`=check-fault` leaves the texture binds out of the walk, so its check reports differences in a scene that binds
textures: the control.

- **One body for the state.** The state ops (`apply_state`) are the replay's own and the walk's: there is no second copy
  of what a bind does to drift from the first. Their logs run on the replay only.
- **The walk** (`plan_run`) starts from the replay's state, its ubo generations, its part count and draws so far, and
  whether its pass is open. It applies the state ops, the occlusion queries of the draws to its own copy of the state
  (`occ_take` and `occ_counter_reset` with `plan`: nothing queued for the replay), and counts the uniform updates. It
  stops at an event wait: the replay checks a cut planned there, then walks again from after it as it comes to the
  wait (a wait changes nothing the walk reads; where it is not met and the replay may stop, it returns there and plans
  again when it comes back; a synchronous replay goes on).
- **The render pass** is a model in the walk: a draw that is recorded, or a clear of some channel (its target taken as
  bound), opens it; a barrier, a dispatch, a copy, a buffer or texture clear and an event signal end it. Where the
  replay's op returns early (a draw with no target to draw to, say) the two can differ: the check counts the cuts where
  the replay's pass was open and the plan's was not. Where the mesh fallback's draws go in batches
  (`RX_VK_FALLBACK_OVERLAP`, at the size this recording took), a direct mesh draw waits in the batch and opens no pass;
  a draw the batch has no room for, or an op that is not state, draws the batch first and opens it (the walk takes
  every direct one as batched, at the size the recording took when the walk began). The replay's pass can also be
  closed where the walk's is open: an `afterDraw` effect ends it after its draw, `RX_VK_BARRIER_EVERY_DRAW` before
  each draw (a batched one is then left with none), and a part begun after `HOS_AB` flipped `RX_VK_FALLBACK_OVERLAP`
  batches at the other size. Each moves a cut, never the state at one: the check counts the replay's part ends that
  were not planned.
- **Conditions.** A render condition the game snapped at its submit carries its words: the cuts after it stay exact. One
  it did not snap reads live guest memory as the replay comes to it, and the stream, the GPU and the replay's own
  write-backs may write that memory before then: counter reports and the occlusion counts written over them
  (`occ_collect`), buffer clears and copies, uniform updates (`split_ub_flush`), texture and storage write-backs. The
  walk reads it as memory is now, and the cuts after it are inexact until the walk starts again at a wait, from the
  replay's own state (the condition's result in it, as the replay read it). An exact cut is not a promise either: the
  walk and the replay read the same command bytes and the objects they point to, which can still change in between, as
  they can in the replay alone (a handle submitted again before its replay gets its deferred binds rewritten in place,
  `resolve_deferred`; a program's shaders set again, `nvnProgramSetShaders`). A helper's part must not take an inexact
  cut on trust: the render thread, which goes through every op anyway (rule 5), compares its state at the cut with the
  plan's, as the check does.
- **The check** (`plan_check`), at each planned cut the replay reaches: each member of `NvnState` but `grid` (which
  `dispatch()` writes before each dispatch reads it), the ubo generations, and the uniform updates since the walk began.
  Logged: the first 20 exact cuts that differ and the first 20 inexact ones, by the first member that does, and at
  the 64th cut and every 5,000th a summary ("vk: part plan"): the walks and their time (one while a frame dump is armed
  counts, and walks nothing), the cuts planned and reached, the same and the different (and how many of those were
  exact), the inexact ones, where the replay's pass was open and the plan's was not, how many of the replay's own part
  ends were where the plan had one (`plan_at`, once an op: a part end skip-tail made counts at its dispatch, the others
  at the op after them), and the skip-tail part ends among them.

What the walk does not model: the part ends `RX_VK_READBACK_EARLY` and `HOS_FRAME_SKIP_TAIL` ask for inside the command
buffer (one still wanted from before it, `part_end_wanted`, the walk takes as the replay does; the summary counts
skip-tail's; readback-early's are among the replay's own ends, not told apart, and its own log line counts them), and an
`HOS_AB` run switching `RX_VK_PART_ADAPTIVE` between two parts of a command buffer (the walk keeps the mode the part it
starts in has). A helper would take its cuts from the plan, not from `maybe_split`, so these only shift where parts end.

### Feedback by default

`RX_VK_PART_ADAPTIVE=feedback` (5) keeps the first two thresholds and chooses later
ones from the number of submitted recordings still outstanding. At the minimum draw count,
read the recording timeline once without waiting. Grow to twice the minimum at three
outstanding recordings and to the maximum at five, shrinking below four and two. The third
part can at most double the minimum. With no timeline, stay at twice the minimum, bounded
by the maximum. A submit held for batching can count as outstanding before it reaches the GPU.
The part plan check uses the original ramp on both sides because it cannot predict future
completion times. The ordinary pass boundaries and hard ceiling are unchanged.
Set `RX_VK_PART_ADAPTIVE=1` for the original ramp or `0` for a fixed minimum after the first part.

## What is left

1. **The helper** (`RX_VK_PART_HELPERS=1`, off): one thread recording planned parts into slots of its own; the shared
   tables the draw path writes without a lock today (`pipelines`, `sampler_book`, `textures`, a texture's views) locked
   or kept to the render thread; the draw path's counters (`prof_ns`, the `st_` counters, the statics in `program_for`)
   per thread; the side effects of rule 5 kept on the render thread, and with them the conditions the game did not
   snap, read in stream order there and not by the helper; the parts' submits through the recorder in part order.
2. **Proof**: thread-safety tests with two threads recording parts of one stream; the recorded commands of each part
   (the replay bench's census, folded per command buffer in submit order) equal to the serial run's; the standard test
   with the helper on and off, with Vulkan's synchronization validation, on PCs where the render thread is and is not
   the limit.
3. **Defaults** only where measured, per platform; the Deck and 6-core PCs measured before any.

## Checking

- `gpu/vk/tests/replay/part_plan.cpp`: the walk, cut from the source, on op streams against a model of
  the replay, and the replay's hook (`plan_at`) op by op, with 24 controls that must fail (a snapshot one op late, no
  stop at a wait, uniform updates of no bytes counted, the walk's queries noted for the part, a live condition taken as
  exact, a condition's words not read (either word, or a snapped one's own), no cut exact, a draw that opens no pass, a
  plain draw that is not drawn taken to begin a part, a clear of no channels that opens one, no 512-draw ceiling, the
  before-draw rule ignored, `grid` compared, the walk after a wait begun one op late or from a count of 0, a cut at a
  wait not checked, skip-tail's part end counted after its dispatch, the legacy part lengths with `RX_VK_PART_ADAPTIVE`
  on, a cut the check compares with nothing, a batched draw that opens the pass, the batch's room ignored, a drawn
  batch that leaves the pass closed); and the source census, `NvnState`'s members against the compare's list,
  every state op in `apply_state` alone and `plan_at` once an op, with 2 controls (a member left out, a state op handled
  in `replay()` itself).
- In the game: `RX_VK_PART_PLAN=check`, then the summary lines; `=check-fault` must report differences (where the game
  binds a new texture to a slot, as every scene does).
