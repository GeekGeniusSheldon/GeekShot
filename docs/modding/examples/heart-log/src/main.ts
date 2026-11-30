// Heart Log: writes Link's hearts to the log whenever they change. The smallest useful script mod, and the example
// docs/modding/scripting.md walks through. TypeScript, compiled by the game as it loads it.

import { update } from "longshot/game";
import player from "longshot/player";
import log from "longshot/log";

let last: number | null = null;

// `update` fires once per game frame, where the game's state is read consistently.
update.on(() => {
  const p = player.state();
  if (!p) {                // no Link: the title screen, loading
    last = null;
    return;
  }
  // (never null here: mod.toml requires player.state.life and player.state.maxLife, and types/longshot-env.d.ts,
  //  which `Longshot.exe mod types` writes from "requires", tells TypeScript so)
  if (p.life !== last) {
    log.info(`hearts: ${p.life / 4} / ${p.maxLife / 4}`);   // life is in quarter hearts
    last = p.life;
  }
});
