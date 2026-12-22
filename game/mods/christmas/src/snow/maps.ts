// Which maps the mod snows on.
import game from "longshot/game";
import log from "longshot/log";
import { mapAllows } from "./weather.ts";

// The maps this mod lays snow on, by name without the age (both ages): all but the Haunted Wasteland and the Desert
// Colossus (left bare on purpose), the enclosed caverns (Goron City, Death Mountain's crater, Zora's Domain) and the
// final battle's (FinalBattleField, GrumblingGanonCastle). Hyrule Field holds Lake Hylia and Lon Lon Ranch.
const SNOWY_MAPS = new Set([
  "HyruleField", "Market", "HyruleCastle", "GanonCastle", "KakarikoVillage", "Graveyard", "DeathMountainTrail",
  "KokiriForest", "LostWood", "SacredForestMeadow", "ZoraRiver", "ZoraFountain", "GerudoValley", "GerudoFortress",
]);
// ...but these ages only once the game's condition (a BoolExp) holds: until then the game's own winter is there (the
// adult's Zora's Fountain is frozen and snowing until the Water Temple is done, and thaws after)
const ONLY_AFTER: Record<string, string> = { ZoraFountain_Adult: "SageOfWater_IsCompleted_Exp" };
function snowy(map: string): boolean {
  if (!SNOWY_MAPS.has(map.replace(/_(Child|Adult)$/, ""))) return false;
  const after = ONLY_AFTER[map];
  if (!after) return true;
  try {
    return game.flags.evaluate(after) === true;
  } catch (e) {
    log.warn(`snow: ${after}: ${e}`);
    return false;
  }
}
// whether this map is in the mod's snow at all: the schedule's own yes/no for it, else the snowy list and the
// map's condition (this is also the fallen-snow gate: no flurries on a map whose ground the mod does not snow)
export function gate(here: string): boolean {
  const over = mapAllows(here);
  return over ?? snowy(here);
}
