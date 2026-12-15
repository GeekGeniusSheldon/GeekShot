# The fake headset

A fake OpenXR runtime, so the [headset](headset.md)'s code runs and is tested with no headset and no OpenXR runtime
installed: in a headless test, on a PC without VR, and on the Test Farm's PCs. It is one file,
[`scripts/fake_headset/fake_openxr.cpp`](../../../scripts/fake_headset/fake_openxr.cpp), compiled into a library by
`dev.py fake-headset build`. Linux only for now ([Windows](#windows)). A development tool: never shipped, and it holds
nothing of the game.

What runs is the game's own: its frame loop, swapchains, queue and controllers. The swapchain images are real Vulkan
images made on the game's device; the head turns, the eyes have a FOV, the controllers press what a test tells them to;
and the runtime holds every call to OpenXR's rules, so a call a real runtime may refuse is refused here too, and said.

## Run it

```sh
python -I scripts/dev.py smoke --headset             # the smoke run with it: PASS or FAIL
python -I scripts/dev.py fake-headset build          # compile it (only when it changed): the development folder's fake-headset/
eval "$(python -I scripts/dev.py fake-headset env)"  # this shell's game runs use it (then turn the Headset row on)
```

- **`dev.py smoke --headset`** is [the smoke run](../developing.md#a-smoke-run) with the VR Headset row on and the fake
  runtime as its headset. Once the game is in play it has the runtime press the right controller's A and trigger and
  push the left stick up for 1.5 s, and after the frames it dumps what each eye sees. Besides the smoke run's own checks
  it prints a report, a line each: that the game reached the runtime, its session got to FOCUSED, frames were ended, the
  runtime refused no call, the controllers were bound and the game took them as a pad, the presses reached the game's
  controller No.1 together (a face button, ZR and the left stick up in its [input recording](input.md#input-recordings),
  `input.jsonl`; Touch's A is the pad's south button, whichever face button the Button mapping makes it), and that each
  eye's dump is [a right picture](#what-a-right-dump-of-the-smoke-run-is). Its folder also holds `fake_xr.txt` (the
  runtime's log) and `dump1-left.ppm`, `dump1-right.ppm`: game frames, which stay on your PC.
- **A run of your own:** `dev.py fake-headset env` prints the two variables a game run needs (below); the row is a
  setting, `system/graphics:headset=1` (`LONGSHOT_SET`, or `dev.py queue run --set`). Its switches go in the run's
  environment. `dev.py smoke` and `game-tests` leave a shell's `FAKE_XR_*` out of their runs, and say so: `smoke
  --headset` sets its own. Run it with the [sandbox](sandbox.md) off, the default: the dump folder, the input file and
  the log are where the switches name them.
- **The Test Farm:** a pull request that changes the headset's code asks for `dev.py smoke --headset` on the PCs it
  wants (`@Beanstalk`, in words). It needs no headset or runtime on the PC, only the Vulkan headers that `mise run
  tools` installs (or the system's) and a C++ compiler.

### How the game finds it

The library is reached either way an app finds a runtime, and `dev.py fake-headset env` sets both:

| Variable | Route |
|---|---|
| `XR_RUNTIME_JSON=<dev folder>/fake-headset/<build>/fake_openxr.json` | Its runtime manifest: an OpenXR loader opens the library and negotiates with it (`xrNegotiateLoaderRuntimeInterface`) |
| `LD_LIBRARY_PATH=<dev folder>/fake-headset/<build>/loader` | A link there named `libopenxr_loader.so.1`: a game that opens the loader by that name gets the library itself, its `xrGetInstanceProcAddr`, on a PC with no loader installed |

The game's log names the runtime (`vk: headset: OpenXR runtime Longshot fake headset`), and the runtime's log says which
way it was reached: `reached as a runtime: an OpenXR loader negotiated with it`, or `reached as the OpenXR loader`.
`<build>` is a name for what was built (the source, the headers, the compiler and its line), a link to the build itself
in `fake-headset/builds/`: each checkout of a PC runs its own source's. A build is made whole in a folder of its own and
never changed; the link is switched to a new one in one rename, so a game starting meanwhile finds the build before or
the one after, never none, and the build a run published first is kept. Finding a build (and marking it used),
publishing one and pruning take one lock, `fake-headset/.lock`, so a prune never removes a link another run has just
switched or found to launch from, nor the build it names. The paths a run gets are absolute. `env` prints
only the shell lines (the build's own lines go to stderr), and a second `eval` does not add the folder to
`LD_LIBRARY_PATH` again. A build no `build`, `env` or `smoke --headset` has used for 14 days is removed at the next
build, and a build no link names (one `--force` replaced) a day from the switch: a shell that set its variables long
ago runs `env` again.

## What it is

- **The room:** its origin is where the head started, -z ahead, +y up. LOCAL is the room until a recenter moves it to
  the head's place and heading then; STAGE (with `FAKE_XR_STAGE=1`) is the floor 1.6 m under the start; VIEW is the
  head.
- **The head** turns `FAKE_XR_TURN` degrees each side over 8 s, tilted `FAKE_XR_PITCH`, and moves `FAKE_XR_SWAY` m each
  way over 5 s. **The eyes** are 63 mm apart, each `FAKE_XR_EYE` pixels at its `FAKE_XR_FOV` (the right eye the left's
  mirror image), turned out by `FAKE_XR_CANT`. One view configuration, PRIMARY_STEREO; blend mode OPAQUE (and
  ALPHA_BLEND with `FAKE_XR_ALPHA=1`); frames paced at `FAKE_XR_HZ`.
- **The controllers:** two hands, held still in the room in front of where the head started (0.2 m out to each side,
  0.45 m down, 0.3 m ahead), aim and grip the same pose. It binds one interaction profile, Oculus Touch or the simple
  controller (`FAKE_XR_PROFILE`), at the first `xrSyncActions` with the session focused, when the app suggested bindings
  for it; any other profile OpenXR itself has is taken as suggested and bound to nothing. It lists no extension but
  `XR_KHR_vulkan_enable`, so a profile an extension brings is refused. Vibration is counted and its first pulses said.
- **The GPU** it hands the app is the one Longshot's renderer takes by itself: `RX_VK_DEVICE`'s, else among the Vulkan
  1.3 GPUs a discrete one before an integrated one, the newest driver between two alike. The Insert menu's GPU device is
  not read: with it set, set `FAKE_XR_GPU` too.
- **Its queue use:** the runtime uses the session's queue only in the four calls `XR_KHR_vulkan_enable` lets it: an
  image barrier at each acquire (an image's first acquire puts it in its layout) and each release, as an in-process
  runtime's client does, and a dump's readback at `xrEndFrame`. `xrDestroySession` waits for its own command buffers'
  fences and `xrDestroySwapchain` looks at them without waiting, never the queue. Its own command buffers wait for nothing of the app's but the queue's
  order. Whatever its pending work names (a readback's buffer, a swapchain's images) is kept until that work is done:
  past a 5 s wait it goes at the runtime's next wait on that work that finds it done. A Vulkan call of its own that
  fails (an out-of-memory) is never taken as done: a command buffer not begun or ended, or a fence not reset, is not
  submitted, and a stall whose signal fails is signalled again each 100 ms. `xrDestroySession` first lets any stall still
  held go itself (tried for 5 s; a lost device lets it go too), so its work waits on nothing else of its own, then waits
  for that work (12 rounds at most, 5 s a command buffer each, said each round; a lost device ends it), then destroys
  every object the session made, so an app may destroy its device after it. When that cannot finish (the stall's
  signal or a wait fails, or the work is still not done), it keeps every object, destroys nothing the work may use,
  says so and returns `XR_ERROR_RUNTIME_FAILURE`; the session handle is gone all the same (a second destroy gets
  `XR_ERROR_HANDLE_INVALID`). That takes 5 s for the stall and 12 rounds of 5 s a pending command buffer at most: about
  8 minutes with all 8 pending, a hung GPU's worst case. Each later `xrCreateSession` looks again, without waiting: once the
  work is done (or the device lost) it destroys what was kept and goes on; until then it is refused the same way, as a
  new session's work would come behind it. So an app that gets that failure keeps its device until a later session is
  made or `xrDestroyInstance` succeeds. That tries a last time (5 s a command buffer); with the work still not done it
  returns `XR_ERROR_RUNTIME_FAILURE` and keeps the instance and every object, so the app may call it again (its
  session has ended all the same: only its objects are kept). No C++
  exception reaches the app. An out-of-memory in the runtime's own lists is said, the call returns
  `XR_ERROR_RUNTIME_FAILURE`, and the instance is lost, as OpenXR has it: every call but the teardowns (`xrDestroy*`)
  gets `XR_ERROR_INSTANCE_LOST`, since what that call had changed may be half done. The app destroys the instance, which
  destroys all it owns, and makes a new one. No Vulkan object is lost on the way: each call makes its objects only after
  what allocates, or gives them back as it ends, and no teardown allocates once it has given anything up. While a session is ending, a new one is refused
  (`XR_ERROR_LIMIT_REACHED`), so it never takes the ring from under the drain. A dump's readback holds the runtime's other calls while it
  reads: a dump is a debugging aid.

### The rules it holds an app to

A call that breaks one returns the error OpenXR 1.0 names for it, and the runtime says the call, the error and why
(`[fake xr] xrEndFrame refused: XR_ERROR_SWAPCHAIN_RECT_INVALID: layer 0: imageRect ...`, the first 200 of a run; the
totals count them all):

- **Structures and handles:** each structure's `type`, each handle the runtime made and has not destroyed, each path
  well formed, each pose a unit quaternion. In OpenXR's two calls, the count and then the list, an array null with a
  capacity over 0 is refused (`XR_ERROR_VALIDATION_FAILURE`), never written through.
- **The session:** begun only once the app has polled READY, ended only once it has STOPPING; SYNCHRONIZED, VISIBLE and
  FOCUSED come after the first frame waited for; after LOSS_PENDING its calls are told the session is lost (an
  `xrWaitFrame` already waiting as well, as soon as the app polls it). A session's events are its own: those it left
  unread go when it is destroyed. One instance and one session at a time; once `xrDestroyInstance` has begun, every
  call on that instance gets `XR_ERROR_HANDLE_INVALID`.
- **The frame loop:** `xrBeginFrame` after an `xrWaitFrame`, `xrEndFrame` after an `xrBeginFrame` (a second begin
  discards the frame before it); a second `xrWaitFrame` waits for the first one's frame to be begun, as OpenXR says, and
  says so each second it waits (a loop on one thread that does it waits for ever, as with a real runtime). The wait
  ends at once when the frame before is begun, the session ends or stops running, the app polls its loss
  (LOSS_PENDING), or the instance is lost;
  the last returns `XR_ERROR_INSTANCE_LOST`; `displayTime`
  a time (over 0). Another than the predicted one is taken, as OpenXR takes it, and counted in the totals.
- **A frame's layers:** 16 at most, each a quad or a projection of two views, on a space of the session; each swapchain
  with an image released since it was made; each rect inside its swapchain, each array index inside it; the blend mode
  one it listed; with `FAKE_XR_FOV_FIXED=1` each view's FOV exactly the one located (`fovMutable` false).
- **Swapchains:** a format it listed; acquire, wait and release in OpenXR's order, the oldest acquired image first, no
  more acquired than there are; a static one (`XR_SWAPCHAIN_CREATE_STATIC_IMAGE_BIT`) has one image, acquired once. An
  image is the app's in COLOR_ATTACHMENT_OPTIMAL (DEPTH_STENCIL_ATTACHMENT_OPTIMAL for its depth format) from its wait
  to its release, whatever usage was asked, as the extension says.
- **Actions:** names OpenXR takes and no name twice in a set; subaction paths that are top-level user paths; a suggested
  binding a path of that profile (Touch's and the simple controller's checked one by one, OpenXR's other profiles' by
  their form); no binding suggested for an action of a set once that set is attached, and nothing made in it, for good;
  a session reads the bindings it had at its attach; a state read only for a subaction path the action has, of its type;
  `xrSyncActions` while not focused says so and every action reads inactive, with no change time. A binding that cannot
  drive its action (a two-axis action on a trigger, a pose on a button), or on a hand the action has no subaction path
  for, is taken, as OpenXR has a runtime take a valid one it does not use, and drives nothing. An input source (a hand's
  identifier: the stick, whichever component a binding names) bound to actions of two active sets drives the higher
  priority set's alone (`priority`), and the lower one's lists it as no bound source; an action space made with no
  subaction path follows the hand the last sync made active, the left before the right.
- **The layers' sides:** a quad is seen from its front alone, as OpenXR says: a dump draws none seen from behind.

What it does not check: what the GPU does with the app's images (the Vulkan validation layer's work), and any extension
but `XR_KHR_vulkan_enable` (it has OpenXR 1.0's core calls and that extension's, no other).

## Switches

Read once, when the app makes its instance. A number is written plainly: digits, a point and a minus, no spaces. One the
runtime does not know, or a value it cannot read, fails the instance (`XR_ERROR_INITIALIZATION_FAILED`) with a line that
names it: a test that set one wrong runs with no headset, said, never with another value. Times are seconds since the
session was made unless a line says otherwise.

| Switch | Default | What it does |
|---|---|---|
| `FAKE_XR_LOG=<file>` | stderr | The runtime's log, appended |
| `FAKE_XR_HZ=<n>` | 90 | Frames a second (10 to 1000) |
| `FAKE_XR_TURN=<deg>` | 25 | The head turns that far each side, over 8 s |
| `FAKE_XR_PITCH=<deg>` | 0 | The head tilted, negative down |
| `FAKE_XR_SWAY=<m>` | 0 | The head also moves that far each way, over 5 s |
| `FAKE_XR_FOV=<l>,<r>,<u>,<d>` | -50,50,50,-50 | The left eye's FOV in degrees (left and down negative); the right eye's its mirror image |
| `FAKE_XR_CANT=<deg>[,<deg>]` | 0 | The eyes turned outward (canted displays); one value: both |
| `FAKE_XR_EYE=<w>x<h>` | 2064x2208 | An eye's recommended and largest image |
| `FAKE_XR_FOV_FIXED=1` | 0 | `fovMutable` false: a projection view at another FOV than the located one refuses the frame (`warn`: only counted) |
| `FAKE_XR_STAGE=1` | 0 | A STAGE space listed too |
| `FAKE_XR_ALPHA=1` | 0 | ALPHA_BLEND listed after OPAQUE |
| `FAKE_XR_LAYERS=1` | 0 | Once a second, each layer of the frame: its kind, place, size or FOV, and swapchain |
| `FAKE_XR_PROFILE=touch\|simple` | touch | The controller it binds: Oculus Touch, or the simple controller |
| `FAKE_XR_PRESS=<presses>` | | Timed presses, from the first `xrSyncActions` with the session focused ([below](#presses)) |
| `FAKE_XR_INPUT=<file>` | | The input file, read again whenever it is replaced ([below](#the-input-file)) |
| `FAKE_XR_DUMP=<folder>` | | Where dumps go ([below](#dumps)) |
| `FAKE_XR_DUMP_S=<s>`, `FAKE_XR_DUMP_N=<n>` | off, 3 | A dump every s seconds from the first frame with a layer, until n dumps (those the input file asked for count) |
| `FAKE_XR_DUMP_W=<px>` | 800 | A dump's width (its height the eye's shape) |
| `FAKE_XR_STOP=<a>-<b>[,...]` | | The session stops at a (down to STOPPING) and is READY again at b, once the app has ended it |
| `FAKE_XR_LOST=<s>` | | The session lost at s, over 0 (LOSS_PENDING) |
| `FAKE_XR_RECENTER=<s>[,...]` | | A recenter at each: LOCAL moves to the head's place and heading, from the next frame on (its change-pending event says when) |
| `FAKE_XR_NO_HMD=1` | 0 | No headset: `xrGetSystem` fails (`XR_ERROR_FORM_FACTOR_UNAVAILABLE`) |
| `FAKE_XR_NO_HMD_S=<s>` | 0 | No headset for that long after the run's first instance asked (it comes late) |
| `FAKE_XR_NO_RUNTIME_S=<s>` | 0 | No runtime for that long after the first ask (`xrCreateInstance`: `XR_ERROR_RUNTIME_UNAVAILABLE`) |
| `FAKE_XR_FAIL_ACQUIRE=<n>` | 0 | Every n-th `xrAcquireSwapchainImage` fails (`XR_ERROR_RUNTIME_FAILURE`) |
| `FAKE_XR_FAIL_WAIT=<n>` | 0 | Every n-th `xrWaitSwapchainImage` fails |
| `FAKE_XR_STALL_S=<s>`, `FAKE_XR_STALL_MS=<ms>` | off, 1500 | Every s seconds an acquire holds the session's queue for ms (4000 at most) behind a wait the CPU ends later, so the app's next queue call there waits that long (the GPU itself never hangs). It needs Vulkan 1.2's `timelineSemaphore` on in the app's device; a device without `vkSignalSemaphore` has none, said |
| `FAKE_XR_INST_EXTS`, `FAKE_XR_DEV_EXTS=<names>` | | The Vulkan instance and device extensions it asks for (space-separated) |
| `FAKE_XR_GPU=<name>` | | The GPU it drives: the first whose name holds this (none: the instance's `xrGetVulkanGraphicsDeviceKHR` fails); unset, the one the renderer takes ([above](#what-it-is)) |

### Presses

`FAKE_XR_PRESS` and the input file's `press` lines take `HOS_INPUT_SCRIPT`'s form ([scripted
input](../developing.md#scripted-input)): `<seconds>:<input>[+<input>...][/<ms>]`, comma-separated, each held 200 ms
unless `/<ms>` says otherwise. The inputs are Touch's, `L` or `R` and the part: `LX LY LMENU LSTICK LTRIGGER LGRIP` and
`RA RB RMENU RSTICK RTRIGGER RGRIP` (a button, the stick's click, a trigger or grip pulled all the way), and the sticks
at their edge, `LUP LDOWN LLEFT LRIGHT RUP RDOWN RLEFT RRIGHT`. The simple controller's select is `LX` or `RA`, its menu
`LMENU` or `RMENU`. `2:RA,5.5:LUP/1500,9:LTRIGGER+RGRIP`.

### The input file

`FAKE_XR_INPUT` names a file the runtime reads at its first sync or frame after it changes: write a new one and rename
it over the old, so it is never read half written. Its times are seconds from when it was read. A line is one of:

- `<t> <L|R> <x> <y> <z> <qx> <qy> <qz> <qw> <trigger> <grip> <stick x> <stick y> <buttons>`: that hand at t, its pose
  in the room (metres, a unit quaternion) and its inputs; buttons 1 lower (X, A, select), 2 upper (Y, B), 4 the stick's
  click, 8 menu. Between two lines of a hand its pose moves evenly, with its velocities told; its inputs are the earlier
  line's. Before a hand's first line it rests; after its last it stays there.
- `press <presses>`: presses as `FAKE_XR_PRESS`'s, from the read.
- `dump`: a dump at the next frame ended.
- `#` a comment. A line it cannot read is said and left out.

### Dumps

A dump is what each eye would see of a frame, composed from its layers in order over black, written as
`<FAKE_XR_DUMP>/dump<n>-left.ppm` and `-right.ppm`: a projection view turned to the eye (with no shift for where it was
rendered from), a quad where the eye's rays meet it, alpha as the layer's flags say. The layers are blended in linear
light, as a compositor blends them: an `_SRGB` image's colour decoded first, a `_UNORM` one's taken as light; the PPM
holds the result sRGB-encoded, as a display shows it. Its size is `FAKE_XR_DUMP_W` wide at the eye's shape, both made
smaller, the shape kept, to 4 Mpx an eye at most (a layer's image is read back whole, 4 bytes a pixel, for the dump).
Layers of 8-bit RGBA swapchains only; another is left out, said. Each eye of a dump is one line of the log: its file,
its size and the head's turn. A dump is a game frame: look at it on your PC, never share it. The log line also says
where each layer landed in that eye, and the part of its image those pixels show (a screen the eye's edge cuts shows
less than 0 to 1), which a test checks the picture against: `; layer 0 quad: 141739 pixels in x 240..728, y 266..588, its
image u 0.002..0.999, v 0.000..1.000`.

### Its log

Each line starts `[fake xr]`: the instance and session made, each session state the app polled, the controllers bound,
each refusal, each fault a switch made, each dump, and every 10 s the frames ended in the last 10 s and the totals
(frames ended and refused, layers by kind, views at another FOV than the located one, vibration per hand, dumps taken
and eye pictures written, calls refused); the totals again when the session ends.

## Writing a VR test

A test of the headset's code, with this runtime or any other, has this shape, so that it is right and anyone can read
it:

- **It says what it proves.** Its name and its first comment say it in plain words: "the session reaches FOCUSED and
  ends frames at 90 Hz", "a stalled headset queue never freezes the game".
- **Each check says what it expected and what it saw,** with numbers: `expected at least 25% of the screen lit, saw
  0.1%`. No bare assert.
- **A picture's properties are written down and checked.** For each picture a test saves or reads, its comment says what
  a right one looks like: what is on it, where, roughly what colours and how bright. The test checks those properties in
  code, never only that a file was written, and its docs say which properties are checked and which are only for a
  person to look at.
- **No check passes on an empty or wrong result.** Each has a case that must fail: a black frame, a frame from the wrong
  moment, the screen missing, a press that did not arrive. A cut's mutant or a test of the judgement on a wrong input.
- **Its output is a short report:** a line a check, `ok` or `FAIL` with what was expected and seen, and where its
  pictures are.

### What a right dump of the smoke run is

`dev.py smoke --headset`'s dumps are taken once the game has presented its frames in play. A right one, each eye: the
room black, and in it the screen in front of the head, 70 degrees wide at 3.5 m (a bit over half the eye's width), with
the game's picture on it: the save's place, lit as the game lights it, many colours. Both eyes show the same screen,
each from its own side.

| Property | Checked | How |
|---|---|---|
| The dump of each eye is there | yes | the file, and the runtime's line about it |
| The screen is in it | yes | the screen's quad drew 2% of the eye or more (the runtime's line) |
| The room is seen round the screen | yes | 10% of the eye or more outside the screen's rectangle: a screen filling the eye fails |
| The room round the screen is black | yes | 0.5% of the pixels outside the screen's rectangle lit at most |
| The game's picture is on the screen, not black | yes | 25% of the screen's pixels lit at least: a fade from black, or an empty picture, lights almost none |
| It is a picture, not one flat colour | yes | 16 colours or more at 32 levels a channel, and a brightness spread of 6 or more |
| Both eyes see the screen the same size | yes | the whole screen's width and height in each eye (its rectangle over the part of the screen's image it shows) within 10%: a screen sized wrong in one eye fails |
| Both eyes see the screen in the same place | yes | where each eye puts the corner of the screen's image (its rectangle less the part cut off) within 3% of the eye: a screen moved in one eye fails |
| Both eyes see the same screen, place by place | yes | the part of the screen both eyes show cut into 12 x 8 cells, found in each eye by the part of the screen's image its rectangle shows (so a screen one eye's edge cuts compares like with like); each cell's colour within 4 a channel of the other eye's on average and 24 at most: a picture mirrored, another, a patch gone or its colours swapped fails, though its means are the same; eyes that show no common part of the screen (a quarter of its image each way) fail |
| It is the save's place, the right way up, sharp; the screen where the head put it | for a person | open the PPMs |
| It is the game live, not a picture frozen on the screen from earlier | for a person | the run's screenshot and log: the dump is one frame |

Each check has its must-fail cases in `tests/py/test_dev_fake_headset.py`. The runtime's own dump, composed from the
layers, has its picture checked by `fake_headset.cpp` at chosen pixels and by the screen's rectangle (within 2 px of
where the eyes put it): each eye's own picture round a screen 2 m ahead, the screen's rectangle where the eyes' FOV and
their 63 mm put it, a half-clear screen blended, a screen behind the head not drawn, nor one turned away; with a mutant
each.

## Its checks

Both C++ checks are registered on Linux alone, as the runtime builds there alone.

- [`gpu/vk/tests/headset/fake_headset.cpp`](../../../gpu/vk/tests/headset/fake_headset.cpp): the switches and presses,
  the profiles against the specification's paths (`openxr_profiles.h`), every profile main suggests taken, the action
  system as main's controllers read it, the session's states, the frame loop's order and a frame's layers, a dump's
  picture at chosen pixels and its rectangles, the loader's negotiation; with mutants for its main rules (36:
  `cuts.toml`'s `fake_openxr`).
- [`gpu/vk/tests/headset/fake_headset_vulkan.cpp`](../../../gpu/vk/tests/headset/fake_headset_vulkan.cpp) (`LS_GPU=1`):
  a whole session on a Vulkan device, its swapchains, frames, controllers, stalls and a dump of the frame it was asked
  at, read at the middle and a corner of each eye.
- `tests/py/test_dev_fake_headset.py`: `dev.py smoke --headset`'s report, game-free: each check passes on a right run's
  leavings and fails, saying what it expected and saw, on each wrong one.

## Windows

Not yet. The source is Linux's in a few places: `dlopen("libvulkan.so.1")`, `stat`'s `st_mtim` and `environ`. A Windows
build would be a DLL with the same two exports, and would register as a runtime as Windows' OpenXR loader finds one:
`XR_RUNTIME_JSON` naming its manifest for one run (no administrator needed, nothing left behind), or the active runtime
in the registry (`HKEY_LOCAL_MACHINE\SOFTWARE\Khronos\OpenXR\1\ActiveRuntime`, the whole PC's). The game opens a Khronos
`openxr_loader.dll` there, which reads `XR_RUNTIME_JSON` as Linux's does, so the loader route above would not be needed.
