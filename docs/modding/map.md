# The map

`longshot/map` is the game's two map screens, the pause menu's map and the minimap in the HUD: what each shows, the
mod's own markers on them, the game's own icons, where a point of a page is on the screen, and a cursor on the pause
map that picks a marker. `longshot/navi` plays Navi's voice lines.

```ts
import { chosen, cursor, layer, pageAt } from "longshot/map";
import player from "longshot/player";
import log from "longshot/log";

const notes = layer("notes");
const link = player.state();
const page = link?.position ? pageAt(link.position) : null;
if (link?.position && page) {
  notes.add({ id: "camp", at: { page: page.page, pos: link.position }, icon: { file: "icons/note.png" } });
}

cursor.enable();
chosen.on((t) => {
  if (t.target === "marker" && t.layer === "notes")
    log.info(`chose ${t.id}`);
});
```

Reading the map screens, their coordinates and the game's icons needs `state.read`. Drawing on them (layers, overrides
of the game's icons, the cursor, the floor shown) needs `map.draw` ("Can draw its own markers on the map and the
minimap, show or hide the game's own map icons, and move the map's cursor and floor"). Navi's lines need `navi`.

The example mod [map-notes](examples/map-notes) leaves notes on the map with a key, and shows a note's text beside it
when the cursor is on it.

## Pages, floors and points

