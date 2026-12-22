# The pause menu

Use [`createPausePage`](#adding-a-page) for a tab with its own content and [footer actions](#adding-footer-buttons).
Use [`addButton`](#adding-a-button) for a single entry on the existing System page.
Both use the `ui.pausemenu` permission. The System button limit applies only to `addButton`.

## Feature index

| What you want to do | API or control |
|---|---|
| [Create a page](#adding-a-page) | Import `createPausePage` from `longshot/ui`. Pass `{ id, label }` and optionally `{ before: "items" }` or `{ after: "equipment" }`, or `{ after: "map" }` for [the Minus menu](#a-page-in-the-minus-menu). The result is a `PausePage`. |
| [Update a tab](#when-a-page-becomes-active) | `page.setLabel(text)`, `page.setVisible(visible)` |
| [Follow the active page](#when-a-page-becomes-active) | `page.isActive()`, `page.onEnter.on(listener)`, `page.onExit.on(listener)` |
| [Fill or clear the centre pane](#filling-the-body) | `page.mount(element)` returns a `Mounted` body. Use `body.update(element)`, `body.isMounted` and `body.unmount()`. `page.mount(element, { underFrame: true })` lets it [paint under the frame](#painting-under-the-frame). |
| [Declare actions in JSX](#declaring-actions-in-jsx) | Import `PauseMenu` from `longshot/ui/kit` and mount `<PauseMenu actions={actions}>…</PauseMenu>` with `page.mount()`. |
| [Add an action independently](#adding-footer-buttons) | `page.addFooterButton({ label, button })` returns a `PauseMenuFooterButton`. The shortcut is optional. Subscribe with `action.pressed.on(listener)`. |
| [Change or remove an action](#adding-footer-buttons) | `action.setLabel(text)`, `action.setVisible(visible)`, `action.setEnabled(enabled)`, `action.release()` |
| [Open a separate window or overlay](#opening-a-window-or-an-overlay) | Use `mount()` from `longshot/ui` with `ui.window` for a window or `ui.hud` for a display-only overlay. |
| [Remove a page permanently](#hiding-clearing-or-releasing-a-page) | `page.release()` or `page[Symbol.dispose]()` |
| [Use the native API](#using-the-lower-level-api) | Import `pauseMenu` from `longshot/game`. Use `pauseMenu.addPage()`, `mount(element, { surface: "pause", id })` and `pauseMenu.addFooterButton()`. |
| [Add a System button](#adding-a-button) | `pauseMenu.addButton({ label })` returns a `PauseMenuButton` with `pressed.on()`, `setLabel()`, `setVisible()` and `release()`. |
| [Test without running the game](testing.md#pause-pages) | `game.menu.pausePages`, `activePage`, `pauseFooter`, `pauseButtons`, `openPause()`, `selectPage()`, `closePause()`, `pressFooter()` and `pressFooterButton()` |
| [Inspect a running game](#checking-a-page-in-the-game) | **F8 → Pause** in developer mode. The [system-only API](mods-together.md#pause-menu-inspection) provides `inspectPause()` and `selectPausePage(key)`. |

The [shared template](#navigation-and-layout) handles layout, navigation, highlights, sounds and
transitions. Mods supply the tab caption, content inside the centre pane and optional actions beside Back.
See [feature checks and permissions](#adding-a-page) for the exact manifest keys.

### TypeScript names

Use `import type` for these declarations. The [native reference](reference.md#pausemenu) gives the
arguments, return values and errors for each registration call.

| Import from | Types |
|---|---|
| `longshot/ui` | `PausePage`, `Mounted`, `PauseMountOptions` |
| `longshot/ui/kit` or `longshot/ui` | `PauseMenuAction` for the entries in `<PauseMenu actions={…}>` |
| `longshot` for tabs | [`PauseMenuPageOptions`](reference.md#pausemenupageoptions-record), [`PauseMenuPagePlacement`](reference.md#pausemenupageplacement-record), [`PauseMenuStockTab`](reference.md#pausemenustocktab-enum), [`PauseMenuPage`](reference.md#pausemenupage-handle), [`PauseMenuPageEvent`](reference.md#pausemenupageevent-record) |
| `longshot` for actions | [`PauseMenuFooterOptions`](reference.md#pausemenufooteroptions-record), [`PauseMenuFooterShortcut`](reference.md#pausemenufootershortcut-enum), [`PauseMenuFooterButton`](reference.md#pausemenufooterbutton-handle), [`PauseMenuPress`](reference.md#pausemenupress-record) |
| `longshot` for System buttons | [`PauseMenuButtonOptions`](reference.md#pausemenubuttonoptions-record), [`PauseMenuButton`](reference.md#pausemenubutton-handle) |
| `longshot/testing` | `FakeMenu`, `FakePausePage`, `FakePauseTarget` |
| `longshot/mods` for the system inspector | `InspectedPausePage` |

## Adding a button

A mod can put a button on the game's pause menu, on its System page below Title Screen. The player moves to it and
chooses it like the game's own buttons, with a controller or the mouse.

```ts
import { pauseMenu } from "longshot/game";
import { tGame } from "longshot/i18n";

const button = pauseMenu.addButton({ label: tGame("My mod") });
button.pressed.on(() => openMyWindow());
```

It needs the permission `ui.pausemenu` ("Can add pages and buttons to the game's pause menu").

- **Add it as the mod starts.** The page is made with the buttons there are when the game makes its pause menu. A
  button added later takes a slot the page already made, if one is free, and shows at once (switching a mod off and on
  again brings its button back); with no such slot it shows from the next time the game makes it. The new button
  shows once the game's thread has given it its text (within a frame of the open menu), and nothing of the button it
  replaced, such as a click playing, carries over to it.
- **Room for two**, all mods together, and one a mod. Past either, `addButton` throws `LimitError`. Longshot's own
  [pause menu button](../../game/mods/menu-button) is one of them while it is on, so one is left for the player's mods;
  switching it off in the Mods tab frees it.
- **It looks and sounds like the game's own buttons.** Its glow pulses while the cursor is on it, and choosing it
  plays the game's click: the button's animation and the same sound as the Options button.
- **Choosing it** does nothing else in the game: the mod hears `pressed` when the click animation has ended, as with
  the game's own buttons, even if the cursor has moved on by then. A press during the animation is ignored. The pause
  menu stays open under whatever the mod shows. While the cursor is on a mod's button the game does not see A at all: a
  choice the game made of a button it does not know would leave the menu unable to close.
- **Its text** is 1 to 48 bytes of UTF-8, shown as given. The game's own font draws it, so a language's letters show
  only where that font has them: look the text up with [`tGame`](i18n.md#the-games-language), in the language the game
  runs in, as the buttons around it are. To change it later, give it its new text with `button.setLabel(...)`: it shows
  within a frame while the menu is open, or when it is next opened.
- **Hiding it** (`button.setVisible(false)`) takes it off the page at once and keeps its place; `true` brings it back.
- **Releasing it** (`release()`, or the mod stopping) stops `pressed` at once; the button leaves the page at once.
- `longshot.has("game.pauseMenu")` checks support for System buttons. Pages and footer actions have separate checks.

## Adding a page

For a mod that needs a page and footer actions, include these entries in the top level of `mod.toml`.
Merge them into any existing lists. Omit `"game.pauseMenu.addFooterButton"` for a page with only Back.

```toml
permissions = ["ui.pausemenu"]
requires = ["game.pauseMenu.addPage", "game.pauseMenu.addFooterButton"]
```

In `src/main.tsx`, register the tab once when the mod starts, outside component rendering.
`createPausePage` alone gives you the dark translucent pane and native **Back** prompt
shown by the [blank Test page](examples/pause-page/src/main.tsx). This example adds a visit counter.

```tsx
import { createPausePage, Text } from "longshot/ui";

const page = createPausePage({ id: "journal", label: "Journal" }, { after: "equipment" });
const body = page.mount(<Text>My journal</Text>);

let visits = 0;
page.onEnter.on(() => {
  visits++;
  body.update(<Text>{`Journal opened ${visits} times`}</Text>);
});
```

| Field | Rule |
|---|---|
| `id` | Unique within this mod. Use 1 to 48 lowercase ASCII letters, digits, hyphens or underscores. |
| `label` | Tab caption, 1 to 48 UTF-8 bytes without control characters. Use [`tGame`](i18n.md#the-games-language) for translated captions. |

Pass an optional placement to `createPausePage()` with either `before` or `after` set to
`collection`, `equipment`, `items` or `system`. For example, `{ before: "items" }` and
`{ after: "equipment" }` refer to the same gap. Tabs in the same gap appear in registration
order. A page with no placement goes after System. TypeScript rejects both keys together.
The game also checks this for JavaScript callers and throws `ArgumentError`.

#### A page in the Minus menu

`{ after: "map" }` puts the tab in the Minus menu instead, after its Map, the menu's last page:
Key Items, Threads of Time, Map, then the mod pages in registration order. Only `after` takes `map` (its type,
`PauseMenuAfterTab`, is not `before`'s); a JavaScript caller passing `before: "map"` gets `ArgumentError`.
R on the Map opens the first mod page; L and R step through them, L from the first returns to the Map, and R on the
last stays. ZR and ZL do as R and L, as on the game's own pages, unless the page shown binds them to a footer action.
The Map is any of the game's: the overworld's, a dungeon's, the overworld's opened from a dungeon, or the one with
nothing to show yet; a mod page shows Back alone over it and gives the Map its other guides back as it leaves. Back
goes to the page first, as in the pause menu, then closes the menu; Minus and Plus close it at once.
On Windows, clicking a tab opens it, from any page of the menu. Over a mod page the hidden Map takes no mouse input.
The page is the same `PausePage` as in the pause menu: its body, footer actions, events and tests work the same way.
In tests, `game.menu.openPause("map")` opens the Minus menu on its Map and `openPause({ id })` on the page. The F8
inspector's **Pause** tab lists the pause menu's tabs only: check a Minus menu page in the Minus menu itself (Minus,
then R from the Map) and in tests.

Each registered page and footer action counts against the mod's heap until release.
Registration throws `LimitError` if there is too little space. Hiding keeps the registration.

If the player takes back an optional `ui.pausemenu` grant, the mod's tabs and System button
disappear on the next frame. The game leaves any active page owned by that mod without firing
`onExit` and discards pending page, body and button events. The handles and mounted content
stay valid. Granting access again restores the previous order and visibility settings without
selecting a tab. A retained reorder list that received a pickup gets one `onGrab(-1)` on
restoration to clear the grip and hints. The game discards any pending move. Reuse the handles
or release them, even while access is suspended.

For optional features, leave their names out of `requires`. Use namespace imports so older runtimes
can load the module even if they lack `createPausePage`. Check each feature before using it.
The permission grants access. The feature check tells you what this game build supports.

```tsx
import * as longshot from "longshot";
import * as ui from "longshot/ui";

if (longshot.has("game.pauseMenu.addPage")) {
  const page = ui.createPausePage({ id: "journal", label: "Journal" });
  if (longshot.has("game.pauseMenu.addFooterButton")) {
    const hide = page.addFooterButton({ label: "Hide journal", button: "x" });
    hide.pressed.on(() => page.setVisible(false));
  }
}
```

| Feature name for `longshot.has()` or `requires` | What it covers |
|---|---|
| `game.pauseMenu.addPage` | `createPausePage()` and `pauseMenu.addPage()` |
| `game.pauseMenu.addFooterButton` | JSX actions on `PauseMenu`, `page.addFooterButton()` and `pauseMenu.addFooterButton()` |
| `game.pauseMenu.addButton` or `game.pauseMenu` | Buttons on the stock System page only |

### When a page becomes active

| Page member | What it does |
|---|---|
| `page.isActive()` | Reports whether this page currently owns the body, even if a window or the footer has focus. |
| `page.onEnter.on(listener)` | Refresh the page when the carousel hands the body to it. |
| `page.onExit.on(listener)` | Stop work when the body passes to another page or the menu closes. |
| `page.setLabel("Journal (3)")` | Change the caption and refit its highlight and click target. |
| `page.setVisible(false)` | Remove the tab from navigation while retaining the body, state and actions. Use `true` to restore its place. |
| `page.release()` | Permanently remove this registration, its body and its actions. The id can be reused. |

Longshot checks the active body once per script frame. The outgoing page receives `onExit` before
the new page receives `onEnter`. Both carry a `PauseMenuPageEvent` with the script `frame`.
Skipped tabs receive neither event. If an exit listener hides or releases the destination,
that page receives no enter event. Resizing the window or moving focus leaves the active page unchanged.

Closing with Back fires `onExit` even when the game keeps the screen in memory. Reopening on the
same tab fires `onEnter` again. Keep the registration and its mount across both events.
Use [`game.paused`](game-events.md#paused) to track the broader pause state, including game over and mod pauses.
When they occur in the same frame, `game.paused` runs first, followed by `onExit`, `onEnter`
and footer `pressed` listeners.

### Hiding, clearing or releasing a page

| Operation | What stays available |
|---|---|
| Close the menu or switch tabs | The page, its state, mounted content, listeners and footer actions remain ready for the next visit. |
| `page.setVisible(false)` | The registration keeps its place, body and actions. Restore it with `page.setVisible(true)`. |
| `body.unmount()` | The tab and footer remain. The pane is blank until the next `page.mount(element)`. |
| `action.release()` | The page and all other actions remain. The shortcut is free to reuse. |
| `page.release()` | The helper unmounts the body, removes the tab and releases all its actions. You can register that id again. |

Hiding or removing the selected page returns to the last stock page. Hiding allows `onExit` to run.
Releasing cancels pending events, including `onExit`. Clean up any separate windows or other resources
you created when you remove the page. Calling `release()` again is safe. Other calls on a released
page or footer action throw `StaleHandleError`, including `.on()` on event references saved before
release. Stopping the mod cleans up its pages automatically.

### Navigation and layout

L/R and the mouse wheel over the body step through the registered order, even when the body is empty.
Holding L or R through a turn moves one tab. A list or scroll pane under the pointer uses the
wheel when its content overflows vertically. If the content fits, the wheel turns the page.
Back takes priority over a wheel turn. The left stick and D-pad navigate the body and footer.
One stick deflection moves one step. Return it to centre before moving again in the same direction.
If a page hands control back to a stock tab while the stick is held, centre it before navigating that tab.
With focus on a `ReorderList` row, press Ctrl+Space or Y to pick it up, move it with Up or Down,
then confirm to drop it or use Back to cancel. Leaving the page cancels the move and clears
the held-row highlight. A visible, enabled footer shortcut on Y takes
priority over picking up a row. Ctrl+Space reserves Space until release, even if Space also toggles the HUD.
A fully covered or disabled control cannot start a move. Covering or disabling it during a move
cancels the move without firing `onReorder`.
On a text-only page with an overflowing scroll pane, Up and Down scroll the text. Once at the
bottom, Down moves to the footer. On Windows, clicking a tab jumps directly to it, even several pages away.
The game draws one body at a time and plays the usual exit and entry animations, fades and sounds.

With just the stock tabs visible, the game keeps the original spacing and highlights. Showing a mod page gives
every tab a highlight fitted to its caption. The strip reserves room for the hearts and pins L/R at
the edges. On overflow, the strip centres the selection and fades partial labels towards the prompts.
On Windows, scrolling over the overflowing strip reveals more tabs without switching pages.
On Linux, use the shoulder buttons to navigate the strip. Wheel input over a mod page's body
is handled separately. Updating a caption
with `setLabel()` keeps the strip centred on the tab you scrolled to while the labels refit.

### Filling the body

Keep at most one body mounted per page. A second simultaneous mount throws `LimitError`.
To leave the pane blank, omit `page.mount(element)`.
Use `body.update(<Text>New entry</Text>)` to replace the contents. Use a `Box` to group controls or a
`Scroll` for long content. A `Window`, `World` or `Slot` cannot appear anywhere inside this tree.
Open [a separate surface](#opening-a-window-or-an-overlay) for a window or overlay.

The template's main pane spans the fitted pause menu, from below the native tab strip
to the bottom footer row. Use the same widget sizes at every aspect ratio. The template
fits a 1920 × 1080 reference layout inside the game picture and scales the content inset,
controls and pointer targets together. A 160-unit button is 100 pixels wide on a
1200 × 900 picture. Extended ultrawide menus provide more horizontal space at the
same scale. Use relative sizing for content that should grow with the pane. Leave screen offsets,
aspect corrections and the frame to the game.

The template supplies the game font and applies the shared slide and fade to the whole widget
tree. The game plays the page-turn sounds, clears stock 3D previews when entering a mod page,
and plays the stock preview's own fade when returning to a stock page.
Both widgets and pointer hits are clipped to the pane's interior, including during
transitions. The frame is passive, and focus goes to interactive widgets inside it.
Extra footer rows draw above the pane and take input wherever they cover it.

Only the exposed part of a control accepts pointer input. Releasing a press over a
footer button or a floating window cancels the underlying click. Keyboard and
controller navigation can scroll a control into view, but Confirm only activates
it once it is visible. Fully covered controls are skipped, including those beneath a floating
window's dropdown. A focused window keeps control when the page updates its contents.

#### Painting under the frame

A page that covers the whole menu as the stock Map's parchment does mounts with `page.mount(element, { underFrame:
true })` (`underFrame` in `mount()`'s pause options). Its drawing then runs up to the header's top and down to the
menu's foot, where the game's frame, its curls and the footer row draw over it; an element reaches there by a negative
margin or inset (`inset: { top: -400, bottom: -400 }` is cut to the menu's edges). Its layout, its controls and their
pointer targets stay in the pane: only the painting runs further. The game's UI textures a page draws to look like the
game's menus are `d.image("uiTexture:" + name)` ([the list](ui.md#pictures-and-icons)).

### Using the lower-level API

Existing mods can keep using `pauseMenu` from `longshot/game`. The two registration styles share
the template, placement rules, events and setters. Use the calls from one column for a given page.

| Operation | `longshot/ui` helper | Native registration with a separate UI mount |
|---|---|---|
| Register | `const page = createPausePage(options, placement)` | `const page = pauseMenu.addPage(options, placement)` |
| Returned type | `PausePage` | `PauseMenuPage` |
| Fill the pane | `page.mount(element)` | `mount(element, { surface: "pause", id: options.id })` |
| Add an action | `page.addFooterButton(action)` | `pauseMenu.addFooterButton(page, action)` |
| Remove permanently | `page.release()` | Call `body.unmount()` if mounted, then `page.release()`. |

The native mount accepts only `surface` and `id`. Its id must belong to a page registered by the same
mod. In both styles, `body.isOpen` stays true while mounted. Check `page.isActive()` for selection.

### Declaring actions in JSX

Use the kit's `PauseMenu` to keep the footer and body together. This standalone example needs
`ui.pausemenu` and both [page and footer features](#adding-a-page). It adds two actions beside
the game's Back prompt. Reading an entry updates the count and reveals Reset.

```tsx
import { Box, createPausePage, Text, useState } from "longshot/ui";
import { PauseMenu } from "longshot/ui/kit";

const page = createPausePage({ id: "journal", label: "Journal" }, { after: "equipment" });

function Journal() {
  const [read, setRead] = useState(0);
  return (
    <PauseMenu actions={[
      { label: "Read", button: "x", enabled: read < 3, onPress: () => setRead(n => n + 1) },
      { label: "Reset", visible: read > 0, onPress: () => setRead(0) },
    ]}>
      <Box style={{ size: { width: "100%", height: "100%" }, alignItems: "center", justifyContent: "center" }}>
        <Text style={{ fontSize: 32, color: "#fff2ce" }}>{read} of 3 entries read</Text>
      </Box>
    </PauseMenu>
  );
}

page.mount(<Journal />);
```

Render one `PauseMenu` inside `page.mount()`, directly or through a component like `Journal`.
Its children use the existing centre pane. Omit the children for an empty pane. Back is automatic.
For a separate array, import `type PauseMenuAction` from `longshot/ui/kit`.

- Each action needs a `label` and an `onPress` callback. The callback receives the same
  `PauseMenuPress` event as a manually registered action. The optional `button` follows the
  [shared shortcut rules](#adding-footer-buttons).
- `visible` and `enabled` default to true. Hiding or disabling an action keeps its shortcut reserved.
  Remove it from the array to free the shortcut. Use a stable, unique string or number `key`
  when entries can move or be replaced. Unkeyed entries use their position.
- Rerendering or calling `body.update()` updates the actions. Changing a label or callback keeps
  the button in place. Switching pages or closing the menu preserves the mount.
  If the player temporarily revokes optional `ui.pausemenu` access, the latest action list
  takes effect when access returns.
- Removing `PauseMenu` or unmounting its body releases its actions. Buttons registered separately
  with `page.addFooterButton()` remain until released. Both styles share the page's shortcuts.
  If registration fails, for example because a shortcut is already taken, render the corrected
  list again. The failed list leaves no partial set of JSX actions behind.
  For a separate low-level `mount()`, use `pauseMenu.addFooterButton()` instead.

### Adding footer buttons

Back is automatic and always uses the player's general Back binding. Clicking the Back prompt
or right-clicking over the page goes back on Windows and Linux. A floating window or a
`Keybind` listening for a button gets its own clicks first.
A registered page can add as many actions as it needs.
Each action requires a `label` of 1 to 48 UTF-8 bytes without control characters. The `button` shortcut is optional.
All prompts share the game's original footer background. It fits the widest visible row and grows
upward as rows wrap. Hovering over an action or focusing it adds a soft highlight without a border.

Back stays at the bottom right. Actions fill the row to its left in registration order. Each action
takes the width of its label and optional shortcut icon, with the game's usual spacing between prompts.
The available width determines how many actions fit. The next action starts a new row above, aligned
with the right edge of Back. The panel blocks input to body controls underneath it, including
in the gaps between actions.
Arrows let players switch between groups of actions only when there's no room for another row.

Continue the [visit counter example](#adding-a-page) with two actions. Only the first has a shortcut.

```tsx
const summary = page.addFooterButton({ button: "x", label: "Summary" });
summary.pressed.on(() => body.update(<Text>My journal</Text>));

const details = page.addFooterButton({ label: "Details" });
details.pressed.on(() => body.update(<Text>Latest entry</Text>));
```

The [shortcut](reference.md#pausemenufootershortcut-enum) can be `a`, `x`, `y`, `zl` or `zr`, each once
per page. A reserved or duplicate shortcut throws `ArgumentError`. The prompt follows the player's
current binding. On Windows the menu reserves left, right and middle clicks for pointer input.
The prompt uses the next usable binding, including a side mouse button, or omits the icon if none
is available. A shortcut also works while a different group of actions is visible. When a window
fully covers a displayed button, that button cannot receive clicks, focus or shortcuts. In TypeScript,
use `import type { PauseMenuFooterShortcut } from "longshot"` for a variable that holds a shortcut.

Click an action to activate it directly. Keyboard and controller focus returns to the body.
To navigate the footer, press Down from the last body control, move between actions
with Left/Right and press Confirm to choose one. Up returns to the body.
An `a` shortcut takes precedence over confirming an ordinary body widget.
While moving a row with the keyboard or controller, Confirm drops the row
even when the footer binds `a`. In the footer, Confirm chooses the focused action.
An open body dropdown gets Confirm and Back first. Back dismisses it without changing the choice.
Back also cancels a text edit, a key binding prompt or a row currently being moved.
Escape cancels an active text edit or key binding prompt as well.
After dropping a row, Back works immediately while the rows settle.
Release Back and press it again to close the pause menu. Calling `release()`
on the action removes it and frees the shortcut. The `pressed` listener receives a `PauseMenuPress`
with `frame` on the next script frame after the UI handles the press, if the page is still active
and the action remains available. Two separate presses can produce two callbacks in the same frame.
Holding the button counts as a single press.
If one handler disables, hides or releases another pending action, its queued press is cancelled.
Restoring the action in that handler lets it receive fresh input.
Opening another menu over the page cancels pending body and footer presses. Returning
to the page keeps the same mount and does not fire another `onEnter`. A temporary
drawing stall keeps focus and queued controller presses until drawing resumes.

Use `details.setLabel("Read more")` to update a caption without losing its position.
Changing another button's caption keeps a held click valid if the player releases over
the same enabled button on the same page.
`details.setEnabled(false)` dims the action and prevents focus, activation and shortcut presses.
Right-clicking over the disabled prompt still goes back.
`details.setVisible(false)` also removes it from layout. Both states cancel queued presses and
reserve its shortcut until release. Restore either flag independently with `true`.
Leaving a page cancels pending presses, even if the player immediately returns to the same tab.

### Opening a window or an overlay

A footer action's `pressed` handler can open a separate UI surface while the pause
page is open. The mod declares and obtains the permission for each surface it uses.
While a window has focus, its tabs handle Home and End and its dropdowns take clicks and wheel
input over the page. Taking focus ends the page's active edit, binding listener or drag. Dismissing
the window with Back restores the previous page control if still available.

| What the mod opens | Permission |
|---|---|
| A floating or fullscreen `Window`, including an interactive overlay made with `titleBar={false}` | `ui.window` |
| A display-only HUD overlay or a notice | `ui.hud` |

This standalone example opens a window from the footer. Declare
`permissions = ["ui.pausemenu", "ui.window"]` in the mod's manifest.

```tsx
import { createPausePage, Text, Window, mount } from "longshot/ui";

const page = createPausePage({ id: "journal", label: "Journal" });
const details = mount(
  <Window title="Journal details" width={540}>
    <Text>Details from the journal</Text>
  </Window>,
  { focus: true },
);
const button = page.addFooterButton({ label: "Details" });
button.pressed.on(() => details.open());
```

A system mod receives the permissions listed in its manifest. Player-installed mods
use the same permission keys and ask the player to grant them. A mod that only adds
pages, body content and footer actions needs `ui.pausemenu`. See [UI surfaces](ui.md#surfaces-mount)
for window and HUD options.

### Automated tests

Run `Longshot.exe mod test` from the [example folder](examples/pause-page/). Its
[tests](examples/pause-page/test/page.test.ts) exercise registration, direct jumps, reopening
the menu, hiding and restoring tabs and pressing footer actions. These tests run without a game window.

See [the runnable test and full list of `game.menu` helpers](testing.md#pause-pages).
For the Journal example, open with `game.menu.openPause({ id: "journal" })`. For the blank Test page,
use `{ id: "test" }`. The fake game completes turns immediately. Advance with `await game.frames(1)`
after a change to deliver the events before checking the result.

### Checking a page in the game

Run `Longshot.exe mod check --types` in the mod folder to refresh the declarations and check your calls.
Use `Longshot.exe mod run` to try the page. Test with the player's saved display settings. Changes to
**Display → Aspect ratio** take effect after a restart. Check **Output resolution** too, since an
explicit non-16:9 output can determine the picture's shape. For a manual check, leave `HOS_ASPECT`
and launcher setting overrides unset.

With the built-in Mod inspector enabled, open the pause menu and press **F8** in developer mode.
The inspector key can be rebound.

1. Select the **Pause** tab. It lists stock and mod tabs in order, including hidden registrations.
2. Select a row to see the owner, id, caption, active state and footer actions. Each action shows
   its shortcut, visibility and enabled state. Selecting a row leaves the game on the current page.
3. Use **Jump** to switch to a visible tab. The inspector closes when the game accepts the jump.
   If a turn is still in progress or the mod reloaded, let the list refresh and select the target again.
   If a replacement layout lacks the required panes, **Jump** is disabled for all tabs. The inspector
   marks affected mod tabs **Unavailable** and still shows their registered footer actions.
4. A page placed `{ after: "map" }` is not listed: it is the Minus menu's (see
   [A page in the Minus menu](#a-page-in-the-minus-menu)).

Using F8 requires no additional permissions for the mod being tested. Check the actual animations,
sounds, pointer targets and display settings in the game.

| Try | Check |
|---|---|
| 4:3 and 16:10 | The header, frame, footer and pointer targets stay inside the fitted menu. On 4:3 the Equipment preview stays inside the menu during fades. |
| Ultrawide menus set to Centred and Extended, then change HUD layout | The strip clears the pause hearts, highlights follow their labels and the body uses the available width. |
| Several short and long tabs | Try both ends, close and reopen, then jump across several tabs. Check the labels, fades and stock 3D previews in both directions. |
| Back alone, then enough actions to wrap | Back stays at bottom right. Click and confirm actions in each row. Covered body controls stay inactive. |

## How the game side does it

### Registered pages

`game/crates/game-core/src/menus/pause_pages` keeps the tab order shared by the
header and navigation. The strip measures the visible parchment in the stock tab
row’s local coordinates. It reuses native caption panes for the visible mod tabs,
all under one pane that inherits the stock row’s position, scale and fade. The same
layout places the shoulder prompts, faded labels and mouse targets. With no added
pages the original tab layout stays in place.

The carousel draws one body at a time and hands off from the outgoing page to the
incoming page during the turn. The UI routes input to the active registration, so a
new page can reuse a released id without receiving the old page's pending clicks.
If a replacement layout lacks the required carousel panes, the menu uses the stock
tabs and controls until the panes are available again. Registrations stay intact.

The Minus menu shares the pause menu's overlay, its field `+0x354` naming the page shown (Key Items 10, Threads of
Time 0, and the Map: the overworld's 3, a dungeon's 17, the overworld's opened from a dungeon 2, nothing to show yet
19). Its mod pages follow the Map: the game stays on the Map underneath, its picture hidden (the map
screen's `MapMenu_00` root pane), while the registry routes the controller to the mod page and the header adds the tabs
after the game's three, in the Minus menu's own caption look. Turning back to the Map shows it again. Closed on a
mod page, the menu opens on that page the next time. The pause
menu's own values of `+0x354` are others (Collection 7, Equipment 4, Items 5, System 8), so the overlay is the Minus
menu's only while it holds one of these. The menu is closed once its overlay has stopped for 100 ms after Back,
Minus or Plus went to the game; with a mod page shown and nothing sent to close it, a longer gap is a hitch, and the
page keeps the controller for up to a second.

The shared tab highlight, page motion and backdrop clipping work with Widescreen switched off.
The Widescreen system mod fits the native pause graphics to narrower pictures.
At 4:3 it also masks the Equipment preview above and below the fitted menu. These
adjustments happen outside the body mount and need no per-page settings.

### System buttons

`game/crates/game-core/src/pause_buttons` uses the five `pauseButtons.*` sites in
`game/sites/sites.toml` and the shared `menu.update` site.

- The page draws the panes its layout has, so two hidden panes are added to `PaSystemMenu_00` in memory, as the game
  reads it. No game file is written, the Button prompts' archive and a mod's layout files are left as they are, and a
  layout that is not the one known is left alone: the log says so, and the buttons are not shown
  (`addButton` still succeeds).
- As the System page makes its own five buttons, one is made on each taken slot, and its pane shown.
- While the cursor is on one, the host keeps A from the game and counts its presses, each for its button
  (`hos_pad_menu_button`, `host/pad_mods.c`).
- The game starts and stops the glow's pulse, a button's `CursorLoop` animation, only for its own five buttons, so
  `pauseButtons.state` does it for a mod's as the cursor comes and goes.
- A press's click is made at the entry of the pause screen's update (`menu.update`), in the frame the press is read:
  the button's `Decide` animation, and the UI sound with the suffix `_decide` under the Options button's control, so it
  sounds like Options. The press is read there, once. When `Decide` has ended the button plays `Select` again (or
  `UnSelect`, if the cursor has left it) and the press is given to the mod.
