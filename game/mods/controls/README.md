# Controls (`system/controls`)

A system mod, always on and required: the declarations of the engine's controls settings (#2434).

The controller, mouse and camera settings: the layout preset, button prompts, the camera, vibration and motion controls.

## Settings and keys

Its `mod.toml` declares each setting with its key in `longshot_options.ini` as players' files hold it
(`game/crates/api/tests/settings_keys.rs`'s FROZEN). Besides any mod's fields, Longshot's own area mods say who reads a setting
natively (`"abi"`: the renderer, the host), what it needs of the PC (`"needs"`, `"choiceNeeds"`), the list its choices
continue with (`"choicesFrom"`), how its line is written (`"codec"`, `"first"`) and when its row shows (`"shownIn"`):
[settings.md](../../../docs/modding/settings.md).

## API and permissions

A Rust system mod with no code and no permission. Its settings' effects are the renderer's and the host's, which read
the generated snapshot (`game/settings_abi.h`, made by `schema-gen` from the area mods' `mod.toml`).

## Minimap shortcut

The native part in `src/lib.rs` reads mapped D-pad down before Toggle. A hold of 350 ms updates the profile choice once.
A tap reaches the boots action on release. Losing input cancels queued taps. The shared HUD service applies visibility
on the game thread. A script's temporary `setHudVisibility` request takes precedence without changing the profile.
