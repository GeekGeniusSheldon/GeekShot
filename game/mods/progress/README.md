# Progress (`system/progress`)

A window over the whole screen with what the save being played has done and what is left, as an atlas: the story and the
areas on the left (Link's first), each with its bar and one mark (✓ when done, "here" for Link's); the area chosen on
the right, kind by kind, what is feasible first, then what is not yet, then what is done, each line with its icon and
the one thing to know about it; the line chosen in full below. A line's icon is the game's own map icon of its kind
when the game has one (a chest, a Gold Skulltula, a Piece of Heart, a boss's Heart Container, a Great Fairy, the
minigames...; `mapIconOf`): in colour when it is feasible, in grey when not yet, with the game's check mark when done
(our check over it when the game's icon has no taken variant); the others keep a built-in icon, in the same three
looks. The Heart Containers show in a group of their own, after the chests (their ids stay `heart.*`). The catalogue's
names of the kinds an icon and a group say are short ("Cliff Chest"), in the corner panel too, beside their icon, and
there without the area's name the panel's title already says ("Lost Woods, bridge" under Lost Woods: "Bridge",
`withoutPlace`); the labels in the world (Labels over chests and Skulltulas) say them so too: a chip each, the game's map icon
(else its kind's built-in one) and the short name with neither its kind's word nor its area, on a dark rounded box, a
stem and a dot down to its place. The header has the totals (Gold Skulltulas and
Pieces of Heart among them), Show (feasible now, what is left so far, or all) and the kinds of reward shown, both kept
between openings. Its key (F2, or both stick presses on a controller; the player's own: the key on the Gameplay tab, the chord in the Mods tab) opens and closes it, and
so does the Select (Minus) menu: with the Gameplay tab's In Select menu row set to a layout (Off at
first), its Progress tab after the Map (R from it, `src/pause.tsx`) shows Link's area in it, and X opens the window
over the menu. **Full**: everything the window has, under the menu's header; Y turns between its list and its map (L and R
being the menu's tabs), A marks or pins the line chosen, and there is no X. **List**, as Threads of Time: the areas round Link's and his area's kinds of secrets, the D-pad from
row to row, the selected one's sheet beside (what is within reach, found / total per kind, the story's next step).
**Counters**: a slot per kind with found / total, the selected kind's nearest lines within reach beside. **Map**: the
area's map on the Map's parchment, its lines' icons at their places and Link's arrow, their legend beside (the D-pad circles one on the
map). Its frames, rules and cursors are the game's own UI textures (`uiTexture:`), and the Map's parchment runs under
the menu's frame (`underFrame`);
Esc, B or its close box closes it. The pop-out box in its title bar shows it in a system window of its own, beside the game: Link plays on, the controller
stays the game's when the window is clicked, and his arrow, his area and the lines follow him there. Show and the rewards row are controls of the header (the mouse, or the controller's
focus): a focused window gets no other action than the one that closes it, so they have no key of their own.

