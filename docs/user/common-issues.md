# Common problems

Find what you see below and follow its steps: each one names the exact message, file or setting to look for. Nothing
fits, or the fix didn't work? [Still stuck?](#still-stuck) says where the log is and how to ask.

- [Installing and building](#installing-and-building)
- [Starting the game](#starting-the-game)
- [In game: graphics](#in-game-graphics)
- [In game: performance and freezes](#in-game-performance-and-freezes)
- [In game: controls, saves and language](#in-game-controls-saves-and-language)
- [Downloads and antivirus](#downloads-and-antivirus)
- [Still stuck?](#still-stuck)

## Installing and building

### The launcher says "This version isn't supported"

Or: "Longshot supports build e0f3ccfa". Longshot builds from one version of the game only.

1. **Check the version.** You need program `0400486024DEC000` with update **v131072** (build `e0f3ccfa`); see
   [the requirements](requirements.md). The game without its update, or with another one, won't build.
2. **Check the files you chose.** Use a `.nup` file, or the `romfs` and `exefs` folders. The launcher looks for `.nup`
   files in your Downloads, Desktop and Documents folders; if the right one isn't listed, point it at the file.

[Search version reports](https://git.magicbean.dev/MagicBeanDev/Longshot/issues?q=version)

### The game says it reads its files from your .nup, which is not there

The game reads its files from the `.nup` you built it from, where it was then. Moved, renamed, deleted or replaced
(another copy of the game), it can't start.

1. **Put the `.nup` back** where it was, on the same drive (plug the drive in, if it is an external one).
2. **Or choose it where it is now:** in the launcher, open **Settings → Game**, press **Change** beside **Your original
   game**, and choose the file (**Choose file**) or folder (**Choose folder**). The next **Play** builds the game again
   from it.

[Search .nup reports](https://git.magicbean.dev/MagicBeanDev/Longshot/issues?q=nup)

### "Your antivirus removed part of the build tools"

A false alarm on unsigned programs: Longshot isn't code-signed yet.

1. **Get the files back and exclude Longshot's folders:** the [antivirus guide](https://longshot.magicbean.dev/help/antivirus/)
   shows how to restore them and which folders to exclude, and how to check first that the download is genuine.
2. **Build again.** If the build then says a build tool is missing, remove the build files (**Settings → Storage**):
   the builder unpacks its tools again, checking every file.

[Search antivirus reports](https://git.magicbean.dev/MagicBeanDev/Longshot/issues?q=antivirus)

### The build is very slow, or runs out of space

1. **Expect about 10 minutes on a fast PC for the first build, longer on a slower one.** Most of the time is
   compiling, which uses every CPU thread but one, so a PC with fewer cores takes longer. An update that changes little
   takes seconds. A hard drive works, but builds are much slower than on an SSD.
2. **Free 10 GB** before the first build ([requirements](requirements.md)). The builder keeps its work (about 2 GB:
   the compiled files) in the launcher's cache, so the next update only rebuilds what changed; **Settings → Storage**
   shows them and removes them. Removing them is safe; the next build then takes as long as the first
   ([where the files go](updates-and-saves.md#where-the-files-go)).

[Search build reports](https://git.magicbean.dev/MagicBeanDev/Longshot/issues?q=build)

### Linux: the launcher or the build won't start

1. **Let the launcher run as a program.** In your file manager, open its **Properties** and turn on "Allow executing
   file as program", or run `chmod +x LongshotLauncher-*.AppImage`.
2. **Check your system.** Linux needs glibc 2.35 or newer (Ubuntu 22.04, Debian 12 or newer). Stable and nightly releases need a CPU with AVX2
   (`lscpu | grep avx2` prints a line if yours has it): on an older one the build stops with "this PC's CPU lacks
   AVX2". Choose the **Main** channel in the launcher instead: it is built for your CPU
   ([requirements](requirements.md)).

[Search Linux reports](https://git.magicbean.dev/MagicBeanDev/Longshot/issues?q=linux)

## Starting the game

### The game opens and closes, shows a black screen, or the log says "device lost"

1. **Restart the PC** (Restart, not Shut down: Windows can keep part of its state through a shutdown). After a crash, for
   example when the PC hibernated with the game open, the graphics driver can keep failing every time you load a save
   until you restart. This is known on Windows with AMD integrated graphics (Radeon 780M, Z1 Extreme): handhelds such as the
   ROG Ally, Legion Go and GPD's, and some laptops.
2. **Update your graphics driver.** On Linux, update Mesa or the NVIDIA driver.
3. **Check your graphics card.** Longshot needs **Vulkan 1.3**; see [the requirements](requirements.md). A
   driver update can't add it to an older card that doesn't have it.
4. **AMD cards** have known crashes. To try the other drawing path, add the line `RX_VK_MESH_SHADERS=compute` to your
   profile's [`longshot_env.txt`](advanced.md#switches-longshot_envtxt) (usually a little slower, and the shaders are
   prepared again; delete the line to undo it).
5. **Frame generation at 3x or more** can be more than a card takes. When the game crashes or is stopped before you
   are in the world, with Frame generation **Fixed** at 3x or more, Longshot turns it off for the next start by itself
   and says so; turn it on again in the menu at a lower multiplier. It leaves Auto and 2x alone, and does nothing when
   you quit or when the PC ran out of memory. To turn it off by hand, open `settings/settings.toml` in your profile's folder, delete the
   `frame_generation` and `frame_generation_multiplier` lines under `["system/graphics"]` and save it.
6. **Read the end of the log.** **Settings → Troubleshooting → Open logs** in the launcher shows the game's last run;
   its last lines usually say what failed.

[Search crash reports](https://git.magicbean.dev/MagicBeanDev/Longshot/issues?q=crash) · [Search black-screen reports](https://git.magicbean.dev/MagicBeanDev/Longshot/issues?q=black+screen)

### The crash window names a mod

- **"The game stopped in the code of the mod"**: turn the mod off in the launcher or look for an update of it, then
  build the game again: a mod's code stays in the game until the next build. If the mod is up to date, report it with
  the log, since Longshot may have built the mod's code wrong.
- **"replaces functions of the game in a way Longshot doesn't support"**: the mod can't work here yet, and the game was
  stopped before it opened your save. Turn the mod off and build the game again.

[Search mod reports](https://git.magicbean.dev/MagicBeanDev/Longshot/issues?q=mod)

### Windows, Intel: the game closes in the first scene

The log names `igvk64.dll`, Intel's driver.

1. **Update the graphics driver.**
2. **Keep the Debug tab's Intel shader compiles row on Auto or One at a time.** Side by side builds faster on a CPU with
   many cores, but Intel's driver can crash the game then.
3. **On integrated graphics with 4 CPU threads or fewer,** set **Quality preset** to **Minimum (4GB)**, and leave
   **ASTC as RGBA8** off: its larger textures take memory the graphics share with the rest of the PC.

If it still crashes, [report it](#still-stuck) with a log from a run with `HOS_VIDEO_LOG=1` in `longshot_env.txt`, and
the FPS on the title screen and in the first scene.

[Search Intel reports](https://git.magicbean.dev/MagicBeanDev/Longshot/issues?q=intel)

### Linux: the game doesn't start, or the picture is broken

1. **Check Vulkan and mesh shaders.** `vulkaninfo | grep mesh` should list `VK_EXT_mesh_shader`. The game needs a
   Vulkan 1.3 driver, ideally with mesh shaders.
2. **Update Mesa or the NVIDIA driver** if it doesn't.
3. **NVIDIA on a real-time kernel** (one with `rt` in its name, such as CachyOS's `linux-cachyos-rt-bore`): if the NVIDIA
   kernel module is not loaded, a driver compatibility or loading issue may be involved. Check the driver and kernel module
   logs, try a supported NVIDIA driver or a standard kernel, and check that a Vulkan driver is installed and loaded.
   `vulkaninfo --summary` lists the available Vulkan devices.
4. **The log warns that `/dev/udmabuf` is denied:** the game runs, but imports GPU memory more slowly, much more on AMD.
   [Give your user access](advanced.md#linux-faster-gpu-memory-devudmabuf).

[Search Linux reports](https://git.magicbean.dev/MagicBeanDev/Longshot/issues?q=linux)

### Linux: Play closed before the game's log appeared

Wait for the game to exit, then open **Settings → Troubleshooting → Open logs** in the launcher and read
**Game launch**: it has what the game printed while it started, its startup errors with it. Started from a terminal,
the game prints there instead.

[Search startup reports](https://git.magicbean.dev/MagicBeanDev/Longshot/issues?q=startup)

### Linux: a low-memory warning, or the desktop freezes while loading

1. **Close other programs** and check `free -h`: the `Mem` and `Swap` rows are separate. Below 10 GiB of RAM the game
   warns even with plenty of swap. On an AMD APU that shares its RAM with the graphics (a BC-250, some handhelds), the
   memory the BIOS keeps for the GPU counts too: the log's `boot: LOW MEMORY` line says what was counted. A card that
   isn't an AMD APU, or a system that won't say, counts its RAM alone.
2. **Don't keep retrying** a load that locks up the PC. After restarting, keep the failed run's log, and check
   `journalctl -k -b -1` for an out-of-memory kill or a GPU reset.

[Search memory reports](https://git.magicbean.dev/MagicBeanDev/Longshot/issues?q=memory)

### Windows: an out-of-memory notice, or a crash with `0xc00000fd` (stack overflow)

Windows has run out of memory: RAM plus the page file. The log has `mem: ... at the commit limit` lines before it. The
game waits up to 5 seconds for memory to come back; when it doesn't, it shows the notice and closes. A crash report that
says `0xc00000fd` with those lines is the same thing, from a version before the wait.

1. **Let Windows manage the page file.** In System > About > Advanced system settings > Performance > Advanced >
   Virtual memory, choose "Automatically manage paging file size for all drives", or give it at least 16 GB.
2. **Close other large programs**, such as browsers and other games, while you play.
3. **Choose a lower Quality preset** in the menu (<kbd>F1</kbd>): it uses less memory.

[Search memory reports](https://git.magicbean.dev/MagicBeanDev/Longshot/issues?q=memory)

## In game: graphics

### Parts of the picture are missing, or a message says your card has no mesh shader support

Without mesh shaders, Longshot draws through its compute fallback, which leaves some draws out.

1. **Update your graphics driver:** a card and driver with mesh shaders draw everything. NVIDIA RTX 20 series and
   newer, AMD RX 6000 series and newer, and Intel Arc have them.
2. **Check your card** against [the requirements](requirements.md).

[Search graphics reports](https://git.magicbean.dev/MagicBeanDev/Longshot/issues?q=graphics)

### One place has a wrong texture, or a floor or wall is missing

1. **Look for `longshot_damaged_files.txt`** in the [game folder](updates-and-saves.md#where-the-files-go). The build writes it when your dump of the game is
   incomplete (about 23.3 GB instead of 23.8 GB), listing each damaged file and what was put in its place.
2. **Look in `longshot_log.txt` for `is damaged in this copy of the game`.** A game built from `romfs` and `exefs`
   folders (unpacked by another tool, or by hand) rather than from the `.nup` gets no `longshot_damaged_files.txt`. The game then reads a similar
   texture in place of each damaged one as it plays, writes nothing to your game files, and logs one line per file.
   Without it, one damaged floor texture cost about a third of the frame rate in the starting forest and the castle
   town's market.
3. **Dump the game again** and build from the new dump. The file and the lines go once the dump is whole.

[Search texture reports](https://git.magicbean.dev/MagicBeanDev/Longshot/issues?q=texture)

### AMD: blocky textures, solid rectangles in the sky, or dark courtyard surfaces

1. **Turn on ASTC as RGBA8:** open the menu (<kbd>F1</kbd>), go to the **Debug** tab, open **Developer** and turn on
   **ASTC as RGBA8**. Restart the game. It keeps those textures as decoded RGBA8 instead of re-encoding them.
2. **Watch the memory.** It can use much more graphics memory, and stalls when the card runs out. To undo it, turn the
   row off and restart.

If the row can't be changed, the start sets it for the run (a `LONGSHOT_SET` line in `longshot_env.txt` naming
`system/developer:astc_as_rgba8`): remove that line.

[Search AMD reports](https://git.magicbean.dev/MagicBeanDev/Longshot/issues?q=amd)

### Windows: HDR is on, but the game stays SDR

The **HDR** row on the menu's **Display** tab (<kbd>F1</kbd>) says why under its help ("The picture stays
SDR: ..."), and `longshot_log.txt` has the same in its `vk: HDR:` line.

1. **"HDR is off for this display":** turn on **Use HDR** for the display the game is on, in Windows' **Settings >
   System > Display**.
2. **"Windows has HDR on, but the graphics driver offers the game no HDR output":** Windows' desktop is in HDR, but
   the driver doesn't offer HDR to Vulkan games. Updating the driver may not be enough: reinstall it with a clean
   install (NVIDIA: run the driver's installer from nvidia.com, choose **Custom**, tick **Perform a clean
   installation**), then restart the PC. A clean install resets the driver's settings, such as the output colour
   depth. If the line stays, [report it](#still-stuck) with your graphics card, your display and `longshot_log.txt`.
3. **Update the graphics driver** if neither fits.

[Search HDR reports](https://git.magicbean.dev/MagicBeanDev/Longshot/issues?q=hdr)

## In game: performance and freezes

### "Longshot could not read part of your game file", or a black, white or loading screen that never ends

The game reads its files from your `.nup` while you play. When the drive can't read a part of it, the game can wait for
good at the place that needs that part, the same place each time. The log has a line starting
`romfs: the game file could not be read`, with the reason.

1. **Check that the drive that holds the `.nup` is connected.** If it had come loose, reconnect it and start Longshot
   again.
2. **If the message comes back, copy the `.nup` to another drive**, then choose the copy in the launcher (**Settings →
   Game**, **Change** beside **Your original game**). The next **Play** builds the game again from it.
3. **If the copy fails with the drive connected, the drive may be failing.** Back up your saves and other files from that
   drive first, then dump the game again onto another one.

When the message gives another reason:

- **Another program has the file locked:** close backup, sync and antivirus programs that may be using it, and start
  Longshot again.
- **The drive is not ready:** reconnect the drive that holds the `.nup`, and start Longshot again.
- **The data there is damaged** (an `.nx` whose contents fail their own check): dump the game again, and build again from
  the new file.
- **The system refused the read:** close any program that may be using the file, and start Longshot again. If it comes
  back, copy the `.nup` to another drive as above.

[Search .nup reports](https://git.magicbean.dev/MagicBeanDev/Longshot/issues?q=nup) · [Search black-screen reports](https://git.magicbean.dev/MagicBeanDev/Longshot/issues?q=black+screen)

### It stutters the first time you see something

The build prepares every pipeline on the game's list of known ones. One not on it yet is built the first time the game
needs it, a short stutter, and it is smooth the next time you pass. You can help remove it for everyone: [send your pipeline list](reporting-and-contributing.md#send-your-pipeline-list)
(**Debug → Developer → Save my pipeline list** in the menu). If it stutters everywhere, see
[Low FPS](#low-fps-or-it-slows-down-after-a-while).

[Search stutter reports](https://git.magicbean.dev/MagicBeanDev/Longshot/issues?q=stutter)

### Windows, NVIDIA: it stutters on every start, in places you have seen

The driver's shader cache is too small to keep them all (Longshot's take about 2 GB, and a driver with a small cache
throws shaders out as it fills). Recent drivers' **Driver Default** holds 16 GB, so leave it unless the problem is there.
When the launcher finds a small cache, **Settings → Game** shows its limit under **NVIDIA shader cache**: press
**Raise to 16 GB** (Windows may ask for an administrator). To do it yourself: open the **NVIDIA Control Panel**, then
**Manage 3D settings**, and set **Shader Cache Size** to **Unlimited** (or 100 GB). The setting is for every game, so do
not pick a size under your driver's default. The log's `vk: driver shader cache: NVIDIA's holds at most` line says what
the game found. On Linux the game raises the driver's limit itself.

[Search stutter reports](https://git.magicbean.dev/MagicBeanDev/Longshot/issues?q=stutter)

### Low FPS, or it slows down after a while

1. **Match the preset to your card.** In the menu's **Graphics** tab, pick the **Quality preset** for your graphics
   memory: Minimum (4GB), Low (6GB), Balanced (8GB) and so on. If the log says
   `vk: over the driver's video-memory allowance`, choose a lower one: its smaller render resolution needs less video
   memory.
2. **On a PC with a separate graphics card, turn on Resizable BAR** if the log says `resizable BAR 0` (in its
   `vk: policy: facts` line): without it, the FPS can be much lower. A PC without a separate graphics card always
   says `0` and doesn't need it. [Resizable BAR](https://longshot.magicbean.dev/help/resizable-bar/) shows how to turn
   it on in the BIOS.
3. **Walk through the same spot twice.** Note whether the slowdown clears the second time, or lasts until you restart.
4. **Compare fairly.** Turn off **Frame generation**, so the FPS counts the game's own frames, and keep the resolution,
   upscaler and frame rate cap the same between runs.
5. **Keep the log from the slow run** (and from the earlier version, after an update), and say where the FPS dropped.
   Every 600 frames it writes a `vk: status:` line with the video memory in use against what the driver allows.
6. **Run the benchmark** (**Graphics → Benchmark → Run benchmark**, [the benchmark](graphics-and-controls.md#the-benchmark)):
   the same places measured the same way every time, so you can compare settings, drivers and versions, and send its
   results (its **Copy** button) with a report.
7. **To find out why,** follow [Report slow performance](performance-report.md): the game measures itself while it is
   slow.

[Search performance reports](https://git.magicbean.dev/MagicBeanDev/Longshot/issues?q=performance)

### A movie stutters, falls behind its sound, or starts on a black picture

On a CPU with 4 logical processors or fewer, the decoder uses 2 threads; `HOS_DAV1D_THREADS=<n>` in `longshot_env.txt`
sets another count. Run once with `HOS_VIDEO_LOG=1` in `longshot_env.txt` and attach the log: its `video:` lines say how
long each picture took to decode.

[Search movie reports](https://git.magicbean.dev/MagicBeanDev/Longshot/issues?q=movie)

### Steam Deck: the game freezes and closes in the starting area or first dungeon

`journalctl -k` shows `gfx_0.0.0 timeout`. Add the line `RX_VK_MESH_NOCULL=2c56dc1006942f74` to your profile's
[`longshot_env.txt`](advanced.md#switches-longshot_envtxt): it turns off the culling pass that runs for seconds there,
and every model is still drawn ([#579](https://git.magicbean.dev/MagicBeanDev/Longshot/issues/579)).

[Search Steam Deck reports](https://git.magicbean.dev/MagicBeanDev/Longshot/issues?q=steam+deck)

## In game: controls, saves and language

### The menu won't open

Press <kbd>F1</kbd>: it always works. <kbd>Insert</kbd> and <kbd>Esc</kbd> do too, unless **Open menu** or **Esc opens
the menu** on **Controls → Bindings** was changed. On a controller, press Select and Start together (that always works),
or Home (the default **Open menu** button). To open it with a DualShock 4's or DualSense's touchpad click, bind **Open
menu** to the touchpad and turn off **Touchpad opens Map and Pause**.

[Search menu reports](https://git.magicbean.dev/MagicBeanDev/Longshot/issues?q=menu)

### A and B are swapped, or a button does the wrong thing

1. **Check the layout.** In the menu, open **Controls → Bindings** and check **Layout preset**. Auto
   follows the first controller. `Nintendo` puts A on the right. Xbox / PC and Swap Face put it on the bottom.
2. **Rebind a button** on that page's **Keyboard** or **Controller** page. For a key, choose its box, press
   <kbd>Enter</kbd>, then the new key (<kbd>Esc</kbd> cancels). For a controller, choose the new input from the list.
   <kbd>Delete</kbd> puts that control's defaults back, and **Reset to defaults** puts them all back.
3. **Wrong icons?** **Button prompts** on the **Bindings** page picks the icons the game shows. It doesn't
   change what a button does.

The [controls](graphics-and-controls.md#controls) cover the keyboard, the mouse and rumble.

[Search controller reports](https://git.magicbean.dev/MagicBeanDev/Longshot/issues?q=controller)

### A controller button opens the pause menu, or the menu opens by itself

Controller software can turn a pad's buttons into keys. Steam Input's **Desktop Layout** does this for a game started
outside Steam (as a Steam Deck in Desktop Mode does): the pad's A becomes <kbd>Enter</kbd>, B and Menu become
<kbd>Esc</kbd> and View becomes <kbd>Tab</kbd>, and the game sees them as keys beside the pad. The game's pause (Plus)
is <kbd>Tab</kbd> and the pad's Start. If you bound Plus to <kbd>Enter</kbd> yourself, go to **Controls → Bindings →
Plus** and choose the key field that shows <kbd>Enter</kbd> (on its row, or on the page **…** at the end of the row
opens); while it waits for a key, press <kbd>Delete</kbd>. That clears that key alone (**Clear** clears every key and
button of Plus, and <kbd>Delete</kbd> on a field that isn't waiting offers to put all of them back to the defaults). Or
turn Steam's non-game controller layout off:
**Steam → Settings → Controller → Desktop Layout → Edit → Disable Steam Input**.

[Search pause menu reports](https://git.magicbean.dev/MagicBeanDev/Longshot/issues?q=pause+menu)

### A save is missing, or a save transfer or update went wrong

1. **Close the game** and stop copying, so nothing else is overwritten.
2. **Copy the save folder somewhere safe:** see [where Longshot keeps them](updates-and-saves.md#where-longshot-keeps-them).
3. **Put the backup back.** Every copy the launcher makes backs up the save it replaces first:
   [undo a copy](updates-and-saves.md#undo-a-copy) shows where. An update keeps your saves; the
   [updates guide](updates-and-saves.md) says what else it keeps.

Keep save files private: don't post them.

[Search save reports](https://git.magicbean.dev/MagicBeanDev/Longshot/issues?q=save)

### The game is in the wrong language

Change **Gameplay → Game language** in the menu and restart, or choose it on the launcher's **Profiles** page. Either
keeps it with your profile's settings, so an update keeps it too.

[Search language reports](https://git.magicbean.dev/MagicBeanDev/Longshot/issues?q=language)

## Downloads and antivirus

### Windows Defender or the browser flags the download

Longshot isn't code-signed yet, so Defender often guesses `Trojan:Win32/Wacatac.H!ml` or `Wacatac.B!ml`: the `!ml`
means a guess, not a known virus.

Download Longshot only from [the install page](https://longshot.magicbean.dev/install/) or the
[launcher's releases](https://git.magicbean.dev/MagicBeanDev/LongshotLauncher/releases). The
[antivirus guide](https://longshot.magicbean.dev/help/antivirus/) shows how to check the file, let it through, and
exclude only Longshot's folders.

[Search antivirus reports](https://git.magicbean.dev/MagicBeanDev/Longshot/issues?q=antivirus)

## Still stuck?

1. **After a crash, use the crash window.** When Longshot closes unexpectedly, at the start or while you play, a window
   says what happened and, where it can tell, why (update the graphics driver: Longshot needs Vulkan 1.3; out of
   memory; build the game again). **Report automatically** shows the report, and sends it to the team when you press
   **Send** ([what it holds](privacy.md#what-longshot-sends)). **Report manually** sends nothing: it copies a report to
   your clipboard and opens the issue form in your browser, for you to paste it and say what you were doing. **Open
   the log folder** shows the logs, and **Save diagnostics** saves a zip of the logs and your PC's details to attach to
   an issue. When a build fails, the launcher's **Report this problem** has **Preview report**, then **Send report**.
2. **Make a bug report.** Open the menu (<kbd>F1</kbd>), go to **Gameplay** and choose **Bug report**: it gathers the
   log, a picture and your PC's details in a folder, with a link that opens the report form already filled in
   ([what is in it](reporting-and-contributing.md#report-a-bug)).
3. **Or find the log yourself,** if the game doesn't get that far: **Settings → Troubleshooting → Open logs** in the
   launcher, or `longshot_log.txt` in the [game folder](updates-and-saves.md#where-the-files-go)'s `diagnostics\logs`
   folder, `logs` in a version from before 4.0 (the last run; `longshot_log.1.txt` to `.4.txt` the four before it).
   The launcher's **Game launch** log has what the game printed while it started. The logs are safe to send: your home
   folder is written `~` and your user name `<user>`.
4. **Run Longshot's own check.** Open the version's folder (**Versions**, select the version, **Open folder**), and in
   a terminal there run `./Longshot doctor` on Linux or `.\Longshot.exe doctor` on Windows. It looks at your graphics
   driver, free space, game file, folders, Windows' long paths and Defender, and says a fix for anything in the way.
   It changes nothing.
5. **Search the reports.** [Someone may have had it already](https://git.magicbean.dev/MagicBeanDev/Longshot/issues),
   with a workaround.
6. **Ask on [Discord](https://discord.gg/magicbean).** The team and other players are there.
7. **Report it** with the [report form](https://git.magicbean.dev/MagicBeanDev/Longshot/issues/new): your version,
   where you were in the game, your graphics card and driver, the log and a screenshot.
   [What to include](reporting-and-contributing.md) has the details.

Never share game files, keys or saves.
