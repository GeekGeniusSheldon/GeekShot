// The pause menu button's test, on the fake game (Longshot.exe mod test game/mods/menu-button): the mod starts without
// a fault. The button on the page and its press are the game side's (game_core::pause_buttons' tests).

import type { Tests } from "longshot/testing";
import { pauseMenu } from "longshot/game";

export default {
  "the mod starts": async (game, assert) => {
    await game.frames(2);
    assert.equal(typeof pauseMenu.addButton, "function");
  },
} satisfies Tests;
