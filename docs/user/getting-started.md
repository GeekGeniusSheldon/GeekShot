# Getting started

Longshot is built on your PC, from your own copy of the game, by the Longshot Launcher. It takes three steps.
**We do not host, store, or distribute game files, ROMs, game dumps, or decryption keys.**

## 1. Check your PC

Your copy of the game must be the supported version, as a `.nup` or `.nx` file, or a folder with its `romfs` and
`exefs` folders. Your PC needs a **Vulkan 1.3** graphics card with **6 GB** of video memory (8 GB and mesh shaders
recommended), **12 GB** of system memory (16 GB recommended) and **10 GB** free for the build
([system requirements](requirements.md)).

## 2. Download the launcher

- [Download for Windows](https://longshot.magicbean.dev/download/launcher/windows)
- [Download for Linux](https://longshot.magicbean.dev/download/launcher/linux)

**Windows:** run the download. Windows may flag the launcher, which isn't code-signed: see
[antivirus warnings](https://longshot.magicbean.dev/help/antivirus/).

**Linux and SteamOS:** before opening the `.AppImage`, open its **Properties** in your file manager and enable
**Allow executing file as program** (the wording differs between desktops), or run
`chmod +x LongshotLauncher-*.AppImage`. **On a Steam Deck,** read [Playing on the Steam Deck](steam-deck-playbook.md)
before your first build.

On its first start the launcher asks where it should live. **Install (Recommended)** puts it in your user folder, with a
Start menu shortcut on Windows or an applications menu entry on Linux; it needs no administrator rights. **Run
portable** keeps it where you downloaded it, with its data and cache in a `Longshot` folder beside it: move the two
together. Then it asks you to **Create profile**: a profile keeps your saves and game settings together.

## 3. Build and play

On the launcher's welcome page, press **Get started**.

<a href="images/guide/launcher-welcome.png">

![Longshot Launcher welcome screen: Welcome to Longshot, how to build and play, and the Get started button.](images/guide/launcher-welcome.png)

</a>

Then:

1. **Choose your game.** The launcher looks for your copy in your Downloads, Desktop and Documents folders. If it isn't
   listed, use **Choose file** for a `.nup` or `.nx` file, or **Choose folder** for a folder with `romfs` and `exefs`.
   The launcher checks it is the [supported version](requirements.md). Keep the file where it is after the build: the
   game reads from it.
2. **Optional modules:** add NVIDIA DLSS, AMD FSR 4 or Intel XeSS (Windows) to your build if you want them. They're off
   unless you turn them on ([optional upscalers](advanced.md#optional-upscalers)).
3. **Press Build Longshot.** The launcher downloads the builder, checks its signature, and builds the game on your PC.
   It takes about 10 minutes on a fast PC, longer on a slower one; you can keep using your PC meanwhile.
4. **Press Play.**

<a href="images/guide/launcher-build.png">

![Launcher Build step: Your copy of the game with a copy found in Downloads, optional modules, and Your build ready with the Stable channel.](images/guide/launcher-build.png)

</a>

*Before it builds, the launcher checks your game file, the free disk space and your PC against the
[requirements](requirements.md): **Your build** shows what it found.*

Next: the [settings](graphics-and-controls.md), and [updates and saves](updates-and-saves.md). If something goes
wrong, see [common problems](common-issues.md).
