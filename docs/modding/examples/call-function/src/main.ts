// Call Function: a mod calls one of the game's own functions (sites.toml's [[function]], the permission hooks.call,
// docs/modding/unsafe.md). The call is made at the frame's end on the game's main thread, so its answer comes as a
// Promise. A pointer argument may be given as bytes, which are put on the game's stack for the call. TypeScript,
// compiled by the game as it loads it.

import { call } from "longshot/hooks";
import { after } from "longshot/time";
import log from "longshot/log";

const WORD = "Hylia";

// (the game's text functions read bytes up to a 0)
const bytes = (text: string) => [...text].map((c) => c.charCodeAt(0) & 0xff).concat(0);

after(1, async () => {
  try {
    const { length } = await call("textLength", { text: bytes(WORD), max: 64 });
    log.info(`the game says "${WORD}" is ${length} bytes long`);
  } catch (e) {
    log.warn(`textLength could not be called: ${e instanceof Error ? e.message : e}`);
  }
});