The game's maps file (`content.read.mapParam`) splits the world into **pages**: `"Field"`, each dungeon's page, and
others; Master Quest's dungeons have pages of their own (`InsideTheDekuTree_MQ`). `content.read.mapPages` lists them
all, each with the capture its picture was made by: its `height` is the page's scale, the metres of the world the
picture shows, from top to bottom for an area and from left to right for a dungeon. A page with floors (a dungeon's)
shows one at a time; `floor` numbers them as the game does, from its lowest.

A point of a page is given as `xz`: the **world's** X and Z, in metres, as the game keeps its own icons' spots (a
chest's is its placement's position); the game moves the page's picture over them by the page's frame
(`content.read.mapFrame` says where the picture lies in the world). So `{ page, xz: [x, z] }` and `{ page, pos: { x,
y, z } }` name the same point, and `pos`'s height only matters to `pageAt` (which floor). Points of the **screen** are HUD pixels,
as `ui.screen()` measures the screen, from its top left; a mod's UI lays out in virtual px, so divide by
`screen().scale` before placing a node there.

## The screens

```ts
import { changed, pageAt, screen } from "longshot/map";

const s = screen();                       // the pause map while it is open, else the minimap
const mini = screen({ kind: "minimap" });
changed.on((c) => log.info(`${c.kind}: ${c.was?.page ?? "-"} -> ${c.page}, open ${c.open}`));
const here = pageAt(player.state()!.position!);   // { page, floor } or null
```

- `screen(options?)` is a screen as it is this frame: `{ kind, page, floor, view, open }`. `kind` is `"pause"` or
  `"minimap"`; `page` the page loaded into it (empty while none is); `floor` the floor shown, null for a page without
  floors; `view` `"area"` or `"world"` (the pause map's world page); `open` whether it is drawn now (not a minimap the game
  hides, in a grotto, or `setHudVisibility` hides). Null before the game has made the screen.
- `changed` fires when a screen opens or closes, or its page, floor or view changes: the screen now, and as it was
  (`was`, null the first time it is seen).
- `pageAt(pos, { map }?)` is the page (and floor) a point of the world is on: on the page `map` names, else on the page
  a map screen has loaded (the minimap's first), else on the smallest page that holds it. A page holds a point within
  its picture's frame in the world, and the floor is the highest whose start is at or below the point's height (the
  maps' files' `TransY`), so it is null where no page holds the point. The frames are read from the game's files the
  first time a page is needed (a page a screen loads, the map Link is on, a page `map` names): until a page's is read,
  a frame or so later, the point is taken to be on that page, and its floor is the one shown.

## Markers

A mod draws markers in **layers** of its own. The game keeps a layer's markers and draws them every frame, on the pause
map's area pages and on the minimap, over its own icons: no script runs per frame. Set them when they change, never
each frame.

```ts
import { layer } from "longshot/map";

const chests = layer("chests", { order: 1 });     // made empty the first time, the same layer after
chests.set([
  { id: "c1", at: { page: "Field", xz: [120, -340] }, icon: { game: "MapIconTreasure_00" } },
  { id: "c2", at: { page: "Field", xz: [80, -310] }, icon: { game: "MapIconTreasure_00" }, state: "done" },
]);
const extra = chests.add({ id: "c3", at: { page: "Field", xz: [60, -300] }, icon: { file: "icons/chest.png" } });
extra.set({ state: "done" });                    // only the fields given change
extra.dispose();
```

A game icon a page lacks is a marker with the game's picture: the Master Quest Water Temple's page has no boss room
icon, so a tracker adds one, `{ id: "boss", at: { page, xz }, icon: { game: "MapIconBoss_01" } }`, which the game
draws and the cursor targets as any marker. To hide one of the game's own icons instead, see `override` below.

- `layer(name, { order }?)` is the mod's layer of that name (1 to 64 bytes). `order` puts it among the layers, lower
  under higher (0 when left out; ties by which mod made its first layer or turned the cursor on first, then the name); given again, it changes the layer's.
- `layer.set(markers)` replaces the layer's markers with these, matched by `id`: a marker whose id was there is
  changed in place, a new one is added, and one left out is taken away. The whole list is checked before anything
  changes.
- `layer.add(marker)` adds one marker, or changes the one with its id, and returns its handle, a `MapMarker`.
  `marker.set(changes)` changes the fields given (its `id` never changes); `marker.dispose()` takes it off.
- `layer.clear()` takes every marker away and keeps the layer; `layer.dispose()` takes the layer away. A marker's
  handle is stale (`StaleHandleError`) once its marker is gone, whichever way.
- What the mod gives is handed to the game at the end of the frame, once, for the layers that changed: the game draws
  it from the next frame on.

A marker:

| Field | What it is |
|---|---|
| `id` | The layer's own name for it, 1 to 64 bytes, unique in the layer |
| `at` | Where it is: `{ page, xz: [x, z] }` on the page, or `{ page, pos: { x, y, z } }` in the world |
| `floor` | The floor it is on, for a page with floors; left out, every floor |
| `icon` | Its picture: `{ game: "MapIconTreasure_00" }`, one of the game's common UI textures by its name (letters, digits and `_`, 1 to 55 bytes), any of them, not only the `uiTexture:` names a Canvas draws: one of the map's icons, or another picture of the game's menus and HUD, a song's note (`OcarinaMelodyIcon_00`) or Navi (`HUDNaviIcon_Body_00`). It is drawn in the game's place icon's stead, filling its square (a picture that is not square is stretched to it), as its file holds it, untinted: a song's note, grey in its file, shows grey. Its shadow is the game's shadow of it where there is one (`HUDNaviIcon_BodySh_00`), else none. A name the game has not leaves the place icon there, which the log says once. Or `{ file: "icons/x.png" }`, a PNG of the mod's folder, read as a UI image is (a larger one made smaller to fit 256 pixels a side; centred on a square, as the game's icons are; its shadow drawn from its outline) |
| `done` | Its picture once done; left out, the game's checked picture of `icon` where it has one, else `icon` with a tick drawn over its lower right corner (a badge of its own, in the screen's room for markers); for a PNG, the PNG with the same tick |
| `state` | `"todo"` (the default), `"done"`, or `"hidden"`: kept, not drawn |
| `show` | `{ pause, minimap }`: which screens show it; left out, both |
| `scale` | Its size, 1 the game's own icons' (0.25 to 4) |
| `badges` | The game's prize-heart badges on it, as it draws them on a place with prize hearts: at most 2 `{ done }` (more is an `ArgumentError`). One ticked heart is drawn for each done badge; a badge not done is not drawn, the game's own look, since it draws only collected prize hearts. On the pause map only (the game draws none on the minimap, its own places' neither). The cursor's targets do not tell a badge apart from its marker: to show something over one, use a `MapAnchor` on the marker ([the map surface](ui.md#the-map-surface)) and `cursor.position()`. Left out, none |
| `shadow` | Its picture's shadow drawn under it, a pale glow around the picture: `false`, none. Left out, `true` |
| `data` | Anything of the mod's (JSON's data, at most 1 KiB), handed back with the marker by `markerAt`, `focused` and `chosen` |

A marker that is not one (a field it does not have, an id given twice, a page or icon name that is no name, a file
outside the mod's folder) is an `ArgumentError`. Past a limit, the call (`set`, `add`, a marker's `set`) throws
`LimitError` and nothing of it changes:

- a mod has at most **32 layers**;
- a page has room for **512 markers**, every mod's layers together (the map screens' room beside the game's own
  icons): a mod that fills a page leaves none for another;
- a mod's layers name at most **16 PNGs** at once, all its layers together (a PNG named by many markers counts once).

A marker on a page the game has no map of is kept, and drawn nowhere.

The map screens have room for the mods' markers only when they are made while a running mod holds `map.draw` (so a
player with no map mod pays nothing for it). Mods start before the game makes its screens, so this is the case unless
a mod holding `map.draw` is switched on, or granted it, later in the session: a screen the game made before then shows
only as many of the mods' markers as fit beside the game's own ten places a page, and the Mods tab notes that a
restart may be needed to show the change whole.

