# Advanced setup

For what the [settings](graphics-and-controls.md) don't cover: build options, upscalers from NVIDIA, AMD and Intel, a
headset, switches, the command line, and the sandbox. Most players never need this page.

## Build options

The launcher's build screen has these, besides the version to build:

- **Optional modules:** extras you add to a build yourself, such as NVIDIA Streamline's Frame Generation (RTX 40 series
  and later) or AMD's FSR 4 library. Each shows its licence before you enable it; see
  [Optional upscalers](#optional-upscalers).
- **Advanced → Game language:** the language the game is built in.
- **Data and cache folders:** where the launcher keeps each build, its downloaded tools and the files that make the next
  build faster.

The launcher keeps the compiled files from each build, so an update rebuilds only what changed and usually takes a
fraction of the first build. **Settings → Storage** shows what it keeps and removes what you no longer need. Removing
them is safe: the next build just takes as long as the first.

## Optional upscalers

AMD FSR 3.1 is in every build. NVIDIA DLSS, AMD FSR 4 and Intel XeSS use their makers' own files, under their makers'
licences, so Longshot never ships them. Turn one on under **Optional modules** on the build screen: it shows the licence,
and the build fetches the files. **Never share a game folder built with them.** Then pick it in the **Upscaler** row.
If one doesn't start, the log's `vk: NVIDIA DLSS:`, `vk: AMD FSR 4:` or `vk: Intel XeSS:` line says why.

### NVIDIA DLSS (RTX cards)

The build puts DLSS's and DLSS Frame Generation's runtimes in the game folder's `ngx` folder; an update keeps them.

- **Frame Generation on Windows** goes through NVIDIA Streamline when the launcher offers it: accept Streamline's
  licence after DLSS's and the build adds its files. To have NVIDIA's NGX make the frames instead, set the Graphics
  tab's **DLSS FG through** row to NGX (it applies after a restart). `RX_VK_DLSSG=0` in
  [`longshot_env.txt`](#switches-longshot_envtxt) leaves Streamline out, whatever the row says.
- **Linux:** NVIDIA's library loads the runtimes only from a folder whose whole path is plain ASCII. If your
  [game folder](updates-and-saves.md#where-the-files-go)'s path has other characters (such as an accent in your user
  name), the menu tells you; copy `libnvidia-ngx-dlss*.so.*` from its
  `ngx` folder into `~/.local/share/longshot/ngx`.

### AMD FSR 4

- **Windows:** the build fetches AMD's two DLLs into the game folder.
- **Linux:** AMD publishes no Linux library. Put a Vulkan FSR 4 library (`amd_fidelityfx_upscaler_vk.so`) beside the
  game yourself.
- **Other GPUs:** on an NVIDIA or Intel GPU, or a Radeon AMD lists no FSR 4 model for, FSR 4's Lite network stands in,
  so FSR 4 is offered there too. `RX_VK_FSR4_STANDIN=0` turns that off.

The **FSR 4 model** row picks AMD's network:

- **Auto** keeps AMD's pick for your GPU (FP8 on RDNA 4, full INT8 on RDNA 3 and Strix Halo, the RDNA 2 model on
  RX 6000, Lite on Strix Point and Van Gogh).
- **Lite (INT8)** forces the lighter network. It works only on Windows, with an AMD GPU and the DLL the build fetched
  (the game checks the file; with any other file the row is hidden). On Linux the saved choice is kept but Auto is used.

### Intel XeSS (Windows)

The build fetches Intel's `libxess.dll` into the game folder. A newer one from an
[Intel XeSS SDK](https://github.com/intel/xess/releases) release, put there by hand, is kept. XeSS runs on Intel Arc and
Iris Xe GPUs, and on other GPUs whose Vulkan driver supports what it needs. There is no XeSS for Linux.

## Headset

The **VR Headset** row (Graphics, More graphics settings) needs your headset's OpenXR runtime (SteamVR, Meta Quest Link,
Monado, WiVRn), set as the active one. Khronos' OpenXR loader, which finds that runtime, comes with the game: a release's
builder (the Longshot Launcher's) puts it in the game folder (`openxr_loader.dll` on Windows, `libopenxr_loader.so.1` on
Linux). A developer's build with its own tools gets it only with `LONGSHOT_OPENXR` set ([setting up the
compiler](../dev/setup.md#3-set-up-the-compiler)). On Linux the system's own
loader is used first when it has one (your distribution's package, such as Debian's and Ubuntu's `libopenxr-loader1`), and
the game's only when it has none.

Start your headset's runtime (SteamVR, Monado, WiVRn) before the game. With [the sandbox](#the-sandbox) on, the game
cannot start other programs, so a runtime that would start itself from the game (SteamVR does when it is not running)
does not.

If you turned the sandbox on:

- **Windows:** it lets no headset runtime through yet. Start the game without `HOS_SANDBOX`.
- **Linux:** it lets the active runtime through from the next start: after turning the row on, quit the game and start
  it again (a restart from the menu keeps the previous run's rules). Start the runtime's service (Monado's,
  WiVRn's) first. Runtimes other than Monado and WiVRn may not be reachable.

The log's `vk: headset:` lines say whether it started, and why not.

**The headset's controllers** play as a gamepad: A and B on the right controller, X and Y on the left, the triggers ZL and
ZR, the grips L and R, the sticks and their clicks, and the left Menu button Plus. They have no Minus and no D-pad: the
Controls tab's **Bindings** page rebinds their buttons as it does any controller's, for example Minus (the map) onto a
stick click. The Insert menu opens from the keyboard (Insert) as before: the controllers have no Back and Start pair for
it. **Aim hand** (Controls > Motion) picks the controller that aims where the game uses motion, as a gyroscope does; Off
turns that off. The game's rumble plays on them.

## Switches: longshot_env.txt

Switches change how the game runs, mostly to work around a problem. The pages that need one tell you which:
[common problems](common-issues.md), [the Steam Deck](steam-deck-playbook.md),
[slow performance](performance-report.md). The full list is for developers: [switches](../dev/reference/switches.md).

To set one:

1. Create `longshot_env.txt` next to your profile's `profile.json`, in the profile's folder
   ([where the files go](updates-and-saves.md#where-the-files-go)). It applies to every version you play with that
   profile. (Without it, Longshot reads `config/longshot_env.txt` in the build folder, or that folder's root in older
   builds. An empty profile file turns all the build's switches off.)
2. Put one `NAME=VALUE` per line, then restart the game. Delete the line to undo it.

Only the game's own switches are read (names starting `RX_`, `HOS_`, `LONGSHOT_`, `EDEN_`, `NVN_` or `SDL_`), and no
paths; the log names any line it skipped. On Windows, make sure the file isn't really `longshot_env.txt.txt` (File
Explorer: **View → Show → File name extensions**).

A menu row's setting is not a switch. To override one for a while, add
`LONGSHOT_SET=<mod id>:<key>=<value>` (`longshot --list-settings` lists them): it wins over the row while the line is
there, and your menu choice stays saved.

## Start the game from the command line

Always start the game through `Longshot.exe` (`Longshot` on Linux), in the version's folder (**Versions**, select the
version, **Open folder**): it checks the game is up to date and starts it with the profile you give it. The game itself
(`longshot-game.exe`, `longshot-game` on Linux, in `builds/default/`) is started only by it. Put the game's arguments after `--`. When the game needs a new build (a mod with code was turned on), Longshot
builds it and starts it again ([updates and saves](updates-and-saves.md#the-folder-you-start-longshot-from)).

| Argument | What it does |
|---|---|
| `--user <folder>` | Where the game keeps your recordings, the mouse's sensitivity and its temporary files. Default: `%APPDATA%\Longshot` on Windows, `~/.local/share/longshot` on Linux; with a portable launcher, the profile's `user` folder. Your saves and settings stay with your profile either way |
| `--romfs <folder>` | Read the game's files from an unpacked RomFS folder instead of your `.nup` |

```sh
cd ~/.local/share/longshot/versions/<version>
./Longshot --profile ~/.local/share/longshot/profiles/default -- --user "$HOME/longshot-data"
```

## The builder from the command line

The launcher is the easy way to build. Its builder, `longshot-builder`, also runs on its own (over SSH, in a script).
Each version is a single file with everything it needs, on [Longshot's
releases](https://git.magicbean.dev/MagicBeanDev/Longshot/releases): `longshot-builder-<version>-linux-x64` or
`longshot-builder-<version>-windows-x64.exe` (same arguments).

```sh
./longshot-builder-<version>-linux-x64 build --game ~/your-game.nup --out ~/Games/Longshot   # build
./longshot-builder-<version>-linux-x64 update ~/Games/Longshot                              # rebuild with this version
./longshot-builder-<version>-linux-x64 check --game ~/your-game.nup                         # only check your game's version
```

Useful options ([all of them](../dev/reference/build.md#build-a-game-folder)):

- `--upscaler dlss,fsr4,xess --accept-licenses nvidia,amd,intel` adds the [optional upscalers](#optional-upscalers).
- `--jobs <n>` (or `LONGSHOT_JOBS=<n>`) limits how many CPU threads the build uses, so the PC stays usable.
- `--log <file>` saves the build's output.

Keep the `.nup` where it was when you built: the game reads its files from it. To build from Longshot's sources, see
the [developer setup](../dev/setup.md).

## Linux: faster GPU memory (/dev/udmabuf)

Longshot imports GPU memory fastest through the kernel's `udmabuf` device. Without access to it, the game warns (on
stderr and in `longshot_log.txt`) and imports more slowly, much more on AMD (RADV). On NVIDIA's driver you can ignore
the warning.

Check with `ls -l /dev/udmabuf` and `id`. If the device is missing, load it with `sudo modprobe udmabuf`. Then give
your user access with a rule in `/etc/udev/rules.d/70-longshot-udmabuf.rules`, one of:

1. **On a desktop:** `SUBSYSTEM=="misc", KERNEL=="udmabuf", TAG+="uaccess"` grants the device to the user at the screen.
2. **Over SSH or as a service:** create a `udmabuf` group with only the game's user in it, and use
   `SUBSYSTEM=="misc", KERNEL=="udmabuf", GROUP="udmabuf", MODE="0660"`.

Apply it with `sudo udevadm control --reload-rules` and
`sudo udevadm trigger --action=add /sys/class/misc/udmabuf`, then log out and back in after a group change. Never run
the game as root or make the device writable for everyone.

## The sandbox

The sandbox is **off by default**: the game, and every mod, can do anything your account can. To turn it on, start
the game with the environment variable `HOS_SANDBOX=1` (`longshot_env.txt` can't set it).

With it on, the game can read its own folder and write its own files (saves, settings, caches, logs), nothing else of
yours, and has no network. Longshot (the program you start) does the rest for it, with its own checks:

- **Controllers:** Longshot reads your pads and passes the game their buttons, sticks, motion and rumble (including HD
  rumble, DualSense haptics and Xbox trigger motors). It needs SDL3: `SDL3.dll` in the game's `bin\` folder or beside
  Longshot on Windows, `libSDL3.so.0` on Linux (beside Longshot, or the system's).
- **Your files:** Longshot opens the game's files in your folders (saves, settings, caches, mods) for it; no
  permission on them changes.
- **Settings, crash reports, links and downloads** are handled by Longshot.
- **Mods' network:** a mod you allowed to reach a server goes through Longshot, limited to what its manifest declares.

If something breaks only with the sandbox on, start once without `HOS_SANDBOX` to compare and report both logs: their
`sandbox:` lines say what was allowed. Headsets: see [Headset](#headset). Details: [the
sandbox](../dev/reference/sandbox.md).
