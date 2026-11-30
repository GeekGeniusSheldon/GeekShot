# Making this mod with a coding agent

This folder is a Longshot script mod, `{{id}}`, made with `Longshot.exe mod init`. You (the agent) change it with the
person you work for. Read the guide first: `agents.md` in https://git.magicbean.dev/MagicBeanDev/Longshot/src/branch/main/docs/modding, then
`getting-started.md` and `scripting.md` beside it. The API's types are in `types/longshot.d.ts`, written by
`Longshot.exe mod types` (and `Longshot.exe mod init`) from `mod.toml`'s `requires` and settings.

## The loop

Every command is the builder's own, `Longshot.exe mod <command>` (on Linux the builder binary takes the same
commands): nothing else to install, no checkout needed. Each takes the mod's folder, this one by default.

1. `Longshot.exe mod check --types` after each change: mod.toml, the modules compiled with the game's compiler, lint,
   the sites, assets and the permissions the code uses against those declared, and the types with TypeScript 7's tsgo.
   `Longshot.exe mod types` again after a change of `requires` or settings.
2. `Longshot.exe mod test` runs `test/` headless on the game's own engine over a fake game: no game needed. Add a test
   for each thing the mod does. (In a Longshot checkout, `python -I scripts/dev.py game-tests <this folder>` runs them
   in the game.)
3. `Longshot.exe mod run` plays the profile with the mod linked in, in dev mode, and reloads it when a file changes.
   The player turns the mod on and accepts its code in the game.
4. `Longshot.exe mod pack` when the person wants the `.lsmod`.

## The rules

- **No game files leave the PC**, nor anything made from them: no dumps, models, textures, sounds or text of the game in
  this folder's history or anywhere you post. Tests use made-up map names.
- **Never edit a profile's `profile.json` or `trust.json`, or anything in the game folder outside this mod's folder.** The player
  turns mods on, accepts their code and grants their permissions in the game, by their own hand. No tool does it for
  them, and neither do you.
- **Ask before you add a permission**, and never add an unsafe one (`native`, `memory.read`, `memory.write`,
  `hooks.unsafe`) unless the person asks for it by name.
- **Say when a prompt will come.** A new mod's code, a changed mod's code and a new permission each show a question in
  the game that the player answers with their own keys or controller. Tell the person before you reload so they can
  answer it; you cannot.
- **Keep this folder under version control** (`git init` here). The launcher renames a build's folder when it updates
  it, and the mod moves with it.
