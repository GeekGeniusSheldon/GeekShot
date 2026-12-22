# Mods tab (`system/mods-tab`)

Longshot's Mods tab as a system mod: the list of mods, each mod's page, the lines across mods, the cheats folders bring
and the permission prompt, from the loader (`longshot/mods-host`), drawn with the mods' UI in the menu's Mods tab (the
slot `mods` of `system/menu`). docs/dev/reference/settings-declarations.md, The Mods tab system mod. The menu's search
leads here by the event `system/menu:goto` (the same page, The menu's search).

It also tells the player, once, as play begins, that mods of theirs did not load or start, or could not add their
content (one notice, `longshot/ui`'s `notify`; the same page, The notice at the start).

- `src/main.tsx`: the drawing (`longshot/ui` and its kit); `src/view.ts`: the texts and rules it draws by (pure), its
  own words in the menu's language through `longshot/i18n`'s `t`.
- `test/`: its tests, `Longshot.exe mod test game/mods/mods-tab` (also run by `cargo test -p modtool`).
- `types/`: the API's types, written by `Longshot.exe mod types` (not committed).
