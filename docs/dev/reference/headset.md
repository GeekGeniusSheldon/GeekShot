# Headset

The **VR Headset** row (key `headset`) shows the game in an OpenXR headset: on a screen set in the room, at the headset's own rate, whatever
the game's. The code is `gpu/vk/vk_headset.cpp` (the runtime, the session and its thread), `gpu/vk/vk_headset_picture.cpp`
(the game's picture, copied on the thread that presents) and `gpu/vk/headset_rules.h` (the decisions, checked without a
game by `gpu/vk/tests/headset/headset_rules.cpp`). `gpu/vk/vk_headset.h` is all the rest of the renderer calls.

## Off

With the row off the options file's `headset=` line is read once and nothing else is done: no OpenXR library is opened, no
extension is asked for, no thread is started, and every call is one test. The row is read at the start, before the Vulkan
instance is made, so a change takes a restart. A run with no window starts the headset too: turn the row off for timing.

## The start

1. Before the instance: the OpenXR loader is opened ([the loader](#the-loader)), then the active runtime, then its
   headset. The instance extensions it asks for are added.
2. Before the device: the GPU it drives must be the game's, and the device has every extension it asks for. With more than
   one GPU the player chooses the headset's in **GPU device**: the game does not move to it by itself.
3. `start`: the session on the replay's own device, on a queue of its own, then the thread.

A step that fails turns the headset off for the run, with one warn line that names it (`vk: headset: ...: off this run`).
On Linux, with the row on, the [sandbox](sandbox.md#a-headset) gives the active runtime's manifest, its library's folder
and, for Monado and WiVRn, its socket; another runtime spoken to through a socket or shared memory (SteamVR: not run
confined) may not be reached with it on, and then looks like no runtime. With the sandbox on, quit and start the game
after turning the row on: a restart from the Insert menu keeps the sandbox's rules of the run before. On Windows the
sandbox gives a headset nothing yet: leave it off (the default).

## The loader

A build whose builder carries the tool (every release's) puts Khronos' OpenXR loader, of the version of `third_party/openxr`'s headers, beside the game's executable:
tools.lock's `openxr` (`openxr_loader.dll`, Khronos' own x64 build; `libopenxr_loader.so.1`, built from OpenXR-SDK by
`builder/tools/linux-x64/openxr.sh`), which the compile copies from `LONGSHOT_OPENXR` ([the build](build.md#build-switches))
and the finish installs with its notices in `data/licenses/openxr/` (`third_party/openxr/PROVENANCE.md` says where each
comes from). A builder without the tool, a developer's own, puts none there, and takes out one an earlier build put there
(a player's own copy stays).

The game looks for it only when the row is on, in `headset_rules.h`'s `loader_places` order, and takes the first that
opens and gives `xrGetInstanceProcAddr` (`first_loader`: a library of that name without it is closed and the search goes
on):

- **Windows:** `openxr_loader.dll` by the system's search, which starts in the executable's folder (the one the build put
  there), then the game folder's.
- **Linux:** `libopenxr_loader.so.1` by the system's search first (a distribution's package, the loader the runtimes
  there are set up with: Monado, WiVRn, SteamVR's), then the game folder's, only when the system has none that works. The
  [sandbox](sandbox.md) maps a shared object beside the executable, so it opens confined too.

The log's `vk: headset: the OpenXR loader <file>` line names the file it took.

## The picture

`do_present` hands over the picture the game presents, before the window's own passes. It is copied into one of six images
with one blit in the frame's recording, at most as wide as an eye's recommended size, in square pixels. The headset's
thread takes the newest one the replay's timeline says is done, so it never waits for the game, and the game never waits
for it: with no image free, that frame's picture is left out.

With the row on, the game's picture may be narrower than 5:4, down to 3:4, an eye's shape, when the shape asked for is
(`HOS_ASPECT`, or the monitor's with the Aspect ratio following it); on a screen the narrowest is 5:4. The Insert menu's
Output resolution list shows each size's picture at that shape, and the renderer is told the picture the run made, the
game's own output too. The widescreen system mod's hidden HUD area (`hud_area_width`, `hud_area_height`) keeps the HUD's
sides and corners in the middle of the picture instead of out at its edges ([its README](../../../game/mods/widescreen/README.md)).

What is drawn at the window is not in it: the Insert menu, mod overlays, the Window scaling filter and the mods'
output effects (Colour vision, the CRT filter: they run in the window's scaling pass, at its size; one warn line says so). With
the headset on there is no HDR surface (`hdr_sdr_headset`), no frame generation, and V-Sync Auto is Off.

## The controllers

The headset's controllers are one more controller, beside the pads SDL and XInput read. `gpu/vk/vk_headset_controls.cpp`
makes one action set on the session: each hand's aim pose, trigger, grip, stick, stick click, the two face buttons and the
left Menu button, and its vibration, with bindings suggested for every controller `gpu/vk/headset_controls.h` lists (Touch,
Touch Plus and Pro, Index, Vive, Cosmos, Focus 3, Windows Mixed Reality, Reverb G2, Odyssey, Pico 4, the Steam Frame, the
simple controller). The Steam Frame's controllers are laid out as a gamepad, so its profile binds a pad's buttons too: the
bumpers, the right hand's X and Y, the left D-pad and View.
A profile an extension brings is turned on at the instance's start only where the runtime lists that extension. The
runtime binds the one in the player's hands; the log names it (`vk: headset: controllers: the left hand's is ...`). The
thread reads them at each frame it runs and keeps a copy; with no frame for 200 ms (the headset taken off) there are none.

`host/headset_pad.c` takes that copy as a pad's (`mkwvk_headset_pad`, looked up by name, `host/rx_backend.c`), in
`host/nn_hid.c pads_read`, before the player's bindings, so its page binds them as any pad's:

| Controller | Pad | The game, by default |
|---|---|---|
| Right lower (A), right upper (B) | bottom, right face button | A, B |
| Left lower (X), left upper (Y) | left, top face button | X, Y |
| Triggers | triggers | ZL, ZR |
| Grips | shoulders | L, R |
| Sticks, their clicks | sticks, their clicks | the sticks |
| Left Menu | Start | Plus |

The Steam Frame (`XR_VALVE_frame_controller_interaction`) has a gamepad's buttons, each where a pad has them. Without that
extension, SteamVR offers the Frame as Touch and lays Touch's bindings over it. Its letters are an Xbox pad's, so with no
other pad there, Auto layout takes the Frame as one (`host/prompts.c hos_pad_device`, from the renderer's
`MKWVK_ACTIVE_GAMEPAD`) and its A B X Y are the game's A B X Y. The Frame's own inputs have actions only where the runtime
offers its profile: on another runtime the frames read nothing more than before.

| Steam Frame | Pad | The game, by default |
|---|---|---|
| Right A, B, X, Y | bottom, right, left, top face button | A, B, X, Y |
| Left D-pad | D-pad | D-pad |
| Bumpers | shoulders | L, R |
| Triggers | triggers | ZL, ZR |
| Sticks, their clicks | sticks, their clicks | the sticks |
| Right Menu, left View | Start, Back | Plus, Minus |
| Grips | (unbound: a hand holding the controller presses them) | |

The sticks take the Controls page's Stick dead zone, Stick range and Invert camera as a pad's do. Touch-style
controllers give no Back (Minus) and no D-pad, so not the Insert menu's Back and Start pair either: the Bindings page puts
the game's Minus or D-pad on one of their buttons, and the menu opens from the keyboard. The Steam Frame's give both,
but the pair opens the menu only with the game's window in front: the menu reads no pad behind another window, and in
the headset another window is usually in front. While they are there the pads count with the
game's window behind another one (unless `HOS_INPUT_BACKGROUND` says otherwise): the player is in the headset. The
ocarina's note rows then play from the pads there too, the keyboard's not (`oc_pad_word`). The right trigger's pull is a
pad's R2 for the Hookshot's Squeeze to fire and Let go to cancel (`hos_headset_hookshot`), the deeper of it and the
pads', taken from the same reading as its buttons, where the player's pads reach the game (`read_input` read them: not
with an exclusive source's word, nor behind other windows with them not counting). ZR falling as what could hold it
changed is no let-go (`headset_pad.h hs_zr_fell_with_source`): the input's source (the window going behind, where
the keys stop counting and the pads count only as they do there; an exclusive source beginning, ending, or handing over
to the other: the control bridge's and `HOS_INPUT_EXCLUSIVE`'s script are two sources, `headset_pad.h HS_SOURCE_*`), or a
VR hand gone. With ZR still held (a pad's trigger past its press point, `host/pad_trigger.h`, a key, a Toggle), or let go with
the same source and every hand there, the Hookshot is the player's as before; a release in the very read a hand goes is
taken for that hand's, and an exclusive bridge press's end, which ends its exclusive input at the same read
(`host/control.c`), is never a let-go. No poll's age decides for another
source, and each value is read with those it is combined with: the pads' pull comes with their buttons and count from
one reading of the SDL poll (`pad_sdl.c hos_sdl_pads`: a stalled builder's none of them, SDL's own their last), cached
together by `pads_read`; a pad gone from that reading (unplugged, or the builder's stalled) is one fewer source; and the
VR controller's pull and hands come with its buttons. The pads' background counting holds the controllers a second
past a late headset frame (`hos_headset_live`), though their input goes stale at 200 ms. A VR controller's aim
readings are handed out while the headset still has their hand as the Aim hand, there with its aim tracked, and their
pose no older than 100 ms by the headset's own clock (`hos_headset_aim_live`), whatever the pads' poll is doing; a pad's
go with its own poll. A touchpad's Map and Pause press comes with the pads' buttons in the same reading too, and lets go after 100 ms
without a poll, as it always has. A replay's frames go by the assist, which starts again after; a recording's don't.

**Aim hand** (Controls > Motion, key `headset_aim_hand`: Off, Left, Right) makes that controller's aim a pad's motion sensors
(`host/pad_sdl.c motion_poll`, `host/headset_pad.h`): the turn between two of its poses as the gyroscope, the room's up in its
frame as the accelerometer, over the poses' own times, smoothed, through the motion rows' filter, sensitivity and inversion.
Each new pose is a reading of its own, held still or not, and the reading the game gets covers that pose's time. It takes
turns with the sources that give motion (a pad with its sensors on, the HID reader's controller) as they do with each
other: whichever was used last aims, and a press on a pad without a gyroscope leaves the aim where it is. A recenter, and
an orientation the runtime only estimates or keeps from before (not tracked: `headset_controls.h aim_usable`), start it
again from the next tracked pose rather than read the jump as a flick.

The game's vibration on each side goes to the controller in that hand (`mkwvk_headset_rumble`), with the Controls page's
Vibration, Vibration strength and Test vibration as the pads have them. The headset's thread plays it, on every controller
the runtime has, used or not: a player on a gamepad with the headset on feels it in the gamepad, and the VR controllers
buzz where they lie. The Controls page's vibration line still tells only SDL's pads. The motion and the vibration go
through SDL's pad poll (`host/pad_sdl.c`); with no SDL controllers (`HOS_NO_SDL`, no SDL found, or its controller support
not starting) a thread of their own polls those two as often (`VR controllers (no SDL)`, only with the row on).

With the row off none of this is made: no action set, no thread, no pad. What still runs is a check of the row as the run
started (`HOS_SETTING_START`, a call to `game_settings_at_start()` and a test) where the host would ask the controllers:
each controller read and its test of whether the pads count behind other windows (`pads_read`, `pads_in_background`), the
Hookshot's read of the trigger pull, once a frame; and in SDL's pad poll, every 4 ms, the vibration's and, with Motion
controls on, the Aim hand's. Each vibration value the game sends also keeps its side's strongest motor in a float, stored
atomically (`hos_headset_rumble_side`), headset or not.

## The thread

It ends a frame each time the runtime asks for one, with one quad layer: the screen, 70 degrees wide from 3.5 m, level, set
in front of the head when the first frame is shown, after the headset was taken off, and after a recenter. The quad's
swapchain is written only when there is a newer picture; a runtime shows the image released last. Before the first picture
the screen is black, so a frame always has a layer.

The session has a queue of its own: the replay family's next one (`dev.headset_queue`), which the device makes with the row
on when the family has one to spare (`headset_rules::session_queue`). The runtime may use that queue inside the calls
XR_KHR_vulkan_enable names, so each is made through `held()` under the queue's own lock (`dev.headset_queue_mu`), one call at
a time and never across a wait of the thread's own (`xrWaitFrame`, `xrWaitSwapchainImage`, the fence). The controllers'
calls (`xrSyncActions`, the action states, `xrLocateSpace`, the vibration) are not among them: the thread makes them with no
lock held, and they put no work on a queue. An out-of-process
runtime's frame calls may wait for its server, and the server for the session's GPU work. On the replay's queue that work is
queued behind the replay's own, and the call holds `dev.present_mu`, which every replay submit takes; on its own queue a
runtime that waits holds the headset's screen alone. (PRF-39: with WiVRn on a Quest 3 the game stopped for 5 s every 30 to
60 s, the recorder blocked on `dev.present_mu`; the log did not say which thread held it.) The copy into the screen's
swapchain waits on the replay's timeline for the picture it reads: that wait is what makes the picture's writes seen on the
other queue, and the timeline is past its value already. The renderer's idle waits (`device_wait_idle_locked`, the probe's,
the benchmark's) then wait for the renderer's own queues one by one (`vkQueueWaitIdle`), never for the device: the session's
queue is the runtime's, and a runtime stalled there, or a copy left behind by a close that gave up on it, holds neither the
game nor its close. Where the family has no queue to spare (one queue, or two with the present gate taking the second), or
with `RX_VK_HEADSET_QUEUE=0`, the session is on the replay's queue under `dev.present_mu`, as before, and the idle waits are
the whole device's; the log says which (`on a queue of its own`, `on the replay's queue`, and why on its own line).

A call made through `held()` (the calls above that may use the queue) that takes 100 ms or more is said, with its name, its
time and its queue, once the queue's lock is let go: `vk: headset: the OpenXR runtime's xrEndFrame took ... ms, on the
session's own queue` (at most once a second, the others counted in the next line). The thread's own waits (`xrWaitFrame`,
`xrWaitSwapchainImage`) are not timed: they wait for the headset's display by design. A hold of the replay's queue's lock
that long is said too, by the thread that held it ([threads](threads.md)).

The thread records into a command buffer of its own, outside the recorder (`gpu/vk/tests/recorder/recorder_sync.cpp`).

| Case | What happens |
|---|---|
| The headset taken off, the runtime pausing (STOPPING) | The session ends, the game goes on in its window; it begins again when the runtime is ready |
| The session or the runtime lost, or the player quits it there | The headset is over for this run (one warn line); the game goes on in its window |
| A call of the thread fails | The same, the line names the call |
| The game closes | The session is asked to stop, the thread joined; 2 s at most. A close while the start makes the session lets it go, and no thread starts after a close. A copy the GPU has not finished by then is left with the session, its swapchain and the copy's pool for the process's exit, never destroyed under it (`gpu/vk/tests/headset/headset_close_gpu.cpp`) |
| The GPU lost | As without a headset |
| The runtime stalls in a call that may use the queue | On the session's own queue, its screen in the headset stops and the replay's submits go on (the line above names a call made through `held()`). The controllers are read at each frame, so after 200 ms they are gone as a pad (`hid: VR controllers gone`, their buttons let go) until the frames come again |

## Without a headset

[The fake headset](fake-headset.md) is an OpenXR runtime for tests: `dev.py smoke --headset` runs the game headless with it
and checks the session, its frames, the controllers' presses as the game's pad and what each eye sees (Linux).
