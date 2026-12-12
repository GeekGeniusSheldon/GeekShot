# System requirements

Longshot runs on most gaming PCs from the last few years. Check the table, then the notes under it for anything your PC
is close on.

| | Minimum | Recommended |
|---|---|---|
| **System** | 64-bit Windows 10 or 11, or 64-bit Linux (glibc 2.35 or newer) | Same |
| **Processor** | 4 cores, x86-64-v3 (AVX2: most CPUs since about 2013): Ryzen 3 3100, Core i3-10100 | 6 cores or more: Ryzen 5 2600, Core i5-8400, or newer |
| **Graphics card** | Vulkan 1.3: GeForce GTX 1060 6 GB or GTX 1660, Radeon RX 5500 XT | With mesh shaders: GeForce RTX 3060, Radeon RX 6600 XT |
| **Video memory** | 6 GB | 8 GB or more |
| **Memory** | 12 GB | 16 GB |
| **Storage** | 10 GB free, besides your game copy | 10 GB free on an SSD |

These come from players' reports, not a promised frame rate: your resolution and settings matter most, and the game
also runs below them.

## Your copy of the game

Version **v131072** (build `e0f3ccfa`), as a `.nup` or `.nx` file, or as a folder with its `romfs` and `exefs`
folders. Other versions aren't supported; the launcher checks your files before it builds. Keep them where they are afterwards: the game reads from
them.

For `.nx`, use an NXFormat 0.2 or 0.3 archive containing the `exefs` and `romfs` folders, such as one made with
NXConvert's `pack-nup`. An archive containing only NCA files won't work. If you already have a supported `.nup`,
you can select it directly.

## If your PC is close

- **4 GB of video memory** should also work, with the in-game *Minimum (4GB)* quality preset.
- **No mesh shaders** (before NVIDIA's RTX 20 series or AMD's RX 6000 series): the game still runs, more slowly.
- **Resizable BAR off** (a BIOS setting many motherboards ship with off): with a separate graphics card, the game can
  run much slower. [Turn it on](https://longshot.magicbean.dev/help/resizable-bar/) if your PC supports it.
- **No AVX2** (some older or budget CPUs): releases won't build. In the launcher, choose the **Main** channel instead:
  it compiles for your CPU, and takes longer.
- **12 GB of memory:** use a lower quality preset, close other programs, and keep swap (the page file) on. Swap avoids
  a crash when memory runs short, but is slow.
- **An AMD APU with shared memory** (a BC-250, a handheld): the start-up memory notice counts the memory the BIOS keeps
  for the graphics with the RAM Linux reports, so a 16 GB board shared between the two does not get it.
- **A hard drive:** it works, but builds are slower. About 2 GB of it stays for quick updates
  ([how it adds up](../dev/reference/build.md#disk-space)).

## Drivers and downloads

Keep your graphics driver up to date. On Linux, use Mesa or NVIDIA's driver: Ubuntu 22.04, Debian 12, Fedora, Arch and
SteamOS all work. [Common problems](common-issues.md) lists each graphics maker's known issues.

The launcher needs an internet connection: it downloads the builder, which brings its own compiler and tools, so there
is nothing else to install.

We don't host or distribute game files: Longshot builds the game on your PC, from your copy.
Next: [install Longshot](getting-started.md).
