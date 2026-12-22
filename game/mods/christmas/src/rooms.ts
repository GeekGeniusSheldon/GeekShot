// The maps' rooms (a shop, a house: data/rooms.json, from the game's own interior models, tools/interiors.py): where no
// snow lies or falls, and where the props wear the indoor light.

import type { CoatShelter } from "longshot";
import table from "../data/rooms.json" with { type: "json" };

// A room: its middle (x, z), its half sizes along its own axes, its turn in radians (its first axis is (cos, sin) on
// (x, z)), its floor, and the height the snow is kept off up to
export type Room = {
  at: [number, number]; half: [number, number]; turn: number; floor: number; top: number;
  ceiling?: number;                             // the roof's underside, where it is higher than `top`
  passage?: { length: number; half: number };   // its way in: past its second axis' end (below 0: the other), half as wide
};

const ROOMS = table as unknown as Record<string, readonly Room[]>;
export const roomsOf = (map: string): readonly Room[] => ROOMS[map] ?? [];

/** The rooms as the coat takes them: places bare up to a height. */
export function shelters(rooms: readonly Room[]): CoatShelter[] {
  return rooms.flatMap(({ at: [x, z], half: [halfX, halfZ], turn, top, passage: way }) => {
    const yaw = (-turn * 180) / Math.PI;
    const hall = { x, z, halfX, halfZ, yaw, top };
    if (!way) return [hall];
    const out = Math.sign(way.length) * halfZ + way.length / 2;   // its middle, along the second axis
    return [hall, { x: x - Math.sin(turn) * out, z: z + Math.cos(turn) * out, halfX: way.half, halfZ: Math.abs(way.length) / 2, yaw, top }];
  });
}
