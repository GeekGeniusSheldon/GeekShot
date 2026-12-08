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
not start on the Deck. Saves you have elsewhere can come across with [the saves guide](updates-and-saves.md#moving-saves).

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

On a Deck the game sets itself up: the **Auto (this PC)** quality preset picks the Minimum picture and the game's own
upscaler; Output resolution starts at the screen's own size, 1280x800 on a Deck; the frame-rate cap stays at 60; and
two settings measured on Decks ship on there. On SteamOS the game holds the Deck's GPU a step below its peak clock
while the CPU is the limit, which leaves the CPU more of the Deck's power. Where the GPU is what holds the game back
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
