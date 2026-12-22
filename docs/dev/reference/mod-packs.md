# Mod packs in the builder

[Player guide](../../user/mod-packs.md) · [Author walkthrough](../../modding/mod-packs.md) ·
[Profiles](profiles.md) · [Mod operations](mod-ops.md)

The builder owns pack validation, installation and updates. A launcher uses the **modpack** builder capability
in `info` to detect support. When absent, leave the ordinary profile available and ask for a newer builder before
starting a pack. An older builder cannot safely select pack saves.

## Commands

Add `--profile DIR` for the containing profile. `--output json` returns the same single document as
`mod`, with `ok`, `command`, `result`, `notes` and on failure `error.code` and `error.text`. Exit codes are 0 for
success, 1 for a failed operation and 2 for usage errors. Play, build and info keep their existing event formats.

| Command after `longshot-builder` | Arguments and result |
|---|---|
| `modpack list` | `result.packs` in folder order. Add `--refresh` for fresh signed listings. Failed refreshes add notes and keep installed packs visible. Includes folder, origin, list, size in bytes, saves, changes, last play and build when known. |
| `modpack search [words]`, `modpack show ID` | Search by text and repeated `--tag TAG`. Restrict with `--source URL`. Show takes a published id and returns one listing. |
| `modpack new --name NAME` | Optional `--icon PNG`, `--from-profile`. Returns the installed row, including the folder to use next. |
| `modpack check FILE` | Read the package, verify bundled content, return manifest fields, presets, uncompressed size and content hash. `--check-index` requires only default-source pins. For the index, `--mod-dir ROOT` supplies `ROOT/owner/name/version/mod.toml` for every pin; a GameBanana pin with none there has no manifest checked and is named in `unchecked`; it still stands in the resolve by its declared id, version and switch, so a mod that depends on it passes. |
| `modpack plan FILE_OR_ID` | Inspect without installing. The result includes the release, permissions, code and unsafe status, added, removed, moved and conflicting ids, missing mods and matching folders. Use `--pack FOLDER` for a specific update. The boolean `update` distinguishes a proposed merge from a new installation. |
| `modpack install FILE_OR_ID` | Use `--copy` for another installation. Pass the preview's `--sha256 HASH` to reject a changed download. IDs may have an exact `@version` suffix. |
| `modpack update FILE_OR_ID --pack FOLDER` | Same id, newer version. Takes `--sha256 HASH` and repeated `--keep ID`. |
| `modpack reset FOLDER` | Put back the installed release's list and presets. Keeps saves. |
| `modpack duplicate FOLDER --name NAME` | A separate editable copy. Include saves only with `--with-saves`. |
| `modpack set FOLDER` | `--version TAG` selects the build, `--start-slot slot_01` selects a save, an empty string clears it. |
| `modpack remove FOLDER --yes` | Delete the pack including its saves. Confirm with the player first. |
| `modpack export FOLDER --id ID --version X.Y.Z --out FILE` | Takes `--name`, `--icon PNG`, `--summary`, `--description`, `--long-description FILE`, `--license`, `--source-code`, `--longshot`, repeated `--author`, `--tag`, `--screenshot`, and switches `--presets`, `--check-index`. |
| `mod --modpack FOLDER COMMAND` | Use the pack's profile with all the ordinary mod operations. The cache and sources are shared. |
| `fits [--modpack FOLDER] --versions TAG,TAG` | Returns `versions`, each with `version`, `fits` and `reason`. Accepts repeated `--version-info FILE`. |
| `version-info --version TAG` | The version, API, features (those a player's game of the supported build has, judged by the game's own rules from its site tables: its hook sites and named locations; no game runs, so Preview features and those only a running game can tell, `net`, `ipc`, `world.cast` and `world.overlap`, are left out), enabled system mod versions (`system_mods`) and game build for a release. Publish the result object as `longshot-version.json`. |
| `info`, `build`, `play` with `--modpack FOLDER` | Inspect, prepare or play that list. The normal play switches including `--safe-start` still apply. |

A version outside the declared range fails immediately. A result of `fits: null` means the builder lacks a
release record, or the record predates system mod versions and a player mod depends on one. Check again with the
target builder. It restores missing source pins from trusted sources before checking the installed pack.
Only the target build supplies `system/` dependencies. The game may record a local switch for a built-in
mod without a pin. Updates keep those switches. Export omits them from the portable mod list.

