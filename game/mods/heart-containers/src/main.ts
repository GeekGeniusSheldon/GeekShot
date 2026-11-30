// Heart containers, a system mod: how many of the eight boss heart containers Link has taken, so Longshot can count
// the pieces of heart he found. TypeScript over longshot/romfs, game.flags and player.provideStat (it was a native
// mod; its BYML reader and count are ./byml.ts and ./containers.ts, their parity with it test/parity.test.ts).
//
// The game keeps the pieces Link holds (0 to 3) and nothing that counts the ones he found. Longshot's map refresh makes
// the total from his hearts, the pieces he holds and the containers he took, the count this mod gives it
// (`provideStat("heartContainers")`): what `player.state()`'s `heartPieces` and the Discord status's `{heart_pieces}`
// show. The containers' ids are read once, the first time Link is in play, from the player's own map files, on
// Longshot's reader thread (romfs.load, never the game's main thread), one file at a time, and each one's actors
// over several frames (512 a frame: a large map's BYML in one continuation ran past its CPU budget); their flags every
// 2 s after. Off, or before the ids are read, no count is given, and the pieces of heart are not known (the game as
// shipped has no such count).

import { flags } from "longshot/game";
import log from "longshot/log";
import player from "longshot/player";
import romfs from "longshot/romfs";
import { after, every } from "longshot/time";
import { CONTAINERS, DUNGEONS, MAP_DICTIONARY, loadedLine, mapFile, scanContainerId, taken } from "./containers.ts";

/** How often the count is looked at, in seconds (Longshot's map refresh reads it as often). */
const EVERY_S = 2;

/** The eight ids once all were found; null before, or when some were not (then there is no count). */
let ids: string[] | null = null;
/** The read of the ids was started. */
let asked = false;
/** The count given last (undefined: none given yet). */
let given: number | null | undefined;

/** The next frame: the read's steps are spread over frames, each well within a callback's CPU budget. */
const nextFrame = () => new Promise<void>((resolve) => { after(0, resolve); });

/** One dungeon's container id, its map file read on Longshot's reader thread and its actors over several frames. */
async function readId(dungeon: string): Promise<string | null> {
  let map: Uint8Array;
  try {
    map = new Uint8Array(await romfs.load(mapFile(dungeon), { zstd: true, dictionary: MAP_DICTIONARY }));
  } catch (e) {
    log.debug(`hearts: ${mapFile(dungeon)}: ${(e as Error).message}`);
    return null;
  }
  await nextFrame();
  const scan = scanContainerId(map);
  for (;;) {
    const r = scan.next();
    if (r.done)
      return r.value;
    await nextFrame();
  }
}

async function readIds(): Promise<void> {
  // (one map file at a time, one part of its actors a frame: a large map's BYML never runs in one continuation)
  const got: string[] = [];
  for (const dungeon of DUNGEONS) {
    const id = await readId(dungeon);
    if (id !== null)
      got.push(id);
  }
  log.info(loadedLine(got.length));
  if (got.length === CONTAINERS)
    ids = got;
}

function look(): void {
  if (!asked) {
    // (the first time Link is in play: the RomFS is read by then, as the native mod waited for the first map)
    if (player.state() === null)
      return;
    asked = true;
    void readIds();
    return;
  }
  if (ids === null)
    return;
  const count = taken(ids, (id) => flags.placement(id));
  if (count !== given) {
    given = count;
    player.provideStat("heartContainers", count);
  }
}

every(EVERY_S, look);
