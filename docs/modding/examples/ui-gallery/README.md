# UI gallery

Every control and container of the kit (`longshot/ui/kit`, [Mods' UI](../../ui.md#the-kit)) in one window: buttons in
their three variants, a checkbox (a row of its own, and compact in a `Field`), a `Choice`, a `Slider`, two `Keybind`s,
a `TextInput`, a declared setting's `SettingRow`, a `ReorderList`, notes, facts, badges, progress bars in each tone, cards, a `Grid`, a
`Stack`, collapsible `Section`s, `Tabs`, a `Link` to a `SubPage` through `Pages`, and a `HelpLine` showing the help of the control you are at.

Try it with the mouse, the keys and a controller, in each Menu theme (Insert menu, Interface): everything is reached by
the D-pad and the arrows, a `Choice` steps with Left and Right and opens its list with A or a click.

```sh
Longshot.exe mod test docs/modding/examples/ui-gallery
```

Its tests walk the focus over every control (`game.ui.reachable()`), step and pick a `Choice` by the keys and the
pointer, put the `ReorderList` in order by the keys, the pad and its handles, and draw it in each theme
(`game.ui.theme(n)`).
