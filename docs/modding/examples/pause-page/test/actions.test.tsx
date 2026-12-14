import { createPausePage, Text, useState } from "longshot/ui";
import { PauseMenu } from "longshot/ui/kit";
import type { PauseMenuAction } from "longshot/ui/kit";
import type { Tests } from "longshot/testing";

export default {
  "JSX actions follow the current render and survive closing the menu": {
    fake: true,
    run: async (game, assert) => {
      game.enterMap("test-field");
      await game.frames(1);
      const page = createPausePage({ id: "journal", label: "Journal" });
      const seen: number[] = [];
      function Journal() {
        const [count, setCount] = useState(0);
        const actions: PauseMenuAction[] = [
          { label: "Read " + count, button: "x", enabled: count < 2, onPress: () => {
            seen.push(count);
            setCount(count + 1);
          } },
          { label: "Reset", visible: count > 0, onPress: () => setCount(0) },
        ];
        return <PauseMenu actions={actions}><Text>{count}</Text></PauseMenu>;
      }
      page.mount(<Journal />);
      const menu = game.menu;
      menu.openPause(menu.pausePages[5]!);
      await game.frames(3);
      assert.deepEqual(menu.pauseFooter, [{ label: "Read 0", button: "x", enabled: true }]);
      menu.pressFooterButton("x");
      await game.frames(3);
      menu.closePause().openPause(menu.pausePages[5]!);
      menu.pressFooterButton("x");
      await game.frames(3);
      assert.deepEqual(menu.pauseFooter, [
        { label: "Read 2", button: "x", enabled: false },
        { label: "Reset", button: null, enabled: true },
      ]);
      menu.pressFooterButton("x").pressFooter(1);
      await game.frames(3);
      assert.deepEqual(seen, [0, 1]);
      assert.deepEqual(menu.pauseFooter, [{ label: "Read 0", button: "x", enabled: true }]);
      page.release();
    },
  },
  "reordering, replacing and unmounting JSX actions leaves manual buttons alone": {
    fake: true,
    run: async (game, assert) => {
      game.enterMap("test-field");
      await game.frames(1);
      const menu = game.menu;
      const page = createPausePage({ id: "extra", label: "Extra" });
      const fired: string[] = [];
      const manual = page.addFooterButton({ label: "Manual", button: "a" });
      manual.pressed.on(() => fired.push("manual"));
      const one: PauseMenuAction = { key: "one", label: "One", button: "x", onPress: () => fired.push("one") };
      const two: PauseMenuAction = { key: "two", label: "Two", button: "y", onPress: () => fired.push("two") };
      const body = page.mount(<PauseMenu actions={[one, two]} />);
      menu.openPause(menu.pausePages[5]!);
      await game.frames(2);
      body.update(<PauseMenu actions={[two, one]} />);
      await game.frames(2);
      assert.deepEqual(menu.pauseFooter.map((a) => a.label), ["Manual", "Two", "One"]);
      menu.pressFooter(1).pressFooterButton("x");
      await game.frames(2);
      body.update(<PauseMenu actions={[{ ...two, button: "x", onPress: () => fired.push("new") }]} />);
      await game.frames(2);
      menu.pressFooterButton("x");
      await game.frames(2);
      body.update(<Text>Body only</Text>);
      await game.frames(2);
      assert.deepEqual(menu.pauseFooter.map((a) => a.label), ["Manual"]);
      body.update(<PauseMenu actions={[one]} />);
      await game.frames(2);
      menu.pressFooterButton("x");
      body.unmount();
      const next = page.addFooterButton({ label: "Replacement", button: "x" });
      next.pressed.on(() => fired.push("replacement"));
      await game.frames(2);
      menu.pressFooterButton("x").pressFooterButton("a");
      await game.frames(2);
      assert.deepEqual(fired, ["two", "one", "new", "replacement", "manual"]);
      page.release();
      assert.deepEqual(menu.pauseFooter, []);
      menu.closePause();
    },
  },
} satisfies Tests;
