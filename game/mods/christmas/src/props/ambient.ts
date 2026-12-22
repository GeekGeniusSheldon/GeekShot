// The colour a prop wears. The world layer draws a mod's models unlit, over the finished picture (gpu/vk/vk_world_layer.cpp):
// at full colour they glare out of the weather around them. So a prop far from Link takes its map's tint, one for the
// street and one for the rooms (data/ambients.json, read off screenshots and tuned by eye), and near him its own colours
// (walkRamp, src/props/hang.ts). A placement's own `tint` (store.ts) goes before the map's.
import ambData from "../../data/ambients.json" with { type: "json" };
import { roomsOf } from "../rooms.ts";

type Ambient = { outdoor: string; indoor: string; fogStart: number; fogEnd: number };   // (the fog in metres)
const AMB = ambData as { default: Ambient; maps: Record<string, Partial<Ambient>> };
const ambientOf = (map: string): Ambient => ({ ...AMB.default, ...AMB.maps[map] });

const MARGIN = 1.0;   // metres over a room's ceiling or under its floor that still count as in it
const INSET = 1.2;    // metres from a room's walls that do not: a wreath on a shopfront is in the street
const INDOORS = { solid: 12, gone: 140 };

type At = { x: number; y: number; z: number };
const inRoom = (map: string, at: At): boolean => roomsOf(map).some((r) => {
  const dx = at.x - r.at[0], dz = at.z - r.at[1], c = Math.cos(r.turn), s = Math.sin(r.turn);
  return Math.abs(dx * c + dz * s) < r.half[0] - INSET && Math.abs(-dx * s + dz * c) < r.half[1] - INSET &&
    at.y > r.floor - MARGIN && at.y < (r.ceiling ?? r.top) + MARGIN;
});

export type Rgb = [number, number, number];
export const rgbOf = (hex: string): Rgb => [1, 3, 5].map((i) => parseInt(hex.slice(i, i + 2), 16)) as Rgb;
export const hex2 = (n: number) => Math.round(Math.max(0, Math.min(255, n))).toString(16).padStart(2, "0");

// By a decorated tree a prop is warmer, as if the tree's bulbs fell on it. (A tint only darkens: this takes some of the
// map's back.)
const LIT_REACH = 6;                    // metres the tree's light reaches
const LIT_STRENGTH = 0.85;              // of LIT_WARM right by it
const LIT_WARM: Rgb = [255, 214, 170];

/** A prop's tint, #rrggbb: its own, else its map's where it stands (null: out of doors), warmed by the `trees` near it. */
export function tintFor(map: string, at: At | null, own?: string, trees: readonly { x: number; z: number }[] = []): string {
  if (own) return own;
  const a = ambientOf(map), tint = at && inRoom(map, at) ? a.indoor : a.outdoor;
  const near = at ? Math.min(LIT_REACH, ...trees.map((t) => Math.hypot(at.x - t.x, at.z - t.z))) : LIT_REACH;
  const warm = (1 - near / LIT_REACH) * LIT_STRENGTH;
  return `#${rgbOf(tint).map((c, i) => hex2(c + (LIT_WARM[i] - c) * warm)).join("")}`;
}

/** Metres from Link: a prop has its own colours up to `solid`, and the whole tint from `gone`. */
export function walkRamp(map: string, at: At): { solid: number; gone: number } {
  const a = ambientOf(map);
  return inRoom(map, at) ? INDOORS : { solid: a.fogStart, gone: a.fogEnd };
}
