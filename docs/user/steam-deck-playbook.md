# Playing on the Steam Deck

Longshot runs natively on the Steam Deck LCD and OLED (both use the same RDNA2 graphics; the OLED's memory is faster).
This page is the Deck's own install guide: how to build on the Deck, how to put the game in your Steam library and play
it from Game Mode, what the game already sets up for the Deck by itself, and what to expect. The general install guide for
any PC is [getting started](getting-started.md).

**We do not host, store, or distribute game files, ROMs, game dumps, or decryption keys.**

## What you need

- The launcher's Linux AppImage, from [the install page](https://longshot.magicbean.dev/install/).
- Your own copy of the game, at the supported version ([requirements](requirements.md)).
- Room: 10 GB free for the build ([requirements](requirements.md)), besides your copy of the game, which the game reads
  its files from: keep it where it was when you built. An SD card works for the finished game, but stutter when you
  arrive in an area is worse there: keep the game on the internal drive if you can.

## Build on the Deck

1. Switch to Desktop mode: in Game Mode press the **Steam** button, then **Power > Switch to Desktop**. To come back,
   the desktop's **Return to Gaming Mode** icon.
2. Download the launcher's `.AppImage`. Before opening it, enable **Allow executing file as program** in its
   Properties, or run `chmod +x LongshotLauncher-*.AppImage` in a terminal.
3. Open the launcher and follow [the install guide](getting-started.md): its first start (at the end of step 2), then
   [step 3](getting-started.md#3-build-and-play). Its defaults suit a Deck.
4. Leave the build running, plugged in, with the display timeout off: the Deck's CPU takes much longer than a desktop's.
   The launcher finishes by itself, and says what it did, or what went wrong, when it's done.

Build on the Deck itself: the game is compiled for the CPU of the PC that builds it, so a game built on a newer PC may
not start on the Deck, and a finished game folder can't be copied over. If you have a faster Linux PC, it can do the
slow part for the Deck instead: [below](#build-faster-with-a-linux-pc-advanced). Saves you have elsewhere can come
across with [the saves guide](updates-and-saves.md#moving-saves).

## Build faster with a Linux PC (advanced)

A faster PC can do the compiling, the longest part of building the game itself. You copy its compiled files to the Deck,
and the Deck puts the game together from them. It takes a few terminal commands, and works without the launcher.

You need a Linux PC that can run Longshot itself: x86-64 (an ARM PC can't), glibc 2.35 or newer, and the rest of
[the requirements](requirements.md) (Windows can't do this). You also need your copy of the game on both the PC and the
Deck, room for a build on each, and a way to move about 1.5 GB between them: a USB drive or the network. **The
compiled files are made from your game: copy them only between your own machines, and never share or upload them.**

**On the PC:**

1. From [the releases page](https://git.magicbean.dev/MagicBeanDev/Longshot/releases), download
   `longshot-builder-<version>-linux-x64` (the file with no ending after `x64`).
2. Make a folder named `longshot-deck` in your home folder, put the file in it and rename it `Longshot`.
3. Open a terminal and run this, with the path of your own game file:

   ```sh
   cd ~/longshot-deck
   chmod +x Longshot
   LONGSHOT_STORE="$PWD/store" RX_MARCH=x86-64-v3 ./Longshot build --profile "$PWD/profile" --game "/path/to/your game.nup" --prepare-shaders off --output text
   ```

   If it says `fast check: up to date` and compiles nothing, this folder already has a build and `store` stays empty:
   delete the `builds` folder and run it again.
4. When it's done, copy `Longshot` and the `store` folder to the Deck, into a folder also named `longshot-deck` in its
   home folder. Leave the rest: `builds` and `profile` are the PC's own.

**On the Deck**, in Desktop mode, plugged in:

1. Open **Konsole** and run this, with the path of the game file on the Deck:

   ```sh
   cd ~/longshot-deck
   chmod +x Longshot
   LONGSHOT_STORE="$PWD/store" RX_MARCH=x86-64-v3 ./Longshot build --profile "$PWD/profile" --game "/path/to/your game.nup" --output text
   ```

2. Look for `0 of ... units compiled now` near the end: the PC's files were all used. A large number instead means the
   two builds differed; the game still works, the Deck just compiled it itself. Check that both used the same
   `Longshot` file and the same command. To try again, delete the Deck's `builds` folder first (keep `profile`, which
   holds your saves): while the game is built, the command checks nothing else and says `fast check: up to date`.
3. Add `Longshot` to Steam [by hand](#put-the-game-in-steam-and-play-from-game-mode). The `store` folder can be deleted
   once the build has finished, though that gives back little space: the build's own copies of the files share it.

The Deck still prepares the shaders itself, as they depend on its graphics chip and driver, so leave it running until it
says it's done. On one Deck it took about 20 minutes, nearly all of it the shaders; the same Deck building the game
alone, with a slightly newer version, had taken about 25. Keep Konsole open until then; a build started over SSH stops
when the connection closes.

This game is apart from the launcher's: its saves and settings are in `longshot-deck/profile`, and the launcher doesn't
list or update it. For a new version, do the same again with the new file, keeping the Deck's `profile` folder. The PC
builds with its own `profile`, with no upscaler and no mods: once you add an upscaler or a mod with code on the Deck,
the PC's files no longer match, and the Deck builds the whole game itself, at every new version too. How it works:
[the developer docs](../dev/reference/build.md#build-on-one-pc-for-another).

## Put the game in Steam and play from Game Mode

The launcher's **Play** starts the game in Desktop mode, where Steam's Desktop layout can send key presses as well as
controller input, causing one action to trigger two things at once. Play from Game Mode instead:

1. In Desktop mode, open the launcher's **Versions** page and press **Add to Steam** on the version you play (it is
   also in each version's menu). The launcher adds a tile to your Steam library that starts that version with your
   profile; **Remove from Steam** takes it away.
2. Restart Steam if it was running: it shows a new tile only after its next start.
3. Return to Game Mode and start Longshot from your library, with your other games.

A Longshot set up without the launcher can be added by hand: in Steam's **Games** menu choose **Add a Non-Steam Game
to My Library...** and browse to its `Longshot`.

Starting through Steam is how the Deck expects a game to run: Steam gives the game its controller settings, and the
game leaves the Deck's own per-game performance controls (the Quick Access menu's performance page) to Steam - it
knows a clock the player set is the player's, not its own to override.

## The game already knows it's on a Deck

On a Deck the game sets itself up: the **Auto (this PC)** quality preset, when it chooses (a new install, a profile back at
its first-start state, or the preset picked again), picks Minimum's memory trimming and the game's own upscaler, and sets the **Render
resolution** to 100% instead of Minimum's 50%, which on a Deck is 640x400 and is what Deck players report as blurry. That
50% is the preset's floor, not a guess about your Deck: on an integrated GPU or an old card a frame usually pays for its
pixels, half of each side is a quarter of them, and Auto starts low on a PC it has never seen and raises the row once it has
measured the machine in play. Neither half of that reasoning fits a Deck, which has one known graphics chip, one fixed
1280x800 panel and 16 GB of memory, so the row starts at the panel instead and the raising is not needed. At
the Deck's own screen the Output resolution is the panel, so that 100% is 1280x800 on the LCD and the OLED alike. Started
docked, the Output resolution starts at the smaller of the display's size and the game's docked start size of 2560x1440: dock
to a 1080p TV and it starts at 1920x1080, and an Output resolution you saved there stays, including back at the Deck's own
screen. 100% is a share of whatever that size turns out to be: this row is never a cap on the display you chose, which makes
a big TV the place where this row is worth setting by hand. That row **holds**, because the preset's in-play
stepping of the Render resolution does not run on a Deck (from the size Auto gave it there is one way for it to go, and
that way is back to the blur). Measured on an LCD Deck in Kokiri Forest's turn and move cell, the scene that runs worst on
that Deck, 100% costs about 18% of the frame rate against 50% (44 fps against 35, clocks pinned, no frame over 60 ms in
either arm), so a player who wants the frames more than the sharpness can set the row by hand; the game then leaves it
where they put it. The Output resolution starts at your own screen's size, 1280x800 on a Deck at its screen; the
frame-rate cap is its own row, 60 by default, and
two settings measured on Decks ship on there. On SteamOS the game holds the Deck's GPU a step below its peak clock
while the CPU is the limit, which leaves the CPU more of the Deck's power. That clock rule asks the graphics driver what the
render node is (its name, `Custom GPU 0405` or `0932`) rather than the model name the machine carries, which on SteamOS is
the Deck's APU either way; a Deck recognised for its picture by its model alone is a Deck whose driver has renamed the APU,
and it gets the same picture and the same clock rule to earn. Where the GPU is what holds the game back
(roughly, the game waiting for it through more than a tenth of each second for a few seconds), it raises the GPU to the
peak, and keeps it there at least 30 seconds before it tries the lower step again; the exact rule is the renderer's
(`gpu/vk/gpu_clock.h`, `Adapt`). With Threaded rendering set to On (the developer mod's Debug tab; the Deck's Auto
keeps the recorder thread alone) it holds the peak throughout instead, as before this rule. The peak gave +8 to 20%
frame rate on the LCD against the Deck's own clocks, more on the OLED. The rule as a whole gave about 5% better 1% lows
than the peak held throughout, measured on the OLED only (15 W, no frame-rate cap); on the LCD it is not measured yet.
It gives the clock back when it closes (no settings, nothing to install). Under Windows on a Deck the game leaves the
GPU's clock to the driver. And small GPU results are read
a frame late where the game's own console behaviour means it can't be relying on them being finished yet (about +20%
more in busy outdoor views). Leave these alone:

- **The quality preset and the Upscaler row.** If you built with FSR 4 (bringing AMD's own library in yourself),
  switch back to the game's own: the Deck's GPU has no AI accelerators, so FSR 4 runs as ordinary shaders - 15.7 fps
  against 20.6 fps with FSR 3.1 on the same save.
- **The cap at 60:** the game's own scripts expect it.
- **Threaded rendering on Auto:** on the Deck it measured the same or worse; it helps at high frame rates on desktop
  GPUs.

You don't need any of the `longshot_env.txt` switches to play well. If a page or a report ever asks you for one line,
it names the line exactly ([common problems](common-issues.md)).

One thing a player can still raise, per game, is Steam's own GPU clock: Steam's per-game performance settings can take
the clock past what the game's own hold keeps, and measured about 10% more in steady play at Steam's 1600 MHz ceiling.
It keeps the fan up and costs battery, so don't leave it on in a bag or for a child, and put it back when you're done.
Longshot reads the clock setting when it starts and leaves a clock you've chosen to you.

## What to expect

At the worst outdoor save measured (the starting village, standing and spinning the camera): about 21 fps at the
Deck's normal clocks, and about 28 to 31 with the clock raised as above. Indoor areas and dungeons run in the mid 30s.
Camera spins in the castle town cost about 30%, loading into a busy outdoor save stutters for a minute or two while
the world streams in, and the opening movie drops a few pictures at the normal clocks. The frame rates on this page
are from a Deck LCD; the OLED has the same graphics with faster memory, so its numbers should be the same or better.

## If something is wrong

If the game freezes and closes in the starting area or the first dungeon, that problem has a one-line fix named here:
[Steam Deck: the game freezes](common-issues.md#steam-deck-the-game-freezes-and-closes-in-the-starting-area-or-first-dungeon).
For anything else, [common problems](common-issues.md) says what to collect, and
[report slow performance](performance-report.md) says how a stutter report gets answered faster.
