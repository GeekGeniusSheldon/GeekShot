# NFC tags

The game reads figures' NFC tags through `nn::nfp`. Longshot implements it over tag dumps of the player's own, kept as
files, and, on Windows, over the reader of a Switch 2 Pro Controller plugged in by USB, which the builder holds and
the game asks over its pads connection ([below](#switch-2-pro-controller-reader-windows-usb)). All of it is in
[`host/nn_nfp.c`](../../../host/nn_nfp.c); the Insert menu's NFC tab ([`api/src/services/devices.rs`](../../../game/crates/api/src/services/devices.rs)) is its front.

**No tag dump is ever committed, uploaded or attached to an issue.** The checks build pretend tags in code.

## The tag folder

| Platform | Folder |
|---|---|
| Windows | `%LOCALAPPDATA%\Longshot\nfc` |
| Linux | `$XDG_DATA_HOME/longshot/nfc` (`~/.local/share/longshot/nfc`) |
| Any | `LONGSHOT_NFC_DIR=<folder>` instead |

Every build and the Longshot Launcher share it. One file per tag, directly in the folder. The file name without its
extension is the tag's name in the menu. Names are listed in order, ignoring case, and only the first 256 are kept.
Files starting with `key_` are skipped.

| File | Contents |
|---|---|
| `.bin` | The tag's bytes: 540 (an NTAG215's 135 pages), or 532 or 572 as some tools write them |
| `.nfc` | A Flipper Zero NFC file: `Page N: xx xx xx xx` lines, at least 130 pages |

A file is a figure's tag when its capability container says NTAG215 (`F1 10 FF EE` at `0x0C`) and its model ends in
`02` (byte `0x5B`). Only the plain parts are read: the tag's ID (bytes 0-2 and 4-7) and the model (`0x54`-`0x5B`). The
rest of a real tag is encrypted and not needed. A tag is never written back: the game's application area is kept in
`user/nfc/<tag ID>.area` in the game folder, and every tag shows as registered.

## In the game

The game calls `StartDetection`, polls `GetDeviceState` until a tag is found, mounts and reads it, then stops. In the
NFC tab, **NFC tag** picks a file, **Tap tag** holds it to the reader until the game has read it (so it can be tapped
ahead of time), and **Remove tag** takes it away. The game's read ends with the tag taken off (StopDetection), so the next
time it asks one is tapped again; a tag it has not found yet stays through its stops. As on the console, tapping another
figure while the game has found or is reading a tag ends that read early: the first is taken off (the game is told it
was removed) and the new one held for the game's next look. The same figure's tag again (its UID and model) changes
nothing.

## Switch 2 Pro Controller reader (Windows, USB)

The builder holds the controller over USB ([`build_core::switch2`](../../../builder/crates/build-core/src/switch2.rs),
one of its pads). The game's reader (`host/nn_nfp.c`) asks the controller's reader commands over the pads slot
(`game_builder_switch2`, message type 15): the builder lets through the reader's read-only subcommands alone, answers
at once and works the controller's reply out on a thread of its own, which the game then asks for, so the pads' polls
never wait on the controller. Without the builder's pads (no pads slot) **Scan tag on
controller** says it is unavailable. With the controller connected, while the game waits and no file is held to the
reader, a real tag on the controller is read and, if it is a figure's, given to the game. **Scan tag on controller** saves one to
the folder as `Scanned <ID>.bin`. A tag is read with the figure tags' password first, then without it if refused. The
reader's commands and their answers are documented in a comment in `host/nn_nfp.c`. Nothing is ever written to a tag.

## Switches

| Switch | Effect |
|---|---|
| `LONGSHOT_NFC_DIR` | The tag folder (above) |
| `HOS_NFP_SEARCH=1` | The reader looks for a tag from the start, without the game's NFC screen |
| `HOS_NFP_TRACE=1` | Logs the application-area calls and their results |

`host/tests/nfc/list_cap.c` checks the 256-file list.
