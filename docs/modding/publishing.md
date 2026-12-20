# Running your own mod index

Players get mods from **sources** they add, in the launcher or with `Longshot.exe mod source add`, and from the
Longshot mods index, which every player has from the start ([below](#the-default-repo)). Anyone can run an index of
their own: a signed `longshot-repo.json` that players add as a source, built and signed with the same tools as the
official one. This page is how to run one, step by step, and how the builder reads and trusts every kind of source.
The source commands are in [the tools](tools.md#sources-and-the-store); the store a player's mods are installed into
is in [the mod store](https://git.magicbean.dev/MagicBeanDev/Longshot/src/branch/main/docs/dev/reference/mod-store.md).

## When you'd want one

Most authors don't need an index. To share a mod you have two simpler ways:

- **List it in the Longshot mods index**, which every player already has: host it, tag it, submit it
  ([how](#publish-to-the-longshot-mods-index)).
- **Share its git repository.** A single mod's git address is a source of its own, with its tags as its releases and
  no index or key ([the kinds of source](#the-kinds-of-source); [your first mod, step
  9](getting-started.md#9-check-and-share-it)).

Run an index of your own when you want **several mods behind one address, signed by you**: a community's collection
(a speedrun group's tools, a translation team's mods), a staging index to try releases on before they go public, or
mods the official index won't take. Players add it once, accept your key, and get every mod in it, with updates.

## Run your own index

An index is two files: `longshot-repo.json` ([the format](#a-repo-longshot-repojson-v1)) and its signature,
`longshot-repo.json.sig`. You build them with the official index's own tools, in
[MagicBeanDev/LongshotMods](https://git.magicbean.dev/MagicBeanDev/LongshotMods): one submission file per mod in,
the signed index out. Its
[README](https://git.magicbean.dev/MagicBeanDev/LongshotMods/src/branch/main/README.md#the-tools) lists the tools
and says how the official index uses them. The commands below run from the root of your copy.

1. **Get the tools.** Fork LongshotMods on any forge (or clone it and push it to a repository of your own). The tools
   need Python 3.11 or newer and `git`; signing also needs OpenSSL 3 or Python's `cryptography` package. Delete what
   is the official index's: the submissions under `mods/`, and the old `longshot-repo.json`, its `.sig` and the
   `.lsmod` at the root. `site/` (the official website) and `.forgejo/` (its pull-request check) are optional.
2. **Make a key** (already running an index made with `mod publish`? Keep its key, its URL and its files:
   [moving an index from `mod publish`](#moving-an-index-from-mod-publish)).

   ```sh
   python3 -I tools/keygen.py ~/keys/my-index.pem
   ```

   It writes a new Ed25519 private key to that file (readable only by you; it never writes over a file) and prints
   the public key in base64: your index's `key`, the one players accept. `openssl genpkey -algorithm ed25519 -out
   ~/keys/my-index.pem` makes one too; its public key is `openssl pkey -in ~/keys/my-index.pem -pubout -outform DER |
   tail -c 32 | base64`. Keep the private key out of the repository (its `.gitignore` refuses `*.pem` and `*.key`),
   secret and backed up: players' builders accept only this key for your index.
3. **Add the mods.** One file per mod, `mods/<owner>/<name>.toml`, where `<owner>/<name>` is the mod's `id` in its
   `mod.toml`. A release is a commit of the mod's git repository, or a package (`.lsmod`) at HTTPS URLs with its
   content hash; the index only points at it, and nothing of the mod's is copied into your repository:

   ```toml
   owner_id = 1                 # a positive number (see below)
   summary  = "Your hearts on the HUD."
   tags     = ["hud"]

   [[release]]
   version = "1.2.0"
   tag     = "v1.2.0"           # optional; when given it must name the commit
   git     = { url = "https://github.com/mooki/heart-tracker.git", commit = "<the full commit id>" }

   [[release]]                  # or a package the author hosts
   version = "1.3.0"
   files   = ["https://example.org/mods/mooki.heart-tracker_1.3.0.lsmod"]
   sha256  = "<the content hash `Longshot.exe mod pack` prints>"
   ```

   LongshotMods' README ([a
   submission](https://git.magicbean.dev/MagicBeanDev/LongshotMods/src/branch/main/README.md#a-submission)) has every
   key. `owner_id` is required: the official index compares it with the owner's account on git.magicbean.dev, in its
   pull-request check, but the build only checks it is a positive number, so in your index any number you keep the
   same for one owner will do. Check a submission before you build: `python3 -I tools/check_entry.py
   mods/<owner>/<name>.toml` fetches the release's files and prints its content hash and the entry it will add.
4. **Build the index.**

   ```sh
   python3 -I tools/build_index.py --key <your public key> --name "<your index's name>" --out build/longshot-repo.json
   ```

   It fetches each release's files as a player's builder will and judges them by the official index's rules: the
   manifest's `id` and `version` match the submission, no unmodified game files, keys or compiled programs, at most 2 MiB of
   script, an open licence, and each required dependency met by a mod of the index. A release that fails is left out,
   with an alert in what it prints; the rest is written. Those rules are in `tools/modindex/` (`release.py`,
   `content.py`, `licenses.py`): your fork may change them, and is then yours to answer for. Nobody approves releases
   in your index but you: the official index's approvals happen in its pull requests, which a build doesn't look at.
   `--name` is the name players see (without it, the official index's, "Longshot mods"). Git ignores `build/`, the
   output folder.
5. **Sign it.**

   ```sh
   python3 -I tools/sign_index.py --index build/longshot-repo.json --key-file ~/keys/my-index.pem --expect <your public key>
   ```

   It writes `build/longshot-repo.json.sig` beside the index, after checking the index is one Longshot reads and the
   key file's public key is the one you expect and the index names.
6. **Check it** as a player's builder will, before and after you host it:

   ```sh
   python3 -I tools/verify_index.py build/longshot-repo.json --key <your public key>
   python3 -I tools/verify_index.py https://<where you host it>/longshot-repo.json --key <your public key>
   ```

7. **Host the two files** side by side on any HTTPS host that serves them as they are: the signature must be at the
   index's URL with `.sig` added, and the index's URL must end in `/longshot-repo.json`. Copy both from `build/`
   (which git ignores) to the root of a branch of your fork, commit them there and use the raw file's address (on Forgejo or Gitea
   `https://<forge>/<owner>/<repo>/raw/branch/<branch>/longshot-repo.json`, on GitHub
   `https://raw.githubusercontent.com/<owner>/<repo>/<branch>/longshot-repo.json`), or put them on a static site.
   The address must stay the same from one update to the next, so not one that names a release's tag. A git address
   works too when the two files are at the root of the repository's default branch, but only on a PC that has `git`
   installed, which most Windows PCs do not.
8. **Give players the URL and the key.** They add the index's URL in the launcher (**Add mods**, then **Manage
   repositories**: paste it, check the key it shows, add it) or on the command line: `Longshot.exe mod source add
   <url>` shows its name, key and mods, and once the key is checked against yours, `Longshot.exe mod source add <url>
   --accept-key <the checked key> --yes` adds it. With `--accept-key` the index is fetched again and taken only if
   signed by that key; `--yes` alone accepts whatever key the second fetch names. The game's Mods tab cannot add a source: once added in the
   launcher, its mods show there too. Put your public key where players can check it (your fork's README), so they
   can compare it with the one they are shown.
9. **Publish an update.** Add the new release to the mod's file (a new `[[release]]` at the end; a new mod is a new
   file), then build again, giving it a copy of the index you host now, and sign and upload both files again,
   together:

   ```sh
   python3 -I tools/build_index.py --published <the published longshot-repo.json> --key <your public key> \
     --name "<your index's name>" --out build/longshot-repo.json
   ```

   With `--published`, every release already published is carried over as it is, never fetched again, so a host that
   is down or a tag that moved can't take a published release away; only new releases are fetched and judged.
   `sign_index.py` also takes `--submissions . --published <the published longshot-repo.json>`, and then refuses to
   sign an index that is not the published one plus what your submissions add. A release never changes, and a version
   is never released twice: to take a bad release back, add `withdrawn = "<the reason>"` to it, and it stays in the
   index, marked withdrawn. Players get the update when their sources are refreshed.
10. **A lost or changed key.** Without the private key you cannot sign the index again, and a new key makes every
    player's refresh fail (`key_changed`) until they accept it on purpose: `Longshot.exe mod source add <url>
    --accept-key <new public key> --yes`. Tell them first, and how to check the new key.

### Moving an index from `mod publish`

Builders before this change had a `mod publish` command, which wrote and signed the index itself. An index it made
is read by players as before; to update it, move to the tools without changing anything players have:

- **The same URL.** Keep serving `longshot-repo.json` and its `.sig` where they are now, and the packages `mod
  publish` copied beside them at the URLs the index names: a published release never changes.
- **The same key.** Its public key is the index's `key`. A PEM written by `mod publish --new-key`, or by `openssl
  genpkey`, is what `--key-file` takes as it is, and so is the 32-byte seed raw or as 64 hex digits. A seed kept in
  base64, which `mod publish` also took, is not: decode it into a new file only you can read,
  `(umask 077 && base64 -d seed.b64 > ~/keys/seed.key)` (a file that already exists keeps its permissions), and give
  that file (keep it as secret as the PEM).
- **The same name.** Give `--name` the index's `name`, or the name players see changes.
- **The current index as the first `--published`.** Download the hosted `longshot-repo.json` and build with
  `--published` pointing at it: every mod and release in it is carried over as it is, so you need submission files
  only for the mods you add releases to, with the new `[[release]]` in them (a release already published may be
  listed too, pinned the same way: the same commit, or the same files and `sha256`). Run `verify_index.py` on the
  hosted URL first: the tools read an index as Longshot does, except that a release's `git` URL must be `https://`,
  so an index with a release `mod publish --git` pinned at an `ssh://` or `user@host:path` address can't be carried
  over.

**Never put unmodified game files in it**: no dumps, keys, the game's code, or anything else made from the game
(extracted assets, generated `*.skeleton.gltf`). A mod may ship its changes to game files, best as [asset
patches](files.md#asset-patches), which copy the spans the diff finds from the player's game and store every other byte literally
(your changes, and possibly unchanged bytes beside them, up to the whole file: [what a patch stores](lspatch.md)); a whole modified file is shown with a warning.

## The kinds of source

| Source | What it is | Its releases |
|---|---|---|
| **A repo** | an index of many mods, `longshot-repo.json`, signed: at the root of a git repository, or at an HTTPS URL (a static site) | the index's entries |
| **A single mod in git** | a git repository with `mod.toml` at its root, or at a folder (`--path DIR`, or `?path=sub/dir` in the URL) | its tags, each the version its `mod.toml` has there (the newest 32 tags); a tag named as a version (`v1.2.0`, `1.2.0`) is one only when its `mod.toml` says that version; with "follow the branch" (`--follow-branch`) the default branch's newest commit too, as a pre-release |
| **A single `.lsmod`** | an HTTPS URL to a package | one release, a new one when the file at the URL changes |

A git URL is `https://...`, a forge's repository page, `ssh://...` or `git@host:path`; it is fetched shallow, with the
PC's `git` program (without one, use the index's HTTPS URL). A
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
      "description": "Draws Link's hearts in a corner of the screen, and how many he lost since the game started.",
      "source_code": "https://git.example.org/mooki/heart-tracker",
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

- `v` is 1. **A key the reader does not know is ignored**, so the format can grow without leaving the builders
  players have behind (a change they must not misread is a new `v`). Builders before this rule refuse an index with a
  key they don't know, the whole index: a field is written into an index only once every builder players still use
  reads it (LongshotMods' `build_index.py` holds `requires` and `game_builds` back until then).
- A mod's `id` is its manifest's; `name`, `summary`, `description`, `source_code`, `tags`, `icon`, `screenshots` and
  `updated` are optional: what a list shows before the mod is installed (the builder downloads the pictures, capped in
  size, and the game never fetches anything itself). The signed index describes the newest live version.
  A `description` may hold the manifest's [line breaks](manifest.md#line-breaks), but builders before that rule refuse
  the whole index for one: until every builder players still use reads them, an index carries it on one line (each
  line break a space). LongshotMods' tools do so
  ([LongshotMods #43](https://git.magicbean.dev/MagicBeanDev/LongshotMods/pulls/43)): a mod's description given in a
  submission's `[[release]]` table may have line breaks, and the site's `listing.json` keeps them. The tools still
  refuse a release whose own `mod.toml` has one in its description (a build leaves it out), until a Longshot release
  reads them: a player's builder reads that `mod.toml` when it installs the release, and a builder from before the rule
  refuses it.
  The site uses `listing.json` alongside it to show each version's description, Markdown and gallery. The
  name and icon are shared. For the fields read from a release and how to override them, see
  [submitting a mod](submitting.md#3-submit-it). The installed files still come from the pinned release.
- A release has `version` (a manifest version), `api` (the major of the manifest's `api`), `sha256`, `size` (its files'
  bytes), `permissions` (the manifest's), and its files one of two ways (or both):
  - **`files`**: release files, `.lsmod` packages at HTTPS URLs, each holding the same files (mirrors);
  - **`git`**: a commit of a git repository (`url`, the full `commit` id, and `path`, the mod's folder in it). On
    GitHub, GitLab, Codeberg and git.magicbean.dev the builder downloads the host's `.tar.gz` of the commit first, so
    the player needs no git; it goes on to git when the host is another or the archive's files don't have the
    release's `sha256`.
- A release may also say, all optional: from its `mod.toml`, `api_minor` (the minor of `api`, which decides what
  fits a 0.x API), `dependencies` (as the manifest writes them) and `licence` (its `license`, an SPDX expression; the
  reader takes `license` as the key's name too), `requires` (its API features), `min_nightly` (its `minNightly`) and `game_builds` (its `game.builds`,
  left out for every build); from the submission, `prerelease` (a [beta](#betas-and-what-a-release-needs)) and
  `withdrawn` (taken back: never offered as the newest, an update or a dependency, and not installed unless named by
  its version); and, from the
  release's files, `replaces_game_files` (it ships a whole file in `romfs/` or `romfslite/`; [asset
  patches](files.md#asset-patches) alone do not count), which the tools set themselves.
- Refused too: a release with neither `git` nor `files`, a URL that is not HTTPS (git's may also be `ssh://` or
  `user@host:path`), a hash that is not 64 lower-case hex digits, an id, a version, a feature's name or a build id the
  manifest reader would refuse, and an id, or a mod's version, twice.

### Betas and what a release needs

An install or an update takes **the newest release that loads on the player's Longshot**, judged before anything is
fetched by the loader's own check of a mod alone: its `api`, a `longshot >= ...` in its `dependencies`, its
`min_nightly`, its `game_builds` and its `requires`. A newer release that would not load is **held back**: the player is told why (`1.3.0
needs Longshot >= 4.2.0; this is 4.1.0`) and is not offered it as an update. So a mod ships one id, and a release
for a newer Longshot simply waits for the players who don't have it yet. Before the player's first game build, the
Longshot judged for is the one their builder is (a stable's release; a nightly counts as newer than every release, and its number is what `min_nightly` is
compared with).
A build in `game_builds` matches by its start (the 8 digits a dump is checked by, or the whole id). A feature in
`requires` that this Longshot does not know holds a release back; whether this game build places a known one's hooks
only the game can tell, and its loader says so at the start.

A release marked `prerelease` is a **beta**: it is offered only to the players who asked for that mod's betas (the
launcher's *Get beta versions* on the mod's page, `Longshot.exe mod beta <id> on`), and then as one more candidate:
the newest release that loads wins, beta or not (a newer stable beats an older beta). A dependency never resolves to
a beta. Betas use plain version numbers, no `-beta` suffix, and a version is released once: a beta `1.3.0`, then the
stable `1.3.1` with what testing found.

You never write this file by hand: [LongshotMods' tools](#run-your-own-index) build it from one submission file per
mod, reading each release's files as a player's builder will.

### The signature

Beside the index, `longshot-repo.json.sig` is the Ed25519 signature of the index's bytes exactly as served, in base64
(spaces and line ends around it are ignored): at the same URL with `.sig` added, or beside it at the git repository's
root. It is verified with the key the player accepted, never with the key the file names, and that key must be the
accepted one.

LongshotMods' `sign_index.py` writes it ([step 5](#run-your-own-index)), and its `verify_index.py` checks a pair of
files as the builder does.

## Accepting a key

A repo's key is accepted **when the player adds the repo**: `source add` shows the key the index names, and adding it
(`--yes`, or the launcher's Add) accepts that key; `--accept-key <key> --yes` accepts only the key given, refusing an
index signed by another. From then on every fetch of the index must be signed by it.

When a repo's index names another key, or its signature does not verify, the fetch is refused (`key_changed`,
`signature`) and the source keeps what it listed before. The player accepts a new key only on purpose: `source add <url>
--accept-key <key> --yes` again, after checking with the repo's author that the key changed. The default repo's key is
built into the builder: it is never asked for, and no other key is accepted for it.

## The default repo

[MagicBeanDev/LongshotMods](https://git.magicbean.dev/MagicBeanDev/LongshotMods), the Longshot mods index, is in
every player's sources without being added: the builder's mod tools add it, so the launcher's Repositories and the
game's Mods tab both have it. Its URL is
`https://releases.magicbean.dev/MagicBeanDev/LongshotMods/longshot-repo.json`, on the release mirror: the index and its signature
are published as the repository's `index-<N>` releases by its CI, and the submissions are on `main`. It is added once, at the
end of the sources, and fetched the first time the sources or their mods are listed. Its key,
`/2K8LBF+S7sVughrFqXczP4V4mjrL0HWrbEm++dKliU=`, is built in. Only the key is special: its mods are installed through
the same review and permission prompts as any source's.

The player may remove it like any source (`source remove`, the launcher's Remove); the builder remembers that it was
added (`<cache>/mods/defaults.json`), so it does not come back. `source add
https://releases.magicbean.dev/MagicBeanDev/LongshotMods/longshot-repo.json --yes` adds it again, with its
built-in key. A builder older than the default repo does not add it; one that shares a cache with a newer builder lists
it as an ordinary repo whose key was accepted.

The index was on `main` before (`.../raw/branch/main/longshot-repo.json`). The builder knows that URL as the default
repo's former one: a source at it is moved to the new URL when the sources are read, keeping its key and its place in
the order, and fetched again there; a player who had removed it keeps it removed; a mod installed from it updates from
the new URL. `source add` with the former URL adds the repo at its new one. A builder older than the move keeps the
former URL: once `main` no longer has the index, its refresh of the default repo fails (what it listed before stays)
until the builder is updated.

## Publish to the Longshot mods index

You need no index of your own to reach every player. The Longshot mods index lists mods kept in their authors' own
git repositories: it holds no mod's files. To list yours:

1. **Host the mod in a public git repository** of your own, with `mod.toml` at its root or in a folder. GitHub or
   GitLab are good choices; any git host served over HTTPS works.
2. **Tag a release.** Raise `version` in `mod.toml`, commit, and push a tag named as that version (`v1.2.0` or
   `1.2.0`). Check the mod first with `Longshot.exe mod check` ([the tools](tools.md)).
3. **Submit each release:** on the mods website, [longshot-mods.magicbean.dev](https://longshot-mods.magicbean.dev/submit/), or with a pull request to
   [MagicBeanDev/LongshotMods](https://git.magicbean.dev/MagicBeanDev/LongshotMods) adding `mods/<owner>/<name>.toml`,
   where `<owner>/<name>` is the mod's `id` (a later release adds a `[[release]]` to that file). [Submitting a mod](https://git.magicbean.dev/MagicBeanDev/LongshotMods/src/branch/main/docs/submitting.md)
   says what the file holds and what is checked.

A release is in the index within 10 minutes of its pull request being merged. Most releases need no one to look at them. A reviewer approves
a release first when it is built into the game, asks for `unsafe`, or asks for a permission of medium risk or higher that
its last listed release did not have. A release with modified game files needs no approval: the index shows a warning
beside whole files, and none for [asset patches](files.md#asset-patches).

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
