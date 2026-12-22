// What both editors ask of the controls and the screen.
import { action, pad } from "longshot/input";
import log from "longshot/log";
import { notify } from "longshot/ui";
import type { Action, PadDevice } from "longshot";

/** A key of the mod's settings; null where the game has not read it yet (scripts reloaded before a restart). None is
 *  consumed: an editor that is off must not swallow the game's button. */
export function bind(id: string): Action | null {
  try {
    return action(id);
  } catch (e) {
    log.warn(`${id}: ${e} (restart the game for its key)`);
    return null;
  }
}

export function device(): PadDevice {
  try {
    return pad.state().device;
  } catch {
    return "keyboard";
  }
}

/** What is printed on the bottom and the right face button (the engine's b and a) of the controller in hand. */
export const faces = (): [string, string] => (device() === "nintendo" ? ["B", "A"] : ["A", "B"]);

/** A notice on the screen; one that is refused is only logged. */
export function say(text: string): void {
  try {
    notify(text);
  } catch (e) {
    log.warn(`the notice was refused: ${e}`);
  }
}
