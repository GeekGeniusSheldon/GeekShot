# Hanging lights: the placing helper

The mod draws strings of coloured bulbs along sagging cords. Some strings ship with the mod (`data/lights.json`); you
add more in the game with the **lights helper**, and they are saved on your PC until they are merged into that file.

## What you need

- The Christmas system mod switched on in the Mods tab.
- **Lights helper: allow editing** switched on. It is off by default.
- One editor has the view at a time: starting the lights helper turns the props builder off.
- A cutscene or a movie puts the helper's own camera on hold: the game needs its view back for those, so the helper
  gives the camera and the controls up for the duration and asks for them again when play comes back.

## Controls

Rebind the keys under **Longshot Options > Controls > Bindings**. A new binding takes effect without a restart. The
other settings are rows under **Longshot Options > Gameplay > Seasonal events**. The mod's own page under
**Mods > Built-in > Christmas** lists its on/off switch and settings too. The keys only work while the game window is
in front.

| Key | What it does |
|---|---|
| **F5** | Turn the helper on or off. On, it also gives you a free camera. |
| **W A S D** | Free camera: forward, left, back, right |
| **Space** / **Left Ctrl** | Free camera: up / down |
| **Left Shift** (held) | Free camera: faster |
| **Left click** | Mark a point. The first click starts a string, the next hangs it, and the string carries on from there, so you can follow a roof edge corner by corner. |
| **Right click** | Finish the string. The next left click starts a new one somewhere else. |
| **Mouse wheel** | Move the target nearer (down) or farther (up), a notch at a time. Hold **D-pad up/down** or a key you rebound to keep it moving. A click returns to surface aiming. |
| **Page Down** / **Page Up** | More / less sag, 5 cm a press: on the string you are making, or else on the last string you hung |
| **F9** | With no chain active, remove the string drawn red. The helper looks within 60 cm of the target first, then along the sight line, so it can pick a string the target cannot reach. While making a chain, take back its last string. |

**F9** and **R3** only undo work in the current chain. Finishing the chain, turning the helper off or changing maps
clears that undo list. Removing a string by aiming at it works across runs, because it works off where the string is
rather than the order it was hung in.

Mod settings: **Lights helper: bulb spacing** (0.15 to 1 m, 0.3 by default) and **Lights helper: sag** (Taut, A little,
Droopy) set what a new string looks like.

The helper works fully on a controller too: **L+R** (both bumpers) turns it on and off, the **left and right sticks**
fly and look, **ZL/ZR** fly down/up, and holding **LS** goes faster. **A** marks a point (starts a string, hangs it,
carries on), **B** finishes the string so the next **A** starts a new one somewhere else, **D-pad up/down** move the
target farther/nearer, **LB/RB** add or take sag, and **R3** removes the red string or takes back the last one in the
chain. On a Nintendo-layout pad the face letters are swapped to match the silk: B marks, A finishes the chain.

The helper takes the whole controller while its free camera is active. It gives the pad back while the game is paused
or a menu holds the world, and asks for it again when play resumes. Turning off editing or changing maps also gives
control back.

## How aiming works

The target is the small box in the middle of the screen, with a line down to the ground under it. It lands where your
view meets the game's **collision**, not what is drawn:

- Railings, signs and beams often have no collision. The target goes past them, or a model sits in front of its
  collision. Use the **mouse wheel** to pull the target out to where you want the point.
- On top of a ledge or railing the point is lifted a little, so the bulbs hang above it, not inside it.
- Where your view meets nothing, the target stays at its last distance.

**A note on points that hang in the air: that is by design, not a bug to fix.** A string hangs from two points, and the
long runs across a street fasten to beams, eaves and roof edges that usually have no collision at all, so a free point
pulled out along your view is exactly what lets a cord join two places the raycast cannot see. The prop builder feels
different only because floors and walls always carry collision, so its aim snaps there almost every time. A "snap to
the beam itself" is not available to a mod either: the mod API's rays meet collision only, never geometry that is
merely drawn. When aiming at eaves, expect the point to float and set its distance with the depth control.

Changing maps turns the helper off. Your strings are kept.

## Where your strings are saved

Edits update the mod's in-memory store at once. The game writes the file after about a second without another edit.
There is one file per Longshot user folder, not one per save. The paths below are the defaults:

| OS | File |
|---|---|
| Windows | `%APPDATA%\Longshot\modstore\global\system~christmas.json` |
| Linux and Steam Deck | `~/.local/share/longshot/modstore/global/system~christmas.json` |
| Other | `<Longshot user folder>/modstore/global/system~christmas.json` |

Inside, `data.placed` lists your strings. If you removed a string that ships with the mod, `data.removed` lists it by its
two ends. The file stays across sessions and game updates. Deleting it throws your strings away.

The game's log records placements, removals, undo and sag edits, one line each, ready to copy:

```
lights: placed {"map":"Market_Child","from":[-6.185,107.46,-6.841],"to":[-20.199,107.398,-6.86],"bulbs":48,"sag":0.07}
lights: resagged {"map":"Market_Child","from":[-6.185,107.46,-6.841],"to":[-20.199,107.398,-6.86],"bulbs":48,"sag":0.11}
lights: removed {...}              (one of your own strings, including undo)
lights: removed (shipped) {...}    (a string from data/lights.json)
```

A string is its map, its two ends (metres), its number of bulbs and its sag (metres the middle hangs down):

```json
{ "map": "Market_Child", "from": [-4.5, 105.0, 60], "to": [2.0, 105.0, 60], "bulbs": 22, "sag": 0.5 }
```

## Sharing your work with the team

Everyone's strings only show on their own PC until they are merged into the mod's `data/lights.json`:

1. Send your `system~christmas.json` to whoever keeps the mod. The store file is the reliable copy of your edits.
   Log lines are handy for copying a placement, but merging `lights: placed` lines alone can bring back strings you
   removed and lose changes to their sag.
2. They add the strings in `data.placed` to the `"strings"` list in `data/lights.json`, and delete shipped strings
   whose ends are listed in `data.removed`.
3. Once your strings are in the shipped file, delete your `system~christmas.json` (with the game closed). Otherwise you
   see each of them twice: the shipped copy and your own. If you made more edits after sending the file, send it again
   before deleting it so none of those edits are lost.

To avoid two people decorating the same spot, agree who takes which map (or which streets of a big one) before you start.

## Limits to keep in mind

- The mod budgets 13,800 shapes for the strings nearest the camera, leaving room in its 16,384-shape limit for falling
  snow and the helper. It picks strings again about every 30 frames. A newly hung string goes straight into the drawing
  queue, and the next selection keeps it if it fits. A bulb is one shape, and so is each piece of cord (at most 8 a
  string). Strings are never lost to this; far ones just aren't drawn. Nothing is drawn past 120 m anyway.
- The bulbs glow but light nothing around them, by day and by night alike.
