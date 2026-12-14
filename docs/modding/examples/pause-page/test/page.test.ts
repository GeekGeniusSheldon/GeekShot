import { pauseMenu } from "longshot/game";
import type { FakeMenu, Tests } from "longshot/testing";

const test = { owner: "local/pause-page-test", id: "test", label: "Test" };

function tabAt(menu: FakeMenu, index: number) {
  const tab = menu.pausePages[index];
  if (!tab || typeof tab === "string") throw new Error("Expected a mod page at position " + index);
  return tab;
}

export default {
  "Test sits between Equipment and Items and adds nothing beside Back": {
    fake: true,
    run: async (game, assert) => {
      game.enterMap("test-field");
      await game.frames(1);
      const menu = game.menu;
      assert.deepEqual(menu.pausePages, ["collection", "equipment", test, "items", "system"]);
      assert.equal(menu.activePage, null);
      menu.openPause().selectPage({ id: "test" });
      assert.deepEqual(menu.activePage, test);
      assert.deepEqual(menu.pauseFooter, []);

      // The test runner has its own registrations, even with the same local id.
      const other = pauseMenu.addPage({ id: "test", label: "Other" });
      const tab = tabAt(menu, 5);
      menu.selectPage(tab);
      assert.equal(other.isActive(), true);
      menu.selectPage({ id: "test" });
      assert.equal(other.isActive(), false);
      assert.deepEqual(menu.activePage, test);
      other.release();
      menu.closePause();
      assert.equal(menu.activePage, null);
    },
  },
  "the active body changes once per turn and again on reopening the menu": {
    fake: true,
    run: async (game, assert) => {
      game.enterMap("test-field");
      await game.frames(1);
      const menu = game.menu;
      const first = pauseMenu.addPage({ id: "map", label: "Map" }, { before: "collection" });
      const last = pauseMenu.addPage({ id: "notes", label: "Notes" });
      const map = tabAt(menu, 0);
      const notes = tabAt(menu, 6);
      const events: string[] = [];
      first.onEnter.on(() => events.push("+map"));
      first.onExit.on(() => events.push("-map"));
      last.onEnter.on(() => events.push("+notes"));
      last.onExit.on(() => events.push("-notes"));

      menu.openPause(map);
      assert.equal(first.isActive(), true);
      assert.deepEqual(events, []);
      await game.frames(2);
      menu.selectPage(notes);
      assert.equal(first.isActive(), false);
      assert.equal(last.isActive(), true);
      await game.frames(1);
      assert.deepEqual(events, ["+map", "-map", "+notes"]);
      menu.closePause().openPause(notes);
      await game.frames(1);
      assert.deepEqual(events, ["+map", "-map", "+notes", "-notes", "+notes"]);

      last.setVisible(false);
      assert.equal(menu.activePage, "items");
      assert.equal(menu.pausePages.length, 6);
      assert.throws(() => menu.selectPage(notes), /no visible pause page/);
      await game.frames(1);
      assert.equal(events[5], "-notes");
      last.setLabel("Journal");
      last.setVisible(true);
      menu.selectPage(notes);
      assert.deepEqual(menu.activePage, { ...notes, label: "Journal" });
      last.release();
      assert.equal(menu.activePage, "items");
      first.release();
      menu.closePause();
    },
  },
  "Back can close and reopen a page while the game keeps its screen allocated": {
    fake: true,
    run: async (game, assert) => {
      game.enterMap("test-field");
      await game.frames(1);
      const menu = game.menu;
      const page = pauseMenu.addPage({ id: "log", label: "Log" });
      const button = pauseMenu.addFooterButton(page, { label: "Details", button: "x" });
      const events: string[] = [];
      page.onEnter.on(() => events.push("enter"));
      page.onExit.on(() => events.push("exit"));
      button.pressed.on(() => events.push("pressed"));
      menu.openPause(tabAt(menu, 5));
      await game.frames(1);
      menu.pressFooterButton("x");
      // Change only the game's native pause state, leaving the same tab and screen in memory.
      game.setGamePaused(false);
      assert.equal(page.isActive(), false);
      assert.equal(menu.activePage, null);
      assert.deepEqual(menu.pauseFooter, []);
      menu.pressFooterButton("x");
      await game.frames(3);
      assert.deepEqual(events, ["enter", "exit"]);
      game.setGamePaused(true);
      await game.frames(2);
      assert.equal(page.isActive(), true);
      assert.deepEqual(events, ["enter", "exit", "enter"]);
      menu.closePause();
      page.release();
    },
  },
  "released pages and their actions reject calls and new listeners": {
    fake: true,
    run: async (game, assert) => {
      await game.start();
      const options = { id: "log", label: "Log" };
      const page = pauseMenu.addPage(options);
      const button = pauseMenu.addFooterButton(page, { label: "Details", button: "x" });
      const enter = page.onEnter;
      const press = button.pressed;
      page.release();
      const replacement = pauseMenu.addPage(options);
      const fresh = pauseMenu.addFooterButton(replacement, { label: "Read", button: "x" });
      page.release();
      button.release();

      const stale = { name: "StaleHandleError" };
      assert.throws(() => page.isActive(), stale);
      assert.throws(() => page.setLabel("Old"), stale);
      assert.throws(() => page.setVisible(false), stale);
      assert.throws(() => pauseMenu.addFooterButton(page, { label: "Old" }), stale);
      assert.throws(() => enter.on(() => {}), stale);
      assert.throws(() => button.setLabel("Old"), stale);
      assert.throws(() => button.setVisible(false), stale);
      assert.throws(() => button.setEnabled(false), stale);
      assert.throws(() => press.on(() => {}), stale);
      fresh.setLabel("New");
      fresh.release();
      assert.throws(() => fresh.pressed.on(() => {}), stale);
      replacement.release();
    },
  },
  "listeners can cancel the next event in the same frame": {
    fake: true,
    run: async (game, assert) => {
      game.enterMap("test-field");
      await game.frames(1);
      const menu = game.menu;
      const first = pauseMenu.addPage({ id: "map", label: "Map" });
      const next = pauseMenu.addPage({ id: "notes", label: "Notes" });
      const cancel = pauseMenu.addFooterButton(first, { label: "Lock" });
      const more = pauseMenu.addFooterButton(first, { label: "More" });
      const read = pauseMenu.addFooterButton(first, { label: "Read" });
      const events: string[] = [];
      cancel.pressed.on(() => {
        events.push("lock");
        more.setEnabled(false);
        more.setEnabled(true);
        read.setVisible(false);
        read.setVisible(true);
      });
      more.pressed.on(() => events.push("more"));
      read.pressed.on(() => events.push("read"));
      first.onExit.on(() => {
        events.push("exit");
        next.setVisible(false);
      });
      next.onEnter.on(() => events.push("enter"));
      next.onExit.on(() => events.push("hidden exit"));
      menu.openPause(tabAt(menu, 5)).pressFooter(0).pressFooter(1).pressFooter(2);
      await game.frames(1);
      assert.deepEqual(events, ["lock"]);
      menu.pressFooter(1).pressFooter(2);
      await game.frames(1);
      menu.selectPage(tabAt(menu, 6));
      await game.frames(2);
      assert.deepEqual(events, ["lock", "more", "read", "exit"]);
      assert.equal(menu.activePage, "items");
      menu.closePause();
      first.release();
      next.release();
    },
  },
  "footer input follows the active page and its visible, enabled actions": {
    fake: true,
    run: async (game, assert) => {
      game.enterMap("test-field");
      await game.frames(1);
      const menu = game.menu;
      const page = pauseMenu.addPage({ id: "log", label: "Log" });
      const details = pauseMenu.addFooterButton(page, { label: "Details", button: "x" });
      const more = pauseMenu.addFooterButton(page, { label: "More" });
      const presses: string[] = [];
      details.pressed.on(() => presses.push("details"));
      more.pressed.on(() => presses.push("more"));
      menu.openPause(test).pressFooterButton("x").pressFooter(0);
      await game.frames(1);
      assert.deepEqual(presses, []);
      menu.selectPage(tabAt(menu, 5));
      menu.pressFooterButton("x");
      await game.frames(1);
      assert.deepEqual(presses, ["details"]);
      details.setEnabled(false);
      more.setLabel("Read more");
      assert.deepEqual(menu.pauseFooter, [
        { label: "Details", button: "x", enabled: false },
        { label: "Read more", button: null, enabled: true },
      ]);
      menu.pressFooter(0).pressFooterButton("x");
      await game.frames(1);
      assert.deepEqual(presses, ["details"]);
      details.setEnabled(true);
      details.setVisible(false);
      menu.pressFooter(0).pressFooterButton("x");
      await game.frames(1);
      assert.deepEqual(presses, ["details", "more"]);
      menu.pressFooter(0);
      page.release();
      await game.frames(1);
      assert.deepEqual(presses, ["details", "more"]);
      assert.deepEqual(menu.pauseFooter, []);
      menu.closePause();
    },
  },
} satisfies Tests;
