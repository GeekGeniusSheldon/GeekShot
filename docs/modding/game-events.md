# The game's moments: maps, saves, flags, the pause, songs and texts

`longshot/game` tells a mod when something happens in the game, so it does not have to read the state every frame
and compare: a map begins and finishes loading, the game asks for a save, a flag the mod named changes, the game is
paused or runs again, the ocarina recognises a song. Another,
`textShown`, is a [filter](reference.md#textshown) over the texts the game shows; it is in the API and the fake game,
and Preview in the game (built, not yet run there). Every one needs `state.read` (`textShown`: `state.write`). The [reference](reference.md) has each
signature; [map-journal](examples/map-journal) uses every one of them.

```ts
import { flagChanged, mapLoaded, mapLoading, saveWriting } from "longshot/game";
import log from "longshot/log";

mapLoading.on((e) => log.info(`leaving ${e.from ?? "the title screen"}`));
mapLoaded.on((e) => log.info(`in ${e.map}`));
saveWriting.on(() => log.info("save request observed"));
flagChanged.on((e) => log.info(`life ${e.previous} -> ${e.value}`), { flag: "PlayerStatus.Life" });
```

## When they come

The watched events run at the frame's event poll, after `update`. The game applies state writes queued by their listeners, such as `flags.set` and `player.set`, in the write phase after the script callbacks. The `textShown` filter runs earlier, before `update`. [The frame's order](api-schema.md#the-frames-order)

## mapLoading and mapLoaded

`mapLoading` comes the first frame the game says a map is loading, with `from`, the map being left (`null` from the
title screen, or for the first load the mod sees). `mapLoaded` comes the first frame the load is over, with `map`, the
map now loaded, and the same `from`. Map names are the game's own (`state().map` gives the same), until Longshot's
name list exists.

- A load always has both, a frame or more apart. A map that changes with no load seen between two frames is told as
  both in the same frame.
- When a mod starts listening while Link is already in a map, that map is not told: read `state().map`.
- A load that is under way when the mod starts listening is told only at its end, with `from` `null`.
- A load that ends with no map (back to the title screen) tells no `mapLoaded`.

## saveWriting

`saveWriting` fires at the next event poll for each observed save request, including the player's, an autosave or a Transition autosave enabled in the Insert menu. The power menu uses the same request during play and while paused. The event carries only `{ frame }`. A request can be held back or discarded, so the event gives no confirmation that a write began or succeeded. The game's built-in System Save can write without an observed request.

Keep per-save data current in `storage.save` as the game changes, for example in an `update` listener. The storage service handles request snapshots before that frame's script callbacks, so data written in a `saveWriting` listener can miss the save that prompted it. [Save timing](storage.md#save-timing) describes which snapshot Longshot writes to the slot.

## paused

For a single [pause page](pause-menu.md#when-a-page-becomes-active), use `page.isActive()`,
`page.onEnter.on(listener)` and `page.onExit.on(listener)`. Changing tabs can leave `paused` unchanged.

`paused` tells when the game is paused and when it runs again: `{ frame, paused, game, mod }`. `game` is the game's own
pause (its pause menu and the screens inside it, or its game over screen), `mod` a mod's [`pause()`](camera.md) (this
mod's or another's), `paused` either. It is told the first frame either changes, so opening the pause menu during a
mod's pause tells `game: true` with `paused` still true.

```ts
import { paused } from "longshot/game";
import log from "longshot/log";

paused.on((e) => { if (e.game) log.info("the pause menu is open"); else if (!e.paused) log.info("playing again"); });
```

- It is read from the game's **pause manager**, the one its pause menu, its loads and its events ask
  ([camera.md for contributors](../dev/reference/camera.md#the-games-pause-manager)): the menu asks for its own pause
  types, which are what `game` means. Loads, warps and cutscenes pause the game too, for their own reasons, and do not
  make it `paused`: `mapLoading` and `state().mode` (`loading`, `movie`) tell those.
- When a mod starts listening while the game is paused, that pause is not told: `state().mode` reads `paused`.
- A pause shorter than a frame is not seen. Nothing is read while no running mod listens.

## flagChanged

`flagChanged` tells a listener of **one flag it names**, and only that one: `on(listener, { flag })` without the filter,
or with an empty one, is an `ArgumentError`. The game reads only the flags some running mod's listener names, once a
frame each; nothing else costs anything. To watch several flags, subscribe once for each.

```ts
for (const flag of ["PlayerStatus.Life", "PlayerStatus.CurrentRupee"])
  flagChanged.on((e) => log.info(`${e.flag}: ${e.previous} -> ${e.value}`), { flag });
```

- `value` and `previous` are as `flags.get` reads them: a switch 0 or 1, a counter its number.
- A change and its change back within one frame are not seen: the flag is read once a frame.
- The first read of a flag after a listener names it tells nothing (there is nothing to compare with); nor do the
  frames when the game's flags do not exist yet (before the title screen).
- A name the game does not have is refused at `on()` with `UnknownNameError` once the game's flags exist (before then
  it is taken, and simply never told). A name is 1 to 256 bytes.
- At most 1,024 flags are watched at once, all mods together and `flagsChanged`'s lists with them: one more is a
  `LimitError`. The same flag named by two listeners counts once.

## flagsChanged

`flagsChanged` is `flagChanged` for a mod that follows many flags (a tracker): one listener names a **list** of flags,
`on(listener, { flags })`, and is called once in a frame where some of them changed, with each of those that did, in
the list's order: `{ frame, changes: [{ flag, value, previous }, ...] }`, each change as `flagChanged` would carry it.
It says the frame a flag changes, which reading the list with `flags.getMany` now and then does not.

```ts
import { flagsChanged } from "longshot/game";

flagsChanged.on((e) => { for (const c of e.changes) log.info(`${c.flag}: ${c.previous} -> ${c.value}`); },
  { flags: ["PlayerStatus.Life", "PlayerStatus.CurrentRupee", ":Seen"] });
```

- Its flags are read as `flagChanged`'s are, with the same rules: once a frame, the first read telling nothing, a name
  the game does not have refused at `on()` (`UnknownNameError`), each name 1 to 256 bytes.
- A list holds 1 to 1,024 names (`ArgumentError` otherwise); a name given twice is told once. Its flags count in the
  1,024 the game watches, all mods and both events together (`LimitError` past that).
- A content flag named by its id (`":Seen"`) is told by its game name, as `flagChanged` tells it.
- **A prefix** (`{ prefix: "PlayerStatus." }`, with `flags` or in its place) stands for every name of Longshot's
  [flag list](flag-names.md) beginning with it, as if listed (those this game does not have left out): 1 to 63
  bytes, matching 1 to 1,024 names, which count as a list's do (an `ArgumentError` for one that begins none or too
  many). A name that holds a number of the game's files is not in the list (a chest's
  `IsTreasureBoxOpen.<its placement's id>`): list those in `flags`, from `content.read.placements`' ids, or follow
  `items.checked`.
