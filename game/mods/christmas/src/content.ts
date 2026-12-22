// Native falling snow: the maps below are set to the game's own Snowy weather (as at the adult's Zora's Fountain)
// by typed patches of their WorldParam files when "Falling snow (the game engine's)" is on. A WorldParam names its
// weather, or takes its parent's (an adult map's parent is its child map's): those without one of their own snow by
// their parent. The weathers some adult maps change to as the story goes on are snow too, but Kakariko's thunderstorm.
//
// These patches leave the Lost Woods and Sacred Forest Meadow alone; both still get the mod's lying snow and are
// eligible for its scheduled snowfall (src/snow/storm.ts, data/schedule.json). The adult's Zora's Fountain keeps its native
// weather, and the mod's snow there waits until the Water Temple is complete. Maps left bare in src/snow/maps.ts are
// not patched here.

import { patch } from "longshot/content";
import settings from "longshot/settings";
import { eventOn } from "./event.ts";

const SNOWY = "Work/WorldMgr/ResWeatherInfluenceParam/Snowy.game__wm__ResWeatherInfluenceParam.gyml";

// The WorldParam files with a weather of their own, and the story's later weathers (WeatherWorldSetting's entries)
// that are turned to snow
const MAPS: [string, number[]][] = [
  ["HyruleField_Child", []],                 // (and the adult's Hyrule Field, Lake Hylia and Lon Lon Ranch)
  ["Market_Child", []],
  ["Market_Adult", []],
  ["HyruleCastle", []],
  ["GanonCastle", []],
  ["KakarikoVillage_Child", []],
  ["KakarikoVillage_Adult", [0, 2]],         // (1 is the Shadow Temple's thunderstorm: kept)
  ["Graveyard_Child", []],                   // (and the adult's)
  ["DeathMountainTrail_Child", []],
  ["DeathMountainTrail_Adult", [0]],
  ["KokiriForest_Child", []],                // (and the adult's)
  ["ZoraRiver_Child", []],
  ["ZoraRiver_Adult", [0]],
  ["ZoraFountain_Child", []],
  ["GerudoValley_Child", []],
  ["GerudoFortress_Adult", []],
];

// (and only while the event is on: system/seasonal-events's flag, as the last run left it, since this runs before
// that mod's first frame: the first start after the event begins or ends still has the other's weather)
if (settings.get("weather") !== false && eventOn()) {
  for (const [map, later] of MAPS) {
    patch({
      target: `WorldMgr/WorldParam/${map}.game__wm__WorldParam.bgyml`,
      description: `${map} snows`,
      ops: [
        { op: "set", path: "WeatherData/WeatherFileName", value: SNOWY },
        ...later.map((i) => ({ op: "set" as const, path: `WeatherData/WeatherWorldSetting/${i}/WeatherFileName`, value: SNOWY })),
      ],
    });
  }
}
