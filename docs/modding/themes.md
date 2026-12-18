# Menu themes

A mod can add themes to the **Menu theme** setting (Gameplay tab), beside Modern dark, Classic and Modern blue. A theme
is data only: a name and values for colours, corners and sizes. It runs no code and needs no permission. The example
[midnight-theme](examples/midnight-theme) is a whole one.

A theme gives the [`$` tokens](ui.md#styles) their values, so it changes everything styled by them: the Insert menu and
every mod's UI that follows the theme.

## A theme mod

```toml
# mod.toml
id = "mooki/midnight"
name = "Midnight theme"
version = "1.0.0"
themes = ["themes/midnight.theme.toml"]
```

```toml
# themes/midnight.theme.toml
name = "Midnight"

[colors]
ink = "#dfe6ff"
surface = "#0d1024fa"
focus = "#7d9bff"

[corners]
radius = 6

[sizes]
row = 44
space = [0, 3, 6, 9, 12, 18, 24, 36, 48]
text = { body = 24 }
```

In a menu language whose words are long (German, Spanish, French, Italian, Dutch, Polish, Portuguese, Russian), the
engine shows every `$text.*` size, and its own tab, list and title texts, at 0.9 of the theme's, so labels fit their
rows. A size a mod writes as a number is its own.

**What a theme leaves out comes from Modern dark.** To start from a whole theme, copy one of the built-in three, which
are the menu system mod's own files:
[modern-dark](../../game/mods/menu/themes/modern-dark.theme.toml) (every value, each said),
[classic](../../game/mods/menu/themes/classic.theme.toml) and
[modern-blue](../../game/mods/menu/themes/modern-blue.theme.toml).

`themes` lists at most 8 files, each `<id>.theme.toml` (the id 1 to 48 of `a-z`, `0-9`, `.`, `_`, `-`) by its path in
the mod's folder. The mods give at most 32 themes in all. The setting keeps a mod's theme as `<mod id>:<theme id>`
(`menu_theme = "mooki/midnight:midnight"` in `settings.toml`), so renaming the file loses the player's choice and
renaming `name` does not. While its mod is off the menu shows Modern dark and the choice is kept.

A mod you copy into `mods` starts off, as any mod does: switch it on in the Mods tab. A mod of themes alone needs no
restart: copied in while the game runs it is listed in the Mods tab, switched on or off its themes join or leave the
setting at once, and removed they leave with it ([mods added and removed](dev.md#mods-added-and-removed)). A mod that
also brings something a start makes (game files, textures, code) waits for the next start.

## The file

| Key | What it is |
|---|---|
| `name` | The theme's name on the setting, 1 to 48 bytes, one line. Needed. Not translated |
| `[colors]` | `"#rrggbb"`, `"#rrggbbaa"` (sRGB, the last two the opacity) or `"transparent"`, by the token's name |
| `[corners]` | `radius`, `small`, `tab`, `card`, `pill`: virtual px (of a 1920 x 1080 screen), 0 to 999 |
| `[sizes]` | `row` (a control's row, 32 to 96), `tab` (a header tab's height, 36 to 96), `icon` (12 to 48), `space` (all nine of `$space.0` to `$space.8`, each 0 to 96), `text` (`small`, `body`, `large`, `title`, 12 to 48) |

The colours: `ink`, `inkBright`, `muted`, `accent`, `accentInk`, `danger`, `warn`, `good`, `surface`, `surfaceRaised`,
`surfaceSunken`, `border`, `focus`, `shade`, `selected`, `hover`, `backdrop`, `backdropGlow`, `wordmark`, `card`,
`cardCompact`, `sand`, `sandInk`, `tab`, `tabHover`, `active`,
`rowAlt`, `shadow`. A theme that leaves out `active` or `rowAlt` gets its own `surfaceRaised` or `surface` there. The Insert menu's panel is `card` (`cardCompact` when the
menu is compact): a theme that changes `surface` usually changes those too.

A file with a key or a value that is not a theme's is refused whole, with why, in the log and by
`Longshot.exe mod check`.

## Seeing changes as you make them

Save the file while the game runs and the menu is drawn with the new values, row height and spacing too:

- your mod as a folder in the profile's `mods/`: with [hot reload](dev.md) on, as it is for every player. No script is
  reloaded for a theme file;
- the built-in themes, in a checkout: start the game with `HOS_SYSTEM_MODS_DIR=<checkout>/game/mods`
  ([system mods](system-mods.md#working-on-a-system-mod-hos_system_mods_dir)).

A save that does not read keeps the values from the one before, and the log says why. A new `themes` entry in
`mod.toml` takes a start of the game, as any change of the manifest does.

## What a theme cannot change

- **Permission prompts and warnings** (a mod's permissions and their risks, a code warning and its Accept) are drawn in
  the built-in Modern dark whatever the theme, so no theme can hide them. A mod's own warnings can be too, with the
  kit's [`BuiltinTheme`](ui.md#the-built-in-theme).
- The start-up screen is drawn in Modern dark while a mod's theme is chosen.
- Fonts and images: not themed.

## The way back from a theme that cannot be read

With a mod's theme chosen and the Insert menu open, **F10** sets the Menu theme back to Modern dark. On a controller,
press **Y** (the compact menu's button) five times within three seconds; the compact menu's key does the same. Starting
[without mods](system-mods.md#on-off-and-required) also shows Modern dark, and keeps the choice for the next start.

## Testing

[`mod test`](testing.md)'s `game.ui.theme(n)` draws in a theme: 0, 1 and 2 the built-in ones, 3 on the tested mod's
own, in its manifest's order.
