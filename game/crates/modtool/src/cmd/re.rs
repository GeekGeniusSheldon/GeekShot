//! `mod re <command>`: reverse engineering over the code index of the player's own game, for an unsafe mod's author
//! finding a function to hook or call (docs/modding/tools.md, "re"; docs/modding/unsafe.md).
//!
//! `mod re index` makes the index from the image the builder lifted the game from (the work folder of the profile's
//! game folder, in the builder's cache; `--work` or `--image` names another): the lift's own discovery, as
//! `longshot-builder dev facts` writes it (the `re-index` crate). It goes into the builder's cache, `<cache>/re/<build>-<generation>`,
//! never a mod's folder, and the queries read the one made last. The queries are `scripts/re.py`'s, with the same
//! meanings (docs/dev/reference/reverse-engineering.md): `fn`, `dis`, `callers`, `callees`, `xrefs`, `strings`,
//! `const`, `vtable`, `vslot`.
//!
//! The index and everything the queries print are made from the player's game: they stay on their PC (CONTRIBUTING's
//! rule). With `--output json` a query's result is its answer (rows an array of objects, `fn` an object, `dis` an
//! array of lines); `index`'s is `{"index", "build", "image", "counts"}`.

use std::ffi::OsString;
use std::path::{Path, PathBuf};

use re_index::index::{self, Answer, Index};
use serde_json::json;

use crate::args::Args;
use crate::cx::BuilderCx;
use crate::error::{Error, Result};
use crate::out::Out;

