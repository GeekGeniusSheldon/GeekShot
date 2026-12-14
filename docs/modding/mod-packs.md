# Making a mod pack

A pack lets two people start with the same mod versions, load order, switches and presets. Each keeps their own
saves and decides which code and permissions to accept. You can also use a private pack for a second playthrough
without changing the mods in your usual profile.

[Play a pack](../user/mod-packs.md) · [Builder commands and file format](../dev/reference/mod-packs.md) ·
[Publish a mod](submitting.md)

## Make a pack and try it in a second profile

The example uses a fresh working directory, two test profiles and the script that comes with
[mod init](tools.md). Use the same builder for every command. On Windows substitute `Longshot.exe` for
`longshot-builder`. No copy of the game is needed until you play.

```sh
longshot-builder mod init ./timer --id me/timer
longshot-builder modpack new --profile ./author --name "Race practice"
longshot-builder mod --profile ./author --modpack local.race-practice add ./timer
longshot-builder mod --profile ./author --modpack local.race-practice installed
longshot-builder modpack export local.race-practice --profile ./author \
  --id me/practice --version 1.0.0 --longshot ">= 4.2.0" \
  --summary "A practice run with a timer" --description "Try this on a fresh save." \
  --out me.practice_1.0.0.lsmodpack
longshot-builder modpack check me.practice_1.0.0.lsmodpack
longshot-builder modpack plan me.practice_1.0.0.lsmodpack --profile ./player
longshot-builder modpack install me.practice_1.0.0.lsmodpack --profile ./player
longshot-builder modpack list --profile ./player
```

Look for `me.practice` in the last command. This is the **installed folder name**, the argument to
`--modpack`. The slash in `me/practice` belongs to the published id. Use the folder reported by the builder
if you made a second copy. The author still edits `local.race-practice`. Exporting leaves it in place.

The starter script logs health. Change its contents to make your own timer. The example bundles it because
you added it from a folder. For a pack you intend to submit, first [publish each mod](submitting.md) and
install its exact version from Longshot Mods into your pack instead.

## Choose what travels

- To start from your usual list, give `new` the path of that profile and add `--from-profile`. You get a copy
  of the list, manual mods and mod settings. No saves or approvals follow it.
- Use the pack's **Mods** page to order and switch mods, or use the ordinary [mod commands](tools.md) with
  `--profile DIR --modpack FOLDER`. Include dependencies in the pack. Test optional combinations by switching
  them on before export. A mod shipped off still needs a valid pin.
- For an icon, pass `--icon my-icon.png` to `new`. Use a square PNG. Add a picture with
  `--screenshot picture.jpg` at export, repeated for more pictures. Use only artwork you may distribute.
- To share your settings choices, add `--presets` at export. Inspect the `presets` in the check result before
  sharing, especially free text. Leave out anything personal. Never include game files, saves, keys, compiled
  programs or anything made from the game. Only bundle a mod if its licence allows sharing it.
- A mod you installed from GameBanana travels as a pin to its file there, not as a bundle: the player's builder
  downloads it and checks it is the same files. Keep that file up on GameBanana while the pack uses it; a file
  archived or removed leaves that mod missing from new installs.
- Use `--check-index` with `export` or `check` to reject bundles and outside sources. Passing the local format
  check alone cannot establish ownership, availability, withdrawal or compatibility with all published releases.
  The index checks those separately.

## Set up the listing

Choose a name and square icon that will identify the pack across releases. To use a different public
name or icon from your local draft, add `--name "Race practice" --icon practice.png` to the export.
These options leave the local draft unchanged.

Each release gets its own description, Markdown and gallery. Add these options when you export it.

```text
--description "A timer for local races." --long-description about.md --screenshot timer.png
```

Keep the description to one line of at most 1024 bytes. The builder includes the Markdown file as
`README.md` (UTF-8, up to 64 KiB). You can include up to eight screenshots in order. Each picture
must be a PNG or JPEG up to 4 MiB, with each side between 16 and 4096 pixels. Use PNG for the icon.

On Longshot Mods, preview the release and check the fields before submitting. A name or icon change
affects the whole listing. Description and gallery changes apply to the version you are publishing.
Add an optional **Changelog** on the site for this version. Mention changed mod versions, new
permissions and any steps players need to take with existing saves. It accepts up to 64 KiB of Markdown.
To correct the notes later, choose the version under **Releases** and edit its listing. Clearing
the changelog removes the notes for that version. The distributed pack stays unchanged.

For an individual mod the equivalent description and gallery fields come from [its manifest](manifest.md#the-mods-listing).

## Release an update

Keep the pack id and increase its version. For example, repeat the export with `--version 1.1.0` and
`--out me.practice_1.1.0.lsmodpack`. Do this from your author copy. Then try the update on the player's copy.

```sh
longshot-builder mod --profile ./player --modpack me.practice disable me/timer
longshot-builder modpack plan me.practice_1.1.0.lsmodpack --profile ./player --pack me.practice
longshot-builder modpack update me.practice_1.1.0.lsmodpack --profile ./player --pack me.practice
longshot-builder modpack list --profile ./player
```

The player's switch stays off. If both the author and the player chose different versions of the same mod,
the plan names it in `conflicts`. The release wins by default. Use `--keep owner/mod` for each local pin to keep.
The [merge rules](../dev/reference/mod-packs.md#updates-and-recovery) explain what happens to added and removed mods.

For a public release, host the file yourself. The [Longshot Mods submission guide](https://git.magicbean.dev/MagicBeanDev/LongshotMods/src/branch/main/docs/mod-packs.md)
describes the index entry. Give each release a stable address and keep earlier files available. A pack's
`sha256` is the **content hash** in the builder's check result. Recompressing the same files leaves it unchanged.
