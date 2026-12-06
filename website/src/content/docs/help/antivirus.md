---
title: Antivirus warnings
description: Why Windows Defender and browsers flag Longshot, how to check your download is genuine, and how to let it through on Windows.
---

Longshot's Windows programs (the launcher, the builder and the game it builds) are new and **not code-signed**, so
Windows Defender and browsers often flag them by guesswork, usually as **`Trojan:Win32/Wacatac.H!ml`** or
**`Wacatac.B!ml`**. The `!ml` means Defender's machine learning guessed: it is not a known virus.

That doesn't mean any file with Longshot's name is safe. Check yours first, then let it through.

## 1. Check that your download is genuine

Only download Longshot from this site's [install page](/install/) or our
[Git](https://git.magicbean.dev/MagicBeanDev/LongshotLauncher/releases). A copy from anywhere else may not be ours, and
may contain malware.

The install page lists each launcher file's SHA-256. In PowerShell, in the folder you downloaded it to, run:

```powershell
Get-FileHash .\LongshotLauncher-*-windows-x64.exe
```

The `Hash` it prints must match. [Check a download](/help/verify/) shows how to check our signature yourself. You only
need to check the launcher: it checks everything it downloads after that by itself.

## 2. Let it through

**The browser blocks the download.** Open your downloads (<kbd>Ctrl</kbd>+<kbd>J</kbd>; in Firefox
<kbd>Ctrl</kbd>+<kbd>Shift</kbd>+<kbd>Y</kbd>) and choose **Keep** (Chrome, Edge: **…** → **Keep** → **Keep anyway**)
or **Allow download** (Firefox).

**"Windows protected your PC" when you start it.** That's SmartScreen: choose **More info**, then **Run anyway**.

**Defender removed a file** (a Defender notification, the launcher saying **"Your antivirus removed part of the build
tools"**, or a file suddenly missing):

1. Open **Windows Security** → **Virus & threat protection** → **Protection history**. For each entry naming Longshot
   or one of its folders, choose **Actions** → **Restore**.
2. Back on **Virus & threat protection**, under its settings choose **Manage settings** → **Exclusions** → **Add an
   exclusion** → **Folder**, and add:
   - `%LOCALAPPDATA%\Longshot` (Longshot's data and cache: your versions, the games built in them, and the build
     tools)
   - `%LOCALAPPDATA%\LongshotLauncher` (the launcher's settings and logs)
   - `%LOCALAPPDATA%\Programs\LongshotLauncher` (the launcher)

   A portable launcher keeps its data and cache in the `Longshot` folder beside it instead: exclude that folder. If you
   moved the data or cache folder in the launcher's **Settings → Game**, exclude the folders you chose.
3. Build again in the launcher.

Or add the three exclusions in one go, in PowerShell started with **Run as administrator**:

```powershell
Add-MpPreference -ExclusionPath "$env:LOCALAPPDATA\Longshot"
Add-MpPreference -ExclusionPath "$env:LOCALAPPDATA\LongshotLauncher"
Add-MpPreference -ExclusionPath "$env:LOCALAPPDATA\Programs\LongshotLauncher"
```

:::caution
Exclude only these folders. Don't exclude a whole drive or your Downloads folder, and don't turn off real-time
protection.
:::

**Another antivirus** (Avast, Norton, Bitdefender, Kaspersky, …): the same steps with its own names. Restore the files
from its quarantine, add the same folders as exceptions, and build again.

## 3. Help get it fixed

Each false-positive report teaches Microsoft that Longshot is safe. Send the file you **downloaded from us** (the
launcher's `LongshotLauncher-<version>-windows-x64.exe`) to [Microsoft's file submission](https://www.microsoft.com/wdsi/filesubmission): choose **Home
customer**, then **Incorrectly detected as malware/malicious**, and give the detection name.

:::danger[Never send anything from your game folder]
`longshot-game.exe` and everything else in your [game folder](/saves/#where-the-files-go) or the launcher's build files is built from **your copy of
the game**: uploading it shares the game's code. If Defender flags one of those, restore it and add the exclusions
above; don't submit it.
:::

Still stuck? [Ask on Discord](https://discord.gg/magicbean) or [report a problem](/help/report/), with the file's name
and version, where you downloaded it, and the detection name. Never send game files or keys.