- Each flag listed costs the frame one read of the game's flags, every frame, whether it changed or not, for as long as
  the listener is on: list only the flags the mod needs. A mod that shows its flags a few times a second (a tracker's
  window) costs less reading them with `flags.getMany` when it shows them, a part a frame, or following the
  Progress catalogue's states (`longshot/progress`), which the game keeps for it.

## Songs

`songPlayed` tells which song the ocarina recognised, and how it was played: `"microphone"` (sung or played on an
instrument, through the game's own Ocarina Mic Input option) or `"buttons"` (the controller's, the keyboard's,
Longshot's note controls, or a mod's presses). A try at the ocarina is told once, at the first frame after the game
recognised the song, whatever the song then does (a warp the player turns down, a song nothing here answers). A filter
keeps a listener to one song, one way of playing, or both:

```ts
import { songPlayed } from "longshot/game";
import log from "longshot/log";

songPlayed.on((e) => log.info(`${e.song} on the ${e.source}`));
songPlayed.on(() => log.info("the sun, sung"), { song: "sunsSong", source: "microphone" });
```

- `song` is one of the game's thirteen, in its own order: `zeldasLullaby`, `eponasSong`, `sariasSong`, `sunsSong`,
  `songOfTime`, `songOfStorms`, the six warps (`minuetOfForest` to `preludeOfLight`) and `scarecrowsSong`.
