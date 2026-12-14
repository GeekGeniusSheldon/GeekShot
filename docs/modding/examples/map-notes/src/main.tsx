// Map Notes: notes the player leaves on the map. A key (N, or Minus with the left stick pressed) leaves a note where
// Link stands; each is a marker of the mod's own layer, on the pause map and the minimap, drawn by the game every
// frame with no script running. With the pause map open, the map's cursor picks a note: its text shows in a panel
// beside it, and choosing it (A, or a click) ticks it done, or back. TSX, compiled by the game as it loads it.
//
// The notes live while the mod runs; a mod that keeps them would put them in longshot/storage's `save`.

import type { MapMarker } from "longshot";
import { chosen, cursor, focused, layer, pageAt, type MapMarkerAt } from "longshot/map";
import { action } from "longshot/input";
import player from "longshot/player";
import log from "longshot/log";
import { Box, MapAnchor, MapSide, Text, mount, styles, useGame } from "longshot/ui";

/** A note: its text, where it is, whether it is done, and its marker. */
interface Note {
  readonly id: string;
  readonly text: string;
  readonly at: MapMarkerAt;
  done: boolean;
  readonly marker: MapMarker;
}

const notes = new Map<string, Note>();
const notesLayer = layer("notes");   // (made once: the same layer again on a second call)
let made = 0;

/** The note the cursor is on, or null. */
let picked: Note | null = null;

const s = styles({
  panel: { padding: "$space.2", background: "$card", borderRadius: "$radius", gap: "$space.1",
    flexDirection: "column" },
  text: { color: "$ink" },
  done: { color: "$good", fontSize: "$text.small" },
  todo: { color: "$muted", fontSize: "$text.small" },
  ring: { size: { width: 40, height: 40 }, borderRadius: 20, border: 3, borderColor: "$accent" },
});

// The game's own map has no cursor: this mod turns it on (snapping to the markers and icons as the stick moves).
cursor.enable();

action("note").pressed.on(() => {
  const link = player.state();
  if (!link?.position)
    return;
  const page = pageAt(link.position);
  if (!page) {
    log.info("map notes: this place has no map page");
    return;
  }
  made += 1;
  const id = `note-${made}`;
  const text = `Note ${made}`;
  const at: MapMarkerAt = { page: page.page, pos: link.position };
  const marker = notesLayer.add({
    id, at, icon: { file: "icons/note.png" },
    ...(page.floor !== null ? { floor: page.floor } : {}),
    data: { text },
  });
  notes.set(id, { id, text, at, done: false, marker });
  log.info(`map notes: ${text} left on ${page.page}`);
});

focused.on((t) => {
  picked = t.target === "marker" && t.layer === "notes" && t.id !== null ? notes.get(t.id) ?? null : null;
});

chosen.on((t) => {
  const note = t.target === "marker" && t.layer === "notes" && t.id !== null ? notes.get(t.id) : undefined;
  if (!note)
    return;
  note.done = !note.done;
  note.marker.set({ state: note.done ? "done" : "todo" });
  log.info(`map notes: ${note.text} ${note.done ? "done" : "to do"}`);
});

/** The picked note: a ring on its marker, and its text in a panel at the pause map's edge. Both follow the map (the
 *  map surface places them every frame, no script running). */
function Picked() {
  const p = useGame(() => picked && { id: picked.id, text: picked.text, done: picked.done },
    (a, b) => a === b || (a !== null && b !== null && a.id === b.id && a.done === b.done));
  if (!p)
    return null;
  return (
    <Box>
      <MapAnchor marker={{ layer: "notes", id: p.id }}>
        <Box style={s.ring} />
      </MapAnchor>
      <MapSide>
        <Box style={s.panel}>
          <Text style={s.text}>{p.text}</Text>
          <Text style={p.done ? s.done : s.todo}>{p.done ? "Done" : "To do: A to tick"}</Text>
        </Box>
      </MapSide>
    </Box>
  );
}

mount(<Picked />, { surface: "map", map: "pause" });
