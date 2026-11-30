// The place a map of the game is, in English: what the banner
// shows. No game state: a map's name in, a place out.
//
// The game names its maps in its data (80 of them on the supported build), with the age, a changed state or Master
// Quest as a suffix: _Child, _Adult, _Alternative (Kakariko after the fire, Zora's Domain frozen), _MQ. The suffixes are
// taken off and the rest looked up; a few places are named by the age (the market's ruins). The rooms of the bosses and
// of the fights inside a dungeon are maps of their own (GohmaStage): they get the fight's name. The names are the
// places' usual English ones; the game's own, translated, are in its message files and not read here (the Discord
// status reads those: content.read.mapName).

/** Each map's place: exact names first (a place named by the age or state), then the places, the dungeons, the bosses'
 *  rooms, the fights inside a dungeon and the rest. */
export const NAMES: readonly (readonly [string, string])[] = [
  ["Market_Adult", "Market Ruins"],
  ["KakarikoVillage_Adult_Alternative", "Kakariko Village"],
  ["ZoraDomain_Adult_Alternative", "Zora's Domain (frozen)"],
  // places
  ["KokiriForest", "Kokiri Forest"],
  ["LostWood", "Lost Woods"],
  ["SacredForestMeadow", "Sacred Forest Meadow"],
  ["HyruleField", "Hyrule Field"],
  ["Market", "Hyrule Market"],
  ["HyruleCastle", "Hyrule Castle"],
  ["GanonCastle", "Ganon's Castle"],
  ["KakarikoVillage", "Kakariko Village"],
  ["Graveyard", "Kakariko Graveyard"],
  ["DeathMountainTrail", "Death Mountain Trail"],
  ["DeathMountainCrater", "Death Mountain Crater"],
  ["GoronCity", "Goron City"],
  ["ZoraRiver", "Zora's River"],
  ["ZoraDomain", "Zora's Domain"],
  ["ZoraFountain", "Zora's Fountain"],
  ["GerudoValley", "Gerudo Valley"],
  ["GerudoFortress", "Gerudo's Fortress"],
  ["HountedWasteland", "Haunted Wasteland"], // (the game's spelling)
  ["DesertColossus", "Desert Colossus"],
  ["SageRoom", "Chamber of Sages"],
  // dungeons
  ["InsideTheDekuTree", "Inside the Deku Tree"],
  ["DodongoCavern", "Dodongo's Cavern"],
  ["InsideJabuJabuBelly", "Inside Jabu-Jabu's Belly"],
  ["ForestTemple", "Forest Temple"],
  ["FireTemple", "Fire Temple"],
  ["WaterTemple", "Water Temple"],
  ["ShadowTemple", "Shadow Temple"],
  ["SpiritTemple", "Spirit Temple"],
  ["BottomOfTheWell", "Bottom of the Well"],
  ["IceCavern", "Ice Cavern"],
  ["GerudoTrainingGround", "Gerudo Training Ground"],
  ["InsideGanonCastle", "Inside Ganon's Castle"],
  ["CrumblingGanonCastle", "Escaping Ganon's Castle"],
  // the bosses' rooms
  ["GohmaStage", "Fighting Queen Gohma"],
  ["DodongoStage", "Fighting King Dodongo"],
  ["BarinadeStage", "Fighting Barinade"],
  ["PhantomGanonStage", "Fighting Phantom Ganon"],
  ["VolvagiaStage", "Fighting Volvagia"],
  ["MorphaStage", "Fighting Morpha"],
  ["BongoBongoStage", "Fighting Bongo Bongo"],
  ["TwinrovaStage", "Fighting Twinrova"],
  ["GanondorfStage", "Fighting Ganondorf"],
  ["GanonStage", "Fighting Ganon"],
  ["FinalBattleField", "The Final Battle"],
  // the fights inside a dungeon
  ["BigOctoStage", "Fighting Big Octo"],
  ["DarkLinkStage", "Fighting Dark Link"],
  ["DeadHandStage", "Fighting Dead Hand"],
  ["DinolfosStage", "Fighting Dinolfos"],
  ["FlareDancerStage", "Fighting Flare Dancer"],
  ["GerudoThiefStage", "Fighting the Gerudo"],
  ["IronKnuckleBlackStage", "Fighting an Iron Knuckle"],
  ["IronKnuckleWhiteStage", "Fighting an Iron Knuckle"],
  ["LizalfosStage", "Fighting Lizalfos"],
  ["MegStage", "Fighting Meg"],
  ["NaboruStage", "Fighting Nabooru"],
  ["StalfosStage", "Fighting Stalfos"],
  ["StalfosWeakStage", "Fighting Stalfos"],
  ["WolfosStage", "Fighting Wolfos"],
  ["WolfosWhiteStage", "Fighting White Wolfos"],
  // the rest
  ["BossRushIntervalRoom", "Boss Rush"],
  ["EnemyMuseum", "Enemy Museum"],
  ["Demo_ShootingLocation_Tapestry_ED", "The Ending"],
];

/** The most bytes of a map's name looked at (a 96-byte key, its NUL included). */
const KEY_MAX = 95;

const BY_MAP = new Map(NAMES);

/** `s` without `suffix`, when it ends with it and is longer. */
function strip(s: string, suffix: string): string | null {
  return s.length > suffix.length && s.endsWith(suffix) ? s.slice(0, s.length - suffix.length) : null;
}

/** `s` cut to at most `max` bytes of UTF-8, on a letter's edge. */
function cut(s: string, max: number): string {
  let bytes = 0;
  let i = 0;
  for (const ch of s) {
    const c = ch.codePointAt(0) ?? 0;
    const n = c < 0x80 ? 1 : c < 0x800 ? 2 : c < 0x10000 ? 3 : 4;
    if (bytes + n > max)
      break;
    bytes += n;
    i += ch.length;
  }
  return s.slice(0, i);
}

/** The place `map` (the game's own map name, "KakarikoVillage_Adult") is, in English ("Kakariko Village"). A map the
 *  table does not know is spelt out from its name ("SomeNewPlace_Child": "Some New Place"). null for an empty map. */
export function areaName(map: string): string | null {
  if (map === "")
    return null;
  let key = cut(map, KEY_MAX);
  // (Master Quest's: the same place)
  const k = strip(key, "_MQ");
  const mq = k !== null;
  if (k !== null)
    key = k;
  let name = BY_MAP.get(key);
  if (name === undefined) {
    key = strip(key, "_Alternative") ?? key;
    name = BY_MAP.get(key);
    const aged = name === undefined ? strip(key, "_Child") ?? strip(key, "_Adult") : null;
    if (aged !== null) {
      key = aged;
      name = BY_MAP.get(key);
    }
  }
  if (name !== undefined)
    return mq ? `${name} (Master Quest)` : name;
  return speltOut(key);
}

const lower = (c: string) => c >= "a" && c <= "z";
const upper = (c: string) => c >= "A" && c <= "Z";

/** A name not in the table spelt out: a space before each capital that follows a small letter, _ as a space, runs of
 *  spaces as one, none at the end. */
function speltOut(key: string): string {
  let out = "";
  let prev: string | null = null;
  for (const ch of key) {
    const c = ch === "_" ? " " : ch;
    if (prev !== null && lower(prev) && upper(c))
      out += " ";
    if (!(c === " " && out.endsWith(" ")))
      out += c;
    prev = ch;
  }
  return out.replace(/ +$/, "");
}
