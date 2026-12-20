# Mods' input

How `longshot/input` works inside the game: a mod's actions, the controller as the game reads it, a filter's draft,
transforms, presses, rumble and the pointer's capture. The player's own input (the controllers, the keyboard, the mouse camera) is
[Input](input.md); what a mod sees is [Input](../../modding/input.md) in the modding docs.

| What | Where |
|---|---|
| The API: actions, `pad.state`, `pad.intercept`, `pad.transform`, `press`, `rumble`, `pointer.capture` | `game/crates/api/src/services/input.rs` |
| The game side's hand-over to the host | `game/crates/game-core/src/pad.rs` |
| The host's half, applied at every controller read | [`host/pad_mods.c`](../../../host/pad_mods.c), [`host/pad_mods.h`](../../../host/pad_mods.h), `host/nn_hid.c`'s `npad_states` |
| A transform's motion and mouse | [`host/hos_motion.h`](../../../host/hos_motion.h)'s `hos_motion_reflect`, `host/nn_hid.c`'s six-axis read, `host/gyro_aim.c`'s `hos_gyro_aim_feed`, `host/mouse_native.c`'s `hos_mouse_cam_take` |
| Keys, rumble and the pointer as the host gives them | `game/crates/host-sys/src/input.rs` (`host_sys::input`) |
| The checks | `cargo test -p api` (input), `cargo test -p game-core` (pad), `host/tests/input/` (`pad_transform`, `gyro_motion_gate`, `mouse_native`) |

## The frame

Everything in the API runs on the main thread. The input step comes after `update` (`input_step`): the actions'
pressed and released events, the pointer's moves, then the filters (`input.pad.intercept`) on a draft of the controller.
A camera rig that looks by the right stick turns by the player's own stick there, before any filter
([Camera](camera.md#an-override-and-its-rig)). With no mod holding an input permission and none of these in use, the
step looks at the running mods' grants and returns, and the game reads its controller as it always did.

An action, a capture, a transform and a press are a mod's own: its stop takes them back (the journal's live effects).

## Actions

An action is a keybind setting's key or controller chord (1,024 actions in all, 128 a mod). A key is read with
`host_sys::input::key_down`, which reads every key as up while the player's input is not the game's (the Insert menu
has it, or another window is in front). A key or chord held from such a time gives no press until it is let go. A
chord is the controller's own buttons by name joined with `+` (`binds::chord`), matched against the controllers' inputs
as the game's input took them (`hos_pad_raw_player`, before the player's bindings), so a control moved, or Sprint taking
the left stick's press, leaves it where it was. While an exclusive source (the control bridge's, `HOS_INPUT_EXCLUSIVE`'s
script) gives the game its input, the word is none and the chord is matched against the inputs that press the buttons
of the mods' controller read instead (`PadSlots::inputs_pressing`); while a replay does, against those of the recorded
word the host gives the game, published in the same word at each read (`ChordSource::Given`). The player's pads neither
hold nor fire an action then. `a`, `b`, `x` and `y` are the inputs the game's faces are on, both slots, either one holding the letter
(resolved again when the bindings change, from one read of them: `host_sys::bindings::PadSlots`). A chord needing the
Insert menu's Open menu chord (`menu_shortcut`'s pad: its one input alone, all of it when it is several inputs), or Plus
and Minus together, is the menu's and never fires; a face also on its one input is held by its other input
(`Chord::without`). Its one input with others fires (`plus+a`): the menu opens as that input is let go with no other
button pressed while it was held (`menu_input::HeldAlone`; a stick turning is none, Select with Start or the palette's
chord made by its press is one, and so is the Compact menu's chord), not as it goes down. An action fired on a chord
holding it tells the menu (`menu_input::chorded`), so its let-go is the chord's whatever the order and whether or not a
present saw the other press: `a` then `plus` fires `plus+a` and the menu stays closed. A button held before it, with no
action fired, is not counted: the menu opens at the let-go. Behind another window the input reads as it was, so a press
held through it is no tap. An action with
`consume` keeps from the game the Switch buttons its chord's held inputs press by the bindings now
(`PadSlots::controls_pressed`), while the chord holds it. The Mods tab's clashes compare chords resolved the same way.

## The hand-over to the host

The game reads the controller through the host, on whichever thread reads (its job workers too), so the service hands
the host what the mods want at the acquire phase (`game_core::pad`), and `npad_states` applies it at every read:

- **a replacement** of the whole read (the filters' draft) and the buttons kept from it (actions' `consume`):
  `game_core::pad::set`. It lapses 250 ms after it was set: the acquire phase sets it again every frame while a mod wants it,
  so if the phase stops, the player's own controller is back;
- **buttons held until a time** (`input.press`, up to 256 presses at once and 64 calls a mod a frame), added after the
  replacement: `press`, `press_set`;
- **the mouse's movement** taken from the mouse look while a mod captures the pointer (`pointer_hold`). A capture
  applies only while the mod's own window is open;
- **a transform** (`input.pad.transform`): the mods' transforms one after the other (factors multiplied, motion axes
  XORed, the product held to -4 to 4), handed over by `game_core::pad::transform` (`hos_pad_transform`) when they change, not every frame, and held
  until handed over again: it does not lapse. The service hands it over at the call, and each input step for those
  of `when: "play"`, whose part comes and goes with `game_core::pad::in_play` (Link's update within 250 ms, no game
  menu, title or ocarina staff up). The host scales each stick axis after the replacement and the presses, so the
  mods' `pad.state()` and drafts stay as read (`axis_scaled`: a factor of 1 leaves the axis exactly as read, any other
  rounds and holds it to +-32767); reflects the motion the game's six-axis read is given, and the Custom gyro aim's
  feed, across the axes named (`hos_motion_reflect`: a vector's components by the axes' signs, a turn's by those signs
  times the reflection's determinant, the orientation's rows by those signs and, for a mirror (an odd number of axes),
  its world x column reversed, so it stays a rotation with the world's up up); and scales the native
  mouse camera's motion (`hos_mouse_cam_take`), keeping the fractions from count to count. The mods' own view of the
  motion (`hos_pad_motion`) is not reflected.

Each side copies whole records under a sequence count (one writer at a time, readers retry a torn copy), as 8-byte
atomic words, so no lock is taken on the game's read. With nothing watched, set or pressed, the host's read costs one
load.

The player's controller as the game last read it is read once a frame for `pad.state()` and the filters (a torn read
keeps the last). Buttons are in the API's order of 16, the sticks -1 to 1 an axis, y up.

## Rumble

`input.rumble` goes to the host's rumble (`host_sys::input::rumble`), at most 10 a second a mod (more are dropped,
not refused). A stopped mod's rumble is ended.
