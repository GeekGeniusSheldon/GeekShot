# Updates and saves

Your saves and settings belong to your **profile**, not to a version of the game, so updating never touches them.

- **Update:** save and quit, back up your saves, press **Update**. [Details](#before-you-update).
- **Bring in a save from an emulator or Hookshot:** **Saves → Import**. [Details](#import-a-save).
- **Keep a copy of one save:** select it on **Saves** and press **Export**.
- **Find your save folder:** **Saves → Open save folder**.
- **Something went wrong after a copy:** [undo a copy](#undo-a-copy).

## Updating

The launcher checks for a newer version on your channel when it starts; press **Update** to get it. It downloads and
rebuilds only what changed, often in seconds to a few minutes. What's new is on
[Longshot's releases](https://git.magicbean.dev/MagicBeanDev/Longshot/releases).

The game reads its files from your copy of the game (`.nup`) while you play, so **leave your `.nup` where it is**.

### Before you update

1. **Save and quit** the game from its own menu.
2. **Back up your saves:** **Saves → Open save folder**, and copy the folder somewhere safe.
3. **After updating, load your save.** If something is wrong, stop and put your backup back.

### What an update keeps

It keeps your saves, your settings and controls (`settings.toml`), `longshot_env.txt`, and your profile with its mods.
It replaces only the game itself and the files built from your copy of the game. A mod made for an older version may
need updating too: see the [mods guide](using-mods.md).

### Channels

You choose a version's channel when you add it (**Versions → Add version**). Each version follows its own channel.

| Channel | What it is |
|---|---|
| **Stable** | The released version. Choose this to play. |
| **Nightly** | Built after every change, untested. It may break your saves or settings: back them up first. |
| **Earlier release** | A release before the newest, chosen from a list. Back up your saves before going back. |
| **Main** | The newest code, built on your PC: untested, and the build takes longer. Back up your saves first. |
| **Pull request** | A change before it's merged, by its number or link: it runs that change's code on your PC. Back up your saves first. |

To go back to an earlier release, add a version from **Earlier release**: an update has no undo. When you report a
problem, give the exact version: it's on the launcher's **Versions** page and on the first line of
`longshot_log.txt`.

## Moving from launcher 1.x

The first time the new launcher starts on a PC that had launcher 1.x, it brings in what you set up there, and only
reads 1.x's files, so 1.x still works:

- **Your saves** are copied into your first profile; the originals stay where they were.
- **Your mods** are brought into that profile.
- **Your game file** is already chosen for your first build, so you don't have to find it again.
- **The launcher's language, the game's language and a build-files folder you chose** are kept. The update channel and
  every sharing and licence choice start fresh.

Games built by 1.x aren't versions of the new launcher: build Longshot again (**Versions → Add version**). Once you no
longer need 1.x, **Previous launcher files → Clean up** on the **Versions** page removes its old builds and caches, and
keeps your saves and mods.

## Profiles and the Saves page

Each profile has its own saves, settings and mods. Switch profiles from the header, or open **Manage** there to create,
duplicate, rename or delete one (deleting backs up its folder first). Coming from launcher 1.x, your saves are copied
into your first profile ([moving from launcher 1.x](#moving-from-launcher-1x)).

The screenshots show ordinary saves in an earlier launcher. For a [mod pack](mod-packs.md), choose
**Mod packs → Installed → your pack → Saves**. Select **None** on Home to play your ordinary saves.

<figure class="guide-screenshot">
<a href="images/guide/launcher-manage-saves.png">

![The Home page's Save menu open, listing the profile's saves, with Manage at the top that opens the Saves page and New save at the bottom.](images/guide/launcher-manage-saves.png)

</a>
<figcaption>The Save menu on the launcher's Home page.</figcaption>
</figure>

**Saves** lists the active profile's saves, with **New save**, **Import** and **Open save folder** at the top. Select a
save to see its hearts, medallions, spiritual stones and thumbnail, and to:

- **Continue from here:** make it the save **Play** opens.
- **Duplicate** it to a free slot, or **Copy to profile** to copy or move it to another profile.
- **Export** it as a ZIP file.
- Rename it with the edit button beside its title.

The launcher only reads your saves to show them; it never uploads anything from them.

<figure class="guide-screenshot">
<a href="images/guide/launcher-saves.png">

![The Saves page with its list of saves and the New save, Import and Open save folder buttons.](images/guide/launcher-saves.png)

</a>
<figcaption>The Saves page.</figcaption>
</figure>

## Moving saves

Longshot uses the same save files as Hookshot and the emulators that run the game. **Close Longshot, Hookshot and any
emulator before a copy**: the launcher won't copy while one may be using the saves, and it always **backs up a save
before replacing it**.

### Import a save

1. On **Saves**, press **Import**. The launcher lists the save locations it found (Hookshot, NX2navi, Lichii, Eden and
   its forks, Eglantine).
2. Expand a location and select a save. If yours isn't listed (a portable emulator, a backup), press **Open folder**
   and pick its save folder, or **Open file** for a save ZIP or a `progress.sav`.

   <figure class="guide-screenshot">
   <a href="images/guide/launcher-import.png">

   ![Import saves dialog listing detected save locations, with Open file, Open folder and Cancel buttons.](images/guide/launcher-import.png)

   </a>
   <figcaption>Choosing a save to import.</figcaption>
   </figure>

3. Check which save goes into which profile and slot; anything already there will be backed up first. Tick **Keep the
   destination's game settings** to keep this profile's settings.

   <figure class="guide-screenshot">
   <a href="images/guide/launcher-import-confirm.png">

   ![Import save slot dialog naming the save to import and the slot it goes to, saying the slot's progress is backed up first, with Cancel and Continue.](images/guide/launcher-import-confirm.png)

   </a>
   <figcaption>Confirming the import.</figcaption>
   </figure>

   When the source and destination are correct, press **Continue**.
4. Start Longshot and load your save.

The program you imported from keeps its save; your other saves stay as they were.

To put a save **into an emulator or Hookshot**, use the [save script](#for-advanced-users-the-save-script): the launcher
doesn't write to their folders.

## Where Longshot keeps them

| Installation | Your saves | The launcher's backups |
|---|---|---|
| Windows | `%LOCALAPPDATA%\Longshot\data\profiles\<profile>\saves\save\` | `%LOCALAPPDATA%\Longshot\save-backups\` |
| Linux and Steam Deck | `~/.local/share/longshot/profiles/<profile>/saves/save/` | `~/.local/share/longshot/save-backups/` |
| Portable launcher | `Longshot\data\profiles\<profile>\saves\save\` beside the launcher | `Longshot\data\save-backups\` |

`<profile>` is `default` for your first profile. Launcher 1.x kept saves in `%APPDATA%\Longshot\save\` or
`~/.local/share/longshot/save/`, and the new launcher leaves them there. Copy save folders only while the game is closed, and keep your
save files private.

## Undo a copy

Each backup is a folder in the backups folder [above](#where-longshot-keeps-them), named by when it was made. Close the
game, then put that folder's contents back into the save folder, all at once. If something still looks wrong,
[ask on Discord](https://discord.gg/magicbean), without posting your save files.

## For advanced users: the save script

[`scripts/longshot_saves.py`](../../scripts/longshot_saves.py) does the same copies from the command line, and also
**exports to emulators and Hookshot**. It needs only Python 3, backs up whatever it replaces, and previews with
`--dry-run`:

```sh
python -I scripts/longshot_saves.py list              # every save it finds
python -I scripts/longshot_saves.py import lichii     # Lichii -> Longshot
python -I scripts/longshot_saves.py export lichii     # Longshot -> Lichii
```

Start the emulator and save once first so its folders exist. Name any other folder with `--from`, `--to` or
`--longshot`. The developer page on [saves](../dev/reference/saves.md) has every command, option and emulator path.

## Where the files go

The launcher keeps everything in a few folders. Choose other places in **Settings → Game**, under **Longshot data** and
**Cache**.

| What | Windows | Linux and Steam Deck |
|---|---|---|
| Profiles: saves, settings, mods, `longshot_env.txt` | `%LOCALAPPDATA%\Longshot\data\profiles\<profile>` | `~/.local/share/longshot/profiles/<profile>` |
| Installed versions | `%LOCALAPPDATA%\Longshot\data\versions` | `~/.local/share/longshot/versions` |
| Build files and downloaded tools (the cache) | `%LOCALAPPDATA%\Longshot\cache` | `~/.cache/longshot` |
| Save backups | `%LOCALAPPDATA%\Longshot\save-backups` | `~/.local/share/longshot/save-backups` |
| Launcher settings and logs | `%LOCALAPPDATA%\LongshotLauncher` | `~/.local/share/longshot/launcher` |
| Recordings, mod screenshots | `%APPDATA%\Longshot` | `~/.local/share/longshot` |
| The launcher itself | `%LOCALAPPDATA%\Programs\LongshotLauncher` | `~/.local/share/longshot/LongshotLauncher.AppImage` |

A portable launcher keeps its data in `Longshot\data` beside the program (profiles, versions, save backups, launcher
settings and logs; recordings in each profile's `user` folder) and its cache in `Longshot\cache`.

**The game folder** is where a version's built game lives: `builds\default` in that version's folder, inside
**Installed versions**. It holds the game's logs (`diagnostics\logs\longshot_log.txt`), its bug reports
(`diagnostics\bug-reports`; a version from before Longshot 4.0 keeps them in `logs` and `bug-reports`) and the
files your build added, such as the upscalers' in `ngx`. Never share it: it is built from your copy of the game.

To open them from the launcher:

- **Your saves:** **Saves → Open save folder**.
- **A version's folder:** **Versions**, select the version, **Open folder**; the game folder is `builds/default`
  inside it. **Open versions folder** opens the folder of them all.
- **The logs:** **Settings → Troubleshooting → Open logs** shows the game's latest log and the launcher's, with **Open
  logs folder** for the launcher's own and **Save all logs** for a zip to attach to a report.
- **The cache:** **Settings → Storage** shows what it holds and removes what you no longer need. Removing build files is
  safe; the next build then takes as long as the first.

## Uninstall

1. **Keep what you want:** copy your saves ([where they are](#where-longshot-keeps-them)). If you added a version to
   Steam, take its tile away first (**Versions**, the version, **Remove from Steam**).
2. **To delete everything the launcher keeps,** open **Settings → Storage → Remove everything**. It lists the folders
   it will remove; your profiles, saves and backups stay unless you tick **Permanently delete profiles, saves and
   existing backups**.
3. **Remove the launcher:**
   - **Windows:** uninstall **Longshot Launcher** in Windows' **Installed apps** (Apps & features). It removes the
     launcher, its shortcuts and its entry there; **Also remove launcher data** first lists the data it would remove,
     and keeps your profiles and save backups. Your versions and saves stay unless you removed them in step 2.
   - **Linux:** remove its menu entry (**Settings → Launcher → Applications menu → Remove**), then delete
     `~/.local/share/longshot/LongshotLauncher.AppImage`.
   - **Portable:** delete the program and the `Longshot` folder beside it.

### The folder you start Longshot from

Longshot can also run without the launcher, from a folder holding a release's `Longshot.exe` (`Longshot` on Linux), as
[RecompLauncher](https://recomplauncher.com) uses it. Each release has a
`longshot-builder-<version>-<system>-recomplauncher.zip` for it.

- **First start:** `Longshot.exe --game "D:\Games\game.nup"` builds the game (about 10 minutes on a fast PC, longer
  on a slower one) and starts it.
  RecompLauncher's Easy Setup does this for you.
- **Always start `Longshot.exe`**: the game it builds in `builds/default/` can't start by itself.
- **Your profile** (saves in `saves/save/`, settings) is `profile/` beside the program, or the folder given with
  `--profile <folder>` ([command line](advanced.md#the-builder-from-the-command-line)). RecompLauncher uses
  the same `profile/` in the install folder. Saves its earlier releases kept in `%APPDATA%\Longshot`
  (`~/.config/Longshot` on Linux), with their settings, are copied in on the first start of a profile that has no saves
  yet, and left where they were. A profile that has saves keeps them.