/// `mod re`'s own help.
pub(crate) const USAGE: &str = "usage: Longshot.exe mod re <command>

  re index [--work DIR | --image DIR]   the code index of your own game, made on this PC from the image the
                                        builder lifted (in the builder's cache; once per game build)
  re fn F                               a function: size, module, callers' count, calls, strings, vtables
  re dis F                              its instructions, branch targets named, strings shown
  re callers F [--depth N]              who calls F (bl and tail calls), N calls away (default 1)
  re callees F [--depth N]              what F calls, and its virtual calls' slots
  re xrefs ADDR                         every call, address made, load, store and data word of ADDR
  re strings TEXT [--regex]             the strings holding TEXT, and the functions that use each
  re const VALUE                        the functions with that constant (decimal or 0x hex)
  re vtable ADDR                        the function pointers from ADDR on, by slot
  re vslot F                            the vtables F is in, at which slot, and the virtual calls of that slot

  F: f_80123450, 0x80123450, 80123450 or an export's name; ADDR hex. The index and everything printed come from
  your own game: keep them on this PC, never in a mod, a commit, an issue or a chat.";

/// Where the indexes are: the builder's cache's `re/`.
pub(crate) fn root(cx: &BuilderCx<'_>) -> PathBuf {
    cx.cache_dir.join("re")
}

/// Runs `mod re`.
pub(crate) fn run(args: &[OsString], cx: &BuilderCx<'_>, out: &mut Out) -> Result<()> {
    let (sub, rest) = match args.split_first() {
        Some((s, rest)) => (s.to_string_lossy().into_owned(), rest),
        None => (String::from("help"), &[][..]),
    };
    let command = format!("re {sub}");
    let one = |switches: &[&'static str], valued: &[&'static str]| -> Result<(Args, String)> {
        let a = Args::parse(&command, rest, switches, valued)?;
        let plain = a.at_most(&command, 1)?;
        let first =
            plain.first().cloned().ok_or_else(|| Error::Usage(format!("mod {command}: what? ({USAGE_HINT})")))?;
        Ok((a, first))
    };
    let answer = match sub.as_str() {
        "help" | "--help" | "-h" => {
            out.line(USAGE);
            return Ok(());
        }
        "index" => return index(rest, cx, out),
        "fn" | "dis" | "vslot" => {
            let (_, f) = one(&[], &[])?;
            let ix = open(cx)?;
            let f = ix.function(&f).map_err(Error::Failed)?;
            match sub.as_str() {
                "fn" => ix.function_info(f),
                "dis" => ix.disassembly(f),
                _ => ix.vslot(f),
            }
        }
        "callers" | "callees" => {
            let (a, f) = one(&[], &["--depth"])?;
            let depth = match a.value("--depth") {
                Some(d) => {
                    d.parse::<usize>().map_err(|_| Error::Usage(format!("mod {command}: --depth {d}: a count")))?
                }
                None => 1,
            };
            let ix = open(cx)?;
            let f = ix.function(&f).map_err(Error::Failed)?;
            ix.calls(f, sub == "callers", depth)
        }
        "xrefs" | "vtable" => {
            let (_, addr) = one(&[], &[])?;
            let addr = index::address(&addr).map_err(|e| Error::Usage(format!("mod {command}: {e}")))?;
            let ix = open(cx)?;
            if sub == "xrefs" { ix.xrefs(addr) } else { ix.vtable(addr) }
        }
        "strings" => {
            let (a, text) = one(&["--regex"], &[])?;
            open(cx)?.strings(&text, a.has("--regex"))
        }
        "const" => {
            let (_, value) = one(&[], &[])?;
            index::number(&value).map_err(|e| Error::Usage(format!("mod {command}: {e}")))?;
            open(cx)?.constants(&value)
        }
        other => return Err(Error::Usage(format!("mod re: no command {other} ({USAGE_HINT})"))),
    }
    .map_err(Error::Failed)?;
    say(&answer, out);
    Ok(())
}

const USAGE_HINT: &str = "mod re help lists them";

fn say(answer: &Answer, out: &mut Out) {
    for line in answer.text() {
        out.line(line);
    }
    out.result(answer.json());
}

/// The index made last.
fn open(cx: &BuilderCx<'_>) -> Result<Index> {
    Index::current(&root(cx)).map_err(|e| {
        Error::Failed(format!("{e}: `mod re index` makes the index from your own game, once for each game build"))
    })
}

/// `mod re index`.
fn index(rest: &[OsString], cx: &BuilderCx<'_>, out: &mut Out) -> Result<()> {
    let a = Args::parse("re index", rest, &[], &["--image", "--work"])?;
    a.at_most("re index", 0)?;
    let image = match (a.value("--image"), a.value("--work")) {
        (Some(_), Some(_)) => return Err(Error::Usage("mod re index: --image or --work, not both".into())),
        (Some(p), None) | (None, Some(p)) => image_in(Path::new(p))?,
        (None, None) => game_image(cx)?,
    };
    let root = root(cx);
    std::fs::create_dir_all(&root).map_err(|e| Error::io(&root, e))?;
    out.line(format!("indexing {} (its discovery: a minute or so)", image.display()));
    let made = index::make_from(&image, &root).map_err(Error::Failed)?;
    let c = &made.counts;
    out.line(format!(
        "index of build {} in {}: {} functions, {} calls, {} refs, {} constants, {} strings, {} pointers, {} symbols",
        made.build,
        made.dir.display(),
        c.functions,
        c.calls,
        c.refs,
        c.consts,
        c.strings,
        c.pointers,
        c.symbols
    ));
    out.line(
        "made from your own game: keep it, and everything mod re prints, on this PC (never in a mod, a commit, an \
              issue or a chat)",
    );
    out.result(json!({
        "index": made.dir.display().to_string(), "build": made.build, "image": image.display().to_string(),
        "counts": index::counts_json(c),
    }));
    Ok(())
}

/// The image in `path`: the folder itself (`image.json` and `image.bin`), or a work folder's `image/` (the builder's)
/// or `sa/image/` (an older lift's).
fn image_in(path: &Path) -> Result<PathBuf> {
    [path.to_path_buf(), path.join("image"), path.join("sa").join("image")]
        .into_iter()
        .find(|d| d.join("image.json").is_file() && d.join("image.bin").is_file())
        .ok_or_else(|| {
            Error::Failed(format!(
                "{}: no image here (image.json and image.bin: a work folder's image/, or that folder)",
                path.display()
            ))
        })
}

/// The image of the profile's game: the work folder in the builder's cache whose `game_folder.txt` names the profile's
/// game folder (`builds/<its code mods' stamp>`, else `builds/default`; in the builds folder the builder resolves), its
/// `image/`. A profile whose code mods' build is not made yet is refused rather than another build indexed; a work
/// folder of the version folder itself (an older flat layout) is taken only when none names the game folder, and only
/// for a profile without code mods.
fn game_image(cx: &BuilderCx<'_>) -> Result<PathBuf> {
    let places = crate::mods_state::Places::of(cx, cx.profile_dir.clone());
    if places.stamp.is_some() && !places.built {
        return Err(Error::Failed(
            "the profile's game is not built yet for its code mods: play it once (Longshot.exe builds it), or give \
             --work DIR (a work folder) or --image DIR"
                .into(),
        ));
    }
    let works = cx.cache_dir.join("work");
    // (the version folder's own, an older flat layout, only for a profile without code mods: their build is another)
    let legacy = cx.version_dir.as_deref().filter(|_| places.stamp.is_none());
    pick(&works, &places.game_dir, legacy).ok_or_else(|| {
        Error::Failed(format!(
            "no lift of your game in {}: build the game first (Longshot.exe builds it from your game), or give \
             --work DIR (a work folder) or --image DIR",
            works.display()
        ))
    })
}

/// The image of the work folder under `works` whose `game_folder.txt` names `game` (the newest when several do), else
/// one naming `legacy`.
fn pick(works: &Path, game: &Path, legacy: Option<&Path>) -> Option<PathBuf> {
    let real = |p: &Path| std::fs::canonicalize(p).unwrap_or_else(|_| p.to_path_buf());
    let mut notes: Vec<(PathBuf, PathBuf)> = Vec::new();
    for entry in std::fs::read_dir(works).into_iter().flatten().flatten() {
        let dir = entry.path();
        let image = dir.join("image");
        if let Ok(note) = std::fs::read_to_string(dir.join("game_folder.txt"))
            && image.join("image.json").is_file()
            && image.join("image.bin").is_file()
        {
            notes.push((real(Path::new(note.trim())), image));
        }
    }
    let newest = |want: &Path| {
        let want = real(want);
        notes
            .iter()
            .filter(|(g, _)| *g == want)
            .map(|(_, image)| {
                let at = std::fs::metadata(image.join("image.json")).and_then(|m| m.modified());
                (at.unwrap_or(std::time::UNIX_EPOCH), image.clone())
            })
            .max()
            .map(|(_, image)| image)
    };
    newest(game).or_else(|| legacy.and_then(newest))
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::cx::OutputMode;
    use crate::testing::FakeBuilder;
    use re_index::testkit::{fixture, write_image};

    /// A builder whose cache holds the fixture's index (its image beside it, in a work folder of the version's game).
    fn indexed(name: &str) -> FakeBuilder {
        let mut b = FakeBuilder::new(name);
        let cache = b.cache.path().to_path_buf();
        let version = cache.join("version");
        std::fs::create_dir_all(&version).unwrap();
        let work = cache.join("work/game-1");
        write_image(&work.join("image"));
        std::fs::write(work.join("game_folder.txt"), version.display().to_string()).unwrap();
        let (image, plan) = fixture();
        let digest = index::image_digest(&work.join("image")).unwrap();
        std::fs::create_dir_all(cache.join("re")).unwrap();
        index::make(&image, &plan, &work.join("image"), &digest, &cache.join("re")).unwrap();
        b.version_dir = Some(version);
        b
    }

    #[test]
    fn each_query_through_the_command_line() {
        let b = indexed("re-queries");
        let (r, text) = b.run(&["re", "strings", "Hello"]);
        assert!(r.is_ok(), "{r:?}");
        assert_eq!(text, "addr=80002010  text=\"Hello\"  functions=[f_80001000]\n");
        let (r, text) = b.run(&["re", "callers", "nnMain"]);
        assert!(r.is_ok(), "{r:?}");
        assert!(text.contains("function=f_80001000  from=nnMain"), "{text}");
        let (r, text) = b.run(&["re", "callees", "f_80001000", "--depth", "2"]);
        assert!(r.is_ok() && text.contains("kind=vcall slot 30"), "{text}");
        let (r, text) = b.run(&["re", "fn", "80001000"]);
        assert!(r.is_ok() && text.contains("instructions: 10"), "{text}");
        let (r, text) = b.run(&["re", "dis", "f_80001000"]);
        assert!(r.is_ok() && text.contains("<nnMain>") && text.contains("\"Hello\""), "{text}");
        let (r, text) = b.run(&["re", "xrefs", "0x80002010"]);
        assert!(r.is_ok() && text.contains("kind=addr  function=f_80001000  pc=80001004"), "{text}");
        let (r, text) = b.run(&["re", "const", "0x123"]);
        assert!(r.is_ok() && text.contains("kind=imm"), "{text}");
        let (r, text) = b.run(&["re", "vtable", "80002100"]);
        assert!(r.is_ok() && text.lines().count() == 2, "{text}");
        let (r, text) = b.run(&["re", "vslot", "nnMain"]);
        assert!(r.is_ok() && text.contains("slot=8"), "{text}");
        let (r, _) = b.run(&["re", "fn", "80001004"]);
        assert!(matches!(&r, Err(Error::Failed(e)) if e.contains("inside f_80001000")), "{r:?}");
    }

    #[test]
    fn json_is_the_answer() {
        let mut b = indexed("re-json");
        b.output = OutputMode::Json;
        let (r, text) = b.run(&["re", "callers", "nnMain"]);
        assert!(r.is_ok(), "{r:?}");
        let doc: serde_json::Value = serde_json::from_str(&text).unwrap();
        assert_eq!(doc["ok"], true);
        assert_eq!(doc["command"], "re");
        assert_eq!(
            doc["result"],
            json!([{"depth": 1, "function": "f_80001000", "from": "nnMain", "pc": "80001008", "kind": "bl"}])
        );
        let (_, text) = b.run(&["re", "fn", "nnMain"]);
        let doc: serde_json::Value = serde_json::from_str(&text).unwrap();
        assert_eq!(doc["result"]["callers"], 1);
    }

    #[test]
    fn usage_errors_and_no_index() {
        let b = FakeBuilder::new("re-usage");
        let (r, text) = b.run(&["re"]);
        assert!(r.is_ok() && text.contains("re strings TEXT"), "{text}");
        assert!(matches!(b.run(&["re", "nothing"]).0, Err(Error::Usage(_))));
        assert!(matches!(b.run(&["re", "fn"]).0, Err(Error::Usage(_))));
        assert!(matches!(b.run(&["re", "fn", "a", "b"]).0, Err(Error::Usage(_))));
        assert!(matches!(b.run(&["re", "xrefs", "zz"]).0, Err(Error::Usage(_))));
        assert!(matches!(b.run(&["re", "callers", "f", "--depth", "x"]).0, Err(Error::Usage(_))));
        assert!(matches!(b.run(&["re", "index", "--image", "a", "--work", "b"]).0, Err(Error::Usage(_))));
        let (r, _) = b.run(&["re", "strings", "Hello"]);
        assert!(
            matches!(&r, Err(Error::Failed(e)) if e.contains("no index yet") && e.contains("mod re index")),
            "{r:?}"
        );
    }

    #[test]
    fn index_finds_the_games_image_in_the_cache() {
        let b = indexed("re-find");
        // (the version folder's own work folder, an older layout: taken while no work folder names the game folder)
        assert_eq!(b.with(game_image).unwrap(), b.cache.path().join("work/game-1/image"));
        // (one naming the game folder, builds/default here, wins whatever their times)
        let version = b.version_dir.clone().unwrap();
        let game = version.join("builds/default");
        std::fs::create_dir_all(&game).unwrap();
        let exact = b.cache.path().join("work/exact");
        write_image(&exact.join("image"));
        std::fs::write(exact.join("game_folder.txt"), game.display().to_string()).unwrap();
        let later = b.cache.path().join("work/game-1/image/image.json");
        let text = std::fs::read(&later).unwrap();
        std::fs::write(&later, text).unwrap();
        assert_eq!(b.with(game_image).unwrap(), exact.join("image"));
        // (a work folder of another game folder is not this game's)
        let mut other = FakeBuilder::new("re-find-other");
        write_image(&other.cache.path().join("work/x/image"));
        std::fs::write(other.cache.path().join("work/x/game_folder.txt"), "/elsewhere").unwrap();
        other.version_dir = Some(other.cache.path().join("version"));
        let e = other.with(game_image).unwrap_err().to_string();
        assert!(e.contains("no lift of your game") && e.contains("--work"), "{e}");
        // (--image and --work: the folder, its image/ or its sa/image/)
        let w = b.cache.path().join("work/game-1");
        assert_eq!(image_in(&w).unwrap(), w.join("image"));
        assert_eq!(image_in(&w.join("image")).unwrap(), w.join("image"));
        assert!(image_in(&b.cache.path().join("nothing")).is_err());
    }

    #[test]
    fn a_profile_with_code_mods_never_takes_the_older_layouts_image() {
        let b = indexed("re-legacy");
        let works = b.cache.path().join("work");
        let version = b.version_dir.clone().unwrap();
        let built = version.join("builds/0123abcd");
        assert_eq!(pick(&works, &built, Some(&version)), Some(works.join("game-1/image")), "no code mods: taken");
        assert_eq!(pick(&works, &built, None), None, "code mods: their own build or nothing");
    }

    #[test]
    fn index_finds_a_standalone_copys_own_builds_folder() {
        let mut b = FakeBuilder::new("re-builds-dir");
        let version = b.cache.path().join("version");
        let builds = b.cache.path().join("custom builds");
        std::fs::create_dir_all(builds.join("default")).unwrap();
        let work = b.cache.path().join("work/standalone");
        write_image(&work.join("image"));
        std::fs::write(work.join("game_folder.txt"), builds.join("default").display().to_string()).unwrap();
        b.version_dir = Some(version);
        assert!(b.with(game_image).is_err(), "not under <version>/builds");
        b.builds_dir = Some(builds);
        assert_eq!(b.with(game_image).unwrap(), work.join("image"));
    }

    #[test]
    fn index_runs_discovery_on_the_image_and_says_why_not() {
        // (the synthetic image is no real module, so discovery refuses it: the command says why, and no index is
        // left; re-index's own tests make an index of it with its plan given)
        let b = FakeBuilder::new("re-index");
        let image = b.cache.path().join("lift/image");
        write_image(&image);
        let (r, _) = b.run(&["re", "index", "--image", image.to_str().unwrap()]);
        assert!(matches!(&r, Err(Error::Failed(e)) if e.contains("the image's modules")), "{r:?}");
        let left: Vec<_> = std::fs::read_dir(b.cache.path().join("re")).unwrap().flatten().collect();
        assert!(left.is_empty(), "nothing written: {left:?}");
        let (r, _) = b.run(&["re", "index", "--work", b.cache.path().join("nothing").to_str().unwrap()]);
        assert!(matches!(&r, Err(Error::Failed(e)) if e.contains("no image here")), "{r:?}");
    }
}