The right column shows the list or the map: the window's tabs, List and Map (a click, or the controller's L and R,
the keyboard's Q and R, their caps beside the tabs; kept between openings). The map is the
game's own picture of the area on its map screen (`content.read.mapFrame`, `<Image map>`), always drawn whole, fitted
to its box with its proportions kept: no zoom, no panning. The lake's and the ranch's are their own pictures, though
their places are in Hyrule Field's maps. Each line the list shows that has a place in the area's
maps (`content.read.placements`: both ages' and their `_Alternative`s) is at that place, with the same icon as in the
list: the place in the map Link is in, else in his age's. Link is a white arrow, turned the way the camera looks (the
game gives no facing of his to read); it takes no click from the point under it. The D-pad and stick move from point
to point (the engine's focus), the line chosen ringed and named beside its point, in full below; the mouse picks one
too. The card's button (A on it, or a click) marks the line chosen on the spot, where its point is: an entry in
Longshot's registry `markers` with no label: the game's marker layer draws its ring and line within 150 m, and a
minimap or a compass reads its point. Over it, in the map Link is in, the labels on or off, a gold chip: the line's
icon and short name, what it needs under it, up to 1000 m away (the world layer's most), the nearest 40; the line's
plain label is left out, its place among the nearest 24 the next one's. A mark is kept
until the line is done, the mark taken away or a save loaded. The List's card has the same button (A on the line chosen, or
Right from the row then A, or a click), for a line with a place in the area's maps; a line placed nowhere there (a story
step, a trade) is pinned alone ("Pin"): no mark in the world, the corner panel shows it first; a marked line has a dot in its icon's corner, on the
map's point and the List's row. While a line is marked, the button left of List and Map is **Remove the marks (n)**: every area's marks
taken away at once. A dungeon's map opens on the whole dungeon (All, first in
the column of floors at its left), all its places and Link on it; a floor (A or a click) shows its rooms over the
whole dungeon at 22 %, with its own places and Link when he is on it. A place is on the floor whose map the game's
map screen shows it on (`mapFrame`'s floors' `places`: its chests and Gold Skulltulas), else on its room's one floor
(its placement's `DefaultDungeonRoomIndex` in their `rooms`: a boss's Heart Container); one on no floor, or in a room
on several, shows on the whole dungeon alone. Link is on the highest floor that starts at or under him (their `y`):
the game keeps no floor of his to read, so within a few metres of where a floor starts he may show on the one beside.
The focus starts on the area's lines (or the map's point); Left goes to the area shown in the areas list, Up and Down
change it, Right or A goes back to the lines. With no line to focus (all done), the areas have it from the start. The row or button with the focus has the focus's edge, what is chosen a
fill alone, as in the Insert menu.
The controller's X and Y reach no window: the engine gives a focused window the D-pad, A, B and the shoulders, and the
game gets no input then.

- The catalogue, its texts and each line's state are `longshot/progress`'s ([progress.md](../../../docs/modding/progress.md)):
  the game reads the save's values and works the states out, once for every mod. Progress keeps no catalogue of its
  own; it asks for it the first time the window opens or a companion needs it in play (the game then resolves its
  placements from the player's own game files).
- `src/view.ts`: the rules (pure): the atlas's areas and groups, each line's value cell, its texts in the menu's
  language (`text`, each as the catalogue writes it, with a capital), the marks, Link's area, the map's points.
  `src/shared.ts`: the catalogue, the texts and the states, shared, and the area's places and the marks on the spot.
  `src/main.tsx`: the window. `src/companions.tsx`: the corner panel (each line on two: its name, then in small what it needs, or its name on both when it needs nothing; the lines pinned
  first, three (any more lead the pages), then the area's feasible ones, five lines in all, the rest in pages that turn every 4 s (on entering an area it shows 8 s, or each page once when they are more than two); gone
  out of play: a film, a load, the pause menu) and the marks in the world. `src/pause.tsx`: the Select menu's page. While the window or Full is open, or the corner panel or the marks need them
  in play, Progress listens to `progress.changed`, so the game reads the save's values once a second; with none of
  them, nothing is read. The window and the companions also ask `states()` themselves: with no read under 3 s old
  (the first time in a save, or the window opened again with the corner panel and the marks off), the game reads the
  whole catalogue at once, in that frame, then once a second again. A check shows up to a second and a few frames
  later. Inside Hyrule Field, Link's area (the lake, the ranch or the field) is the one of the catalogue's line placed
  nearest him (`content.read.placements`): the game keeps no place of his to read there, its own place volumes only
  showing a banner. Until they are read, neither the corner panel nor the Select menu's page names an area (the save's
  place would be the area he came from); read with none of the catalogue's, the field. In the game's menus, which
  stop his update, his place as the game paused.
- `test/`: its tests, `Longshot.exe mod test game/mods/progress` (also run by `cargo test -p modtool`: its cost test
  alone in `the_progress_passes_its_timed_tests`, the others in `the_progress_passes_its_tests_0`).
- `strings/`: its own words in the menu's language; the catalogue's texts are `longshot/progress`'s.
