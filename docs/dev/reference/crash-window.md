# Crash window

The builder starts the game (`longshot-builder play`) and waits for it. When the game crashed, the builder says so; in its
windows (no `--output`, a person looking: [output](build.md#output)) it shows a window that offers **Report automatically**, **Report manually**, **Open the log folder**,
**Save diagnostics** and **Close**. Nothing leaves the PC unless the player presses **Send** (or opted in to automatic
sending, below). The crash records are the builder's too: the game writes no file of them, starts no helper and shows
no window. Crash records and logs themselves are covered in [developing](../developing.md#crash-records).

## Parts

| Part | What it does |
|---|---|
| [`builder/crates/crash`](../../../builder/crates/crash) | After the game: whether it crashed, the reports, their sending. `src/facts.rs` decides (verdict, cause, stage); `src/report.rs` builds the reports; `src/post.rs` posts them with `curl`; `src/record.rs` writes the crash and unclean records; `src/store.rs` reads and writes the files of `bug-reports/`; `src/redact.rs` is the one redaction rule (the game's log as the builder copies it, the builder's log, the reports); `src/flow.rs` drives the window's pages |
| [`builder/crates/ui`](../../../builder/crates/ui) | The builder's Slint windows, the crash window among them |
| [`builder/crates/build-core/src/crash_block.rs`](../../../builder/crates/build-core/src/crash_block.rs) | The crash block the builder hands the game, and what the builder reads of a crashing game from outside |
| [`host/hos_crash_record.c`](../../../host/hos_crash_record.c) | The game's half: the block mapped, a crash's numbers written into it, the wait for the builder |
| [`assets/addresses.ini`](../../../assets/addresses.ini) | `crash_reports` (the telemetry endpoint, which keeps the reports where only the team reads them) |
| `longshot_crash.ini` | In the game folder, written by the launcher: `send=1` sends reports without asking |

## How it runs

1. `longshot-builder play` starts the game with a crash block (`LONGSHOT_CRASH_BLOCK`: Linux a memory file, Windows a
   mapping and two events) and waits for it to end. `longshot-builder game` (dev.py, the checks) does the same and
   records a crash the same way, with no window and nothing sent: a line on stderr names the record (none under
   `--wait-for-debugger`, whose debugger owns the stops). The builder loads nothing of the game's and never Vulkan.
2. A crashing game (a fault, `hos_fatal`, a renderer FATAL) writes numbers into the block only: the signal or
   exception, the registers, the guest's registers, a reason's index, its thread, and on Linux a bounded copy of its
   two stacks (16 KB and 8 KB, a `write()` from the stack into the block's file, so a bad address is an error and
   never a second fault). Then it waits for the builder:
   - Linux: it stops itself (`SIGSTOP`). The builder's wait sees the stop, reads `/proc/<pid>/maps` and the stacks
     (`process_vm_readv`, from outside: the game's seccomp filter refuses that call to the game) and lets the game go on
     (`SIGCONT`) to its `CRASH:` lines and its end. Where Yama refuses the read (`ptrace_scope` 3; at 2 a game in the
     private folders' user namespace is still the builder's to read, the builder owning that namespace), the record
     uses the game's copies and says so (`stack_source`).
   - Windows: it sets the request and waits (10 s at most). The builder reads the exception and context the game
     copied into the block, lists the modules and walks the stack with dbghelp through the process handle it holds,
     takes the minidump when `HOS_CRASH_MINIDUMP` asks, and sets done.
3. Once the game has ended, the crate's `after_run` writes the run's record into the game folder's
   `bug-reports/pending/` (an organized folder's `diagnostics/bug-reports/pending/`) (`crash-<UTC>.txt`, never over another; the newest 15 kept): the crash it read, else an unclean record when the game
   neither ended cleanly (the block's `ended` word, written at every clean exit) nor ran its crash handler (killed, out
   of memory, ended before it set the block up). The run's log is found by the record's `run_id`. It also reads the
   run's settings file (the profile's `settings/settings.toml`, else the game folder's `settings/settings.toml`,
   `config/` in an organized folder), and the game folder's `longshot_defaults.ini` and `longshot_version.txt`. A crash before the block is mapped is an
   unclean record only, as a kill is.
   A crash (not an unclean end) with a ray tracing row on in the run's settings file takes those rows and the preset out
   of it (`crash::safe`: a setting at its default has no line), so the next start has ray tracing off; the player turns
   it on again in the menu. A row set only for the run (`--set`, `LONGSHOT_SET`, `RX_VK_RT`) is not in the file.
   A crash or an unclean end before any map is loaded (shader preparation included), with Frame generation Fixed at 3x
   or more in the file, takes both frame generation rows out of it, so the next start has it off and a multiplier of 2x:
   a card that cannot take the multiplier would otherwise stop every start, before the menu is there to turn it off in.
   The file is read as the game reads it (a setting by its key under any table) and the rest is kept as written. Left
   alone: Off, 2x and Auto (which picks its own), a quit, a crash once a map is loaded, an end for memory, the game's
   files, Vulkan or the window, a run whose frame generation was set for it alone (`--set`, `--settings`,
   `LONGSHOT_SET`, `RX_VK_FRAMEGEN=0`), and a run whose settings writer had not ended 10 s after the game. The run's log
   gets a `[builder crash]` line with the stage and the multiplier. The window, the `crash` event and a record shown at
   the next start say what was turned off, or that the file could not be rewritten (also with `send=1`), and the reports
   hold the settings as the run had them (`bug-reports/turned-off.txt`).
4. The verdict, the cause and the stage are decided as the game's own crash window decided them before, rule for rule.
   These are not crashes, and the builder says nothing for them: a normal exit (0) and a quit (the record's
   `quit_asked: yes`, from the block's `quit` word).
   One cause is newer than that window: a stop at an address in a mod's code module (`exefs/subsdk<n>`, built into the
   game) names the mod. The game finds the module in the build's list, `exefs_modules.txt`, by the base and size it
   gives (`host/mod_module.h`), and ends its `FATAL:` line with `, in the code module <file> of the mod "<name>"`;
   `facts.rs` reads the name from that line, ahead of the game's own causes. Any other address is said as before. A start
   the host stopped because of a mod's module (`mods: not started:`, [import slots](mods.md#not-part-of-the-contract))
   is a start that failed, with the mod named the same way.
5. What it shows depends on `--output`:
   - none, a person looking: the crash window.
   - `text`: what happened, and the record's path.
   - `json`: a `crash` event with the record's path ([build events](build-events.md#the-events)).

The window's pages:

- **Report automatically** shows the full report, every field as sent, and posts it on **Send**. The Sent page says
  the team has it and links nowhere: the reports are kept where only the team can read them. The answer's status is
  kept in `bug-reports/sent/<record>`, so the same crash is not offered again.
- **Report manually** puts a redacted text report on the clipboard, saves it as `bug-reports/pending/report-<UTC>.txt`
  and opens the issue form in the browser.
- **Open the log folder** opens the folder of the run's log.
- **Save diagnostics** writes a zip in `bug-reports/`: the redacted logs, the build's record and `profile.json`. Never
  a save. Nothing is sent.
- **Close**.

The window ignores key repeats and any key or click in a page's first 0.4 s, so keys held or mashed as the game died
press nothing.

With `send=1` in `longshot_crash.ini` (the launcher's **Send crash reports automatically**), the builder posts the same
report with no window and appends `[builder crash] sent on its own (longshot_crash.ini): <answer>` to the run's log. If
sending fails, the window shows as usual.

A record nobody showed is shown at the builder's next start: a crash record, or an unclean end the out-of-memory killer
caused, a day old at most. `bug-reports/shown.txt` lists the records shown. A record goes unshown when no window could
open.

**Report automatically** is offered only for a crash record (not an unclean end), only when `longshot_version.txt` has
`crash_reports=`, and only until sent. The build's finish writes it (`build_driver::folder::version_text`), from
`assets/addresses.ini` when its address is `https://`, only in a build from packaged tools (a `VERSION` or
`version.txt` at the tools' root); a build from a checkout has no Report automatically.

Posting uses the system's `curl` (on Windows `%SystemRoot%\System32\curl.exe`): `--disable` (ignores `.curlrc`),
`--proto =https`, no redirects, 10 s to connect and 25 s in all. It runs without the game's `LD_LIBRARY_PATH` and
`LD_PRELOAD`.

## The report

| Field | From |
|---|---|
| `version` | The log's first line |
| `release` | True when the version is a channel's ([releases](releases.md)) and the log's source fingerprint matches `longshot_version.txt`'s `source=`. A sorting label, not proof |
| `os`, `cpu`, `gpu`, `renderer` | The log's `report:` lines (from `host/rx_backend.c` and `gpu/vk/vk_main.cpp`) |
| `map` | The last `map:` line before the crash |
| `options` | Every setting, changed ones first, up to 4000 characters |
| `crash` | The `CRASH:` lines, up to 80; a library is named by its module, not its path |
| `log_tail` | The 150 lines before the first `CRASH:` line, 300 characters each |
| `client` | Always `"Longshot"` |

**Never sent:** register and memory rows (they hold game memory), key and pad bindings, the microphone's name, hardware
hashes, audio device names, any file. The user's name and home folder are replaced (`~`, `%USERPROFILE%`, `<user>`);
the server does it again. The game logs raw: the builder redacts each line as it copies the game's output into the log
(`build_core::game_log`, by `crash::redact`).

## Out of memory (Linux)

The OOM killer ends the game with SIGKILL, and systemd may then stop the game's whole scope. So the builder:

- reads the game's cgroup `memory.events` `oom_kill` count once the game has started;
- moves itself into its own `longshot-crash-<pid>.scope` (`StartTransientUnit` through `busctl`; not possible in a
  Flatpak);
- writes `oom_kill: yes` into the unclean record when the count grew by the game's end.

## Switches

| Switch | Effect |
|---|---|
| `HOS_CRASH_TEST=start` or `=<seconds>` | Crashes the game on purpose (`host/hos_crash_test.c`); read from the environment only, not `longshot_env.txt` |
| `HOS_CRASH_MINIDUMP=1` | Windows: the builder also writes a minidump, `bug-reports/local-only/<record>.dmp` (local only, never sent) |

`HOS_CRASH_WATCH` is gone: the game has no helper to turn off. The game's `--crash-watch` and `--crash-show` went
with it.

## Tests

- `cargo test -p crash`: the decisions (`builder/crates/crash/src/facts/tests.rs`) and a run's end read from made-up
  folders (`builder/crates/crash/tests/after_run.rs`).
- `cargo test -p build-core crash_block`: the block's layout, and a stopped child read from outside (Linux).
- `host/tests/crash/record.cpp`: the game's half (host/hos_crash_record.c) in a tiny child that faults, fails or is
  killed, started and read by the builder's own code (`crash`'s `record_child` example), its records checked.
- `host/tests/crash/mod_module.c`: which mod's code module an address is in, from the build's list.
- `host/tests/game/mod_slots.c`: which import slots a mod changed as the game starts.
- `host/tests/crash/wiring.toml`: the game has no crash helper or window any more.