## Package format

A ZIP with a UTF-8 `modpack.toml` at its root. Unknown manifest and mod fields fail. The following is a complete
manifest for a pack that starts empty. Use the [walkthrough](../../modding/mod-packs.md) to generate a populated one.

```toml
v = 1
id = "me/practice"
name = "Race practice"
version = "1.0.0"
summary = "A clean start for practice."
description = "Add the trackers you like."
longshot = ">= 4.2.0"
authors = ["Me"]
license = "CC0-1.0"
tags = ["practice"]
mods = []
```

Replace `mods = []` with one `[[mods]]` per mod in order. Each requires a valid player mod `id`, exact
`version` and lowercase hexadecimal `sha256`. `on` defaults to true. Omit source fields for Longshot Mods,
pair `repo` (HTTPS URL) with `key` (accepted Ed25519 public key) for another index, or use `bundled` for a
direct `mods/*.lsmod` file. Only a local file may use the last two forms. A pack grants no trust. A client
must ask before adding a source or granting any permissions. Declined sources can leave the install incomplete.

A mod from GameBanana is pinned there, in a published pack as in a local one:

```toml
[[mods]]
id = "mooki/hud"
version = "1.2.0"
sha256 = "<the mod's content hash>"
gamebanana = { mod = 1234, file = 5678 }
```

