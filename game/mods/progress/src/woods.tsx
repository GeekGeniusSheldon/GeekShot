// The Lost Woods' drawing over their map picture (WOODS, view.ts's): the ways through and off it, the exits back to
// Kokiri Forest, the places' names. The Progress window's map (main.tsx) and the pause page's Map layout (pause.tsx)
// draw it alike.

import { Box, Text } from "longshot/ui";
import type { Draw, UiNode } from "longshot/ui";
import { t } from "longshot/i18n";
import { flags } from "longshot/game";
import { placeName } from "./shared.ts";
import type { AreaMap } from "./shared.ts";
import { WOODS, onFrame, woodsLabelBox } from "./view.ts";
/** WOODS drawn over the Lost Woods' picture laid at `r`: the picture darkened, the clearings, the ways off the way
 *  through in grey, the exits back to Kokiri Forest crossed in red, then the ways to
 *  Goron City and Zora's River (each unless `hidden`, WOODS.locked) and the way through */
export function drawWoods(d: Draw, frame: AreaMap["frame"], r: { x: number; y: number; w: number; h: number },
  hidden: ReadonlySet<string>): void {
  const P = ([x, z]: readonly [number, number]): [number, number] => {
    const [u, v] = onFrame(frame, [x, 0, z]);
    return [r.x + u * r.w, r.y + v * r.h];
  };
  const line = (pts: readonly (readonly [number, number])[], color: string, w: number): void => {
    d.path({ points: pts.map(P), stroke: "#1b140b", lineWidth: w + 4 });
    d.path({ points: pts.map(P), stroke: color, lineWidth: w });
  };
  d.rect({ x: 0, y: 0, w: 4000, h: 4000, fill: "#1b140b80" });
  for (const at of WOODS.clearings) {
    const [px, py] = P(at), [qx] = P([at[0] + 7, at[1]]);
    d.circle({ x: px, y: py, r: qx - px, fill: "#2c4420", stroke: "#a8c98a", lineWidth: 2 });
  }
  for (const way of WOODS.side)
    line(way, "#cfc6b0", 3);
  for (const at of WOODS.back) {
    const [px, py] = P(at), k = 5;
    d.line({ x1: px - k, y1: py - k, x2: px + k, y2: py + k, color: "#e0483e", lineWidth: 3 });
    d.line({ x1: px - k, y1: py + k, x2: px + k, y2: py - k, color: "#e0483e", lineWidth: 3 });
  }
  if (!hidden.has("GoronCity"))
    line(WOODS.goron, "#f0a030", 5);
  if (!hidden.has("ZoraRiver"))
    line(WOODS.zora, "#4aa8f0", 5);
  line(WOODS.way, "#5ed36a", 5);
}

const WOODS_PILL = { padding: { left: 8, right: 8, top: 1, bottom: 2 }, borderRadius: 6, background: "$surfaceSunken", border: 1,
  borderColor: "$border" };

/** Whether the save played has an item: its IsGet flag set (false when the game can't tell) */
export function hasItem(flag: string): boolean {
  try {
    return flags.has(flag) && flags.get(flag) !== 0;
  } catch {
    return false;
  }
}

/** WOODS' names beside their places but those `hidden`, and what a red cross is, over the picture laid at `r` in `box` */
export function woodsLabels(frame: AreaMap["frame"], r: { x: number; y: number; w: number; h: number },
  box: { width: number; height: number }, hidden: ReadonlySet<string>): UiNode {
  return (
    <Box inert style={{ position: "absolute", inset: { left: 0, top: 0 }, size: { width: box.width, height: box.height } }}>
      {WOODS.labels.filter((l) => !hidden.has(l[6] ?? "")).map(([x, z, name, color, side, gap, place]) => {
        const [u, v] = onFrame(frame, [x, 0, z]);
        const b = woodsLabelBox(side, r.x + u * r.w, r.y + v * r.h, gap, box);
        return (
          <Box key={`${x}:${z}`} style={{ position: "absolute", inset: { left: b.left, top: b.top }, size: { width: b.width },
            flexDirection: "column", alignItems: b.align }}>
            <Box style={[WOODS_PILL, { maxSize: { width: b.width } }]}><Text style={{ fontSize: 16, fontWeight: "bold", color }} maxLines={1}>{place ? placeName(place) : t(name)}</Text></Box>
          </Box>
        );
      })}
      <Box style={[WOODS_PILL, { position: "absolute", inset: { left: 10, top: 10 }, flexDirection: "row", alignItems: "center",
        gap: 6 }]}>
        <Text style={{ fontSize: 16, fontWeight: "bold", color: "$danger" }}>X</Text>
        <Text style={{ fontSize: 16, color: "$ink" }} maxLines={1}>{t("An exit that leads back to {place}", { place: placeName("KokiriForest") })}</Text>
      </Box>
    </Box>
  );
}
