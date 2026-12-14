# Map Notes

Notes the player leaves on the game's map ([the map guide](../../map.md)):

- a key (N, or Minus with the left stick pressed: the setting **Leave a note here**) leaves a note where Link stands:
  `pageAt` finds the map page Link is on, and the note is a marker of the mod's own layer at his position, with a PNG of
  the mod's folder ([icons/note.png](icons/note.png)) as its picture;
- the game draws the layer's markers on the pause map and on the minimap every frame, with no script running: the mod
  hands them over once (`layer.add`), and changes one only when it changes (`marker.set`);
- the mod turns the pause map's cursor on (`cursor.enable`); when it is on a note (`focused`), a map root
  ([the map surface](../../ui.md#the-map-surface)) rings the note's marker (`MapAnchor marker`) and shows its text in a
  panel at the pause map's edge (`MapSide`), both kept in place by the game as the map scrolls; choosing it (`chosen`: A,
  or a click) ticks the note done, or back.

The notes live while the mod runs; a mod that keeps them puts them in `longshot/storage`'s `save`.

Its tests ([test/notes.test.ts](test/notes.test.ts)) put Link on a made-up page (`game.map.places`), press the key
(`game.input.tapKey`), read the markers as the game draws them (`game.map.markers`), open the pause map
(`game.map.open`), move its cursor and choose (`game.map.moveCursor`, `game.map.choose`), and read the panel
(`game.ui.text()`). Run them with `Longshot.exe mod test` in this folder, or from the root of a Longshot checkout:

```sh
Longshot.exe mod test docs/modding/examples/map-notes
```

It is TypeScript, laid out as [the guide](../../scripting.md#getting-started) says: [src/main.tsx](src/main.tsx) and
its tests in `test/*.test.ts`. The game loads `src/` from this folder and compiles it as it loads it: there is nothing
to build.
