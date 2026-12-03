// Seven Rupee's script: gives Link one seven rupee, once (its key is kept, so a later start does not give it again).
// ":Rupee7" is this mod's own item by its id; "local/seven-rupee:Rupee7" names it from another mod.

import { read } from "longshot/content";
import { grant } from "longshot/items";
import log from "longshot/log";

log.info("a seven rupee is on its way");
void grant(":Rupee7", { key: "welcome" }).then((result) => log.info(`the seven rupee: ${result}`));   // (given, or known)

// Its name as the game shows it, read from the game's texts after the mods' changes (its own text, made by content.js,
// included): longshot/content's read, content.read. The answer comes at a later frame.
read.actorName(":Rupee7").then((name) => log.info(`its name in this game: ${name}`));
