# Publishing a mod: repos, sources and trust

Players get mods from **sources** they add, in the launcher or with `Longshot.exe mod source add`, and from
MagicBeanDev's own repo, which every player has from the start ([below](#the-default-repo)). There is no central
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

- `v` is 1. The file is read strictly: **an unknown key anywhere is refused** (a newer format is a new `v`).
- A mod's `id` is its manifest's; `name`, `summary`, `description`, `source_code`, `tags`, `icon`, `screenshots` and
  `updated` are optional: what a list shows before the mod is installed (the builder downloads the pictures, capped in
  size, and the game never fetches anything itself). `description` and `source_code` (an `https://` page where the
  mod's source can be read) are its newest release's manifest's `description` and `sourceCode`: `mod publish` copies
  them. An index with either is refused by a builder older than these two fields.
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

The Longshot mods index lists mods kept in their authors' own git repositories: it holds no mod's files. To list yours:

1. **Host the mod in a public git repository** of your own, with `mod.toml` at its root or in a folder. GitHub or
   GitLab are good choices; any git host served over HTTPS works.
2. **Tag a release.** Raise `version` in `mod.toml`, commit, and push a tag named as that version (`v1.2.0` or
   `1.2.0`). Check the mod first with `Longshot.exe mod check` ([the tools](tools.md)).
3. **Submit each release:** on the mods website, [longshot-mods.magicbean.dev](https://longshot-mods.magicbean.dev/submit/), or with a pull request to
   [MagicBeanDev/LongshotMods](https://git.magicbean.dev/MagicBeanDev/LongshotMods) adding `mods/<owner>/<name>.toml`,
   where `<owner>/<name>` is the mod's `id` (a later release adds a `[[release]]` to that file). [Submitting a mod](https://git.magicbean.dev/MagicBeanDev/LongshotMods/src/branch/main/docs/submitting.md)
   says what the file holds and what is checked.

A release is in the index within 10 minutes of its pull request being merged. Most releases need no one to look at them. A reviewer approves
a release first when it replaces game files, asks for `unsafe`, or asks for a permission of medium risk or higher that
its last listed release did not have.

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

## Set up your own repository

A repository of your own, signed with your own key, step by step (to be listed in the Longshot mods index instead,
see [above](#publish-to-the-longshot-mods-index)). `Longshot.exe` below is the
builder (`Longshot.exe` on Windows, the builder's binary of the same name elsewhere; [the tools](tools.md)).

1. **The folder.** One folder, kept in git: each mod's source in `mods/<name>/`, and at the root the index
   `longshot-repo.json`, its signature `longshot-repo.json.sig` and the packages (`<owner>.<name>_<version>.lsmod`),
   which `mod publish` writes. Add a README and the licence. Put `*.pem` and `*.key` in `.gitignore`.
2. **A key.** `Longshot.exe mod publish --new-key <file>` writes a new private key to `<file>` (readable only by you;
   it never writes over a file) and prints the public key. Keep the file out of the repository, secret and backed up:
   the players' builders accept only this key for your repository.
3. **Publish a mod.** Give its `mod.toml` an `id` of your own owner (`you/name`; `longshot/` and `system/` are
   reserved, and `local/` is for mods kept on one PC), a `license` and a `sourceCode` pointing at its folder. Then,
   at the root:

   ```sh
   Longshot.exe mod publish mods/<name> --repo . --key <file> --name "<the repository's name>" \
     --url <where the packages are served>/
   ```

   It checks and packs the mod, adds the release to `longshot-repo.json` (made the first time, named `--name`),
   copies the package beside it and signs the index. `--url` is the folder the packages are downloaded from: for a
   git repository on a forge, its raw files' address (on Forgejo or Gitea
   `https://<forge>/<owner>/<repo>/raw/branch/main/`).
4. **Host it.** Commit the source, the package, `longshot-repo.json` and `longshot-repo.json.sig` together and push
   them: a git repository is a repository as it is. Or copy the index, its `.sig` and the packages to any HTTPS
   static site, side by side.
5. **The URL players add.** Give them the index's own HTTPS URL: on a static site
   `https://<site>/<folder>/longshot-repo.json`, on Forgejo or Gitea
   `https://<forge>/<owner>/<repo>/raw/branch/main/longshot-repo.json`. A git address
   (`https://<forge>/<owner>/<repo>.git`) works too, but only on a PC that has `git` installed, which most Windows PCs
   do not. Players add it in the launcher's
   **Repositories** (paste it, **Add**) or with `Longshot.exe mod source add <url>`, then `--yes` once the name, key
   and mods it shows are right. The game's Mods tab cannot add a source: once added in the launcher, its mods show
   there too. Tell players your public key, so they can check it when they add.
6. **An update.** Raise the mod's `version` in `mod.toml` (three numbers, `1.2.0`, higher than the last), run the same
   `mod publish`, then commit and push (or upload) again. A version can never be published twice; a bad release is
   marked `"withdrawn": true` in the index rather than removed, then the index signed again by publishing the fix.
   Players get the update when their sources are refreshed.
7. **A lost or changed key.** Without the private key you cannot sign the index again, and a new key makes every
   player's refresh fail (`key_changed`) until they accept it on purpose: `Longshot.exe mod source add <url>
   --accept-key <new public key> --yes`. Tell them first, and how to check the new key.

**Never put game files in it**: nothing from the game, its keys, or anything made from them (dumps, extracted
assets, generated `*.skeleton.gltf`). Mods ship only their own source and assets.
