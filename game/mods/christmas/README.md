# Christmas

Christmas is omgitsgela's original procedural snow, lights, weather, and decorations mod for Longshot. It is on for 24 and 25 December, while its switch, **Christmas**, is on: on the **Seasonal events** page (Longshot Options > Gameplay), on those days at the top of the Gameplay tab, and as **Enabled** on the mod's own page. The mod itself can be switched off as well, under **Mods > Built-in > Christmas**. That page lists its switch and settings; the settings also have rows under **Longshot Options > Gameplay > Seasonal events**.

- **Falling snow (the mod's overlay)** is on by default. The mod's weather schedule controls where and when flurries appear. The game's own falling snow is a separate option, off by default, and changing it requires a restart.
- **Lying snow (on the ground)** is on by default. Turn it off to clear snow from the ground and the roofs without turning off flurries.
- The switch, **Lights helper: allow editing**, is off by default, so the lights helper won't take over your controls. Turn it on to place and edit lights locally. See [the lights guide](LIGHTS.md) for controls.
- **Props** (trees, wreaths, presents, toys) stand at the places in `data/props.json`; the santa hats ride the Tektites instead. `data/rooms.json` also picks their indoor tint.

## Props builder

With **Props builder: allow editing** on (off by default), press **F6**, or **ZL + ZR** together on a controller, to toggle Build mode.
If a pause-menu slot is free, the mod adds its **Build mode: off** button while the editing switch is on. Select it and
it reads **Build mode: on**; the builder starts when the menu closes. Your edits
stay on your PC, in the mod's own store file, and other players do not need the mod to run alongside you.

That file is `modstore/global/system~christmas.json` under Longshot's user folder. By default that is
`~/.local/share/longshot/` on Linux and the Steam Deck, or `%APPDATA%\Longshot\` on Windows. An explicit user folder or
portable launch can change that location. There is one file per user folder, not one per save; copying it to the other
machine's user folder under `modstore/global/` carries your edits across.

While the builder flies its own camera, it holds the controller, including the pause button. Press **F6** or both
triggers again to hand the controls back. If the game takes the view for a pause or a cutscene, the builder gives it
and the controls back until play resumes. The two editors never share the view: starting
one stands the other down. On a Steam Deck the builder works
like this:

- D-pad up and down: previous and next prop.
- D-pad left and right: turn the prop. **Y** tilts it into the second plane.
- **A**: place the prop under the ghost. **B**: take the prop under the ghost away.
- **X**: pick up the placed prop under the ghost so you can adjust it.
- Left bumper: bigger. Right bumper: smaller.
- The builder's free camera: the left stick moves and the right stick looks, **ZL** and **ZR** take
  it down and up, and holding **LS** goes faster. On a keyboard that is **W A S D**, **Space** up,
  **left Ctrl** down, **left Shift** faster, and the mouse to look.

The readout estimates how much of the triangle budget is in use. It adds the models' measured triangle costs for the
map's placement records and the ghost, rather than counting what's drawn on screen. One mod may draw at most 200,000
model triangles at once. The builder refuses a placement that would go over that budget and says so on the readout.

The mod's models, textures, and code are omgitsgela's original procedural work and include no Nintendo art assets. Indoor snow masking reads a small table of room coordinates (`data/rooms.json`). Longshot and this mod are not affiliated with or endorsed by Nintendo.
