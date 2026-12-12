# Progress (`system/progress`)

A window over the game with what the save being played has done and what is left, as an atlas: the story and the
areas on the left (Link's first), each with its bar and one mark (✓ when done, "here" for Link's); the area chosen on
the right, kind by kind, what is feasible first (◆), then what is not yet (a padlock), then what is done (✓), each line
with the one thing to know about it; the line chosen in full below. The header has the totals (Gold Skulltulas and
Pieces of Heart among them), Show (feasible now, what is left so far, or all) and the kinds of reward shown, both kept
between openings. Its key (F2, or both stick presses on a controller; the player's own: the key on the Gameplay tab, the chord in the Mods tab) opens and closes it;
Esc, B or its close box closes it. Show and the rewards row are controls of the header (the mouse, or the controller's
focus): a focused window gets no other action than the one that closes it, so they have no key of their own.

- The catalogue, its texts and each line's state are `longshot/progress`'s ([progress.md](../../../docs/modding/progress.md)):
  the game reads the save's values and works the states out, once for every mod. Progress keeps no catalogue of its
  own; it asks for it the first time the window opens or a companion needs it in play (the game then resolves its
  placements from the player's own game files).
- `src/view.ts`: the rules (pure): the atlas's areas and groups, each line's value cell, its texts in the menu's
  language (`text`, each as the catalogue writes it, with a capital), the marks, Link's area.
  `src/shared.ts`: the catalogue, the texts and the states, shared. `src/main.tsx`: the window. `src/companions.tsx`:
  the corner panel and the marks in the world. While the window is open, or the corner panel or the marks need them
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
