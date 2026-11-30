# Mods' UI

`longshot/ui` is the mods' UI: components, hooks and a reconciler in the mod's own script, over a small set of
**primitives** whose layout (taffy), text (parley: complex scripts, bidirectional text, emoji), focus and drawing the
game does in Rust, styled by **interned styles** with **states** and the player's **theme tokens**, with a **kit** of
ready controls written in TypeScript over them. Its modules are `longshot/ui`, `longshot/ui/jsx-runtime` and
`longshot/ui/kit`. How it works inside, and its wire format, are [game/DESIGN.md](../../game/DESIGN.md)'s "The mods' UI
in Rust"; the renderer's side is [docs/dev/reference/ui-draw-list.md](../dev/reference/ui-draw-list.md).

## A first HUD and window

`tsconfig.json` as [the guide's](scripting.md#typescript-settings), with `"jsxImportSource": "longshot/ui"` (the
game compiles every `.tsx` the same way whatever it says; the line is for the type checker):

```tsx
import { Box, Text, Window, mount, styles, useGame } from "longshot/ui";
import { Button, Card, Row, Progress } from "longshot/ui/kit";
import player from "longshot/player";

const s = styles({
  hud: { padding: "$space.3", gap: "$space.2", background: "$shade", borderRadius: "$radius" },
  hearts: { color: "$danger", fontSize: "$text.large", fontWeight: "bold" },
});

function Hearts() {
  const life = useGame(() => player.state()?.life ?? 0);
  return (
    <Box style={s.hud}>
      <Text style={s.hearts}>{life / 4} hearts</Text>
      <Progress value={life} max={80} />
    </Box>
  );
}
mount(<Hearts />, { surface: "hud", region: "top-left" });

const tools = mount(
  <Window title="Tools" width={600}>
    <Card>
      <Row justify="end"><Button onPress={() => tools.close()}>Close</Button></Row>
    </Card>
  </Window>,
);
```

