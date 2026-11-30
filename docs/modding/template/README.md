# {{title}}

A Longshot script mod (`{{id}}`), made with `Longshot.exe mod init`. It writes Link's hearts to the log when they change:
change it into your own.

- `src/main.ts`: the mod. The game compiles it as it loads it, and reloads it when a file changes.
- `test/`: its tests, for `Longshot.exe mod test` (headless, on the game's own engine over a fake game; no game needed).
- `types/`: the API's types, written by `Longshot.exe mod types` from `mod.toml`'s `requires` and settings.
- `mod.toml`: its id, version, permissions and settings (the game's [manifest](https://git.magicbean.dev/MagicBeanDev/Longshot/src/branch/main/docs/modding/manifest.md)).

The guides are in Longshot's repository, https://git.magicbean.dev/MagicBeanDev/Longshot/src/branch/main/docs/modding (start with `getting-started.md`). `Longshot.exe mod check
--types`, `test`, `run` and `pack` are the loop.
