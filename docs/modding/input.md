# Input: the controller, for mods

`longshot/input` lets a mod take input of its own (actions the player binds), read the controller as the game reads it,
change what the game reads (a filter, or a transform of its sticks and motion), press buttons for the player, rumble the
controller, and take the mouse for its own window or camera. The design is the spec's 9.9; [the reference](reference.md#longshotinput) has every member;
[`turbo-remap`](examples/turbo-remap) and [`photo-mode`](examples/photo-mode) are worked
examples. How it works inside the game is [docs/dev/reference/mods-input.md](../dev/reference/mods-input.md).

| Permission | Allows |
|---|---|
| none | `action()` and its events (the mod's own keys and chords), `pad.device()` (the kind of controller) |
| `input.read` | `pad.state()`, `pointer.capture()` |
| `input.write` | `pad.intercept()`, `pad.transform()`, `press()`, `rumble()`, an action's `consume` |

**A mod that only reacts to keys of its own needs no permission.** Declare each key as a keybind setting and take its
[action](#actions-keys-and-buttons-the-player-binds): that is the way for a hotkey, never `input.read`. With
`pad.device()` for the glyphs to show, a mod that reads the game, draws and has keys of its own can do without any
input permission, and so without the permission prompt (its other permissions all of the low risk:
[the permission table](permissions.md)).

**A mod never reads the keyboard as a whole.** Of the keys it sees only those of its own keybind settings, each as
held or not (with no permission: at most 128 a mod, each listed on its page and on the **Keybinds** page, and none
while the Insert menu, a window or another program has the input), and with `input.read` the game's buttons and sticks
as the player's bindings make them (keys bound to the game's controls included), and the mouse's movement only while
its own window is open or it holds the camera. It cannot read what the player types into a field, and its input can
never operate the Insert menu or answer a permission prompt.

## Actions: keys and buttons the player binds

Declare a **keybind setting** in `mod.toml`, and ask for its action (no permission needed):

```toml
[[settings]]
id = "turbo"
type = "keybind"
label = "Hold for turbo A"
default = "T"
pad = "zl+zr"
```

```js
import { action } from "longshot/input";

const turbo = action("turbo");                    // an Action handle
turbo.pressed.on((e) => log.info("down at", e.frame));
turbo.released.on(() => log.info("up"));
if (turbo.held()) { /* ... */ }
```

- The key is the setting's value: what the player picks in the mod's settings page (the `Keybind` element's names: `F6`,
  `A`, `Num1`, `Space`...), or the `default`. `pad` is a controller button or a chord, names joined with `+`
  (`"l+r"`, `"minus+rs"`, in any case): the controller's own buttons, whatever the player bound the game's controls to: `l`, `r`, `zl`, `zr`, `plus`, `minus`, `ls` and `rs` (the sticks' presses), `dpadUp`, `dpadDown`, `dpadLeft`, `dpadRight`, `home`, the back paddles `gl`, `gr`, `gl2`, `gr2`, and `touchpad` (a DualShock 4's or DualSense's click); `a`, `b`, `x` and `y` are the buttons the game's A, B, X and Y are on, as the Layout preset puts them, either of
  them when the player gave one a second (a paddle as a second Y holds `"y"` too). So a chord
  stays where it is when the player moves a control, or turns Sprint on (which moves the left stick's press to Sprint):
  `"ls+rs"` is still both sticks' presses. The action is held while the key is down or every button of the chord is.
  The Insert menu's own buttons are never an action's: the Open menu shortcut's controller button alone (Controls →
  Bindings; Home by default), or all of its chord when it is several, or Plus and Minus together, opens the menu, and
  the log says so once; a face letter whose button is also that one is held by its other button alone. That one button
  with others is a chord of its own (`"plus+a"` with Start as the menu's button): the menu opens as the button is let
  go with no other pressed after it, and never after an action's chord on it fired, so Start then A, or A then Start,
  fires the chord and the menu stays closed. With
  Touchpad Map and Pause on, the touchpad's click with a finger on it is the game's Map or Pause, not `touchpad`. While
  the control bridge's exclusive input or a replay drives the game, the chord is read from the buttons the game is
  given (a replay's recorded ones), not the player's controllers. A mod
  has at most 128 actions at once, and the mods 1,024 together (`LimitError`).
- `pressed` and `released` fire once a frame at the most, after `update`, on the frame the action changed.
- It needs no permission: it tells the mod only whether its own key or chord is down, a key the player sees and
  rebinds on the mod's page and the **Keybinds** page, and never while the Insert menu or a window has the input (a key
  typed into a text field is the field's). Only `consume` needs `input.write`.
- The key may be a notch of the wheel, `WheelUp` or `WheelDown` (a depth nudged a notch at a time, a list stepped
  through): it is never held, so a notch taps an action that is not held, `pressed` and `released` in the same frame.
  Notches the same way between two frames are one tap, and while the action is held already (its controller chord down)
  a notch adds nothing. The wheel reaches an action in play only: not while the Insert menu, a game menu or the item
  wheel takes it, nor while a window of a mod has the pointer over it.
- `action("turbo", { consume: true })` (needs `input.write`) keeps from the game the buttons the chord's buttons
  press (by the player's bindings) while the chord holds the action, so ZL+ZR for turbo does not also make Link do something. The key never reaches the game either way: Longshot's
  own bindings come first, so pick a key the game's controls do not use.
- The game's log names each action's key and chord as the action is made (`mods: you/turbo: action turbo on key T and
  pad zl+zr`) and its first press (`action turbo pressed, its first time (by key T)`): when a key seems to do nothing,
  the log says whether it reached your mod.
- An action is a handle: `turbo.release()`, or the end of a `using` block, ends it.
- Two mods (or one) whose keys or chords are the same both act on them. The Mods tab's **Keybinds** page lists every
  running mod's keybind settings side by side, with Longshot's own keys (the menu's, the game's keyboard controls), marks
  those that share a key or a chord, and rebinds each mod's in place; a key the mod binds another way joins the list as
  an entry of the registry `keybinds`
  ([Longshot's own registries](mods-together.md#longshots-own-registries)).

## Reading the controller

```js
import { pad } from "longshot/input";

update.on(() => {
  const s = pad.state();          // the same frozen object within a frame
  if (s.buttons.zr && s.left.y > 0.5) { /* ... */ }
});
```

`pad.state()` is the controller as the player holds it (on a mod's first frame there may be none yet: `connected` false), through their own bindings (a keyboard or a mouse as the game sees
them included), **before** any mod's filter or press. Buttons are by `PadButton`'s names; sticks go from -1 to 1 with up and
right positive. `connected` is false when the game sees no controller.

```js
const s = pad.state();
if (s.device === "ps5") { /* show a DualSense's glyphs */ }
if (s.gyro) yaw -= s.gyro.rate.z * dt;     // degrees a second about the controller's z (out of its face)
```

- `device` is the kind of controller the player plays with (`PadDevice`: `nintendo` (a Switch controller), `xbox`, `ps4`, `ps5`, `steamDeck`,
  `keyboard`), as the game's own Auto button prompts tell it: the first controller's by its name and type, `keyboard` with
  none. It is the device's kind, not the player's Button prompts setting. A controller the game does not know is `xbox`.
  **`pad.device()`** gives the same with no permission, for a mod that only shows the right glyphs (its own key's, or
  the controller's buttons beside a marker it draws): it reads nothing the player presses.

```js
import { pad } from "longshot/input";
const glyphs = pad.device() === "keyboard" ? "keys" : pad.device();   // no input.read needed
```
- `gyro` is the controller's motion as the game is given it for aiming, or `null` while the game is given a controller
  lying still: Motion controls off, no controller with a gyroscope, or the game's window behind another (unless the
  player lets the controller count there). `rate` is how fast it turns, in degrees a second, and `accel` what it feels, in
  G (lying face up and still, `{ x: 0, y: 0, z: -1 }`), both in the controller's own frame: `x` to its right, `y` away from
  the player, `z` out of its face, after the player's Motion sensitivity and Invert motion settings. The fake game's
  `game.input.setPad({ device, gyro })` sets both.

## Changing what the game reads: a filter

```js
pad.intercept((draft) => {
  if (draft.buttons.l && draft.buttons.r) {     // L+R is ZL
    draft.buttons.l = draft.buttons.r = false;
    draft.buttons.zl = true;
  }
  draft.left.x *= -1;                           // mirror the stick
});
```

- The filter runs once a game frame, after the frame's events, with a **draft**: the controller as the player holds it (or
  as the filter before it left it: filters chain in the mods' load order). What it leaves is what the game reads until the
  next frame. `draft.frame`, `draft.connected`, `draft.device` and `draft.gyro` are fixed; no field can be added or removed, and a value of the wrong type
  (a string for a stick) skips the filter for that frame and counts as a fault, as a throw does.
- `draft.cancel()` gives the game nothing this frame: every button up, the sticks at rest. No later filter runs.
- A synchronous filter on the input thread, with no delay, is [system mods only for now](system-mods.md#system-mods-only-for-now).
- **A filter adds up to one frame of delay** to the controller while it is on (script runs only at the frame's serial point;
  the game reads the controller in between). With no filter, the game reads the controller exactly as it always does.
- `intercept` returns a subscription: `off()` ends the filter.
- **Taking the controller away** (a photo mode, a cutscene editor) is `pad.intercept(fn, { exclusive: true })`. It takes the
  claim `input.pad`: the filter runs after every other mod's and has the last word, and another mod asking for the claim
  gets `ClaimError` naming this one. Declare `claims = ["input.pad"]` in `mod.toml` when the mod always takes it, so two
  such mods are found to conflict before the game starts.

## Transforming what the game reads

```js
import { pad } from "longshot/input";
const mirror = pad.transform({
  left: { x: -1 },                 // the left stick's x reversed
  right: { x: -1 },                // the right stick's (the camera, the mouse as the right stick with it)
  mouse: { x: -1 },                // the native mouse camera's motion across
  motion: { x: true },             // the motion sensor seen in a mirror between left and right
  when: "play",                    // only while Link is in play
});
mirror.set({ left: { y: 0 } });    // replaced: what it leaves out is as read again
mirror.release();
```

A transform changes what the game reads at every read of the controller, by the host itself, so unlike a filter it
adds **no frame of delay**, and it reaches what a filter cannot: the motion sensor and the native mouse camera. It is
for a change that holds for a while (a mirrored world, an inverted stick, a slow walk), not one that looks at each
frame's input (a filter's).

- `left`, `right` and `mouse` are factors for their axes, `x` across (right is positive) and `y` (a stick's up, the
  mouse's down), each from -4 to 4 and 1 when left out: -1 reverses the axis, 0 holds it at rest, 2 doubles it. A
  stick's value past its range is held to it. `mouse` is the native Mouse camera's motion (the Mouse camera row on
  Native); the mouse as the right stick is the right stick.
- `motion` names the controller's axes to reverse for the motion sensor (`x` to its right, `y` toward its top edge, `z`
  out of its face): the game is given the readings of the controller seen in a mirror across each one. Reversing `x`
  is a mirror between left and right: turning the controller left reads as a turn to the right, tilting it up still
  reads as up. Both of the game's motion aims take it (its own, and the Custom gyro aim). `pad.state().gyro` stays as
  the player holds the controller.
- `when: "play"` applies it only while Link is in play: his update ran in the last quarter second and no game menu,
  title screen, file select or ocarina staff is up. Those screens are drawn the right way round over the world, so they
  keep their own left and right. Left out, `"always"`.
- It applies after the filters, the presses and the consumed buttons, to what the game is given. `pad.state()` and a
  filter's draft are the controller as the player holds it, untransformed.
- The mods' transforms apply one after the other: their factors multiply, the product held to -4 to 4 (two mods' 4
  and 4 make 4), and an axis reversed by two is as read.
- At most 8 a mod at once (`LimitError`), 64 of all mods. A transform is the mod's own: its stop releases it, and so
  does the player taking back its `input.write`. With none, the host's read costs what it did.

## Pressing buttons for the player

```js
import { press } from "longshot/input";
press("a");                        // a tap: 0.1 seconds
press("zl", { seconds: 2 });       // held for two seconds
```

The button is added to what the player holds from the next time the game reads the controller, for its seconds of real
time (0.01 to 60), the control bridge's press for mods. At most 64 presses a frame from one mod, and 256 held at once
by the mods together (`LimitError`). A mod that stops takes
its presses (and its rumble) with it.

## Rumble

```js
import { rumble } from "longshot/input";
rumble({ strength: 0.4, seconds: 0.15 });
```

Played on the player's controller over the game's own rumble (which comes back after it), scaled by the player's Vibration
setting, so nothing when they turned it off. Strength 0 to 1 (0.5 left out), 0.01 to 2 seconds (0.2 left out); more than 10 a second from one mod are
dropped, not refused.

## The mouse: pointer capture

```js
import { pointer } from "longshot/input";
const mouse = pointer.capture();
mouse.moved.on((m) => { yaw -= m.dx * 0.003; pitch -= m.dy * 0.003; });
// ... mouse.release();
```

While the mod has one of its windows open, or holds the camera (`camera.override`), the mouse's movement goes to the
capture's `moved` instead of the game's mouse look (in the mouse's counts, after the player's sensitivity; once a frame,
when it moved). At other times the game keeps it. Never the pointer's position, and nothing while the Insert menu is open.
One capture a mod at once. If the UI thread drops an event (its queue is full, logged), every mod's windows count as
closed until the mod mounts them again: a mod that keeps a window mounted should remount it to take the pointer again.

## Testing input in the fake game

```js
export default {
  "L and R together reach the game as ZL": async (game, assert) => {
    game.input.setPad({ buttons: { l: true, r: true } });
    await game.frames(1);
    assert.equal(game.input.gameReads.buttons.zl, true);
  },
  "turbo by its key": async (game, assert) => {
    game.input.holdKey("T");
    await game.frames(60);
    assert.equal(game.input.presses.length, 8);
  },
};
```

`game.input.setPad(...)` is what the player holds from then on, `holdKey`/`releaseKey` a key (only actions see keys),
`movePointer(dx, dy)` the mouse; `game.input.gameReads` is what the game reads this frame (after the filters, consumed
buttons, presses and transforms; its `transform` the native mouse camera's factors and the motion's axes reversed, null
with none), `game.input.presses` and `game.input.rumbles` what the mod did. `game.claimHeldBy("input.pad",
"other/mod")` makes another mod hold a claim.
