// Link on an area's map: where he is on its picture and the arrow drawn there, the same on the Progress window's map
// (main.tsx) and on the Select menu page's Map layout (pause.tsx).

import type { Draw } from "longshot/ui";
import { t } from "longshot/i18n";
import { state as gameState } from "longshot/game";
import { state as cameraState } from "longshot/camera";
import { linkSeenNow } from "./shared.ts";
import type { AreaMap } from "./shared.ts";
import { floorAt, headingOn, mapAreaOf, onFrame } from "./view.ts";

/** Where Link is on the frame's picture, as fractions of it; null when he is not in the area's maps, off its picture,
 *  or not on the dungeon's `floor` shown (-1: the whole dungeon) */
export function linkAt(frame: AreaMap["frame"], chosen: string, floor: number): { x: number; y: number } | null {
  // (his last place seen: the game's pause menus stop his own)
  const me = linkSeenNow();
  if (!me || (gameState().map ?? "").split("_")[0] !== mapAreaOf(chosen)
    || (floor >= 0 && floorAt(frame.floors, me[1]) !== floor))
    return null;
  const [u, v] = onFrame(frame, me);
  return u < 0 || u > 1 || v < 0 || v > 1 ? null : { x: u, y: v };
}

/** Where Link is on the picture drawn at `r`, and the angle he looks at (the camera's, radians; null: unknown); null
 *  when he is not in the area's maps, off its picture, or not on the dungeon's `floor` shown (-1: the whole dungeon) */
export function linkOn(frame: AreaMap["frame"], chosen: string, r: { x: number; y: number; w: number; h: number },
  floor: number): { x: number; y: number; angle: number | null } | null {
  const at = linkAt(frame, chosen, floor);
  if (!at)
    return null;
  let cam;
  try {
    cam = cameraState();
  } catch {
    // (a build without camera.state: Link without his heading)
  }
  const dx = cam ? cam.target.x - cam.position.x : 0, dz = cam ? cam.target.z - cam.position.z : 0;
  return { x: r.x + at.x * r.w, y: r.y + at.y * r.h, angle: Math.abs(dx) + Math.abs(dz) > 1e-3 ? headingOn(frame, r.w, r.h, dx, dz) : null };
}

/** Link's canvas: the arrow's middle in it, and its size */
export const LINK = { x: 32, y: 16, w: 64, h: 48 };

/** Link on the map: a white arrow, outlined, pointing at `angle` (a dot when it is unknown), his name under it */
export function drawLink(d: Draw, angle: number | null): void {
  if (angle === null)
    d.circle({ x: LINK.x, y: LINK.y, r: 7, fill: "#ffffff", stroke: "#1b140b", lineWidth: 2 });
  else {
    const at = (a: number, len: number): [number, number] =>
      [LINK.x + len * Math.cos(angle + a), LINK.y + len * Math.sin(angle + a)];
    d.path({ points: [at(0, 13), at(2.5, 12), at(Math.PI, 4), at(-2.5, 12)], closed: true, fill: "#ffffff",
      stroke: "#1b140b", lineWidth: 2 });
  }
  d.text(t("Link"), { x: LINK.x, y: LINK.y + 14, size: 15, weight: "bold", align: "center", color: "#9fd3ff", shadow: "#1b140b" });
}
