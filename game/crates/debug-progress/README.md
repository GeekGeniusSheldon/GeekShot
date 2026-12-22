# debug-progress

The catalog behind the Progress and Collectibles pages of the Insert menu's Cheats (the system mod `system/debug-progress`, through `longshot/progress-host`). It reads the game's saved flags from the player's own RomFS, names them and groups them into the story's parts, the side quests and each area's collectibles. It also plans the changes that mark a group done or not done. Pure Rust, no `unsafe`, tested without the game. Nothing of the game is in it except the story's order, the words that tell which group a flag belongs to, and the table of prizes ([`groups`](src/groups.rs)). The design is in [docs/dev/reference/debug-progress.md](../../../docs/dev/reference/debug-progress.md).

## Main parts

- `extract`: the whole read, through the `Files` trait. The game gives its RomFS and the tests give a fake one. A catalog is whole or none: a file that cannot be read fails it, naming the file. `sources` lists every file it reads, for the cache's key.
- `raw`: the GameDataList (hashes only), every flag of a slot's save, named by hashing the strings of the event flows and logic files.
- `uses`: where the game sets and reads each flag (logic files, event flows), so the pages can group flags by place.
- `catalog`: what the pages show (`Catalog`, `Group`, `Chest`, `Area`, `Gift`), and its JSON for the game's cache.
- `groups`: the groups' table (`GROUPS`), the prizes (`PRIZES`) and the rules that assign each flag and chest a group.
- `plan`: a group's state from the values read (`GroupState`), and the changes (`Change::Flag`, `Change::Gift`) that mark it done or not done.

## Used by / uses

Used by `api` (`services::progress_host`, behind its `progress` feature), which makes the catalog on a thread, keeps it in the game folder's `cache/debug-progress/`, and turns a plan's changes into `game_core::edits`. Uses `content` (BYML, SARC, MSBT), `serde` and `serde_json`.

## Tests

```
cargo test -p debug-progress
```

The extract runs over a RomFS the tests build themselves; `content`'s host is `host-sys`'s fake.
