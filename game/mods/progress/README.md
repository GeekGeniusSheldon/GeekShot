# Progress (`system/progress`)

A window over the game with what the save being played has done and what is left, as an atlas: the story and the
areas on the left (Link's first), each with its bar and one mark (✓ when done, "here" for Link's); the area chosen on
the right, kind by kind, what is feasible first, then what is not yet, then what is done, each line with its icon and
the one thing to know about it; the line chosen in full below. A line's icon is the game's own map icon of its kind
when the game has one (a chest, a Gold Skulltula, a Piece of Heart, a boss's Heart Container, a Great Fairy, the
minigames...; `mapIconOf`): in colour when it is feasible, in grey when not yet, with the game's check mark when done
(our check over it when the game's icon has no taken variant); the others keep a built-in icon, in the same three
looks. The Heart Containers show in a group of their own, after the chests (their ids stay `heart.*`). The catalogue's
names of the kinds an icon and a group say are short ("Cliff Chest"); the corner panel and the labels in the world,
which show a name alone, put its kind's word before it ("Piece of Heart: Cliff Chest", `fullName`). The header has the totals (Gold Skulltulas and
Pieces of Heart among them), Show (feasible now, what is left so far, or all) and the kinds of reward shown, both kept
between openings. Its key (F2, or both stick presses on a controller; the player's own: the key on the Gameplay tab, the chord in the Mods tab) opens and closes it;
Esc, B or its close box closes it. The pop-out box in its title bar shows it in a system window of its own, beside the game. Show and the rewards row are controls of the header (the mouse, or the controller's
focus): a focused window gets no other action than the one that closes it, so they have no key of their own.

The right column shows the list or the map: the window's tabs, List and Map (a click, or the controller's L and R,
the keyboard's Home and End, which the engine gives a focused window's Tabs; kept between openings). The map is the
game's own picture of the area on its map screen (`content.read.mapFrame`, `<Image map>`), always drawn whole, fitted
to its box with its proportions kept: no zoom, no panning. The lake's and the ranch's are their own pictures, though
their places are in Hyrule Field's maps. Each line the list shows that has a place in the area's
maps (`content.read.placements`: both ages' and their `_Alternative`s) is at that place, with the same icon as in the
list: the place in the map Link is in, else in his age's. Link is a white arrow, turned the way the camera looks (the
game gives no facing of his to read); it takes no click from the point under it. The D-pad and stick move from point
to point (the engine's focus), the line chosen ringed and named beside its point, in full below; the mouse picks one
too. The card's button (A on it, or a click) marks the line chosen on the spot, where its point is: an entry in
Longshot's registry `markers`, which the game draws in the world, its label cut to the 64 bytes the game takes, kept
until the line is done, the mark taken away or a save loaded. The List's card has the same button (Right from the row,
then A, or a click), for a line with a place in the area's maps; a marked line has a dot in its icon's corner, on the
map's point and the List's row. While a line is marked, the header has **Remove the marks (n)**: every area's marks
taken away at once. A dungeon's map opens on the whole dungeon (All, first in
the column of floors at its left), all its places and Link on it; a floor (A or a click) shows its rooms over the
whole dungeon at 22 %, with its own places and Link when he is on it. A place is on the floor whose map the game's
map screen shows it on (`mapFrame`'s floors' `places`: its chests and Gold Skulltulas), else on its room's one floor
(its placement's `DefaultDungeonRoomIndex` in their `rooms`: a boss's Heart Container); one on no floor, or in a room
on several, shows on the whole dungeon alone. Link is on the highest floor that starts at or under him (their `y`):
the game keeps no floor of his to read, so within a few metres of where a floor starts he may show on the one beside.
The controller's X and Y reach no window: the engine gives a focused window the D-pad, A, B and the shoulders, and the
game gets no input then.

- The catalogue, its texts and each line's state are `longshot/progress`'s ([progress.md](../../../docs/modding/progress.md)):
  the game reads the save's values and works the states out, once for every mod. Progress keeps no catalogue of its
  own; it asks for it the first time the window opens or a companion needs it in play (the game then resolves its
  placements from the player's own game files).
- `src/view.ts`: the rules (pure): the atlas's areas and groups, each line's value cell, its texts in the menu's
  language (`text`, each as the catalogue writes it, with a capital), the marks, Link's area, the map's points.
  `src/shared.ts`: the catalogue, the texts and the states, shared, and the area's places and the marks on the spot.
  `src/main.tsx`: the window. `src/companions.tsx`: the corner panel and the marks in the world. While the window is open, or the corner panel or the marks need them
  in play, Progress listens to `progress.changed`, so the game reads the save's values once a second; with none of
  them, nothing is read. The window and the companions also ask `states()` themselves: with no read under 3 s old
  (the first time in a save, or the window opened again with the corner panel and the marks off), the game reads the
  whole catalogue at once, in that frame, then once a second again. A check shows up to a second and a few frames
  later. Inside Hyrule Field, Link's area (the lake, the ranch or the field) is the one of the catalogue's line placed
  nearest him (`content.read.placements`): the game keeps no place of his to read there, its own place volumes only
  showing a banner.
- `test/`: its tests, `Longshot.exe mod test game/mods/progress` (also run by `cargo test -p modtool`: its cost test
  alone in `the_progress_passes_its_timed_tests`, the others in `the_progress_passes_its_tests_0`).
- `strings/`: its own words in the menu's language; the catalogue's texts are `longshot/progress`'s.