`mod` and `file` are GameBanana's numbers of the mod and of its file that holds the mod `id` (a file of several mods
holds more). A mod in the emulators' layout at the file's root also needs `name`, the name its `mod.toml` was made
with (`gamebanana = { mod = 1234, file = 5678, name = "Better Sprint" }`): its content hash depends on it. `modpack
export` writes the pin for a mod installed from GameBanana (its origin in `profile.json`, [the mod
ops](mod-ops.md#gamebanana)). An install or update downloads the file, finds the mod `id` in it as `mod gamebanana
install` does (a plan's kept download of that file read, not fetched again; its own download is never kept), and keeps it only when its content hash is
`sha256`, in a folder of that op's own: it is written into the pack's own `mods/<owner>~<name>/`, a manual mod of the
pack whose entry carries its origin (`"gamebanana"`, its `file_name` and `name` empty, its `sha256` the pin's; when
the installed entry's origin names the same mod and file, that origin is carried over, its file name, version, name and
`named` with it, and the pin's content hash), so an export pins it again and `mod gamebanana updates` sees it. GameBanana must be on (`mod gamebanana on`: a client asks
first, as for a source). A file GameBanana no longer offers, one whose mod is other files, or GameBanana off leaves
that mod missing (the plan's row says why in `unavailable`); the rest of the pack installs, as for a release its source
no longer has. The pins an install meant to have and could not get are written down in the pack's `modpack.json`
(`"unavailable"`), and the next update tries them again rather than take their missing entries for the player's
removals; a mod the player removed is never written down, so an outage does not bring it back. An update (or a reset)
whose release keeps the very pin of the release before (its GameBanana mod and file, its content hash) keeps the pack's
copy when it is still the pin's (id, version, content hash), with nothing fetched, and stages it again where the stage
has it not; a pin naming another upload is always checked through GameBanana. A row the player changed and kept
(`--keep`) keeps the player's origin, or none, as the player left it. The files of a pack's GameBanana pins are fetched
before the op takes the profile's and the pack's locks, so a slow download keeps no other edit waiting; under the locks
the op decides again from the pack as it is then, uses the files fetched, and fetches only a pin it could not foresee
(the pack changed in between). Stopping `modpack` stops a download (the command takes no `cancel`); it holds no lock.
A later release that drops the pin removes the folder, unless the player changed its files. `modpack export` pins a
GameBanana mod only while its files have the content hash its origin was checked to have, and refuses it otherwise.

Optional entries are `README.md`, `settings.toml`, `icon.png` and PNG or JPEG files in `media/`.
The release's long description comes from `README.md` (UTF-8 Markdown, up to 64 KiB). The builder returns
its text as `long_description` with the checked package. The short description is a single line up to 1024
bytes. A summary is at most 222 bytes. The name is at most 128 bytes.
Use `icon = "icon.png"` and `screenshots = ["media/1.jpg"]` to name pictures. Only settings declared by the
listed mods can be presets. Use quoted mod ids as TOML table names, as in the [settings file](profiles.md#the-settings-file).
The reader caps non-bundle contents at 16 MiB, bundled files at 512 MiB combined and the expanded contents of
each bundled mod at 512 MiB. Ordinary mods continue to reject nested archives.

The [mod content hash](../../modding/publishing.md#the-content-hash) covers every file in the pack, including the
bytes of bundled packages. The separate signed `longshot-packs.json` and `.sig` use the source's accepted key.
A missing companion file leaves that source's ordinary mods usable. A downloaded pack must match the signed
hash, id, version, range and ordered pins. Source mods use the shared store and hold their pins through cache cleanup.

## Updates and recovery

The installed folder is `modpacks/owner.name/` under the profile, or `modpacks/local.slug/` for a local creation.
Collisions add `-2`, `-3` and so on. The launcher remembers the selection separately. Only a release install has
`release/`. Treat that directory as immutable. Its manifest is the merge base and its settings supply defaults.
The menu sends Reset separately from a value edit. Reset drops the override even without a preset.
A later preset can then take effect.

1. Resolve the proposed list against the previous release and the player's current `profile.json`. Unchanged
   entries follow the release. Local switches survive. Removed mods stay removed unless a dependency needs them.
   An added mod follows the preceding surviving mod. If both lists reorder, the release order wins.
   A conflicting addition stays in the list switched off. Use `--keep ID` for a local pin, to keep a
   required mod removed, or to keep an incompatible addition on. Check `fits` after overriding the defaults.
   The preview gives the proposed list in `resulting_mods` and each release mod's `new_permissions` and
   `code_changed`. Treat `code_unknown` as unverified until the mod files are available. Hook sites count as code.
   If both sides added different versions of one mod, keeping yours retains its file and switch. Accepting the
   release saves displaced manual files under `before-update-N/mods/`. Check `optional_permissions` as well as required permissions. A disabled requirement
   stays off and appears in `unmet_dependencies`. A reset also clears stored settings in all scopes, including individual save slots.
   Gameplay data and other mod storage remain in place. If manual files differ from the release,
   reset saves the previous mods folder under `before-reset-N/mods/`.
2. Show conflicts and ask for decisions before applying. Back up saves before accepting the removal of a mod
   that a save may require. The pack's own `trust.json` remains separate. Trust is checked by the ordinary loader.
3. Stage the release, list and manual files together. A first install becomes visible by renaming a complete
   sibling folder. An update keeps saves and storage in place. A failed replacement attempts to restore the
   previous files, reporting the backup path if restoration fails. A reset uses the verified local release.
   Removal holds the parent profile, save and edit locks while moving the pack out of the list. On Windows
   only the removal handle grants delete sharing. It still excludes readers and writers of the transfer lock.
4. The active pack supplies its own `mods/`, `saves/`, `modstore/` and mod settings. The parent supplies the
   game, licences, graphics, controls, language and environment. The builder sets `LONGSHOT_PROFILE` to that
   parent and `LONGSHOT_MODPACK` to the absolute pack folder for this run. A start without a pack clears the latter.
5. The normal code-mod stamp selects `builds/default` or `builds/<stamp>`. Successful preparation records the
   version and stamp under `build` in `modpack.json`. It leaves the selected version alone until the launcher
   finishes registration or play starts. A successful start records the selected version and UTC play time. Cleaners need to
   collect every profile and pack reference before deleting an unused build.
6. When the loaded mods choose separate saves, the game records the folder name in
   `saves/modstore/active-profile.txt`. The launcher reads slots from `saves/save/.profiles/<name>/save/` for
   that last run. An empty marker means the ordinary pack slots. Never count a `save-work/` copy as a slot.

Use `modpack list` and `info --profile DIR --modpack FOLDER` to check which folder is selected. A pack that
no longer opens after a manual edit should be backed up before repair. Install a separate copy with `--copy`
to compare the release files. Do not replace `saves/` or copy a trust file from another installation.