- A try is `"buttons"` when one note button went down during it (a button already held as the ocarina came out is no
  note until it is let go and pressed again), and `"microphone"` when none did and the game listened on the microphone:
  its option on, and the Insert menu's Microphone not Off.

**A flag bound to how it was played.** By the time `songPlayed` is told, the game has gone on with the song: its event
flow has already branched. A flow that must branch on how the song was played (with a [typed patch](files.md))
reads a content flag Longshot sets at the moment the song is recognised, on the game's own thread, before the flow goes
on: `bind: "ocarina.sung"` on a `bool` [content flag](content.md#flags), true heard and false on the buttons.

```ts
import { flag } from "longshot/content";

flag({ id: "Sung", kind: "bool", bind: "ocarina.sung" });   // a flow patch's "flag": ":Sung" reads it
```

Both come from the hook site `ocarina.melody`: `has("game.songPlayed")` says whether this game build has it, and so
whether a bound flag is set.

## textShown (Preview)

`textShown(filter)` lets a mod change a text the game is about to show in a message box (dialogue, a sign, Navi): the
filter gets a draft `{ frame, file, label, text }` once for each new text, at the frame after the game took it from its
message file, and what the filters leave in `draft.text` is shown when the box sets it on its pane. `file` and `label`
say which message it is (as [`content.text`](content.md) names one) and cannot be changed. Filters chain in load order;
`draft.cancel()` shows an empty text and runs no later filter; `{ exclusive: true }` takes the claim `text`. It needs
`state.write`.

The text's control codes (a colour, a button's icon, a page break, the player's name) are tags in the draft, as
`content.text` writes them: a tag Longshot names by its name (`{page}`), any other by its numbers
(`{tag:<group>.<type>:<hex>}`), and `{{` and `}}` for braces. Keep the tags you do not mean to change; add one as
`content.text` takes it. A text whose tags do not read is shown as the game had it, and the log says why. A text longer
than 4,096 bytes is not filtered.

```ts
import { has } from "longshot";
import { textShown } from "longshot/game";

if (has("game.textShown"))
  textShown((draft) => {
    if (draft.file === "Test/Made.msbt") draft.text = draft.text.replace(/ {2,}/g, " ");
  });
```

**Preview**: the game side is built and tested without the game but not yet run in it, so `has("game.textShown")` is
false and subscribing is `NotAvailableError` in this build ([what a run must show](../dev/reference/game-events.md#textshown)).
Ask `has()` first, as above.

## In the fake game

[`Longshot.exe mod test`](testing.md) runs them all. What a test scripts:

| The game | In a test |
|---|---|
| A map loads | `game.setState({ mode: "loading" })`, frames, then `game.enterMap(map)`: `mapLoading` at the frame the mode became `loading`, `mapLoaded` at the frame after `enterMap` |
| A map changes with no load | `game.enterMap(map)` alone: both in one frame |
| The title screen | `game.toTitle()`: the next load's `from` is `null` |
| A simulated save | `game.saveGame(slot)` reports a request and a completed save. The next frame delivers `saveWriting`. |
| A flag changes | `game.setFlag(name, value)`: `flagChanged` at the next frame, for a listener that named it, and `flagsChanged` for a listener whose list (or prefix) names it (the flags set in one frame in one call); set the flag before the mod starts, or `on()` refuses the name, as the game does |
| A song | `game.playSong(song, { source })` (`source` `"buttons"`, the default, or `"microphone"`): the running mods' flags bound to `"ocarina.sung"` set at once (the fake game has a content flag once a test sets it: `game.setFlag(name, false, { kind: "bool" })`), `songPlayed` at the next frame |
| The game's pause | `game.setGamePaused(true)` (and `false`): `paused` with `game: true` (`false`) at the next frame; `state().mode` is set apart, with `game.setState` |
| A text shown | `game.allowTextShown()` before the first frame, then `game.showText(text, { file, label })` (the text with its tags, as the draft has it): the filters run at the next frame, and `game.texts` has `{ frame, file, label, text, shown }` |
