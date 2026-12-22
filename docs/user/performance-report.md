# Report slow performance

If the game runs slowly, stutters or hitches, a normal bug report often isn't enough for the team to find out why. This
page shows how to have the game measure itself while it is slow. You only add a few lines to a text file: you don't need
to build anything again or install any tools.

## Before you start: run the benchmark

Run the built-in benchmark once: **F1 → Graphics → Benchmark → Run benchmark**
([the benchmark](graphics-and-controls.md#the-benchmark)). It measures the same three places the same way on every PC, so
the team can compare your numbers with theirs. Pick **1080p** in **Benchmark settings** to compare PCs, or **Your
settings** to measure what you play with. When its results show, press **Copy** and paste them into your report: they
already say your settings, graphics card, driver, CPU and Longshot version. **Last results** shows them again later.

If the benchmark runs well but the game is slow somewhere else, the profiling run below shows why.

## 1. Turn on the profiling mode

In your profile's folder (`%LOCALAPPDATA%\Longshot\data\profiles\<profile>` on Windows,
`~/.local/share/longshot/profiles/<profile>` on Linux: [where the files go](updates-and-saves.md#where-the-files-go)),
create a text file named **`longshot_env.txt`**, next to `profile.json`, that contains this line:

```
HOS_PROFILE=1
```

While it's on, the game records what each part of it is doing all the time, how long each frame takes and what each
stutter was spent on, into a new folder in the [game folder](updates-and-saves.md#where-the-files-go)'s `diagnostics/logs` folder (`logs` in a version from before 4.0), named after the time you started the game
(for example `diagnostics/logs/profile-20261116-190312`). Each start makes a new folder. It makes the game a little slower while it
is on, and the folder grows by roughly 10 to 30 MB a minute.

On Windows, check that the file isn't really called `longshot_env.txt.txt`: in File Explorer, turn on **View → Show →
File name extensions**.

## 2. Play where it's slow

1. Start the game. If it was already running, close it and start it again, because it only reads the file at startup.
2. Go to the place where it runs badly and stay there for **60 to 90 seconds**. Do the same thing the whole time, for
   example stand still, turn the camera or walk one route. Write down what you did.
3. While it's still slow, open the menu (<kbd>F1</kbd>), go to **Gameplay** and choose **Bug report**
   ([what it saves](reporting-and-contributing.md#report-a-bug)).
4. Quit the game normally.

## 3. Send it

Send the team, on [Discord](https://discord.gg/magicbean) or with a [report](https://git.magicbean.dev/MagicBeanDev/Longshot/issues/new):

- the **benchmark's results** (its **Copy** button), if you ran it;
- the **bug report folder** from step 3, and `longshot_log.txt` from that run, in the game folder's `diagnostics/logs`
  folder. With the profiling mode on, the log also records the busiest threads and each thread's share of the CPU every
  5 seconds, the GPU time of each part of a frame, and the times of every frame over 50 ms. In any run, when the game
  gets much slower for a few seconds, it also records what your PC did then: how fast and how busy the processor was, the
  memory, and whether it ran on battery;
- about **how many minutes** into your play the worst slowdowns or stutters were;
- **where** you were in the game, and **what you did** there;
- your **settings**: the quality preset, render resolution, upscaler, frame generation and V-Sync (or a screenshot of
  the menu);
- your **graphics card and driver version**.

Send nothing else from the game folder: no game files, keys or saves, and not the `profile-...` folder. It names places in
the game's code, so it is made from the game and stays on your PC
([the rule](../../CONTRIBUTING.md#the-rule-with-no-exceptions)). Keep it until your report is answered: the team may ask
you for another run.

## 4. Turn it off again

Delete `longshot_env.txt`, or the lines you added to it. Measuring costs a little speed, so don't leave it on while you
play normally. Delete the `profile-...` folders in `diagnostics/logs` once your report is answered: the game doesn't
delete them itself.

If you already had a `longshot_env.txt` before step 1 (with a workaround from [common problems](common-issues.md), for
example), add the lines to it rather than replacing it, and remove only those lines afterwards.