`has("map.layer.minimap")` says whether the minimap shows the layers' markers in this build, and
`has("map.layer.file")` whether a marker's picture can be a PNG of the mod's (else such a marker is a
`NotAvailableError`). A PNG marker shows the game's place icon while its picture is read and prepared, a few frames
after it is first named. A prepared picture is kept while the mod runs, so a layer that names it again shows it at once:
a mod keeps 16 at most, those its layers name among them, the one named longest ago let go first.

## The game's own icons

```ts
import { gameIcons, override } from "longshot/map";

const open = gameIcons("Field").filter((i) => i.kind === "chest" && !i.done);
override("chest", { show: "always" });                         // every chest, compass or not
override({ placement: "00a1b2c3d4e5f607" }, { show: "never" }); // one placement's icon
override("boss", { show: "never", screen: "minimap" });        // the minimap's alone
override("counters", { totals: true });                        // the area's counters: 3/7
```

- `gameIcons(page)` is the game's icons on a page, as the page was last loaded into a map screen: `{ kind, placement,
  at, floor, shown, done, drawnAt }`. `kind` is `chest`, `skull` (a Gold Skulltula's sign), `heart`, `boss`, `tablet`,
  `facility` or `other`; `placement` the placement's id (16 hex digits, as `content.read.placements` and
  `items.checked` give it) when the icon is of one; `shown` whether the game shows it now, after the overrides;
  `done` whether it is drawn as done; `drawnAt` where the map screen showing the page draws its picture's middle now,
  or null while no screen draws it. Empty for a page not loaded yet this session.
- `at` is the icon's own spot; the game draws a few icons off it, and `drawnAt` is where: the boss room's face beside
  its door, towards the boss room (further while the door is locked), the Water Temple's tablets, and the Magic Bean
  seller on Zora's River. To put the mod's own UI on an icon, take `drawnAt` to `toScreen`; the cursor and `markerAt`
  find an icon there.
- `override(select, options)` shows or hides the game's icons, or forces their done look, whatever the game would do:
  every icon of a kind, or one placement's (which stands over its kind's). `show` is `"always"`, `"never"` or
  `"game"` (as the game decides); `done` forces the done look on or off. `show: "game"` with no `done` lets the
  override go. What the game can draw is less for some kinds (below): an override it cannot draw is an
  `ArgumentError` naming what it can. `screen` (`"pause"` or `"minimap"`) keeps an override to that screen, so each has
  its own rule from the frame it opens (a rule changed at `changed` would draw the other screen's for that frame);
  left out, it is both screens'. One for a screen stands over one for both there, and letting one for a screen go
  (`show: "game"`) leaves the one for both elsewhere; one for both replaces the selection's every override.
  `gameIcons` tells `shown` and `done` as the screen showing the page draws them (an open one first, then one closed on
  the page, the pause map's before the minimap's; a page neither shows, by the pause map's rules): the minimap draws
  none of the game's `skull` and `heart` icons but those an override shows `"always"`. The game draws a `skull` or
  `heart` only once it is taken, and as done: one not taken is neither `shown` nor `done`, whatever an override says.
  It draws a `facility` only once it is found (the save's flag its place names; the Gerudo carpenters' four only while
  one is left to help): one not found is not `shown` unless an override shows it `"always"`. A place of no name, or
  whose name names no flag the save has, it draws at once, found or not. `override("counters", { totals })` makes the
  area's chest and Gold Skulltula counters show the totals there are beside those found. Overrides stand until the mod
  changes them or stops.

| Kind | `show` by kind | `show` by placement | `done` |
|---|---|---|---|
| `chest` | yes | yes | yes |
| `skull`, `heart` | yes, once taken | yes, once taken | no: their tick is the game's done mark itself |
| `boss` | yes | yes | no |
| `tablet` | yes | no: the game shows a page's tablets all or none | no |
| `facility` | yes | yes | no |
| `other` | no | no | no |

A placement's override is checked by its icon's kind when a page the game loaded this session has that icon; one not
seen yet is taken, and the game draws of it what its kind allows.

Only one mod changes the game's icons at a time: an override needs the **claim** `map.game-icons` in the mod's
`mod.toml` (`claims = ["map.game-icons"]`, [mods together](mods-together.md#claims)). Without it, or while another
mod holds it, `override` throws `ClaimError`; reading the icons needs no claim.

## On the screen

```ts
import { fromScreen, markerAt, toScreen } from "longshot/map";

