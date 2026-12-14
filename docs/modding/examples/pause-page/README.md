# Pause page test

[`mod.toml`](mod.toml) requests `ui.pausemenu` and requires `game.pauseMenu.addPage`.
[`src/main.tsx`](src/main.tsx) calls `createPausePage` from `longshot/ui` once. It leaves the body blank and adds no footer
actions, so you can see the shared dark pane and **Back** prompt on their own.

From this folder, run `Longshot.exe mod check --types` and `Longshot.exe mod test`. The
[automated tests](test/page.test.ts) exercise extra pages and actions in the fake game only.

For a visual check, run `Longshot.exe mod run`. Load a save
and open the pause menu. With this example as the only added page, **Test** sits between **Equipment**
and **Items**. Try L/R, clicking a tab and scrolling over the body. **Back** uses the player's binding.
Right-click also goes back on Windows.

With the menu open in developer mode, press **F8** and choose **Pause**. Select **Test** to see
its owner, `local/pause-page-test`, and the **Back only** footer. **Jump** takes you to the tab.

To extend the example, keep the page returned by `createPausePage`. Call `page.mount(element)` to
fill the pane. For required footer actions, add `"game.pauseMenu.addFooterButton"` to `requires`
and mount the kit's `<PauseMenu actions={actions}>` around the page contents.
The [Journal example](../../pause-menu.md#declaring-actions-in-jsx) shows how the actions follow
component state. The [JSX tests](test/actions.test.tsx) exercise updates and cleanup without changing
the blank Test page. [Independent actions](../../pause-menu.md#adding-footer-buttons) are also supported.
