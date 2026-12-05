# Mods

Longshot plays mods of two kinds: mods made for Longshot (a folder or a file with a `mod.toml`), which can add to the
game with scripts, and mods made for emulators, which replace or add the game's files: textures, models, texts,
sounds and other data. Mods that change the game's code with patch files work too, once the game has been built again
with them ([below](#mods-that-change-the-games-code)).

You can get mods two ways: **from a source**, which Longshot installs and keeps up to date for you, or **as a file or a
folder** you put in your profile yourself. This page covers both, turning mods off, their order and checking that
they loaded.

## Before you start

- **Back up your saves.** A mod can change what gets saved, and removing it later doesn't undo progress made with it.
  See [where Longshot keeps them](saves.md#where-longshot-keeps-them).
- **Stop the game for some mods.** A mod of scripts, game files, ReShade presets, textures or menu themes can be added,
  removed or switched while you play ([which ones](../modding/dev.md#mods-added-and-removed)). Changed game files may
  not show until you restart: the game does not read again a file it already holds, and we have not yet seen a mod's
  files change anything on screen without a restart. Any other mod (code, an emulator mod's ExeFS patches and cheats
  among it, a save folder, a game language) applies at the next start: add, remove or change those with the game closed.
- **Each profile has its own mods.** The game plays a profile (the launcher's, or the builder's default `profile/`)
  and loads only that profile's mods. A `mods` folder in the game folder is not read.

## Install mods from a source

A **source** is where a mod's author shares it. There is no central store: anyone can host one, and you add the ones
you want. A source is one of:

- a **git repository** with a mod in it (on any forge), whose tags are its versions;
- a **repo**, a list of many mods (a `longshot-repo.json`), signed by its author;
- a link to an **`.lsmod` file**, one mod in one file.

**In the launcher**, open **Mods**, add the source's URL under **Repositories**, then find its mods in **Discover** and
install them.

**From the command line**, the same with `Longshot.exe mod` (add `--profile DIR` to pick the profile):

```text
Longshot.exe mod source add https://git.example.org/mooki/heart-tracker
Longshot.exe mod source add https://git.example.org/mooki/heart-tracker --yes
Longshot.exe mod search heart
Longshot.exe mod install mooki/heart-tracker
```

- `source add` shows what the URL is (a single mod or a repo, its name, its key and its mods) and adds nothing:
  check it, then run it again with `--yes` to add it, as above. A mod in a sub-folder of a repository is added with
  `--path DIR`.
- Adding a repo accepts its key: from then on, Longshot takes that repo's list only when it is signed with that key.
  If the key changes, the repo is refused until you accept the new one: check with its author first, then run
  `source add <url> --accept-key KEY --yes` again.
- `install <id>` (the id `search` shows, from the mod's `mod.toml`) brings the newest version, with any other mods
  it needs, checks its files against what the source listed, and switches it on. `--version V` installs another version.
- `update` brings every installed mod's newest version (`update <id>`: one mod's). `pin <id> <version>` installs that
  version if the mod is on another one, then keeps it there; `unpin <id>` lets it move again.
- `remove <id>` takes a mod out of the profile. `source list`, `source remove <url>` and `source order` manage your
  sources: when two sources offer the same mod, the first one in your order is used.

Installed mods are kept in Longshot's own store (in the builder's cache), not in your profile's `mods` folder, so
profiles share them. `mod gc` clears the versions no profile uses any more.

Only add sources you trust. A mod's details (`mod details <id>`, or its page in the launcher) list its versions, its
licences and the code it carries, and Longshot asks you before a mod's code goes into the game or reaches the network
([below](#turn-a-mod-on-or-off)).

## Add a mod of your own

Open your profile's folder, then its `mods` folder beside its `profile.json` (make it if there isn't one yet). It can
hold:

- **an `.lsmod` file**, or a `.zip` with `mod.toml` at its root: put it in `mods` as it is;
- **a Longshot mod's folder**, the one with `mod.toml` in it;
- **an emulator mod**: a folder of its own with the mod's `romfs` folder in it (and its `exefs` and `cheats` folders,
  when it has them):

  ```text
  mods/
    01-hd-textures/
      romfs/
        ...
    02-new-music/
      romfs/
        ...
  ```

  Most mods made for emulators already come in this layout: unpack them into `mods` as they are. Their deeper layouts
  work too, such as `mods/contents/<title id>/<name>/romfs`. One with an `exefs` folder changes the game's code, which
  you are asked to accept ([below](#mods-that-change-the-games-code)).
- **a console patch set**: `atmosphere/exefs_patches/<name>/`, the `.ips` and `.pchtxt` files in that folder (no
  `exefs/` of its own). Import it once first ([below](#mods-that-change-the-games-code)).

**A mod you copy into `mods` yourself starts off**, whatever its layout: switch it on in the Mods tab
([below](#turn-a-mod-on-or-off)) and it stays on. The first time Longshot goes through a profile's mods, those already
there keep the switch they had (an emulator mod on). Longshot remembers a mod's switch by its folder (or its id), so a
different mod put in the same place keeps that switch.

Or let Longshot copy it in, switched on: the launcher's **Add mods** (a file, a folder, or an import from an emulator), or
`Longshot.exe mod add <file.lsmod | folder>` for a Longshot mod and `Longshot.exe mod import <folder | file.zip>` for
an emulator mod. `Longshot.exe mod emulators` lists the emulators on this PC and their mods for this game.

An update of the game keeps your profile and its `mods` folder. A mod made for an older version of the game files may
need an update of its own.

## Turn a mod on or off

Open Longshot's menu in the game (<kbd>F1</kbd>) and go to the **Mods** tab (it is there when you have mods). It
lists your mods first, each with its state at the end of its line (On, Off, or what it needs: Needs your OK, Waits for
permissions, Stopped, Failed, Not loaded, Cannot run), and Longshot's own mods under **Built-in**, shut until
you open it. Enter on a mod opens its page, whose first row switches it. A
mod of scripts, game files, ReShade presets, textures or menu themes switches at once. For one that applies at the next
start, the list's first lines then include **Restart now**, and closing the menu offers the restart too. A mod's
**Permissions** page lists what it may do in plain words, the ones it needs first, then the ones it may ask for (a
checkbox each, which you can switch), the high-risk ones marked; the help card says more about each.

**Safe start** starts the game once with none of your mods (only Longshot's own): for a mod that keeps the game from
playing. Ask for it from your launcher (its Safe start) or with `Longshot.exe play --safe-start`; the Mods tab's last line
then says "Started without mods (safe start)". Your list is kept as it is, and a normal start has your mods again.

With the game closed you can also rename a mod's folder so that it starts with `_` or `-`, for example
`_02-new-music`. Everything inside it is then left out, and the mod is not on the tab. Remove the `_` to bring it
back. Delete the folder (or `Longshot.exe mod remove mods/<folder>`) to remove the mod for good.

When you switch on a mod that talks to the internet or to your home network, Longshot asks you first in a window of
its own (not the game's menu): "A mod asks for the network", naming the mod and what it wants to reach. Say yes only
for a mod you trust. A mod switched on in the launcher is asked about the first time it reaches for the network. Until
you say yes it has no network, even after a restart. If you say no, you are not asked again until the next start.
Your answer is kept in your profile's `trust.json`, for that copy of the mod: if the mod is replaced by another with the
same id, comes from another source, or its files are changed, you are asked again.

The tab's switches and order are kept in your profile's `profile.json`, in the profile's folder with its `mods/` and
its saves, so an update of the game keeps them. A game started without a profile loads none of your mods (only
Longshot's own).

`mods.json` and `longshot_mods.txt`, where older builds kept the list, are no longer read: their order and switches
are not carried over. Set them again on the Mods tab once.

## When two mods change the same file

The one lower in the Mods tab's list wins. To move one of your mods, drag it by the handle at the start of its line. With
the keyboard or a controller, go to its line and press <kbd>Ctrl</kbd>+<kbd>Space</kbd> (the controller's Y) to grab
it, move it with Up and Down, and drop it with <kbd>Enter</kbd> or <kbd>Space</kbd> (A or Y); <kbd>Esc</kbd> (B) puts it
back. The new order applies at the next start. Longshot's own mods keep their place. While the focus is on one of your
mods, the controller's Y moves it instead of making the menu compact. Until you move something, the list is in the order of the mods' paths inside
`mods`, ignoring case, so numbering the folders (`01-...`, `02-...`) still sets it: here `02-new-music` wins over
`01-hd-textures` for any file they both have. Files that only one mod has are used either way, and the tab says
how many of a mod's files a lower mod takes.

Many of the game's files are archives: one file that holds many (an actor's pack, the menus' layouts, a language's
texts). When two mods each change such an archive, Longshot serves one archive with each mod's changes in it, so
both mods work; only where both changed the same file inside it does the one lower in the Mods tab's list win. The
tab says how many of a mod's archives are served that way.

Some mods ask to load last, such as one a randomizer generates. They are marked **Loads last** and stay at the bottom of
the list, so they win over every other mod without you moving anything. You can order them among themselves, but not
move another mod below them.

## Mods that make files bigger

The game sets aside a fixed amount of memory for each of its files, in a resource size table
(`System/Resource/ResourceSizeTable.Product.111.Nin_Ounce_NVN2.rsizetable.zs`). A mod with larger files, such as HD
textures, ships that table with its entries grown. Without it the game leaves the mod's file out, or a loading screen
waits forever.

You don't have to combine tables yourself. At each start Longshot makes one table from the game's and every enabled
mod's (the larger entry wins), and raises the entry of any mod file that is bigger than its entry says, so mods that
each make files bigger load together. The button prompts' sizes are in it too, so your controller's icons keep
working. The first start after you add large mods can take a few seconds longer while their files are measured.

## Check that a mod loaded

Open `longshot_log.txt` in the game folder's `logs` folder after a start:

| The log says | It means |
|---|---|
| `mods: 2 mods from the profile (...)` | The mods found, and the folder they came from |
| `mods: the list (the order and the switches) is ...` | Which `profile.json` this start read |
| `mods: 01-hd-textures: 154 RomFS files (...)` | That mod is on, with this many files |
| `mods: ... <- ...` | The game read that file from a mod |
| `mods: none in ...` | A `mods` folder with no mod in it: check that each mod has its `romfs` folder |
| `mods: ...: off (the Mods tab)` | A mod you switched off on the tab |
| `mods: ... is off (its name starts with _)` | A folder you turned off by its name |
| `mods: resource size table: ...` | The one size table made from your mods' tables |
| `mods: ...: ExeFS ...: built into the game` | That code patch is in this build of the game |
| `mods: ...: ExeFS ...: not in the game yet: ...` | That code patch waits for a build (below) |

`mods: no profile (LONGSHOT_PROFILE): ...` means the game was started without a profile, so none of your mods load.

## Mods that change the game's code

Some mods have an `exefs` folder with patch files (`.ips`, `.pchtxt`): a new menu page, a gameplay change, a frame
rate patch. Longshot builds the game's code ahead of time, so such a patch is not read at a start: it goes in when the
game is built. An emulator mod's patches need nothing converted: put its folder in your profile's `mods` folder as it
is.

Console packs often ship the same files in `atmosphere/exefs_patches/<name>/`, with no `exefs` folder. Such a patch set
is imported once, which copies its files into a Longshot mod of its own (with an `exefs` folder):

```text
Longshot.exe mod import <the pack's or the patch set's folder>
```

Until then its page in the Mods tab says to import it, and its patches are not built in. Once it is imported, that page
says so, and you can remove the patch set's own folder. The steps below are then the same for the imported mod, by the
id `mod import` gave it.

1. **Switch the mod on** and **accept its code** when asked (the Mods tab, the launcher's Mods page, or
   `Longshot.exe mod allow local/<its folder>`). You are asked again if its code files change. Its `romfs` files and
   cheats work without this; only its code waits.
2. **Start Longshot.** It builds the accepted patches of the mods that are on into the game. Only the game code the
   patches change is rebuilt, so this takes seconds to a minute or two.
3. The Mods tab says for each mod whether its patches are built into the game.

A mod in a game folder's `mods` folder is not loaded at all: put it in your profile's `mods` folder.

The build notes which mods' code it built in, so the builder can tell when your mods need another build. When the
builder started the game and you turn on, or accept, a mod in the Mods tab whose code waits for a build, the restart
the menu asks for ("Restart to apply the mods?") hands over to the builder: the game closes, the builder builds the
mod in, and starts the game again. A game started some other way cannot build: its Mods tab says so, and the code
applies once you start the game from the builder. A restart after switching only mods that need no build starts the
game as before.

Most patch mods need no build to switch: the build puts their patches in whether the mod is on or off, and the game
sets them as the mod is at each start. For a mod whose patches change the game's code, the build translates the code
it changes both ways, with the mod and without. The start-up log says "built into the game behind a switch" for each
such patch file and gives its state.
Up to eight mods that change code are built this way, the first in your list. The others switch at the next build: a
mod past those eight, one that brings a code module (`exefs/subsdk*`), or one the builder fixes because switching
would leave a branch or call without a destination. Mods that share bytes with a fixed patch can also need a build.
When patches write one place differently, their mods switch at the next build. The Mods tab and build log name
the patches that are on, and the lower one in the list wins. If a mod as you have it set would itself make such a
call, the build stops and names it: turn it off, or ask its author for a version made for this game. If the game's
switch table is missing or unreadable, every switched patch is active at that start.

A mod made for Longshot (a folder with `mod.toml`) may bring an `exefs` folder too. Its patches are its own code: they
go in only when its `mod.toml` asks for the `exefs` permission and you accepted its warning in the Mods tab, and again
after its patches change.

A patch made for another version of the game is left out, and the tab says so.

**Cheats** in a mod's `cheats` folder (Atmosphere's text format) are listed on the mod's page in the Mods tab (Enter on
its line), under **Cheats**, and switched there, at once. Cheats that change the game's code are not supported and are
listed as such.

## What doesn't work

- **Code modules that hook the game at their start.** A mod whose `exefs` folder holds a `subsdk` file brings its own
  program code. It is built into the game with the mod's patches (build the game again after adding it). It is left
  out when the file cannot be placed, when it uses a system call the host does not have, or when it imports a function
  nothing placed before it provides. A module that writes into the game's code when it starts (exlaunch and similar)
  is one of those: Longshot cannot run that start-up yet. The mod's page in the Mods tab says which, for each module,
  on its **Code modules** line ("built in", "waits for a build" or "left out: ..." with the reason).

Longshot rewords one of the game's texts for a PC (a hint that names the console's built-in microphone). A mod that
has its own copy of that text file wins over the rewording.

## For mod authors

The [file mod contract](../dev/reference/mods.md) covers discovery, the order, conflicting files, the size table,
disabling and what the loader does not provide, with an example checked without the game. Also:

- **Code patches** apply when their file's name (IPS) or its `@nsobid` line (pchtxt) is the game code's build id,
  `E0F3CCFAF50065AE4EA01EB5AEB13B1A45DA3348`. `exefs_patches.txt` in the game folder lists what the build applied.
  Bytes a patch writes into a word the game's loader relocates are left out, and that file says how many.
  A hook that branches back to its only caller gets a return so the caller resumes once. The build log explains when the branch stays.
- **Cheats** run as Atmosphere runs them, every frame (opcodes 0 to A and C0 to C3), from
  `mods/<name>/cheats/E0F3CCFAF50065AE.txt`. `{Master}` codes are always on.
- **The size table** Longshot makes at each start is written to `modcache/rsizetable.zs` in the game folder.
- **Elsewhere:** no switch names another mods folder: the mods are the profile's. `HOS_TEXTS=0` shows the game's own texts instead of the ones reworded for a PC.