const p = toScreen({ page: "Field", xz: [120, -340] });   // { x, y } in HUD pixels, or null
const under = fromScreen({ x: 900, y: 500 });             // { page, xz, floor } or null
const near = markerAt({ x: 900, y: 500 }, { radius: 32 });
```

- `toScreen(at, { kind }?)` is where a point of a page (`{ page, xz }` or `{ page, pos }`) is drawn now, in HUD
  pixels: to put the mod's own UI beside a marker. Null when the screen is not open on that page, or the point is
  outside its map's visible part.
- `fromScreen(point)` is the point of the open pause map's area page under a point of the screen, with the floor
  shown: null when the pause map is not open on an area page.
- `markerAt(point, { radius }?)` is what is under a point of the open pause map: the nearest marker or game icon within
  `radius` pixels (24 when left out, 256 at most), as the cursor picks one, or null.

What these and the cursor's events say of a target is a `MapTarget`: `target` is `"marker"` for one of the mod's own
markers (its `layer`, `id` and `data` given), `"other"` for another mod's marker (which one is that mod's to know),
`"game"` for one of the game's icons (`game`, a `GameIcon`), or `"none"`.

## The cursor

The game's map has no cursor of its own. `cursor.enable()` turns one on over the pause map's area page, moved by the
right stick or the mouse, kept to the map's visible area, snapping to the markers and icons as it goes
(`{ snap: false }`: it glides). Snapped with the mouse, it stays on its target until the pointer is 72 pixels away (it
snaps within 48), so a slow mouse at a target's edge does not flip it, and the focus, back and forth. Longshot's UI
draws it: a reticle (a ring and a dot in the menu theme's focus colour, outlined in its shade) over the map and over
every mod's map root ([the map surface](ui.md#the-map-surface)), faded with the map; the system's pointer is hidden
over the map meanwhile (the reticle is the pointer there), and shown over a map root's control and off the map. It is
on while any mod enables it, and off once every one has called `cursor.disable()` or stopped. Turned off and on again,
or with the map closed and opened, it comes back where it was.

```ts
import { chosen, cursor, focused } from "longshot/map";

cursor.enable();
focused.on((t) => showPanel(t.target === "marker" ? t.id : null));
chosen.on((t) => { if (t.target === "marker") tick(t.id!); });
const at = cursor.position();        // { x, y } in HUD pixels, or null
```

- `focused` fires when the cursor moves onto a marker or a game icon, or off it (`target: "none"`); and again when
  it comes back on what it was on (turned on again, the map opened again), with no move needed.
- `chosen` fires when the player chooses what the cursor is on (A, or a click). Which controller the player uses (to
  name its button in a hint) is `pad.device()` (`longshot/input`), which needs no permission.
- Each mod is told its own view of the target: its own marker in full, another mod's as `"other"`.
- `cursor.position()` is where the cursor is, null while it is off or the pause map is not open on an area page; a
  mod that adds a marker where the player points reads it and gives it to `fromScreen`.

While the cursor is shown, the right stick and A are its, and the game does not see them (it would change the floor
with the right stick, and choose with A, under the cursor): the floor changes with the mouse wheel over the map, or
with `setFloor`. The wheel on the Map page is the cursor's alone then: it no longer turns the floor wherever the pointer
is, nor zooms (the stick the zoom holds moved the cursor); over the menu's tab bar it still turns the page. A mod that wants a button for it binds an action of its own (`longshot/input`) and calls `setFloor`.

`setFloor(floor)` shows a floor of the open pause map's page, as the floor buttons do: false when the pause map is not
open on a page with that floor.

## Navi

```ts
import navi from "longshot/navi";

if (navi.lines().includes("Attention_00"))
  navi.say("Attention_00", { ifIdle: true });
