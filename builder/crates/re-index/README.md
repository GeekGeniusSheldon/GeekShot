# re-index

The [reverse-engineering](../../../docs/dev/reference/reverse-engineering.md) code index of the player's own game:
what the lift's discovery knows of each function, written as tab-separated facts, and the queries over them. The
developers' `longshot-builder dev facts` and `dev disasm` and the mod authors' `Longshot.exe mod re`
([tools](../../../docs/modding/tools.md#re)) are this crate's; `scripts/re.py` loads the same facts into SQLite.

## Main parts

- [`src/facts.rs`](src/facts.rs): `discovered` (an image folder and its discovery, as the lift has them), `write` (the
  facts' files: `functions`, `calls`, `refs`, `consts`, `strings`, `pointers`, `symbols`, `stores`, each file's
  columns in its doc), `disasm` (a range's instructions, each branch with its target) and `range`.
- [`src/index.rs`](src/index.rs): `make` and `make_from` (an index: the facts and `index.json`, written whole under a
  root and named in its `current`), `Index` (an index opened, each file read when a query needs it) and its queries
  (`function_info`, `calls`, `xrefs`, `strings`, `constants`, `vtable`, `vslot`, `disassembly`), each an `Answer`
  (rows, a record or lines) as JSON or text.
- [`src/testkit.rs`](src/testkit.rs) (feature `testkit`): a small synthetic image and its plan, for the tests here and
  modtool's.

## Used by / uses

Used by `longshot-builder` (`dev facts`, `dev disasm`) and `modtool` (`mod re`). Uses `a64`, `cfg`, `image`, regex
(`strings --regex`), serde_json and sha2 (the image's digest).

## Rules it keeps

- Everything it writes or answers is made from the game: an index lives in the builder's cache (`<cache>/re/<build>-<generation>`)
  or a developer's `~/.cache/longshot-dev/re`, never in a mod, a commit or a chat; `index.json` carries the notice.
- An index is written whole (into a folder of its own, then moved in place) and never changed after; `current` is
  replaced by a rename, and an index a query holds open (`Index::open` holds its `index.json` shared) is never
  removed (one is marked `gone` while held exclusively, then removed; a query that holds it after the mark leaves
  it), so a query never reads half of one or a mix of two. Making one (its folder put in place, `current`, the
  older ones removed) is done under the root's `.lock`, exclusive; `Index::current` reads `current` and takes its
  hold under the same lock, shared, so it never opens an index being removed.
- An index's folder name is made of hex digits alone (an image's build id is not trusted to name a path), and
  `current` is read only when it names such a folder.
- `dis` refuses an image that is no longer the one the index was made of: the SHA-256 of the bytes it decodes (as
  `scripts/function_map` checks it), and an index without one.
- The queries have `scripts/re.py`'s meanings and keys.

## Tests

```
cargo test -p re-index
```

[`src/facts/tests.rs`](src/facts/tests.rs) covers each fact file and the disassembly, and
[`src/index/tests.rs`](src/index/tests.rs) each query, over the synthetic image (no game data).
