// The controller speaker's kinds of sound: which of the game's sounds each row of the Controller speaker page routes
// (they were host/audio_source.h's classes, by the names of the game's sound archives and of the sounds in them).
//
// A sound archive is Sound/Resource/<archive>.bars.zs; `archive` and `asset` are audio.routeToPad's patterns ("*" any
// run, "?" one character, "|" between alternatives), matched whole. A sound's name may carry bytes of its metadata
// before it, so the asset patterns start with "*". Where two routes match a sound, the one made first has it: the list
// is in that order (Z-targeting before Navi's other sounds, the pick-ups of the interface's archive before the menu's).

import type { SettingId } from "longshot";

/** Where the rows' values play: 0 Off, 1 Controller only, 2 Controller + TV. */
export type Mode = "tv" | "pad" | "both";

/** A row's value (its choice's index) as the route's mode; anything else is Off (the TV alone). */
export function modeOf(value: unknown): Mode {
  return value === 1 ? "pad" : value === 2 ? "both" : "tv";
}

/** One route: the row (its setting) whose value says where its sounds play, and the sounds. */
export interface Route {
  readonly setting: SettingId;
  readonly archive: string;
  readonly asset: string;
  /** The pad's vibration while one of its sounds plays there, in percent (the ocarina's notes shake the speaker). */
  readonly rumble?: number;
}

const NAVI = "Npc_Navi|Dm_Npc_Navi";
const INTERFACE = "UI_Static*";

export const ROUTES: readonly Route[] = [
  // Z-targeting: SE_Navi_LockOn, LockOff, LockOnEnemy
  { setting: "pad_speaker_target", archive: NAVI, asset: "*SE_Navi_Lock*" },
  // Navi's flight and emotes (not the cutscenes' beds in the same archives)
  { setting: "pad_speaker_navi_sound", archive: NAVI, asset: "*SE_Navi_*" },
  // Navi's calls ("Hey!", "Listen!", "Watch out!"), in every language
  { setting: "pad_speaker_navi_voice", archive: "NV_*_Custom_Navi*", asset: "*" },
  { setting: "pad_speaker_ocarina", archive: "Ocarina", asset: "*", rumble: 50 },
  { setting: "pad_speaker_agony", archive: "Armor_Child_AgonyStone", asset: "*" },
  { setting: "pad_speaker_fairy", archive: "Fairy|RevivalFairy", asset: "*" },
  // rupees, hearts, keys, drops, Gold Skulltula tokens and magic jars
  { setting: "pad_speaker_pickup", archive: "Obj_Rupee*|Obj_Heart*|DropItem|Obj_Token_Gold|Obj_MagicJar_*", asset: "*" },
  {
    setting: "pad_speaker_pickup", archive: INTERFACE,
    asset: "*SE_UI_PickUp_*|*SE_Sys_HeartRecover*|*SE_Sys_KeySmallGet*|*SE_Sys_BossKeyGet*|*SE_Sys_PieceofHeart*"
      + "|*SE_Sys_PeaceOfHeart*|*SE_Sys_HeartMax_Up*|*SE_Sys_MagicRecover*",
  },
  // the alarm while the hearts run low
  { setting: "pad_speaker_low_health", archive: "Player", asset: "*SE_Sys_HeartAlert*" },
  // the rod's reel and the lures; a fish biting or hooked (not its splashes)
  { setting: "pad_speaker_fishing", archive: "Weapon_FishingRod|Weapon_Lure|Weapon_SinkingLure", asset: "*" },
  { setting: "pad_speaker_fishing", archive: "Animal_Fish_*", asset: "*Bite*|*Hooking*" },
  // a bottle in use: a bug, a fish, a Poe caught; a potion
  { setting: "pad_speaker_bottle", archive: "Weapon_Bottle_*", asset: "*" },
  // items in use: bombs, the boomerang, the slingshot, the bow, the hookshot
  { setting: "pad_speaker_item", archive: "Item_*|Weapon_Range_*", asset: "*" },
  // menus, cursors and message sounds
  { setting: "pad_speaker_ui", archive: INTERFACE, asset: "*SE_Sys_*|*SE_UI_*" },
];