```

- `navi.lines()` is the names of the lines this game has (empty when the build cannot play them).
- `navi.say(line, { ifIdle }?)` plays one from the next frame: `true` when it is played. A name not in `lines()` is
  `UnknownNameError`. A mod says one line every 2 seconds at most; a call sooner, one while the game is not in play, and
  one `ifIdle` keeps quiet (Navi is saying something) play nothing and return `false`.

## Features

The map's members work through the map screen's hook sites: in a game build that does not place them, `has("map")` is
false and every member throws `NotAvailableError`. The features are `map.screen`, `map.pageAt`, `map.layer` (with
`map.layer.minimap` and `map.layer.file`), `map.gameIcons`, `map.override`, `map.cursor`, `map.toScreen`,
`map.fromScreen`, `map.markerAt`, `map.setFloor`, the events `map.changed`, `map.focused` and `map.chosen`, and
`navi.lines` and `navi.say`. Name the ones a mod cannot do without in its manifest's `requires`.

## In tests

The fake game has both screens (`game.map`, [testing](testing.md#the-map-screens-gamemap)): a test opens the pause map
or the minimap on a page, gives a page its floors and the game's icons, says which page `pageAt` answers, reads the
markers as the game would draw them, moves the cursor and chooses, and reads what Navi was asked to say.

## For contributors

- The schema is `game/modapi/schema/map.toml`, `map.cursor.toml` and `navi.toml`, with the types (`MapLayer`,
  `MapMarker`, `MapScreen`, `GameIcon`, `MapTarget`...) in `types.toml`; the marker's TypeScript shape is the map
  namespace's `ts_types`, a marker crossing as a structured `value`.
- The services are `api::services::map` (`game/crates/api/src/services/map.rs`) over `game_core::map`, the contract
  the map's engine implements (`game/crates/game-core/src/map/`). The services reach it through the trait `MapGame`:
  the game's own (`GameMap`), or a stand-in the hosts give (`Hosts::map`: the fake game's `testing_game/map.rs`, which
  also sets `Drawn::map` so the features are there).
- A layer is checked and kept on the host, and handed to the game side whole at the frame's end
  (`Services::map_frame_end`), only when it changed; the game side diffs it by id. A marker's PNG is one of the mod's
  UI images (`api::services::ui`'s image set, kept while a layer names it, and let go at its layers' next change once
  the game side holds it), its texture key the mod's UI serial and the image's id. Once decoded its pixels go to the
  game side (`MapGame::set_picture`, once a key), which holds them while the mod runs (`MapService::held`: a layer
  naming the PNG again names the same key; 16 a mod at most with those named, the least recently named let go first),
  makes them square, a shadow and a done copy (`game_core::map`'s `pictures/host.rs`), and at the first icon update that
  binds one has the host make it a texture (`hos_ui_texture_make`, `host/nvn_native.c`: guest memory the renderer reads
  as the game's textures, registered in the game's texture pool past the game's own descriptors), bound on the icon's
  panes as a game picture is. A held picture no layer names rests (`MapGame::rest_picture`): its textures' slots go to
  other pictures, and its next binding makes them again from the pixels kept.
- `map.changed`, `map.focused` and `map.chosen` are orders 37 to 39 ([the frame's order](api-schema.md#the-frames-order)),
  from what the game side gathered since the last frame (`take_changes`, `take_cursor_events`); the cursor's are fired
  to each listening mod with its own view of the target.
- A mod's stop drops its layers, its PNGs held, its overrides (and the claim), its cursor and its owner on the game side
  (`remove_owner`).
- Each frame (`Services::map_step`) the game side is told, as each changes: whether the screens it makes from now on
  have room for the mods' markers (`set_marker_room`, while a running mod holds `map.draw`; turned on after a screen
  was made, `RestartNote::needed`); whether anything reads the screens (`set_consumers`: a listener of the map's
  events, a layer, an override, the cursor, or a mod's map root, the last asked every 15 frames); and the frames of
  the pages now needed (`set_page_frame`), read off the main thread from `content.read.mapFrame`'s reader
  (`lsmap-frames`), each page once a run.
- The layers changed in a frame, and those gone, are handed over at its end as one batch (`set_layers`), checked by
  the result: changes that only pass through a page over its room one at a time (a page emptied by one layer and
  filled by another) are taken. A batch the game side refuses stays changed, and is handed over again at the next
  frame's end; the log says so once. The PNGs of a mod whose layers changed or went are reconciled with its UI's
  image set each time, an empty set too, so a layer cleared or disposed lets its images go.
- With nothing of a mod's reading the map (no consumer), the frame's step polls no screen and reads no page's frame;
  `pageAt` asks the frames it looks in itself. The 512 a page is counted on the host over every mod's layers, what is not handed over
  yet included, so a call is refused at once rather than at the frame's end.
- While the cursor is shown (`game_core::map::cursor_shown`), the input service publishes the player's controller
  with its right stick at rest and takes A (`Services::input_step`); the cursor reads the player's own reads
  (`game_core::pad::last`), before any mod.
