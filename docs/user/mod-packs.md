# Mod packs

Want to try a randomizer with a tracker and keep your usual adventure going? Install them together as
a mod pack. Each pack starts with empty save slots. To return to your usual mods and saves, choose
**Home → Mod pack → None**. The launcher remembers your choice for each player.

## Find and play a pack

1. [Browse packs on Longshot Mods](https://longshot-mods.magicbean.dev/packs/) and choose **Open in the
   launcher**, or open **Mod packs → Add mod packs** in the launcher. For a file from a friend, choose
   **From file…** or drop the `.lsmodpack` on the window.
2. Check the included mods, their permissions and any code that will be built into the game. Each pack
   has its own approvals. If a pack asks you to add a repository, check its address and signing key with
   the author. Declining leaves those mods out. Check the missing list before playing.
3. Choose **Install**. In **Installed**, select the pack and choose **Play**. On Home, the version
   and save selectors follow the pack you pick.

<figure class="guide-screenshot">
<a href="images/guide/launcher-mod-packs.png">

![The launcher with Randomizer Night selected, its two saves, and the available update](images/guide/launcher-mod-packs.png)

</a>
<figcaption>Longshot Launcher preview on Linux, using sample data.</figcaption>
</figure>

**Open in the launcher** sends the pack id to the installed launcher. Your browser may ask permission
to open it. You still choose whether to install after reviewing the pack. If nothing opens, choose
**Copy id** and paste it into **Mod packs → Add mod packs**, or use **Download .lsmodpack** when available.

**Prepare now** builds the game ahead of time. A pack with code mods can need several gigabytes.
Packs using the same accepted code can share that space. Switching back to a prepared pack reuses its build
as long as the version, game and build settings still match.

## Which settings and saves change?

| What you want to change | Where to go |
| --- | --- |
| This pack's mods, their order, switches and settings | **Mod packs → Installed → your pack → Mods**, or the in-game Mods tab while playing the pack |
| This pack's saves | **Mod packs → Installed → your pack → Saves** |
| Your ordinary mods and saves | The main **Mods** and **Saves** tabs, even with a pack selected on Home |
| Graphics, audio, controls and other game settings | The game menu. These apply to all packs in this profile. |

Some mods keep separate saves for each setup or seed. After playing, the launcher shows the slots
the game used on your last run. Export the whole pack's saves to back up every setup.

Mod settings and storage stay inside each pack. A setting you leave alone follows the author's preset
on update. Choosing a value keeps it, even when it matches the default. Use **Reset** to remove that choice. The row will then
follow future presets, even if the pack has no preset for it today.

## Update without losing progress

Choose **Refresh** in Installed. Open the pack and choose **Update**, or open a newer file with the same
pack id. Read the changes, particularly withdrawn mods and new permissions. Your switches and additions
normally stay. If you and the author added different versions of a mod, decide which to keep.
Accepting the release puts displaced manual files in `before-update-N/mods/` in the pack folder.

- **Export saves first** if a mod used by a save will disappear. Keep the backup outside the pack folder.
- **Duplicate** with saves to try a change on a copy. A second installation starts with fresh saves.
- **Reset to pack** restores the installed mod list and presets, including settings saved for individual slots.
  Your game progress stays in place. If you added or edited manual mods, **Open folder** shows a
  `before-reset-` backup of the previous mods folder. Move a file out of that backup to reuse it.
- **Delete** removes that pack and its saves. Deleting the whole profile removes every pack in it.

If a version is disabled, check the reason beside it. Both the pack and the enabled mods must fit.
A safe start uses the pack's saves with mods off. Avoid saving over an adventure that depends on a missing mod.

## Make one to share

Choose **New mod pack**, name it and choose an optional square PNG icon. Start empty or copy your profile's
mods and settings. Open the new pack's **Mods** page, adjust the list and test it in play.

**Export** asks for an id such as `alex/practice`, a version such as `1.0.0`, and a description.
Give the pack a public name and square PNG icon. Both apply to the whole listing. For this version,
you can include a Markdown file and up to eight screenshots. Check the description and gallery on
the publishing page before submitting. A later version can show new pictures while earlier releases
keep theirs.

<figure class="guide-screenshot">
<a href="images/guide/launcher-mod-pack-export.png">

![The Export form with a pack version and a separate Longshot version range](images/guide/launcher-mod-pack-export.png)

</a>
<figcaption>Longshot Launcher preview on Linux, using sample data.</figcaption>
</figure>

Review which mods will be bundled and whether to include changed settings as presets. Check that you
may share every bundled file. Leave out private text, game files, keys and anything made from the game.
Saves and approvals stay on your PC.

For a public release, use only mods published on Longshot Mods, host the pack yourself and
[submit the link](https://longshot-mods.magicbean.dev/packs/submit/). For a command-line example and
a test update, follow the [pack author walkthrough](../modding/mod-packs.md).
