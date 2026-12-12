# repo-checks

The repository's own rules, game-free, as Rust tests (`cargo test -p repo-checks`; tests/README.md): the rules about
the whole tree that belong to no one crate. Each `tests/<rule>.rs` is one rule, or a few closely related ones: doc
anchors and commands, the switch table, the game's line (game_boundary), the game's title, third-party crates' sources,
the build tools' pins and workflows, the menu's credits and translations' sources, and every folder's `wiring.toml`
text rules (`tests/wiring.rs`).

`src/lib.rs` holds what they share: the checkout's root, its tracked files, a walk of a folder, `Failures` (a rule's
failures reported together). Nothing here builds or runs the game; a rule that asks cargo or a compiler skips when it
is missing.
