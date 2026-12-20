# Submitting a mod to the Longshot mods index

Every player has [MagicBeanDev/LongshotMods](https://git.magicbean.dev/MagicBeanDev/LongshotMods), the Longshot mods
index, in their sources from the start ([the default repo](publishing.md#the-default-repo)): its mods are in the
launcher's Repositories and the game's Mods tab without anyone adding anything. Getting your mod there is a pull
request to the index, which the mods website can open for you.

> **Which builders see new mods.** The index is published on the release mirror,
> `https://releases.magicbean.dev/MagicBeanDev/LongshotMods/longshot-repo.json`. Only a builder with
> [#3697](https://git.magicbean.dev/MagicBeanDev/Longshot/pulls/3697) reads it there. An older builder reads the old
> copy on LongshotMods' `main`, which no longer changes, so its players don't see a mod published since, however
> often they refresh.

The index is **only an index**. It hosts none of your mod's files: your mod lives in your own git repository, and the
index records where each release is (a commit, or a package you host) and its content hash. This page is the guide:
where to host the mod, how to make a release, how to submit it, and a CI workflow to copy. The full rules are in
LongshotMods' [README](https://git.magicbean.dev/MagicBeanDev/LongshotMods/src/branch/main/README.md) and its
[submitter's guide](https://git.magicbean.dev/MagicBeanDev/LongshotMods/src/branch/main/docs/submitting.md).

To run a repo of your own instead, signed with your own key, see [publishing](publishing.md#set-up-your-own-repository).

**Steps:** [1. Host it](#1-host-the-mod) · [2. Make a release](#2-make-a-release) · [3. Submit it](#3-submit-it) ·
[4. Checked and published](#4-checked-merged-and-published) · [Later](#later-releases-co-owners-withdrawals) ·
[Example CI](#example-ci-a-release-from-a-tag)

## 1. Host the mod

Put the mod in a **public git repository** of its own. GitHub or GitLab is recommended; any host that serves git
over `https://` works (Codeberg, git.magicbean.dev, another Forgejo or Gitea). The index fetches your release over
https, without credentials: a private repository can't be read.

On **GitHub, GitLab, Codeberg and git.magicbean.dev** players need no git: the builder downloads the host's archive of
the commit (its `.tar.gz`) and checks it against the release's content hash. Elsewhere, or when the archive is not the
commit's files (a `.gitattributes` with `export-ignore` or `export-subst` on a shipped file, files kept with Git LFS),
it fetches the commit with git, which most Windows players don't have: there, attach a package (`.lsmod`) to the
release too.

- **The layout.** `mod.toml` at the repository's root, or in a folder of it (you give that folder as the release's
  `path`). `Longshot.exe mod init` makes the files a mod needs, and its `.gitignore` leaves out what the tools write
  ([your first mod](getting-started.md#2-make-the-mod)).
- **The id.** `mod.toml`'s `id` is `<owner>/<name>`, and `<owner>` is **your account on git.magicbean.dev** (or an
  organisation there you are a public member of), even when the code is on GitHub or GitLab. Change `local/` to it
  before the first release. Sign in to git.magicbean.dev once (with Discord) to have an account. A mod's id
  never changes once it is published ([ids](manifest.md#ids)).
- **The licence.** `license` in `mod.toml`, an open licence as an SPDX expression (`MIT`, `GPL-3.0-or-later`), and
  its text in a `LICENSE` file. A mod built into the game (hook sites, ExeFS patches) needs a GPL-compatible licence;
  a mod with no code may also use CC0, CC-BY or CC-BY-SA. Give `description` (on one line for now:
  [line breaks](manifest.md#line-breaks)) and `sourceCode` (your repository's page) too: the index shows them
  ([every field](manifest.md#every-field)).
- **The source, nothing built.** Commit `src/`, never a `dist/`: the game compiles TypeScript itself
  ([how TypeScript runs](scripting.md#how-typescript-runs)). A player gets what [`mod pack`](tools.md#pack) would ship:
  `mod.toml`, `src/`, `vendor/`, the mod's assets, data, README and licences. Tests, `types/`, `node_modules/`, the
  npm and TypeScript project files and dot files stay in your repository and are not shipped.
- **Changed game files: as asset patches.** A mod may change the game's files. Ship each change as an
  [asset patch](files.md#asset-patches) (`romfs/<path>.lspatch`, made with [`mod asset`](tools.md#asset)): it copies the
  spans the diff finds from each player's own game and stores every other byte literally: your changes, and possibly
  unchanged bytes beside them, up to the whole file ([what a patch stores](lspatch.md); `mod asset diff` says each
  patch's size). A whole modified game file in `romfs/` is allowed too, and the index shows a warning beside a
  release that ships one.
- **Never in it**: an unmodified game file, keys, the game's code, dumps, or anything else made from the game (your
  `extracted-assets/`, a generated `*.skeleton.gltf`), not even in the repository's history. No compiled programs or
  bytecode either. At most 2 MiB of script.
- **No `.gitattributes` that changes the files git checks out.** A line with `text` (`* text=auto`), `eol`, `ident`,
  a `filter` (Git LFS's too) or `working-tree-encoding`, in the mod's folder or any folder above it, is refused: the
  content hash is over the bytes as committed, and a player's builder must check out those same bytes. Remove such
  lines. (A builder without [#3697](https://git.magicbean.dev/MagicBeanDev/Longshot/pulls/3697) also reads the
  player's own git config, so `core.autocrlf=true`, common on Windows, still changes the line ends and the install
  fails its content hash: [a package](#2-make-a-release) avoids that.) No links
  or submodules among the mod's files either, and no file name Windows can't check out anywhere in the repository
  (`aux.ts`, a name ending in a dot, `:` in a name).

## 2. Make a release

Raise `version` in `mod.toml` (three numbers, `1.2.0`), commit, tag the commit with that version, and
push both:

```sh
git add -A
git status                  # only what the release should have: a new file (LICENSE, an asset) included
git commit -m "Release 1.2.0"
git tag v1.2.0
git push origin HEAD v1.2.0
```

A release in the index is one of two kinds:

| Kind | What the index records | What you build |
|---|---|---|
| **Git** (simplest) | your repository's URL, the full commit id (and the tag, when you give one), and the mod's folder | nothing |
| **Package** | the HTTPS URLs of an `.lsmod` you host (mirrors allowed), and its content hash | the package, with `Longshot.exe mod pack` |

**Git is the simplest**: the index pins the commit, so you build and upload nothing, and a player's builder fetches
that commit from your repository. But it fetches it with the PC's own `git` program, which many Windows PCs don't
have. **A package** needs nothing on the player's PC but the download, so choose one when you want every player to
be able to install the mod, or when the repository is much larger than the mod. Each release is one kind or the other,
never both.

For a package release, pack a clean checkout of the tag, so the package holds exactly what the tag does (a file
added or changed in your working folder since would otherwise go in):

```sh
git clone --depth 1 --branch v1.2.0 https://github.com/you/your-mod.git your-mod-v1.2.0
cd your-mod-v1.2.0          # (and into the mod's folder, when mod.toml isn't at the root)
Longshot.exe mod pack
```

`mod pack` checks the mod, writes `<owner>.<name>_<version>.lsmod` in the mod's folder and prints its `content hash:`
(`--output json` before `mod` gives it as `result.sha256`). Upload the `.lsmod` where it stays forever at one URL: a
GitHub or GitLab release's file is a good place ([the CI below](#example-ci-a-release-from-a-tag) does it). The content
hash is the same for the folder, the package and the commit ([the content hash](publishing.md#the-content-hash)).
**Never change a file once it is submitted**: the index and every player's builder refuse one whose files differ
from the hash. A player's builder downloads a package of at most 8 GiB, and the mod's files unpacked from it are at most
8 GiB too (each file at most 4 GiB). `mod pack` itself writes no Zip64, so the packages it makes are under 4 GiB: a mod
larger than that is released as a git commit (its host's archive), or packed by another zip tool that writes Zip64.

Every mod your mod requires (a dependency with no prefix, or `~`) must already be in the index: publish a library
first, then the mod that needs it.

Before you submit, check the release as players will get it, in the mod's folder ([check](tools.md#check),
[testing](testing.md)):

- `Longshot.exe mod check`, every mod; `Longshot.exe mod check --types` instead for a mod with TypeScript and a
  `tsconfig.json` (a texture pack or a theme has neither: `--types` fails without one);
- `Longshot.exe mod test`, for a mod with tests (it fails when it finds none).

## 3. Submit it

A submission is one file in LongshotMods, `mods/<owner>/<name>.toml`, added or changed by a pull request. You can
write it yourself, or let the website write it.

### On the website

1. Open the mods website, [longshot-mods.magicbean.dev](https://longshot-mods.magicbean.dev), and sign in with your
   git.magicbean.dev account.
2. Go to **Publish a mod**, paste your repository's address as you would clone it
   (`https://github.com/you/your-mod.git`; a pasted page of the repository is turned into its clone address), and give
   the folder when `mod.toml` is not at the root.
3. Find its tags and pick the release's tag. For a package release, give its URL instead (one per line for mirrors).
4. Check the release. The preview is the index's own check: the id, version, permissions, licence, content hash, any
   problem that would refuse it, and whether a Big Bean must look at it first.
5. Check the listing. The website reads the [files named in your manifest](manifest.md#the-mods-listing).
   The name and icon apply to every release. The description, Markdown and up to eight images describe
   just the version you are publishing. Edit these fields in the preview. Use **Changelog** to explain
   what changed in this version and any steps players should take before upgrading. It accepts up to
   64 KiB of Markdown. For a new listing, give a one-line summary and up to eight tags using lower-case letters, numbers and hyphens.
6. Open the pull request. The site opens it from your account, so the check judges it like any other.

**Your mods**, on the site, lists your mods and your pull requests to the index.

### By hand

Fork [MagicBeanDev/LongshotMods](https://git.magicbean.dev/MagicBeanDev/LongshotMods), add
`mods/<owner>/<name>.toml`, and open a pull request titled `mod(<owner>/<name>): <what changes>`, such as
`mod(mooki/heart-tracker): release 1.2.0`. One mod per pull request, and change nothing else.

```toml
# mods/mooki/heart-tracker.toml
owner_id = 1234          # <owner>'s numeric id on git.magicbean.dev (below)
summary  = "Your hearts on the HUD."
tags     = ["hud"]
# Optional shared overrides
name = "Heart Tracker"
icon = "https://example.org/heart-tracker/icon.png"

[[release]]
version = "1.2.0"
tag     = "v1.2.0"       # optional; when given, it must name the commit
git     = { url = "https://github.com/mooki/heart-tracker.git", commit = "<the full commit id>" }
# add path = "mod" in git when mod.toml is in a folder
# Optional, this version's listing (the only keys that may change later), below its pins
description      = "Shows a heart counter and a low-health warning."
long_description = "## Getting started\n\nChoose a corner for the counter."
changelog        = "Added a low-health warning. Turn it on in the mod settings."
images           = ["https://example.org/heart-tracker/1.2.0/counter.png"]

# or a package you host:
# [[release]]
# version = "1.3.0"
# files   = ["https://github.com/mooki/heart-tracker/releases/download/v1.3.0/mooki.heart-tracker_1.3.0.lsmod"]
# sha256  = "<the content hash mod pack printed>"
```

- `owner_id` is the numeric id of `<owner>`, the account or organisation the mod's id begins with (for a mod of an
  organisation, the organisation's id, not yours): `id` at `https://git.magicbean.dev/api/v1/users/<owner>`. The
  check says so when it is wrong.
- Omit overrides to use the release's own listing. Each version can have a different gallery.
  Put a version's `description`, `long_description`, `changelog` and `images` in its own `[[release]]`: the
  check refuses a `[listing]` table, and `images` at the top of the file. A mod's `description` there may
  have [line breaks](manifest.md#line-breaks), while its `mod.toml`'s stays on one line for now. A name or icon at the
  top of the file changes the shared listing. The release's source link, permissions, licence and
  dependencies come from its `mod.toml`. An unknown key in the submission is refused.
- For a pack, follow the [pack author guide](mod-packs.md) and use `packs/<owner>/<name>.toml`.
  Its Markdown comes from the pack's `README.md`.
- To run the same check on your PC before you open the pull request, from a clone of LongshotMods (Python 3.11 or
  newer, and `git`): `python3 -I tools/check_entry.py mods/<owner>/<name>.toml`.

### Pictures

The icon and screenshots are PNG or JPEG, at most 4 MiB each, each side 16 to 4096 pixels. The index copies each one
once, when it publishes, and serves its copy: players' launchers never ask your host for anything. So a picture you
change at the same address does not change in the index: to change one, give a new address (`?v=2` will do).

## 4. Checked, merged and published

The pull request's check fetches your release as a player's builder would and reads its files as data (nothing of the
mod runs): the paths, the owner, the title, the files, the manifest, the dependencies, the content and the licence
([what is checked](https://git.magicbean.dev/MagicBeanDev/LongshotMods/src/branch/main/README.md#what-is-checked)). Its
summary gives the release's content hash and the exact entry players will get.

Some releases also need a Big Bean's approving review
([the table](https://git.magicbean.dev/MagicBeanDev/LongshotMods/src/branch/main/README.md#what-a-big-bean-approves)):

- **A mod new to the index**: once, for its first release.
- **Every release** that is built into the game (hook sites, ExeFS patches, cheats) or asks for an unsafe permission.
  A release that ships modified game files needs no approval for that: the index shows a warning beside one that ships
  whole files (`replaces_game_files`), and none for asset patches alone.
- **A release that adds a permission of medium risk or more** (`state.write`, `net:...`, `items.grant`, `gfx.shader`,
  ...) that the previous published version did not have.

Any other release (scripts, typed patches, asset patches, modified game files, texts, your own textures, sounds, models
and shaders) merges once the check
passes. A merged release is signed and published **within about 10 minutes**, and players get it when their sources
are next refreshed, on a builder that reads the index from the release mirror
([above](#submitting-a-mod-to-the-longshot-mods-index)).

## Later: releases, co-owners, withdrawals

- **A new version**: tag it, then submit again on the website, or add another `[[release]]` at the end of the same
  file. A published release never changes and is never removed, and a version is never released twice.
- **A beta**: `prerelease = true` in its `[[release]]`. Only the players who turn on *Get beta versions* for the mod
  get it ([betas and what a release needs](publishing.md#betas-and-what-a-release-needs)). Same id, plain version
  numbers: after a beta `1.3.0` comes the stable `1.3.1`.
- **A release for a newer Longshot**: its `mod.toml`'s `requires` (preferred), or `longshot >= x.y.z` with
  [`minNightly`](manifest.md#dependencies), says so, and
  players on an older Longshot keep the newest release that loads for them. Never a second id.
- **Co-owners**: add the numeric ids of the accounts that may submit releases with you to `co_owners`. Only the owner
  changes that list. Any public member of an organisation can submit its mods. To hand a mod to someone else, add them
  as a co-owner: a mod's id never moves to another owner.
- **A bad release**: publish a fixed version. To take a release away from players, ask a maintainer to withdraw it
  (only maintainers can): it stays listed, marked withdrawn, so the launcher can warn the players who have it.

## Example CI: a release from a tag

**An example to copy**, as `.github/workflows/release.yml` in your mod's repository. On a `v*` tag it:

- downloads Longshot's builder for Linux from the release mirror and checks it against the release's `SHA256SUMS`;
- checks your mod with it: [`mod check`](tools.md#check), with `--types` (TypeScript 7's `tsgo`) when the mod has a
  `tsconfig.json`, and [`mod test`](tools.md#test) when it has tests, run headless over the fake game. None of these
  needs the game or its files;
- checks the tag is `v` and `mod.toml`'s version;
- for a package release, packs the mod with [`mod pack`](tools.md#pack) from the tag's checkout, attaches the `.lsmod`
  to the tag's GitHub release, and writes its URL and content hash on the run's summary page, ready to submit.

For a git release, delete the `package` job: there is nothing to build, and the `check` job still tells you the tag is
good before you submit it. Set `LONGSHOT_VERSION` to the Longshot release your mod is written for (its `api`), and
`MOD_DIR` to the mod's folder when it is not the repository's root. The actions are pinned by full commit id, each
job's token gets only the permissions it needs, and only the step that makes the release is given the token.

```yaml
# .github/workflows/release.yml: check a Longshot mod on a v* tag, and (package releases) attach its .lsmod
name: release

on:
  push:
    tags: ["v*"]

permissions: {}

env:
  LONGSHOT_VERSION: v4.1.0   # the Longshot release whose builder checks and packs the mod
  MOD_DIR: .                 # the folder with mod.toml

jobs:
  check:
    runs-on: ubuntu-24.04
    permissions:
      contents: read
    steps:
      - uses: actions/checkout@3d3c42e5aac5ba805825da76410c181273ba90b1 # v7.0.1
        with:
          persist-credentials: false
      - uses: actions/setup-node@8fccf151e3ba8038c300f83b40c8fd1e94f9c5ce # v7.2.0
        with:
          node-version: 24
      - name: TypeScript 7 (tsgo), for a mod with a tsconfig.json
        run: if [ -f "$MOD_DIR/tsconfig.json" ]; then npm install -g @typescript/native-preview; fi
      - name: Longshot's builder
        run: |
          file="longshot-builder-$LONGSHOT_VERSION-linux-x64"
          base="https://releases.magicbean.dev/MagicBeanDev/Longshot/releases/download/$LONGSHOT_VERSION"
          mkdir -p "$RUNNER_TEMP/longshot" && cd "$RUNNER_TEMP/longshot"
          curl -fsSLO "$base/SHA256SUMS"
          curl -fsSLO "$base/$file"
          grep " $file\$" SHA256SUMS | sha256sum -c -
          chmod +x "$file" && mv "$file" longshot-builder
          echo "$PWD" >> "$GITHUB_PATH"
      - name: Check and test
        working-directory: ${{ env.MOD_DIR }}
        run: |
          if [ -f tsconfig.json ]; then
            longshot-builder mod check --types
          else
            longshot-builder mod check
          fi
          # (the files mod test runs: *.test.ts, .mts, .tsx, .js or .mjs in test/, tests/ or src/, not in a dot
          # folder or node_modules, 8 folders down at most, as the builder finds them)
          tests=$(find test tests src -mindepth 1 -maxdepth 9 \( -name '.*' -o -name node_modules \) -prune -o \
            -type f \( -name '?*.test.ts' -o -name '?*.test.mts' -o -name '?*.test.tsx' -o -name '?*.test.js' \
            -o -name '?*.test.mjs' \) -print -quit 2> /dev/null || true)
          if [ -n "$tests" ]; then
            longshot-builder mod test
          fi
      - name: The tag is the version
        if: github.ref_type == 'tag'
        working-directory: ${{ env.MOD_DIR }}
        run: |
          version=$(longshot-builder --output json mod check | jq -r .result.version)
          if [ "v$version" != "$GITHUB_REF_NAME" ]; then
            echo "::error::the tag is $GITHUB_REF_NAME, but mod.toml's version is $version"
            exit 1
          fi

  # A package release only: delete this job for a git release.
  package:
    needs: check
    if: github.ref_type == 'tag'
    runs-on: ubuntu-24.04
    permissions:
      contents: write   # (to make the tag's release and attach the package)
    steps:
      - uses: actions/checkout@3d3c42e5aac5ba805825da76410c181273ba90b1 # v7.0.1
        with:
          persist-credentials: false
      - name: Longshot's builder
        run: |
          file="longshot-builder-$LONGSHOT_VERSION-linux-x64"
          base="https://releases.magicbean.dev/MagicBeanDev/Longshot/releases/download/$LONGSHOT_VERSION"
          mkdir -p "$RUNNER_TEMP/longshot" && cd "$RUNNER_TEMP/longshot"
          curl -fsSLO "$base/SHA256SUMS"
          curl -fsSLO "$base/$file"
          grep " $file\$" SHA256SUMS | sha256sum -c -
          chmod +x "$file" && mv "$file" longshot-builder
          echo "$PWD" >> "$GITHUB_PATH"
      - name: Pack
        working-directory: ${{ env.MOD_DIR }}
        run: |
          longshot-builder --output json mod pack > "$RUNNER_TEMP/pack.json"
          mkdir -p "$RUNNER_TEMP/package"
          mv "$(jq -r .result.file "$RUNNER_TEMP/pack.json")" "$RUNNER_TEMP/package/"
      - name: Attach it to the tag's release
        env:
          GH_TOKEN: ${{ github.token }}
          GH_REPO: ${{ github.repository }}
        run: |
          tag="$GITHUB_REF_NAME"
          package=$(ls "$RUNNER_TEMP"/package/*.lsmod)
          hash=$(jq -r .result.sha256 "$RUNNER_TEMP/pack.json")
          if gh release view "$tag" > /dev/null 2>&1; then
            # (no --clobber: a file once submitted never changes)
            gh release upload "$tag" "$package"
          else
            # (the file given here is uploaded before the release is published, as immutable releases need)
            gh release create "$tag" "$package" --verify-tag --title "$tag" --notes "Content hash: $hash"
          fi
          url="https://github.com/$GITHUB_REPOSITORY/releases/download/$tag/$(basename "$package")"
          {
            echo "### Submit this release"
            echo
            echo "- files: \`$url\`"
            echo "- sha256: \`$hash\`"
          } >> "$GITHUB_STEP_SUMMARY"
```

Notes:

- To check every push to `main` and every pull request too, so a problem shows long before a release, add
  `branches: ["main"]` beside `tags`, and `pull_request:` under `on:`. The tag's step and the `package` job run only
  for a tag.
- With GitHub's immutable releases on, let the workflow make the tag's release: a release you published by hand
  before it can't take the file any more.
- `longshot-builder` is the same program as `Longshot.exe` on your PC: the release's file, named
  `longshot-builder-<version>-linux-x64` ([a release's longshot-builder](../dev/setup.md#a-releases-longshot-builder)).
  It is about 225 MB; it needs nothing else installed.
- `mod check --types` runs in the mod's folder (`working-directory`): it writes the API's types into `types/` first,
  so they need not be committed.

### GitLab CI

The same check as a GitLab job, in `.gitlab-ci.yml`. GitLab has none of GitHub's `RUNNER_TEMP`, `GITHUB_PATH` or
`GITHUB_REF_NAME`: the builder goes in a folder of the job's own, on `PATH` with `export`, and the tag is
`CI_COMMIT_TAG`. The `node:24` image has `curl` and Node, which reads the JSON here (it has no `jq`).
The builder is Linux x86-64, so run the job on an x86-64 runner: an ARM64 runner can pull `node:24`
but can't run the builder.

```yaml
# .gitlab-ci.yml: check a Longshot mod on a v* tag (an example to copy)
check:
  image: node:24
  rules:
    - if: $CI_COMMIT_TAG =~ /^v/
  variables:
    LONGSHOT_VERSION: v4.1.0
    MOD_DIR: .
  script:
    - |
      file="longshot-builder-$LONGSHOT_VERSION-linux-x64"
      base="https://releases.magicbean.dev/MagicBeanDev/Longshot/releases/download/$LONGSHOT_VERSION"
      mkdir -p /tmp/longshot && cd /tmp/longshot
      curl -fsSLO "$base/SHA256SUMS"
      curl -fsSLO "$base/$file"
      grep " $file\$" SHA256SUMS | sha256sum -c -
      chmod +x "$file" && mv "$file" longshot-builder
      export PATH="/tmp/longshot:$PATH"
      cd "$CI_PROJECT_DIR/$MOD_DIR"
      if [ -f tsconfig.json ]; then
        npm install -g @typescript/native-preview
        longshot-builder mod check --types
      else
        longshot-builder mod check
      fi
      # (the files mod test runs: *.test.ts, .mts, .tsx, .js or .mjs in test/, tests/ or src/, not in a dot
      # folder or node_modules, 8 folders down at most, as the builder finds them)
      tests=$(find test tests src -mindepth 1 -maxdepth 9 \( -name '.*' -o -name node_modules \) -prune -o \
        -type f \( -name '?*.test.ts' -o -name '?*.test.mts' -o -name '?*.test.tsx' -o -name '?*.test.js' \
        -o -name '?*.test.mjs' \) -print -quit 2> /dev/null || true)
      if [ -n "$tests" ]; then
        longshot-builder mod test
      fi
      version=$(longshot-builder --output json mod check | node -p 'JSON.parse(require("fs").readFileSync(0, "utf8")).result.version')
      if [ "v$version" != "$CI_COMMIT_TAG" ]; then
        echo "the tag is $CI_COMMIT_TAG, but mod.toml's version is $version"
        exit 1
      fi
```

For a package release on GitLab, pack the same way (`longshot-builder mod pack` in that folder), upload the `.lsmod`
to the project's generic package registry and link it from the tag's release: a package's URL there never changes,
unlike a job's artifacts, which expire.
