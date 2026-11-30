# Publishing a mod: repos, sources and trust

Players get mods from **sources** they add, in the launcher or with `Longshot.exe mod source add`. There is no central
store: anyone can host a source, and a player can add as many as they like. This page is how a source works, for an
author publishing one and for anyone reading what the builder checks. The commands are in [the tools](tools.md#publish);
the store a player's mods are installed into is in [the mod
store](https://git.magicbean.dev/MagicBeanDev/Longshot/src/branch/main/docs/dev/reference/mod-store.md).

## The kinds of source

| Source | What it is | Its releases |
|---|---|---|
| **A repo** | an index of many mods, `longshot-repo.json`, signed: at the root of a git repository, or at an HTTPS URL (a static site) | the index's entries |
| **A single mod in git** | a git repository with `mod.toml` at its root, or at a folder (`--path DIR`, or `?path=sub/dir` in the URL) | its tags: a tag named as a version (`v1.2.0`, `1.2.0`) is that version, any other tag the version its `mod.toml` has there (the newest 32 tags); with "follow the branch" (`--follow-branch`) the default branch's newest commit too, as a pre-release |
| **A single `.lsmod`** | an HTTPS URL to a package | one release, a new one when the file at the URL changes |

A git URL is `https://...`, a forge's repository page, `ssh://...` or `git@host:path`; it is fetched shallow. A
single-mod source is shown as "not from a repo": it has no signature, and what it offers is only what its files say.
The builder computes each of its releases' content hash when it lists them, so what is installed later is checked
against what was listed.

A player may add up to 200 sources. `source add` shows what a URL is (its kind, name, key and mods) before anything is
added; the player confirms (`--yes`).

## Source order and clashes

The sources are in the **player's order** (`source order`). Two sources may offer the same mod id: the first in the
order is the one used, and the others are shown as a clash beside the mod (`search`'s `clash`, the launcher's list).
Releases of two sources are never mixed: an installed mod remembers its source, and updates come from it alone.

## A repo: `longshot-repo.json` v1

```json
{
  "v": 1,
  "name": "Mooki's mods",
  "key": "<the repo's Ed25519 public key, base64>",
  "mods": [
    {
      "id": "mooki/heart-tracker",
      "name": "Heart Tracker",
      "summary": "Your hearts on the HUD.",
      "tags": ["hud"],
      "icon": "https://example.org/mods/heart-tracker.png",
      "screenshots": ["https://example.org/mods/heart-tracker-1.png"],
      "updated": "2026-11-24T10:00:00Z",
      "releases": [
        {
          "version": "1.2.0",
          "api": 0,
          "sha256": "<the mod's content hash: 64 lower-case hex digits>",
          "size": 12345,
          "permissions": ["state.read", "ui.hud"],
          "files": [{"url": "https://example.org/mods/mooki.heart-tracker_1.2.0.lsmod"},
                    {"url": "https://mirror.example.net/mooki.heart-tracker_1.2.0.lsmod"}]
        },
        {
          "version": "1.1.0",
          "api": 0,
          "sha256": "...",
          "size": 11002,
          "permissions": ["state.read", "ui.hud"],
          "git": {"url": "https://git.example.org/mooki/heart-tracker.git", "commit": "<the full commit id>",
                  "path": "mod"}
        }
      ]
    }
  ]
}
```

- `v` is 1. The file is read strictly: **an unknown key anywhere is refused** (a newer format is a new `v`).
- A mod's `id` is its manifest's; `name`, `summary`, `tags`, `icon`, `screenshots` and `updated` are optional: what a
  list shows before the mod is installed (the builder downloads the pictures, capped in size, and the game never
  fetches anything itself).
- A release has `version` (a manifest version), `api` (the major of the manifest's `api`), `sha256`, `size` (its files'
  bytes), `permissions` (the manifest's), and its files one of two ways (or both):
  - **`files`**: release files, `.lsmod` packages at HTTPS URLs, each holding the same files (mirrors);
  - **`git`**: a commit of a git repository (`url`, the full `commit` id, and `path`, the mod's folder in it).
- Refused too: a release with neither `git` nor `files`, a URL that is not HTTPS (git's may also be `ssh://` or
  `user@host:path`), a hash that is not 64 lower-case hex digits, an id or a version the manifest reader would refuse,
  and an id, or a mod's version, twice.

`Longshot.exe mod publish` makes the entry: a package release by default, a git pin with `--git` ([the
tools](tools.md#publish)).

### The signature

Beside the index, `longshot-repo.json.sig` is the Ed25519 signature of the index's bytes exactly as served, in base64
(spaces and line ends around it are ignored): at the same URL with `.sig` added, or beside it at the git repository's
root. It is verified with the key the player accepted, never with the key the file names, and that key must be the
accepted one.

For a static repo, `mod publish --repo DIR --key FILE` adds the release, copies the package beside the index and signs
it. For a repo kept in git, the maintainer signs: `mod publish` without `--repo` prints the entry for a pull request.
`mod publish --new-key FILE` makes a key pair.

## Accepting a key

A repo's key is accepted **when the player adds the repo**: `source add` shows the key the index names, and adding it
(`--yes`, or the launcher's Add) accepts that key. From then on every fetch of the index must be signed by it.

When a repo's index names another key, or its signature does not verify, the fetch is refused (`key_changed`,
`signature`) and the source keeps what it listed before. The player accepts a new key only on purpose: `source add <url>
--accept-key <key> --yes` again, after checking with the repo's author that the key changed. Longshot's own repo, when
it has one, has its key built into the builder, and no other key is accepted for it.

## The content hash

A release's `sha256` is the mod's **content hash**: SHA-256 over `"<path>\n<the file's SHA-256>\n"` for each file the
mod ships, in the order of the paths' bytes, the files being what `mod pack` puts in a package. It is the same hash for
the mod's folder, its package and its git commit, and the same one a mod's trust and the store are keyed by. So where
the bytes came from does not matter: **git's SHA-1 is never what is trusted**, nor a package's own bytes. The builder
checks every install against the hash the source listed, and refuses one that differs.

## Vendored npm packages

A mod ships no `node_modules/` and installs never contact npm. A mod that uses npm packages ships them in `vendor/`
([`mod vendor`](packages.md#npm-packages-in-a-mod)), recorded in `vendor/longshot-vendor.json`: each package's name,
version, licence and content hash. A mod's details (`Longshot.exe mod details <id>`, the launcher's page) list them,
with the mod's own licence, so a player sees what code it carries.
