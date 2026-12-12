# The pause menu

A mod can put a button on the game's pause menu, on its System page below Title Screen. The player moves to it and
chooses it like the game's own buttons, with a controller or the mouse.

```ts
import { pauseMenu } from "longshot/game";
import { tGame } from "longshot/i18n";

const button = pauseMenu.addButton({ label: tGame("My mod") });
button.pressed.on(() => openMyWindow());
```

It needs the permission `ui.pausemenu` ("Can add a button to the game's pause menu").

- **Add it as the mod starts.** The page is made with the buttons there are when the game makes its pause menu. A
  button added later takes a slot the page already made, if one is free, and shows at once (switching a mod off and on
  again brings its button back); with no such slot it shows from the next time the game makes it. The new button
  shows once the game's thread has given it its text (within a frame of the open menu), and nothing of the button it
  replaced, such as a click playing, carries over to it.
- **Room for two**, all mods together, and one a mod. Past either, `addButton` throws `LimitError`. Longshot's own
  [pause menu button](../../game/mods/menu-button) is one of them while it is on, so one is left for the player's mods;
  switching it off in the Mods tab frees it.
- **It looks and sounds like the game's own buttons.** Its glow pulses while the cursor is on it, and choosing it
  plays the game's click: the button's animation and the same sound as the Options button.
- **Choosing it** does nothing else in the game: the mod hears `pressed` when the click animation has ended, as with
  the game's own buttons, even if the cursor has moved on by then. A press during the animation is ignored. The pause
  menu stays open under whatever the mod shows. While the cursor is on a mod's button the game does not see A at all: a
  choice the game made of a button it does not know would leave the menu unable to close.
- **Its text** is 1 to 48 bytes of UTF-8, shown as given. The game's own font draws it, so a language's letters show
  only where that font has them: look the text up with [`tGame`](i18n.md#the-games-language), in the language the game
  runs in, as the buttons around it are. To change it later, give it its new text with `button.setLabel(...)`: it shows
  from the next time the menu is opened or its cursor moves.
- **Hiding it** (`button.setVisible(false)`) takes it off the page at once and keeps its place; `true` brings it back.
- **Releasing it** (`release()`, or the mod stopping) stops `pressed` at once; the button leaves the page at once.
- `longshot.has("game.pauseMenu")` is false in a game build whose hook sites for it are not placed.

## How the game side does it

`game/crates/game-core/src/pause_buttons`, over five sites of its own (`game/sites/sites.toml`, `pauseButtons.*`) and
the menus' `menu.update`:

- The page draws the panes its layout has, so two hidden panes are added to `PaSystemMenu_00` in memory, as the game
  reads it. No game file is written, the Button prompts' archive and a mod's layout files are left as they are, and a
  layout that is not the one known is left alone: the log says so, and the buttons are not shown
  (`addButton` still succeeds).
- As the System page makes its own five buttons, one is made on each taken slot, and its pane shown.
- While the cursor is on one, the host keeps A from the game and counts its presses, each for its button
  (`hos_pad_menu_button`, `host/pad_mods.c`).
- The game starts and stops the glow's pulse, a button's `CursorLoop` animation, only for its own five buttons, so
  `pauseButtons.state` does it for a mod's as the cursor comes and goes.
- A press's click is made at the entry of the pause screen's update (`menu.update`), in the frame the press is read:
  the button's `Decide` animation, and the UI sound with the suffix `_decide` under the Options button's control, so it
  sounds like Options. The press is read there, once. When `Decide` has ended the button plays `Select` again (or
  `UnSelect`, if the cursor has left it) and the press is given to the mod.
