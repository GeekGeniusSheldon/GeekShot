# Discord status (`system/discord`)

A script system mod: the player's Discord status. Its guide is
[docs/modding/system-mods.md](../../../docs/modding/system-mods.md#the-discord-status).

**`discord_status` has no menu row and no place.** The mod is switched in the Mods tab (`profile.json`), and the mod
does not read a player's old `discord_status=` line; the game does, once at the start: while `profile.json` has no
switch saved for `system/discord`, `discord_status=0` starts the mod off until the player turns it on in the Mods tab
(`game/crates/longshot-game/src/runtime.rs`'s `systems_off`; once a switch is saved, it decides).
`game/crates/api/tests/settings_keys.rs` keeps the key retired, never reused.
