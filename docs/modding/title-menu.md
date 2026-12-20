# The title screen

A mod can take over the title screen's **Continue**, to show a save list of its own and load the save the player picks
there. The button looks like the game's; the player chooses it with a controller or the mouse.

```tsx
import { titleMenu } from "longshot/game";
import { saves } from "longshot/storage";
import { Text, Window, mount } from "longshot/ui";
import { Button } from "longshot/ui/kit";

const button = titleMenu.replaceButton("continueGame");

button.pressed.on(() => {
  // [{ slot: 0, savedAt: 1767225600, playTime: 37800 }, ...]; past slot 12 the game cannot load yet (below)
  const files = saves.slots().filter((f) => f.slot <= 12);
  const menu = mount(
    <Window title="Choose a file" width={600}>
      {files.length === 0 ? <Text>No file this menu can load.</Text> : null}
      {files.map((f) => (
        <Button key={f.slot} onPress={() => { menu.unmount(); button.load(f.slot); }}>
          {`File ${f.slot + 1}`}
        </Button>
      ))}
    </Window>,
    { open: true, focus: true },
  );
});
```

It needs the permissions `ui.titlemenu` ("Can replace the title screen's Continue and choose which of your saves it
loads"), for `saves.slots()` `state.read`, and for the window `ui.window`. With `"jsxImportSource": "longshot/ui"`
in the mod's `tsconfig.json`, as [Mods' UI](ui.md) has it.

- **Released, the button is the game's again**, as it is when the player takes the permission back: Continue opens the
  game's own save list.
- **With no save there is no Continue**: the title's first button is New Game, which stays the game's.
- **One mod at a time** has the button: a second `replaceButton` throws `LimitError`.
- **Your menu.** Pressing the button does nothing in the game: the title stays under whatever the mod shows. A
  [`Window`](ui.md#windows-and-the-games-input) mounted with `focus: true` takes the controller while it is open.
- **`load(slot)` works after a press**, from the menu that press opened, until the player chooses another button or
  leaves the title. Otherwise it throws `ContextError`. A slot with no save the game can load is left, with a line in
  the log.
- **`saves.slots()`** lists the Normal Quest's slots that hold a save, in the saves the game plays with, numbered as
  the game counts them (0 to 49 with the Save slots mod). Past the first six a slot's number is not its folder's: slot 6
  is the folder `slot_12`. Master Quest saves are not listed yet.
  Each gives when it was saved (`savedAt`) and the seconds played on it (`playTime`, the game's own count:
  `game.flags.get("PlayReport_PlaySecond")` is the loaded save's, live). `playTime` is null for a save it cannot
  read, and absent in an older Longshot: test it with `== null`, or name `storage.saves.slots.playTime` in the manifest's `requires` to load only where it is.
- **Only slots 0 to 12 load for now**: the game has room for 13 saves' pictures and treats the rest as unloadable, in
  its own list too ([#3509](https://git.magicbean.dev/MagicBeanDev/Longshot/issues/3509)). `load` leaves a slot past
  them, with a line in the log.
- `longshot.has("game.titleMenu")` is false in a game build whose hook sites for it are not placed.

Copying, erasing and starting a new game from a mod's menu are not here yet.

## How the game side does it

`game/crates/game-core/src/title_menu.rs`. The title waits for a button, then a selector on the button's name goes on:

- On a press, the name is changed to one the selector does not know, so the title waits again.
- For a load, the slot is picked as the save list's card picks it, the loaded title graph's Continue case is pointed at
  the saved-game load (`content::ainb::title::continue_route`), and the wait is answered with Continue. The case is put
  back the next time that graph waits.
