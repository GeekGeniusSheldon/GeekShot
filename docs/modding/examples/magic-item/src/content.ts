// Magic Item's content module: run once while the game starts (docs/modding/content.md). A new item, the Shock Stone: a
// copy of the game's bomb with a name and description of its own, placed in Kokiri Forest, whose every copy runs the
// mod's scripted component "magic-item.Shockwave" (src/shockwave.ts). Nothing of the game is in this file.

import { item, place } from "longshot/content";
import log from "longshot/log";

const stone = item({
  id: "ShockStone",
  from: "Weapon_Bomb",
  name: { en: "Shock Stone", fr: "Pierre de choc" },
  description: { en: "Lift it: what stands near is thrown back.", fr: "Soulevez-la : ce qui est près est repoussé." },
  scripts: ["magic-item.Shockwave"],
});

const at = place({ id: "Stone1", map: "KokiriForest", age: "child", actor: stone, position: [-70, 117, -2] });

log.info(`content: ${stone} at ${at}`);
