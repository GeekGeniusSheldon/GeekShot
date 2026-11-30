// Kept Chest's content module (docs/modding/content.md#saved-flags): a chest of the mod's own in Kokiri Forest, and the
// saved flag that makes the game remember it was opened. Without the flag the chest closes again at the next load.
// `saved: true` needs the permission save.flags.

import { flag, place } from "longshot/content";
import log from "longshot/log";

place({ id: "Chest1", map: "KokiriForest", actor: "Obj_TreasureBox", position: [-60, 117, 10], age: "child" });

// (its key: the placement's 64-bit id, as items.checked reports it)
const opened = flag({ id: "Chest1", kind: "bool64", saved: true });
log.info(`the chest's saved flag: ${opened}`);