A HUD root, the settings page and any root that is not a `Window` or a `World` say their surface in `mount()`'s options
(`surface: "hud"`, `"settings"`, `"slot"`); a `Window` is a window unless it says `"debug"` (a
[debug page](#a-debug-page)), and a `World` goes on the world. A HUD root's options: `region`, `id` and `title`
(its name and label in the Mods tab's HUD layout, where the player may move it to another region or hide it), `anchor`
and `margin`, `hideWithGame`. A slot's: `mod` and `name` (the slot's owner and its name). Permissions are
`longshot/ui`'s: `ui.hud`, `ui.window`, `ui.settings`, and `gfx.world` for a `World`.

## The primitives

| Primitive | What it is |
|---|---|
| `Box` | a flex (or grid) container; everything a box looks like is its style |
| `Text` | text (its children), shaped by the game: complex scripts, bidirectional text, emoji; `maxLines` cuts it with an ellipsis |
| `Image`, `Icon` | a PNG of the mod's folder (`src`, `fit`, `tint`); a built-in icon (`name`) in the text's colour and size, or the game's picture of an item (`item`: `"Item_Bomb"`), `tint` either's |
| `Pressable` | what the focus reaches and the player presses (`onPress`), with any children; its states are its styles' |
| `List` | a virtualised list: `items` (or `count`), `itemSize`, `render(item, index)`, `keyOf`, `selected`, `onPress`, `onChange`, `onRange` |
| `Slider`, `Choice`, `Keybind`, `TextInput` | the inputs: controlled (`value`, `onChange`), each with `disabled`, `label`, `help`, `focusKey`, `autoFocus`, `onFocus`, `onBlur`, `onReset` |
| `Scroll` | its children scrolled (`axis`: `"block"`, `"inline"`, `"both"`; `follow: "end"` for a log) |
| `Canvas` | free drawing, `onDraw(d)` as [below](#free-drawing-canvas), its colours tokens too (`"$accent"`) |
| `ButtonPrompt` | the player's controller's glyph for an action, or a key cap (`action`, `keyName`) |
| `Window` | a window: `title`, `x`, `y`, `width`, `height`, `resizable`, `dock` (`"top"`, `"bottom"`, `"start"`, `"end"`), `passInput`, `closeOn`, `onClose`, `onMove`, `onResize` |
| `Tabs` | `titles` and its panels as children, the `selected` one shown (`onChange`; without `selected` it keeps its own) |
| `World` | a label over a point of the world: `at` (a point, or an actor the game follows), `offset`, `maxDistance`, `fade`, `occlude` (`"hide"`, `"fade"`, `"none"`, `"depth"`: drawn in the scene), `metres`; display only |
| `Slot` | a place other mods fill by its `name` (`mount(el, { surface: "slot", mod, name })`), as tall as they are; their controls join its window's focus |
| `ModPage` | another mod's settings page drawn in its place (`of`: its id), with its own events |
| `Compare` | a before and after split: its two children over each other, each on its side of a divider the player drags (`value`, 0 to 1, `onChange`; Left and Right while it has the focus) |

A `Slider` shows its value at its end: its own text of the step (`options`: `"Native"`, `"Auto"`) or the number and its
`unit`. A `Window` with `fullscreen` fills the screen and is never dragged. A `Scroll` keeps its `selected` child (an
index) in view, and a `Scroll` or a `List` with `follow: "end"` stays at its end until the player scrolls back from it.

The game does the behaviour of each in Rust: hovering and pressing, dragging a slider or a window, typing into a text
field (with the IME's composition), scrolling, the focus. The mod hears what the player did as events, and the values shown are the mod's.

## Styles

`styles({...})` makes styles once and gives their ids; a node's `style` names one, or a list (later ones win), or
gives a plain object, which is interned the same way the first time it is seen:

```tsx
const s = styles({
  item: {
    flexDirection: "row", gap: "$space.2", padding: { left: "$space.4", right: "$space.4" },
    minSize: { height: "$row" }, borderRadius: "$radius", border: 2, borderColor: "#00000000",
    hover: { background: "$selected" },
    focus: { borderColor: "$focus" },
    press: { background: "$accent", color: "$accentInk" },
    selected: { fontWeight: "bold" },
    disabled: { opacity: 0.45 },
  },
});
<Pressable style={[s.item, done && { color: "$muted" }]} selected={chosen} onPress={pick}>...</Pressable>
```

- **States.** `hover`, `focus`, `press`, `selected` and `disabled` are blocks of properties that apply, in that order
  over the base, while the node is in that state: a `Pressable`'s own, or for anything inside one, its nearest
  `Pressable`'s (a `Text` in a button turns the button's pressed colour). Nothing runs in the mod for them: the game
  resolves them as the player moves.
- **Interned.** Each distinct definition is one id, sent to the game once with the first node that names it. Those of
  `styles()` are kept for the run; a plain object given as a `style` is counted by the nodes that name it, and let go
  (the game told, at the end of the frame's batch) once none does. A mod holds 4,096 at a time: make the lasting ones
  with `styles()` at the top of a module, and give widgets their changing numbers as props (`value`) rather than a new
  style each frame, which costs a definition sent and resolved each time.
- **Tokens.** A colour is `"#rrggbb"`, `"#rrggbbaa"` or a theme token: `$ink`, `$inkBright`, `$muted`, `$accent`,
  `$accentInk`, `$danger`, `$warn`, `$good`, `$surface`, `$surfaceRaised`, `$surfaceSunken`, `$border`, `$focus`, `$shade`, `$selected`,
  `$hover`, `$backdrop`, `$backdropGlow`, `$wordmark` (the last three the start-up screen's). A length is virtual px of
  the 1920 x 1080 screen, `"n%"`, `"auto"` or a size token: `$text.small`, `$text.body`, `$text.large`, `$text.title`,
  `$space.0` to `$space.8`, `$radius`, `$radius.pill` (round ends in Modern dark, square in Classic), `$row`. Tokens are
  sent as tokens and resolved by the game against the theme the player chose (the Menu theme: Modern dark or Classic),
  so a mod styled by tokens follows it, and a theme change costs the mod nothing.
- **The keys are the libraries' own.** A resolved style is taffy's `Style` (the layout), parley's text properties and a
  small visual of UI's (fill, border colour, corners, shadow, opacity); each key is one of those fields by its own name,
  camelCase, so what taffy's and parley's documentation say of a field holds here. The sides (`padding`, `margin`,
  `inset`, `border`) are physical: one length, or `{ left, right, top, bottom }`, a side left out keeping what it had;
  sizes (`size`, `minSize`, `maxSize`, `gap`) one length or `{ width, height }`. `direction: "rtl"` (inherited) runs a
  row from the right, puts `start` alignment on the right and lays Arabic or Hebrew out as it should. A CSS name is
  refused with UI's (`width` is `size: { width }`, `borderWidth` is `border`).

The properties, by what they are part of (their values and ranges are [the wire format's](../../game/DESIGN.md),
game/DESIGN.md, "Styles"; the types say each):

- **taffy's layout**: `display`, `boxSizing`, `position`, `direction`, `overflow`, `inset`, `margin`, `padding`,
  `border`, `size`, `minSize`, `maxSize`, `aspectRatio`, `alignItems`, `alignSelf`, `justifyItems`, `justifySelf`,
  `alignContent`, `justifyContent`, `gap`, `flexDirection`, `flexWrap`, `flexBasis`, `flexGrow`, `flexShrink`,
  `gridTemplateRows`, `gridTemplateColumns`, `gridAutoFlow`, `gridRow`, `gridColumn`. A `Box` runs its children
  across (taffy's and CSS's `row`); a `Window`'s and a `Scroll`'s run down unless their style gives `flexDirection`;
- **parley's text** (inherited): `color`, `fontSize`, `fontWeight`, `fontStyle`, `lineHeight`, `letterSpacing`,
  `wordSpacing`, `textAlign`, `textWrapMode`;
- **the visual**: `background`, `borderColor`, `borderRadius` (one length, or `{ topLeft, topRight, bottomRight,
  bottomLeft }`), `boxShadow` (`{ x, y, blur, spread, color }`), `radialGradient` (`{ x, y, radius, color }`: a soft
  light, `color` at `x`, `y` of the box, fractions, fading to the box's `background` `radius` virtual px away; the game
  dithers it, so it shows no bands, where a large `boxShadow` blur does), `opacity`, `accent`, `translate` (`{ x, y }`)
  and `scale`, which move and scale the node as painted, its children with it, keeping its place in the layout;
- **animation** ([below](#animation)): `transition`, `enter`, `exit`.

## Animation

The game animates a style, as CSS does, with no script running a frame of it: a `transition` eases a property from the
value shown to its new one when the node's style changes (a state such as `hover`, a style named or let go of, the
theme), `enter` plays as a node first shows, and `exit` as a HUD root or a window goes.

```tsx
const s = styles({
  toast: {
    background: "$surfaceRaised", padding: "$space.4", borderRadius: "$radius",
    transition: { background: 0.2, scale: { duration: 0.15, easing: "ease-out" } },
    hover: { background: "$selected", scale: 1.05 },
    enter: { opacity: 0, translate: { y: -24 }, duration: 0.3, easing: "ease-out" },
    exit: { opacity: 0, duration: 1 },
  },
});
mount(<Box style={s.toast}><Text>Saved</Text></Box>, { surface: "hud", region: "top", for: 3 });
```

- **`transition`**: seconds for every property, or each property's (and `all`'s) seconds or `{ duration, delay,
  easing }` (at most 60 seconds). The properties that animate: `opacity`, `background`, `color`, `borderColor`,
  `translate`, `scale`, and `size` (between two lengths of px: from or to `auto` or a percentage it changes at once).
  A change halfway eases on from where it is. A state's block gives its own (`hover: { transition: ... }`), merged
  over the base's property by property. A node's `color` eases on the node that sets it (a `Text`); its children
  inherit it as laid out.
- **`enter`** and **`exit`**: `{ opacity, translate, scale, duration, delay, easing }`. Their values are their own:
  a multiple of the node's opacity and scale and a move from its place, each one value (an enter's start, an exit's
  end; the other is none) or `[from, to]`. An enter plays when the node first shows with it (mounted, or inserted into
  a tree shown). An exit is a mounted root's (a HUD root's or a window's): `unmount()`, `close()` or its time running
  out takes it from the mod's tree at once, and the player sees it leave; a mod turned off goes at once.
- **Easing**: CSS's names: `"linear"`, `"ease"` (the default), `"ease-in"`, `"ease-out"`, `"ease-in-out"`,
  `"step-start"`, `"step-end"`, `"cubic-bezier(x1, y1, x2, y2)"`, `"steps(n)"` or `"steps(n, start)"`.
- **`mount(element, { for: seconds })`** shows a root for that long, then unmounts it, its exit playing: its handle's
  `isMounted` turns false. A `unmount()` before then plays it too.
- **Cost.** A node animating is painted again each frame with the values of the moment, by the game: no style is made
  or resolved for a step and nothing is sent. A `size` animating is laid out again too. Animate the painted properties
  where you can; an idle tree costs nothing, as before.
- **Testing.** In `mod test` the clock is the fake game's frames' (`frames(n, { dt })`): `game.ui.look(node)` gives
  its `opacity`, `translate` and `scale` at that moment, a root leaving included (`leaving: true`).

## The kit

`longshot/ui/kit` is TypeScript Longshot ships, each control a composition of the primitives and `styles()` a mod
could write itself: `Row`, `Column`, `Stack` (its first child in the flow, the rest over it), `Grid` (`columns`),
`Spacer`, `Divider`, `Section` (`title`), `Card`, `Badge` (`tone`), `Progress`, `Button`, `Toggle`, `Field` (a label and
a control in the menu's row) and `SettingRow` (one of the mod's [declared settings](settings.md) as its standard row,
bound to its value). The containers take `gap`, `padding`, `align`, `justify`, `wrap` and `grow` as props; every control
takes a `style` given after its own, so a mod restyles one without copying it. The game compiles the kit the first time a
mod imports it in a run, as it compiles a mod's own TSX.

## A big tree over a few frames

The reconciler renders until the mod's script has run 1 ms of CPU in the frame (every callback of the frame counted, as
the 2 ms warning counts them). A component still to render past that (one made, or one given new
props) renders at the next frame, what it showed staying till then: a page of a few hundred nodes built whole, or a
big tree drawn again, takes a few frames, and the frame stays under the 2 ms warning (the batch is committed after
the render). Each frame renders at least one component, so it always gets there. To show the top of a
page first, put it first: components render in the order they appear. Under `mod test`'s fake game a frame renders 24
components at most instead, the same on every PC: a test waits for a page drawn whole until `game.ui.pending` is false
(testing.md), not a count of frames.

A component is drawn again only when its own state or a hook of its changed, or its props did. Props are compared by
their parts: each the same value, two arrays whose items are, or two elements of one type and key whose props are (a
few levels down). So a parent drawn again that gives a child `<Line style={[s.small, s.muted]}>{text}</Line>` with the
same text leaves that child alone, its whole subtree too; a function made in the render (`onPress={() => ...}`) or a new
object is new each time, and draws its component again (make it once, at the module's top or with `useMemo`, where that
matters). A frame where nothing changed renders nothing and sends nothing: an idle UI costs nothing. A value read again
on a timer and kept in state keeps its unchanged parts with `share(before, now)` (useHost does that itself), so the
components given them are not drawn again.

## Lists: only the rows that show

```tsx
<List items={log} itemSize={44} keyOf={(e) => e.id} render={(e) => <Text>{e.text}</Text>} selected={at}
  onChange={(i) => setAt(i)} style={{ size: { height: 600 } }} />
```

Every row is `itemSize` virtual px along the list, so the game knows where each is without making it: it says which
rows show (with some to spare) as the list scrolls, and the `List` renders those alone. Ten thousand rows cost the
twenty that show, in the mod's script and in the game. Each row is a component of its own (it may use hooks). Up and
Down walk the list row by row, past its view too, which scrolls the row reached into it.

## Measuring

`measure(text, style?)` is a text's size as the game lays it out, `{ width, height }` in virtual px: its fonts, its
shaping (a ligature, an Arabic word's joined letters), its line height, one line a line of the text. `onLayout` on any
node gives its laid-out size, from the game's own layout, when it changes. A `Canvas`'s `d.measure` is the same
measure.

## The focus: the controller's navigation

There is one focus model, the Insert menu's: the arrows and the D-pad move the focus to the nearest control that way on
the screen (a `List` row by row), Enter and A press, Left and Right change a `Slider` or a `Choice`, the shoulders and
PageUp and PageDown switch a window's `Tabs`, Back closes what is open inside before the window. The mouse hovers and
clicks; typing goes to the text field with the focus. A mod hints with `focusKey` and `autoFocus`; it cannot break the
order, which is the layout's.

## Testing it: game.ui

`Longshot.exe mod test` runs UI headless with the game's own layout and text, so a test reads real sizes:

| `game.ui.` | Does |
|---|---|
| `tree()` | the mod's mounted roots as the game has them: each `{ mod, root, surface, closed, node }`, a node `{ id, kind, text, value, children }` (`text` a Text's, `value` an input's) |
| `layout(target)` | a node's laid-out box (`{ x, y, width, height }`, virtual px): what its `onLayout` hears |
| `press(target)` | the player presses a `Pressable` (or a kit control) by its text or a query |
| `nav(dir)` | the player's arrow or D-pad (`"up"`, `"down"`, `"left"`, `"right"`): the focus moves as in the game |
| `nodes(surface?)`, `find(query)`, `findAll(query)`, `query(query)`, `text(node?)` | every node shown (each with its `mod`, `root`, `surface` and `parent`), those a query matches (a text, a RegExp, or `{ kind, text, focusKey, label, title, name, of, props }`; `within` a node), and the text under a node or of every root |
| `click(target)`, `change(target, value)`, `activate(target)`, `submit(target, text)`, `reset(target)`, `type(text)`, `key(vk)` | the player clicks a node, gives a control a value at once (a Slider's number, a Tabs' tab, a List's row, a TextInput's text), presses it (wherever it is scrolled), submits a field, asks for its default (Delete), types, presses a key |
| `focused()` | `{ window, control }`: the window with the input (its root's id, null: the game has it) and the focused control |
| `look(target)`, `color(text)` | how a node is drawn now (`{ color, background, fontSize, fontWeight, opacity, translate, scale, leaving }`, as its animation has it at this frame) and a colour as the theme draws it, to compare with |
| `windows()`, `window(title)` | the windows open, back to front, each `{ mod, root, title, open, focused, x, y, width, height }` (target px), and one by its title (open or closed by the player) |
| `close(window)`, `move(window, dx, dy)`, `resize(window, dx, dy)`, `clickOutside()` | the player presses a window's close box, drags its title bar or its grip, clicks where no window is (the input back to the game) |
| `worlds()` | each World root and where the game placed it this frame (`visible`, `x`, `y`, `depth`, `alpha`, `point`), through the fake camera |
| `canvas(target?)` | a Canvas's draw list as the game keeps it, a command an object (`{ op: "circle", x, y, r, fill, ... }`), its colours as `color()` gives them |
| `image(target?)` | an image as the game has it: `{ src, state, width, height, bytes, why }` (`"ready"`, `"failed"` with the game's reason, `"loading"`) |
| `host(mod, surface?)`, `openDebug(mod?)`, `closeDebug()`, `debugPage()`, `setDebugKey(key)`, `pressDebugKey()` | a page hosted as the Insert menu hosts one (a settings page, its top Tabs' titles on the banner), the player opening and closing the debug page, and the debug page mounted (`{ root, title, open }`) |
| `commits`, `lastBatch` | the batches the mod's UI sent, and the last one's changes (`["text", id, text]`, `["draw", id]`, ...): an idle frame sends none |
| `snapshot()` | the screen drawn by the reference renderer, as PNG bytes: compare against a file of the mod's |

Actions are events the mod gets at its next frame: step a frame after one. [ui-demo](examples/ui-demo) has a test of each.

## Pictures and icons

`<Image src>` shows a **PNG of the mod's own folder** (`"images/badge.png"`: `/` between folders, letters, digits, `.`,
`_` and `-`, no `..`), decoded by the game on a thread of its own: it shows from a frame or two after the first one that
names it, its place a dark cell until then (and when it cannot be read: the log says why). `fit` says how it fills its
box (`"contain"`, the default, `"cover"`, `"fill"`, `"none"`); `tint` multiplies its pixels. Caps: a side at most 2,048
pixels, 4 MiB decoded, a mod's images 16 MiB together and 64 at once.

`<Icon name>` is a **built-in icon** in the text's colour (or `tint`) and size: `heart`, `heart-empty`, `rupee`, the
arrows, `check`, `cross`, `plus`, `minus`, `gear`, `star`, `map-pin`, `info`, `warning`, `clock`, `eye`, `lock`, `bell`,
`home`, `search`, `person`, `flag`, `sword`, `shield`, `key`, `dot`, `circle`, `square`. `<Icon item>` is **the game's
own icon of an item** (`item="Item_Bomb"`, as `items.held()` and `content.read` name it), read from the game's files:
the mod never sees its pixels; tinted only when `tint` is given; it counts among the mod's images.

### A live before and after

`Compare` puts its two children over each other, each shown on its side of a divider the player drags (the mouse, or
Left and Right while it has the focus): `value` 0 (all after) to 1 (all before), `onChange` the player's. For an
output effect of `longshot/gfx`, its value drives the effect's split too (`effect.setSplit`,
[gfx.md](gfx.md#output-effects)).

## Free drawing: Canvas

`<Canvas onDraw>` is a node like any other, its size its style's, and `onDraw(d)` draws in it in its own virtual px
from its top-left (what passes its box is cut): `d.rect`, `d.line`, `d.circle`, `d.path`, `d.text`, `d.image`, `d.clip`
and `d.measure`, colours `"#rrggbb"`, `"#rrggbbaa"` or tokens (`"$accent"`). The game makes its paths triangles
(lyon), anti-aliased. `onDraw` runs when the Canvas renders, and its list is sent only when it changed, so a still
canvas costs nothing a frame. `onPointer(e)` hears the mouse over it while its window has the input (`e.kind`:
`"move"`, `"down"`, `"up"`, `"leave"`; `e.x`, `e.y` its own virtual px). Caps: 10,000 commands a canvas, 20,000 a mod's
canvases together, 1,024 points a path.

## Surfaces: mount()

```ts
mount(element, options?): Mounted
```

| Surface | Root | Notes |
|---|---|---|
| `"hud"` | any node | over the game, under the Insert menu, in a cell of the screen's 3x3 grid (`region`), `anchor` across it, `margin` from the edges; hidden with the game's HUD unless `hideWithGame: false`; never takes input; 8 a mod |
| `"world"` | a `World` | over a point of the world ([below](#world-labels-over-the-world)); 64 a mod |
| `"window"` | a `Window` | floating (or `fullscreen`), with a title bar the game draws; input only while it has the focus ([below](#windows-and-the-games-input)); 4 a mod |
| `"settings"` | any node | the mod's page, which the host lays into its place: the Insert menu's body is `system/menu`'s, a mod's page in the Mods tab is a `ModPage` of it; one a mod |
| `"debug"` | a `Window` | the mod's debug page ([below](#a-debug-page)); one a mod |
| `"slot"` | any node | into another mod's (or its own) `Slot`: `{ mod, name }` ([below](#slots-mods-ui-together)) |

Each needs its permission in `mod.toml`: `ui.hud` for the HUD, `gfx.world` for a World, `ui.window` for a window,
`ui.settings` for a settings or debug page, and any of the three for a slot; without it `mount()` throws
`PermissionError`. The handle: `update(element)`, `unmount()` (and `[Symbol.dispose]`), and for a window `open()`,
`close()` and `isOpen` (a window starts closed: `mount(el, { open: true })` opens it at once). `{ for: seconds }`
unmounts it after that long, playing its exit ([Animation](#animation)). Mount from the top of
the module, a handler or an effect, not while a component renders.

`<SettingRow id>` of the kit places one of the mod's declared settings on a page as its standard row, bound to it.

### A debug page

A `Window` mounted on `"debug"` is a page of the mod's own for what it shows while you test it. The player opens it:
the Mods tab's **Open debug page** line (the menu closes) or its key (the mod's Open debug page key, once set), in
play. The game lays it in the middle of the picture with the input, and the Window hears `onOpen` and `onClose`; Esc,
its close box or its key again closes it. Render its contents only while it is open (a state set in `onOpen`), so a
closed page costs nothing a frame.

### The HUD with the game's

A HUD root hides while the game hides its own HUD (a cutscene, a movie) and shows with it again, unless it is mounted
with `hideWithGame: false` (a speedrun timer). A mod's own `hideGameHud()` does not hide the mods' HUD. World roots
hide with it too; windows do not.

### The player's HUD layout

The player can move each HUD root to another region, or hide it, on the Mods tab's **HUD layout** page. The place is kept
with the mod by the root's `id` (else its place among the mod's HUD roots, `#1` the first mounted), and applied as the UI
is drawn; the mod's tree is not told. Give each root an `id` and a `title` so the page names it:

```tsx
mount(<Tracker />, { surface: "hud", id: "tracker", title: "Item tracker", region: "top-right" });
```

### Windows and the game's input

A window open on the screen does not take the game's input. It **has the focus** only when the player clicks it, or its
mod mounted it with `focus: true` (keep that for a window the player asked for that moment). While it has the focus the
game gets none of the player's input: the arrows and the D-pad move between its controls, Enter and A press, PageUp,
PageDown and the shoulders switch its `Tabs`, Esc and B close it (what is open inside first: a field being typed into, a
`Keybind` waiting). `passInput` leaves the game its keys and controller (a strip over the live game). `closeOn` names one of the mod's own [actions](input.md) (a keybind setting's id; the host refuses any other): pressed while the window has the focus, it closes the window and does nothing else, so the key that opens a window closes it too. The player drags a
window by its title bar and, when `resizable`, resizes it; `onMove` and `onResize` tell the mod, and its `x`, `y`,
`width` and `height` props win again when they change. A `fullscreen` window fills the screen and is never dragged.
The player closing a window always closes it: `isOpen` turns false and `onClose` hears it after, as a notice.

## World: labels over the world

```tsx
<World at={actor} offset={{ x: 0, y: 1.6, z: 0 }} maxDistance={20} occlude="fade">
  <Text style={s.name}>{name}</Text>
</World>
```

mounted with `mount(el)` (its surface is the world): its children are drawn centred above where `at` is on the screen
this frame, the same size at any distance (or `metres` high in the world, smaller the farther it is). `at` is a point
(`{ x, y, z }`, metres) or an actor (its handle, a snapshot or event of it, or its key), which the game follows each
frame with no script running (`actors.read`); `offset` is metres from it. It shows within `maxDistance` metres of the
camera (30) and fades over its last `fade` metres (a fifth of it); it hides behind the camera, off the picture, beyond
`maxDistance` or with its actor gone. Display only: it never takes input.

**Behind the scene** (`occlude`): `"hide"` (the default) hides it when the scene's depth at its point is in front of
it, `"fade"` dims it, `"none"` draws it anyway; tested at its point a frame or two late, eased over about 0.1 s.

### In the scene: occlude="depth"

`"depth"` draws it **in the scene** instead: into a cell of the world layer's labels' atlas, then as a quad of the scene
at its point, each pixel tested against the scene's own depth, so a wall in front cuts it edge by edge in the same frame.
When the atlas has no room, it is drawn over the picture as `"hide"` (the log says so, once).

### What a game run must confirm

Game-free tests check the placing, the groups and the caps; only the game shows a label against the real scene: that
it sits above its actor at any distance, fades at `maxDistance`, hides behind a wall (`"hide"`), dims (`"fade"`), and is
cut by a pillar in front (`"depth"`), at 16:9 and on an ultrawide.

## Slots: mods' UI together

A `Slot` is a place other mods (and this one) fill: `<Slot name="sidebar" />` in the owner's tree, and
`mount(el, { surface: "slot", mod: "owner/mod", name: "sidebar" })` in theirs. The slot is as wide as its parent gives
it and as tall as what fills it; each filler is laid out in its width and drawn in its place, its controls in the
owner's window's focus, its events the filler's own. `<ModPage of="some/mod" />` is a slot that mod's settings page fills
(the Mods tab's page of a mod that draws its own).

## Hooks

`useState`, `useReducer`, `useRef`, `memo`, `useMemo` and `useEffect` work as React's. `useGame(selector, isEqual?)`
reads the game once a frame and renders again only when the value changed (shallow by default);
`useSetting(id)` is a declared setting and its setter; `useEvent(event, fn)` subscribes for the component's life;
`useHost(read, events, deps?)` is `read()`'s value, read again at the next frame once one of `events` fired (a
module's `changed`) or `deps` changed, once however many, never polled (until then the value read before, but
`undefined` once `deps` changed: never the old deps' value, and the read kept out of that render): what did not change keeps its objects, so a `memo` line given it is not drawn again, and
a read that changed nothing draws nothing;
`useSyncExternalStore(subscribe, getSnapshot)` reads a store of the mod's own in every render, and draws again when
`subscribe`'s callback fires and `getSnapshot()` is then not `Object.is` the value drawn (subscribed after the commit,
again when `subscribe` is another function, unsubscribed at the unmount; `getSnapshot` gives the same value while the
store is unchanged);
`useFrame(fn)` runs each frame (the one hook that costs every frame). Hooks only while a component renders, in the same
order every time.

## Settings store

`longshot/settings-host/store` (TypeScript Longshot ships, for a mod holding `settings.host`, such as the Insert menu)
keeps what `longshot/settings-host` gives, one store a mod, fed by what the game pushes: each row the mod read is
given again by `rowsChanged` when it changes, and `changed` gives the declarations' generation, whether the menu is
open and the status. A new generation forgets the declarations and rows kept (the game forgets what the mod watched).

- `useRow(key)`: a row, drawn again only when that row changes.
- `useDecls(page, lay?, keysOf?)`: a page's declarations, laid out by `lay` (kept with them), read once a generation a
  page: the declarations in one frame, the page's rows (`keysOf`, by default its rows' keys) in one `rows` call the
  next, then drawn; `undefined` until then. `page` null reads nothing.
- `useRows(keys, select)`: `select` of those rows as kept, drawn again only when its result changes (shallowly). After
  a new generation it gives the rows kept from before until the page is read again (a row never read is read then).
- `useStatus()`, `useMenu()`: the status, and `{ generation, menuOpen }`.
- `row(key)`, `decls(...)`, `currentStatus()`: the same outside a component; `keptRow(key)` a row as kept, from the
  generation before too (read only when never read); `showing(keys)` tells the game the page shown is the one of those
  rows (a read of its first, unless the last read told it already): the renderer runs page-bound work, such as the
  microphone test on Audio, by it.
- A row's `useRow` reads it by itself when it was not read with its page (the tune bar's row); while a page's read is
  pending, a line draws the row it had.

