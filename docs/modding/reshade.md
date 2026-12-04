# ReShade presets

A mod can add ReShade FX presets to the Insert menu's **Graphics → Post-processing → ReShade preset** row. It needs no
code: a manifest with the `gfx.shader` permission (its shaders run on the player's GPU) and a `reshade/` folder.

```
my-looks/
  mod.toml
  reshade/
    presets/evening.ini
    shaders/Evening.fx
    textures/            PNG images the shaders read, if any
```

```toml
id = "me/my-looks"
name = "My looks"
version = "1.0.0"
api = "0.1"
permissions = ["gfx.shader"]
```

Each INI in `reshade/presets/` is one preset, in the form [players import](../user/reshade-presets.md#import-a-preset),
with the same [supported effects](../user/reshade-presets.md#supported-effects). Shaders and includes resolve inside the
mod's own `reshade/shaders/` and textures inside its `reshade/textures/`: a preset reaches nothing outside its mod, so
ship every file it includes (`ReShade.fxh` too).

These keys of the INI's global section are Longshot's:

| Key | |
|---|---|
| `LongshotName` | the name the menu shows (64 characters at most); with none, the file's name |
| `LongshotOrder` | its place among the mod's presets, lowest first; with none, 1000, and equal ones by file name |
| `LongshotColorSpace` | `SDR` (the default: runs with SDR and Expanded HDR), `LinearHDR` (Native HDR only) or `Any` (its shaders handle both, by `BUFFER_COLOR_SPACE`) |

The player's choice is saved as `<mod id>:<file name without .ini>`, so renaming the file loses it. With the mod off or
gone the row shows Off and the saved choice waits for it.

## Changes while the game runs

Presets are read again with no restart, as [hot reload](dev.md) watches the mods:

- **an edit** of an INI, shader or texture under a folder mod's `reshade/` (or a file added or removed there): the
  list is read again once the folder has been still for 0.3 s, and the preset in use is compiled again. Until the new
  one is ready, or when it does not compile, the effect before stays on screen and the row says why. A development mod
  (`mod run`) is walked every 2 s;
- **a switch** of a mod in the Mods tab or `profile.json`: a mod of presets alone (`gfx.shader` its only permission,
  and no script, files, code or settings; it may add [Menu themes](themes.md)) and a script mod switch at once. A mod whose switch waits for a restart for
  another reason (code, a save folder, a recipe) keeps its presets until then;
- **a mod added or removed** ([as any mod of scripts or presets](dev.md#mods-added-and-removed)): its presets join
  the list once it is on, or leave it.

These show at the next start: a new version of a mod that is there (from the store, or a `.lsmod` changed in place), a
`mod.toml` changed, an added mod that waits for a start, and anything with `HOS_MODS_WATCH=0`.

A mod's `reshade/` holds at most 256 files, 16 MiB a file and 64 MiB in all. When it cannot be read, or grows past
that, while the game runs, the mod's presets stay as they were and the log says why.

A script mod's presets are listed only while the player grants it `gfx.shader`: not while it waits for the grant or
cannot start, and not once the grant is taken back. A mod without a script is asked nothing, as with texture packs.

Longshot's own presets are the system mod [`system/reshade-presets`](../../game/mods/reshade-presets), in this layout.
