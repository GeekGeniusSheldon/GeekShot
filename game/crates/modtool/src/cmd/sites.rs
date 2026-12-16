//! `mod sites port [folder] --to IMAGE [--from IMAGE] [--write] [--json]`: a mod's own hook sites (its `sites.toml`: a
//! player's unsafe mod, assets of the unsafe tier in docs/modding/unsafe.md, or a built-in mod's, `game/mods/<name>`)
//! found in another game build, and with `--write` each found one's entry for that build added to its row
//! (`builds.<id> = { fn = "f_..." }`). On the builder's own crates: the table is read by site-table's reader (the one
//! the build uses, so a table this reads is one the build takes), and each site is looked for in main's code as the
//! lift looks for it (`sites::modsites::find_one`), so a site this finds is one the build will find.
//!
//! IMAGE is what a lift made of a build on this PC from the player's own dump: a folder with `image.json` and
//! `image.bin`, or a lift's work folder (`<work>/sa/image`). Nothing is sent anywhere; only what the table already
//! holds (names, an offset, masked words) and words of the player's own build in a suggestion are printed or written.
//!
//! Each site of the mod's own (a row that names one of the game's sites is the game's table's to find) is:
//!
//! - already there: its row has an entry for the `--to` build;
//! - found: its signature (the row's own, else an entry's of another build, the `--from` build's first) is in the
//!   `--to` build's code once and its guards hold: its function there, which `--write` writes as the build's entry
//!   (with the other entry's offset, signature and guards when the signature was that entry's);
//! - else, with `--from` (the image of a build the site has an entry for), its code there grown into a longer signature,
//!   the words after its signature in that build, up to [`sites::MAX_WORDS`], when that finds it once and its guards
//!   hold: written as the entry's own signature;
//! - else for a person: not there, there several times, or found once where a guard differs.
//!
//! A function the mod calls (`[[function]]`) is looked for the same way, and what is found must also be the entry of a
//! function of the `--to` build, as the lift works them out from the image (and not an import's stub): the build takes
//! no other, so a match elsewhere is passed over for the next finder. From an image that does not give its functions,
//! a match is said to be unverified.
//!
//! The result (`--output json`, and `--json`'s text): `{"build", "sites": [{"name", "ok", "function", "why",
//! "unverified", "suggest": {"signature", "function"} | null}]}`. The command fails when a site is not found.

use std::ffi::OsString;
use std::path::Path;

use serde_json::{Value, json};
use sites::modsites::find_one;
use sites::{MAX_WORDS, MaskedWord, Row, Signature, Site, Space, build_entry, check_site, for_build, found_alone};
use toml::Table;

use crate::args::Args;
use crate::cx::{BuilderCx, OutputMode};
use crate::error::{Error, Result};
use crate::moddir;
use crate::out::Out;

/// A mod's sites file, beside its `mod.toml`.
const TABLE: &str = "sites.toml";

/// Runs `mod sites <subcommand>`.
pub(crate) fn run(args: &[OsString], _cx: &BuilderCx<'_>, out: &mut Out) -> Result<()> {
    let a = Args::parse("sites", args, &["--write", "--json"], &["--to", "--from"])?;
    match a.plain.first().map(String::as_str) {
        Some("port") => {}
        other => {
            return Err(Error::Usage(format!(
                "mod sites: the one subcommand is port{}",
                other.map(|o| format!(", not {o}")).unwrap_or_default()
            )));
        }
    }
    let rest = a.at_most("sites port", 2)?;
    let dir = moddir::folder(rest.get(1..).unwrap_or_default());
    let to = a.value("--to").ok_or_else(|| {
        Error::Usage(
            "mod sites port: --to IMAGE names the build to port to: the image a lift made of it (<work>/sa/image, or \
             the work folder)"
                .into(),
        )
    })?;
    let table = dir.join(TABLE);
    let text = match std::fs::read_to_string(&table) {
        Ok(t) => t,
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => {
            return Err(Error::Failed(format!(
                "{} has no {TABLE}: only a mod with hook sites of its own has one",
                dir.display()
            )));
        }
        Err(e) => return Err(Error::io(&table, e)),
    };
    let place = table.display().to_string();
    let mut rows: Vec<Table> = sites::parse_rows(&text, &place, true)
        .map_err(|e| Error::Failed(e.to_string()))?
        .into_iter()
        .filter_map(|r| match r {
            Row::Site(t) => Some(t),
            Row::Reference(_) => None,
        })
        .collect();
    // (the functions the mod calls are found as its sites are)
    let sites_only = rows.len();
    rows.extend(sites::modsites::function_rows(&text, &place).map_err(|e| Error::Failed(e.to_string()))?);
    let new = Build::load(Path::new(to))?;
    let old = a.value("--from").map(|f| Build::load(Path::new(f))).transpose()?;
    let new_space = new.space()?;
    let old_space = old.as_ref().map(Build::space).transpose()?;
    let plan = (rows.len() > sites_only).then(|| new.plan()).flatten();
    let results = port(
        &rows,
        Functions { from: sites_only, plan: plan.as_ref() },
        (&new_space, new.id.as_str()),
        old_space.as_ref().zip(old.as_ref().map(|o| o.id.as_str())),
    );
    let doc = json!({"build": new.id, "sites": results.iter().map(Ported::json).collect::<Vec<_>>()});
    if a.has("--json") && out.mode() == OutputMode::Text {
        out.line(serde_json::to_string_pretty(&doc).unwrap_or_default());
    } else {
        out.line(format!(
            "sites port: {} site(s) of {} in build {}",
            results.len(),
            table.display(),
            if new.id.is_empty() { "(no build id)" } else { &new.id }
        ));
        for r in &results {
            let unverified = if r.unverified {
                " (unverified: the image does not give its functions, so that this is one's entry is not checked)"
            } else {
                ""
            };
            match &r.found {
                Ok(f) if r.entry.is_none() => {
                    out.line(format!("  there  {}: {f} (its entry for the build){unverified}", r.name));
                }
                Ok(f) => out.line(format!("  found  {}: {f}{unverified}", r.name)),
                Err(why) => out.line(format!("  needs a person  {}: {why}", r.name)),
            }
            if let Some((sig, f)) = &r.suggest {
                out.line(format!("    a longer signature finds it once ({f}): signature = \"{sig}\""));
            }
        }
    }
    if a.has("--write") {
        write(&table, &text, &results, &new.id, out)?;
    }
    out.result(doc);
    let missing = results.iter().filter(|r| r.found.is_err()).count();
    if missing > 0 {
        return Err(Error::Failed(format!("{missing} site(s) not found in build {}: each needs a person", new.id)));
    }
    Ok(())
}

/// A build's image, as a lift wrote it.
struct Build {
    image: image::Image,
    /// main's build id, lower case (as the lift reads it).
    id: String,
}

impl Build {
    /// The image at `path`: the folder itself, or `<path>/sa/image` of a lift's work folder.
    fn load(path: &Path) -> Result<Build> {
        let dir = [path.to_path_buf(), path.join("sa").join("image")]
            .into_iter()
            .find(|d| d.join("image.json").is_file() && d.join("image.bin").is_file())
            .ok_or_else(|| {
                Error::Failed(format!(
                    "{}: no image here (image.json and image.bin of a lift: <work>/sa/image)",
                    path.display()
                ))
            })?;
        let image = image::Image::load(&dir)
            .map_err(|e| Error::Failed(format!("{}: not an image this can read ({e})", dir.display())))?;
        let id = image.module("main").map(|m| m.build_id.to_ascii_lowercase()).unwrap_or_default();
        Ok(Build { image, id })
    }

    fn space(&self) -> Result<Space<'_>> {
        Space::of(&self.image, "main").ok_or_else(|| Error::Failed("the image has no main module with code".into()))
    }

    /// The build's functions and import stubs, as the lift works them out; `None` when the image does not give them.
    fn plan(&self) -> Option<cfg::plan::Plan> {
        let plan = cfg::discover(&self.image, cfg::entries::inputs(&self.image).ok()?);
        (!plan.functions.is_empty()).then_some(plan)
    }
}

/// Which rows are functions to call (those `from` this one on), and what a match for one is held to.
#[derive(Clone, Copy)]
struct Functions<'a> {
    from: usize,
    /// The build's functions; `None` when the image does not give them.
    plan: Option<&'a cfg::plan::Plan>,
}

/// The build's rule for a function to call (`sites::modsites`, the lift's placement): the entry of a function, not an
/// import's stub. With no `plan` nothing is refused.
fn entry_of_a_function(plan: Option<&cfg::plan::Plan>, found: &str) -> std::result::Result<(), String> {
    let Some(plan) = plan else { return Ok(()) };
    match sites::function_address(found) {
        Some(a) if plan.functions.contains_key(&a) && !plan.plt.contains_key(&a) => Ok(()),
        _ => Err(format!("{found} is not the entry of a function of the game's")),
    }
}

/// What became of one site.
#[derive(Debug, Clone, PartialEq, Eq)]
struct Ported {
    name: String,
    /// The function it is in (`f_<address>`), or why it was not found.
    found: std::result::Result<String, String>,
    /// The entry `--write` adds for the build (`{ fn = ..., ... }`'s inside); `None` when its row has one, or it was
    /// not found.
    entry: Option<String>,
    /// A longer signature that finds it once, and the function it finds (written into its entry).
    suggest: Option<(String, String)>,
    /// A function to call that could not be checked to be a function's entry.
    unverified: bool,
}

impl Ported {
    fn json(&self) -> Value {
        json!({
            "name": self.name,
            "ok": self.found.is_ok(),
            "function": self.found.as_ref().ok(),
            "why": self.found.as_ref().err().map_or("", String::as_str),
            "unverified": self.unverified,
            "suggest": self.suggest.as_ref().map(|(s, f)| json!({"signature": s, "function": f})),
        })
    }
}

fn function(entry: u64) -> String {
    format!("f_{entry:08x}")
}

/// A signature's text from its words (the format's: `value/mask` where a nibble mask cannot say it).
fn text_of(words: &[MaskedWord]) -> String {
    words
        .iter()
        .map(|w| if w.is_whole() { format!("{:08x}", w.value) } else { format!("{:08x}/{:08x}", w.value, w.mask) })
        .collect::<Vec<_>>()
        .join(" ")
}

/// A signature that finds the site once in `new`: its own words, then the words after them in `old` (where its
/// signature is at `at_old`), whole, up to [`MAX_WORDS`]; `None` when none does.
fn longer(sig: &Signature, at_old: u64, old: &Space<'_>, new: &Space<'_>) -> Option<(Signature, u64)> {
    let mut words = sig.words().to_vec();
    let mut i = old.index(at_old)?.checked_add(words.len())?;
    while words.len() < MAX_WORDS {
        let &w = old.code.get(i)?;
        words.push(MaskedWord { value: w, mask: u32::MAX });
        i += 1;
        let s = Signature::parse(&text_of(&words)).ok()?;
        match s.find(&new.code, new.base, 2)[..] {
            [hit] => return Some((s, hit)),
            [] => return None,
            _ => {}
        }
    }
    None
}

/// A merged site's table (a row as one build has it) checked as the format reads it, its signature's search made by
/// the build's lift (`located` false: found by its signature alone).
fn as_site(merged: Table) -> std::result::Result<Site, String> {
    check_site(&merged, None)
}

/// A value of an entry as a table writes it: offsets in hex, the rest as TOML does.
fn toml_value(key: &str, v: &toml::Value) -> String {
    match v {
        toml::Value::Integer(n) if matches!(key, "offset" | "signature_offset" | "to") && *n >= 0 => format!("{n:#x}"),
        other => other.to_string(),
    }
}

/// One row's entry for a new build: `fn`, then the keys of `from` (another build's entry the signature came from)
/// but its `fn`, `signature` replaced by `signature` when given.
fn entry_text(entry: u64, from: Option<&Table>, signature: Option<&str>) -> String {
    let mut parts = vec![format!("fn = \"{}\"", function(entry))];
    let mut from: Vec<(&String, &toml::Value)> = from.into_iter().flatten().collect();
    from.sort_by(|a, b| a.0.cmp(b.0));
    for (k, v) in from {
        if k == "fn" || (k == "signature" && signature.is_some()) {
            continue;
        }
        parts.push(format!("{k} = {}", toml_value(k, v)));
    }
    if let Some(sig) = signature {
        parts.push(format!("signature = \"{sig}\""));
    }
    parts.join(", ")
}

/// Each of the mod's own sites looked for in `new` (its space and build id): with `old` (a build one of its entries
/// names), its code there grown into a longer signature when nothing else finds it. A match for one of `functions`
/// that is no function's entry is passed over for the next finder.
fn port(
    rows: &[Table],
    functions: Functions<'_>,
    new: (&Space<'_>, &str),
    old: Option<(&Space<'_>, &str)>,
) -> Vec<Ported> {
    let mut out = Vec::new();
    for (i, row) in rows.iter().enumerate() {
        let is_function = i >= functions.from;
        let held = |found: &str| if is_function { entry_of_a_function(functions.plan, found) } else { Ok(()) };
        let name = row.get("name").and_then(toml::Value::as_str).unwrap_or_default().to_owned();
        let mut r = Ported { name, found: Err(String::new()), entry: None, suggest: None, unverified: false };
        if let Some(e) = build_entry(row, new.1) {
            r.found = match e.get("fn").and_then(toml::Value::as_str) {
                Some(f) => held(f).map(|()| f.to_owned()),
                None => Ok("(no fn: a vslot's)".into()),
            };
            r.unverified = is_function && functions.plan.is_none();
            out.push(r);
            continue;
        }
        // (the finders, in order: the row's own signature, then each other build's entry's, the --from build's first)
        let mut tries: Vec<(Option<Table>, Table)> = Vec::new();
        if let Some(m) = found_alone(row) {
            tries.push((None, m));
        }
        let mut keys: Vec<String> =
            row.get("builds").and_then(toml::Value::as_table).map(|b| b.keys().cloned().collect()).unwrap_or_default();
        keys.sort();
        if let Some((_, id)) = old {
            keys.sort_by_key(|k| !id.starts_with(k.as_str()));
        }
        for k in &keys {
            if let (Ok(Some((mut merged, _))), Some(e)) = (for_build(row, k), build_entry(row, k))
                && merged.contains_key("signature")
                && !["point", "within", "fingerprint"].iter().any(|x| merged.contains_key(*x))
            {
                merged.insert("function".into(), toml::Value::String("f_00000000".into()));
                tries.push((Some(e.clone()), merged));
            }
        }
        let mut why = Vec::new();
        for (from, merged) in &tries {
            let hit = as_site(merged.clone())
                .and_then(|s| find_one(&s, false, new.0))
                .and_then(|(_, entry)| held(&function(entry)).map(|()| entry));
            match hit {
                Ok(entry) => {
                    r.entry = Some(entry_text(entry, from.as_ref(), None));
                    r.found = Ok(function(entry));
                    break;
                }
                Err(e) => why.push(e),
            }
        }
        if r.found.is_err() {
            // (the --from build's code after the signature, grown until it finds the site once)
            if let Some((space, id)) = old
                && let Some(e) = build_entry(row, id)
                && let Ok(Some((merged, _))) = for_build(row, id)
                && let Ok(site) = as_site(merged.clone())
                && let Ok((at_old, _)) = find_one(&site, true, space)
                && let Some(c) = site.code()
                && let Some(sig) = &c.signature
                && let Some((s, hit)) = longer(sig, at_old, space, new.0)
                && let entry = hit.wrapping_sub_signed(c.signature_offset)
                && held(&function(entry)).is_ok()
            {
                let text = s.to_string();
                // (found by the longer signature as the build will look for it: its guards hold there too)
                let mut grown = merged;
                grown.insert("signature".into(), toml::Value::String(text.clone()));
                match as_site(grown).and_then(|g| find_one(&g, false, new.0)) {
                    Ok((_, entry)) => {
                        r.entry = Some(entry_text(entry, Some(e), Some(&text)));
                        r.suggest = Some((text, function(entry)));
                        r.found = Ok(function(entry));
                    }
                    Err(why_grown) => why.push(format!("a longer signature, {text}: {why_grown}")),
                }
            }
            if r.found.is_err() {
                r.found = Err(if why.is_empty() {
                    "no signature to find it by (none of its own, and no entry's)".into()
                } else {
                    why.join("; ")
                });
            }
        }
        r.unverified = is_function && functions.plan.is_none() && r.found.is_ok();
        out.push(r);
    }
    out
}

/// The `builds` key for build `id` in a row whose keys are `taken`: its id's first 8 hex digits, or more until no key
/// starts the other.
fn key_for(id: &str, taken: &[String]) -> String {
    (8..=id.len())
        .map(|n| &id[..n])
        .find(|k| !taken.iter().any(|t| t.starts_with(k) || k.starts_with(t.as_str())))
        .unwrap_or(id)
        .to_owned()
}

/// `--write`: each found site's entry for `build` added to its row, `table` written again when that changed it, and
/// read back by the reader the build uses first.
fn write(table: &Path, text: &str, results: &[Ported], build: &str, out: &mut Out) -> Result<()> {
    if !sites::is_build_key(build) || build.len() != 40 {
        return Err(Error::Failed("the --to image has no build id a table takes: nothing written".into()));
    }
    let new = add_entries(text, results, build);
    if let Some(name) = not_added(&new, results, build) {
        return Err(Error::Failed(format!(
            "no place for {name}'s entry (write its row as a [[site]] or [[function]] table): nothing written"
        )));
    }
    if new != text {
        if let Err(e) = sites::parse_rows(&new, &table.display().to_string(), true) {
            return Err(Error::Failed(format!("the entries would not read, nothing written: {e}")));
        }
        super::pack::write_whole(table, new.as_bytes())?;
        out.line(format!("sites port: {}: an entry for {build} for each site found", table.display()));
    }
    Ok(())
}

/// The first of `results` with an entry to write whose row in `text` has none for `build`.
fn not_added<'a>(text: &str, results: &'a [Ported], build: &str) -> Option<&'a str> {
    let doc = text.parse::<Table>().ok();
    let has = |name: &str| {
        ["site", "function"]
            .iter()
            .filter_map(|k| doc.as_ref()?.get(*k)?.as_array())
            .flatten()
            .filter_map(toml::Value::as_table)
            .any(|row| row.get("name").and_then(toml::Value::as_str) == Some(name) && build_entry(row, build).is_some())
    };
    results.iter().find(|r| r.entry.is_some() && !has(&r.name)).map(|r| r.name.as_str())
}

/// The table's text with each found site's entry for `build` added to its row, the rows and their keys taken where
/// the TOML parser says they are (however a header or a key is written): a `builds.<key> = { ... }` line after the
/// row's last key, before any subtable of it (`[site.builds.<id>]`), so the line is the row's own; into the row's
/// `builds = { ... }` when it is written so, and into its `[site.builds]` table when it has that header. A row that is not a table of its own (an item of an inline array) is left
/// as it is.
fn add_entries(text: &str, results: &[Ported], build: &str) -> String {
    let Ok(doc) = toml_edit::Document::parse(text) else { return text.to_owned() };
    // (what goes in, and where)
    let mut inserts: Vec<(usize, String)> = Vec::new();
    for kind in ["site", "function"] {
        for row in doc.get(kind).and_then(toml_edit::Item::as_array_of_tables).into_iter().flatten() {
            let name = row.get("name").and_then(toml_edit::Item::as_str).unwrap_or_default();
            let Some(entry) = results.iter().find(|r| r.name == name).and_then(|r| r.entry.as_ref()) else {
                continue;
            };
            let builds = row.get("builds");
            let taken: Vec<String> = builds
                .and_then(toml_edit::Item::as_table_like)
                .map(|t| t.iter().map(|(k, _)| k.to_owned()).collect())
                .unwrap_or_default();
            let key = key_for(build, &taken);
            if let Some(inline) = builds.and_then(toml_edit::Item::as_inline_table) {
                let Some(span) = inline.span() else { continue };
                let comma = if inline.is_empty() { " " } else { "," };
                inserts.push((span.start + 1, format!(" {key} = {{ {entry} }}{comma}")));
                continue;
            }
            // (a [site.builds] header's table takes the key itself, under that header: a dotted builds.<key> before it
            // would define the table twice)
            let own_header = builds.and_then(toml_edit::Item::as_table).filter(|t| !t.is_implicit() && !t.is_dotted());
            let (end, line) = match own_header {
                Some(t) => {
                    let end = last_value_end(t).or_else(|| t.span().map(|s| s.start));
                    (end, format!("{key} = {{ {entry} }}\n"))
                }
                None => (last_value_end(row), format!("builds.{key} = {{ {entry} }}\n")),
            };
            let Some(end) = end else { continue };
            match text[end..].find('\n') {
                Some(n) => inserts.push((end + n + 1, line)),
                None => inserts.push((text.len(), format!("\n{line}"))),
            }
        }
    }
    inserts.sort_by_key(|(at, _)| std::cmp::Reverse(*at));
    let mut new = text.to_owned();
    for (at, what) in inserts {
        new.insert_str(at, &what);
    }
    new
}

/// Where the last of a table's own values ends, those of its dotted keys included; its subtables are not its own lines.
fn last_value_end(table: &toml_edit::Table) -> Option<usize> {
    table
        .iter()
        .filter_map(|(_, item)| match item {
            toml_edit::Item::Value(v) => v.span().map(|s| s.end),
            toml_edit::Item::Table(t) if t.is_dotted() => last_value_end(t),
            _ => None,
        })
        .max()
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::testing::{FakeBuilder, Scratch};

    const BUILD: &str = "0123456789abcdef0123456789abcdef01234567";
    const OTHER: &str = "1111111111111111111111111111111111111111";

    /// A made-up image of main's code: these words from 0x80000000.
    fn image(dir: &Path, build: &str, words: &[u32]) {
        std::fs::create_dir_all(dir).expect("a folder");
        let bin: Vec<u8> = words.iter().flat_map(|w| w.to_le_bytes()).collect();
        let (base, n) = (0x8000_0000u64, bin.len() as u64);
        let meta = json!({"base": base, "end": base + n, "modules": [{"name": "main", "base": base, "size": n,
            "build_id": build, "segments": [{"name": ".text", "addr": base, "size": n}]}]});
        std::fs::write(dir.join("image.bin"), bin).expect("written");
        std::fs::write(dir.join("image.json"), meta.to_string()).expect("written");
    }

    const A: u32 = 0xaaaa_0001;
    const B: u32 = 0xbbbb_0002;
    const C: u32 = 0xcccc_0003;
    const E: u32 = 0xeeee_0005;

    fn row(name: &str, sig: &str, extra: &str) -> String {
        format!(
            "[[site]]\nname = \"{name}\"\ndoc = \"a site\"\nat = \"entry\"\nshape = \"event\"\nthread = \"worker\"\n\
             {sig}args = [\"x0:ptr:it\"]\n{extra}\n"
        )
    }

    #[test]
    fn sites_found_again_and_written() {
        let s = Scratch::new("sites-port");
        image(&s.path().join("new"), BUILD, &[A, B, C, 0, A, B, E, 0]);
        image(&s.path().join("old/sa/image"), OTHER, &[9, 9, A, B, E, 0, 0, 0]);
        let old_key = &OTHER[..8];
        let table = format!(
            "format = 1\n\n{}{}{}",
            // (one: its own signature finds it once)
            row(
                "one",
                "signature = \"aaaa0001 bbbb0002 cccc0003\"\n",
                &format!("builds.{old_key} = {{ fn = \"f_80000400\" }}\n")
            ),
            // (two: its signature is twice in the new code; the old build's code after it finds it once)
            row(
                "two",
                "",
                &format!("builds.{old_key} = {{ fn = \"f_80000008\", signature = \"aaaa0001 bbbb0002\" }}\n")
            ),
            // (three: its signature is nowhere in the new code)
            row("three", "signature = \"dddd0004\"\n", "")
        );
        s.write("mod/sites.toml", &table);
        let dir = s.path().join("mod").to_string_lossy().into_owned();
        let new = s.path().join("new").to_string_lossy().into_owned();
        let old = s.path().join("old").to_string_lossy().into_owned();
        let b = FakeBuilder::new("sites-port");
        let (r, text) = b.run(&["sites", "port", &dir, "--to", &new, "--from", &old, "--write"]);
        assert!(matches!(r, Err(Error::Failed(_))), "three needs a person: {text}");
        assert!(text.contains("  found  one: f_80000000"), "{text}");
        assert!(text.contains("  found  two: f_80000010"), "{text}");
        assert!(
            text.contains("a longer signature finds it once (f_80000010): signature = \"aaaa0001 bbbb0002 eeee0005\""),
            "{text}"
        );
        assert!(text.contains("  needs a person  three:"), "{text}");
        let written = std::fs::read_to_string(s.path().join("mod/sites.toml")).expect("there");
        let key = &BUILD[..8];
        assert!(written.contains(&format!("builds.{key} = {{ fn = \"f_80000000\" }}\n")), "{written}");
        assert!(
            written.contains(&format!(
                "builds.{key} = {{ fn = \"f_80000010\", signature = \"aaaa0001 bbbb0002 eeee0005\" }}\n"
            )),
            "{written}"
        );
        assert_eq!(written.matches(&format!("builds.{key}")).count(), 2, "three is not written: {written}");
        assert!(sites::modsites::parse_mod_table(&written, "t").is_ok(), "the build still reads it");

        // (the second time, each found one has its entry: there, and the file as it is)
        let (_, text) = b.run(&["sites", "port", &dir, "--to", &new, "--write"]);
        assert!(text.contains("  there  one: f_80000000"), "{text}");
        assert_eq!(std::fs::read_to_string(s.path().join("mod/sites.toml")).expect("there"), written);
    }

    /// A longer signature from the `--from` build finds the site once, but its guard's word changed in the new build:
    /// not found (the build would refuse the entry), nothing written.
    #[test]
    fn a_longer_signature_is_found_only_where_its_guards_hold() {
        let s = Scratch::new("sites-guard");
        image(&s.path().join("new"), BUILD, &[A, B, C, 0, A, B, E, 0x0bad_0007]);
        image(&s.path().join("old/sa/image"), OTHER, &[9, 9, A, B, E, 0xf0f0_0006, 0, 0]);
        let old_key = &OTHER[..8];
        let table = format!(
            "format = 1\n\n{}",
            row(
                "two",
                "guards = [{ offset = 0xc, signature = \"f0f00006\" }]\n",
                &format!("builds.{old_key} = {{ fn = \"f_80000008\", signature = \"aaaa0001 bbbb0002\" }}\n")
            )
        );
        s.write("mod/sites.toml", &table);
        let dir = s.path().join("mod").to_string_lossy().into_owned();
        let new = s.path().join("new").to_string_lossy().into_owned();
        let old = s.path().join("old").to_string_lossy().into_owned();
        let b = FakeBuilder::new("sites-guard");
        let (r, text) = b.run(&["sites", "port", &dir, "--to", &new, "--from", &old, "--write"]);
        assert!(matches!(r, Err(Error::Failed(_))), "{text}");
        assert!(text.contains("  needs a person  two:") && text.contains("guard at +0xc"), "{text}");
        assert_eq!(std::fs::read_to_string(s.path().join("mod/sites.toml")).expect("there"), table, "nothing written");
    }

    #[test]
    fn an_entry_goes_before_a_row_s_subtable_with_a_key_of_its_own() {
        let results = [Ported {
            name: "one".into(),
            found: Ok("f_80000010".into()),
            entry: Some("fn = \"f_80000010\"".into()),
            suggest: None,
            unverified: false,
        }];
        let text = format!(
            "format = 1\n{}[site.builds.01234567aa]\nfn = \"f_80000400\"\n",
            row("one", "signature = \"aaaa0001\"\n", "")
        );
        let out = add_entries(&text, &results, BUILD);
        assert!(
            out.contains("args = [\"x0:ptr:it\"]\nbuilds.012345678 = { fn = \"f_80000010\" }\n\n[site.builds"),
            "{out}"
        );
        assert!(sites::parse_rows(&out, "t", true).is_ok(), "{out}");
        assert_eq!(key_for(BUILD, &[]), &BUILD[..8]);
    }

    fn found(name: &str, at: &str) -> Ported {
        Ported {
            name: name.into(),
            found: Ok(at.into()),
            entry: Some(format!("fn = \"{at}\"")),
            suggest: None,
            unverified: false,
        }
    }

    #[test]
    fn a_functions_entry_is_written_in_its_own_row_however_its_header_is_written() {
        let keys = "name = \"count\"\ndoc = \"d\"\nsignature = \"d503201f\"\n";
        let written = [
            format!("[[function]]\n{keys}"),
            format!("[[ function ]]\n{keys}"),
            format!("  [[\"function\"]]  # one to call\n{keys}"),
            format!("[['function']]\n{keys}"),
            format!("[[\"func\\u0074ion\"]]\n{keys}"),
            // (lines of a text that look like headers)
            "[[function]]\nname = \"count\"\ndoc = \"\"\"\n[[function]]\n[not.a.table]\n\"\"\"\nsignature = \"d503201f\"\n"
                .to_string(),
            // (the row's builds as one inline table, with an entry or none)
            format!("[[function]]\n{keys}builds = {{ aaaaaaaa = {{ fn = \"f_80000400\" }} }}\n"),
            format!("[[function]]\n{keys}builds = {{}}\n"),
            // (another row after it, and no newline at the end)
            format!("[[function]]\n{keys}[[function]]\n{}", keys.replace("count", "other").trim_end()),
        ];
        let results = [found("count", "f_80000010"), found("other", "f_80000020")];
        for table in written {
            let text = format!("format = 1\n{table}");
            let out = add_entries(&text, &results, BUILD);
            let rows = sites::modsites::function_rows(&out, "t").unwrap_or_else(|e| panic!("{e}: {out}"));
            for (row, at) in rows.iter().zip(["f_80000010", "f_80000020"]) {
                let entry = build_entry(row, BUILD).unwrap_or_else(|| panic!("no entry: {out}"));
                assert_eq!(entry.get("fn").and_then(toml::Value::as_str), Some(at), "{out}");
            }
            assert_eq!(not_added(&out, &results[..rows.len()], BUILD), None, "{out}");
        }
        // (a row that is no table of its own is said to have no place for the entry, never left as it was in silence)
        let inline = "format = 1\nfunction = [{ name = \"count\", doc = \"d\", signature = \"d503201f\" }]\n";
        let results = [found("count", "f_80000010")];
        assert_eq!(not_added(&add_entries(inline, &results, BUILD), &results, BUILD), Some("count"));
    }

    #[test]
    fn an_entry_goes_into_a_rows_builds_table_when_it_has_that_header() {
        let old = "aaaaaaaa = { fn = \"f_80000400\" }\n";
        let shapes = [
            format!("[KIND.builds]\n{old}"),
            // (nothing under the header yet, and no newline after it)
            "[KIND.builds]\n".to_string(),
            "[KIND.builds]".to_string(),
            // (spaced, with a comment; the entry there written with dotted keys)
            "[ KIND . builds ]  # by build\naaaaaaaa.fn = \"f_80000400\"\n".to_string(),
            // (with a build's own table under it, and none of the header's own keys)
            "[KIND.builds]\n[KIND.builds.aaaaaaaa]\nfn = \"f_80000400\"\n".to_string(),
            format!("[KIND.builds]\n{old}\n[KIND.builds.bbbbbbbb]\nfn = \"f_80000800\"\n"),
        ];
        let results = [found("count", "f_80000010")];
        for kind in ["site", "function"] {
            let first = if kind == "site" {
                row("count", "signature = \"d503201f\"\n", "")
            } else {
                "[[function]]\nname = \"count\"\ndoc = \"d\"\nsignature = \"d503201f\"\n".to_string()
            };
            // (the row alone, and with another row after it)
            let next = first.replace("count", "other");
            for shape in &shapes {
                let shape = shape.replace("KIND", kind);
                let mut texts = vec![format!("format = 1\n{first}{shape}")];
                if shape.ends_with('\n') {
                    texts.push(format!("format = 1\n{first}{shape}\n{next}"));
                }
                for text in texts {
                    let out = add_entries(&text, &results, BUILD);
                    assert_eq!(not_added(&out, &results, BUILD), None, "{out}");
                    let doc: Table = out.parse().unwrap_or_else(|e| panic!("{e}: {out}"));
                    let rows = doc[kind].as_array().expect("the rows");
                    let builds = rows[0]["builds"].as_table().expect("its builds");
                    assert_eq!(builds["01234567"]["fn"].as_str(), Some("f_80000010"), "{out}");
                    assert_eq!(builds.contains_key("aaaaaaaa"), text.contains("aaaaaaaa"), "{out}");
                    assert!(rows[1..].iter().all(|r| r.get("builds").is_none()), "{out}");
                    let read = if kind == "site" {
                        sites::parse_rows(&out, "t", true).map(|_| ())
                    } else {
                        sites::modsites::function_rows(&out, "t").map(|_| ())
                    };
                    assert!(read.is_ok(), "{read:?}: {out}");
                }
            }
        }
    }

    /// A plan with a function at each of `entries`, the ones in `stubs` import stubs.
    fn plan(entries: &[u64], stubs: &[u64]) -> cfg::plan::Plan {
        let mut plan = cfg::plan::Plan::default();
        for &e in entries {
            plan.functions.insert(e, cfg::plan::Function::from_pcs([e, e + 4], Default::default()));
        }
        for &e in stubs {
            plan.plt.insert(e, cfg::plan::Plt { target: 0x8000_0000, slot: 0x8000_1000 });
        }
        plan
    }

    #[test]
    fn a_match_that_is_no_functions_entry_is_passed_over_for_the_next_finder() {
        let s = Scratch::new("sites-port-entries");
        // (A is at 0x80000004, inside the function at 0; E at 0x80000010, a function's entry; C at 0x80000018, a stub)
        image(&s.path().join("new"), BUILD, &[0, A, 0, 0, E, 0, C, 0]);
        let build = Build::load(&s.path().join("new")).expect("the image");
        let space = build.space().expect("its code");
        let function = |name: &str, sig: &str, other: &str| {
            let table = format!(
                "format = 1\n[[function]]\nname = \"{name}\"\ndoc = \"d\"\nsignature = \"{sig}\"\n\
                 builds.11111111 = {{ fn = \"f_80000400\", signature = \"{other}\" }}\n"
            );
            sites::modsites::function_rows(&table, "t").expect("a function").remove(0)
        };
        let rows = [
            // (its own signature lands inside a function, its other build's at an entry)
            function("second", "aaaa0001", "eeee0005"),
            // (inside a function, then an import's stub: no finder left)
            function("neither", "aaaa0001", "cccc0003"),
        ];
        let plan = plan(&[0x8000_0000, 0x8000_0010, 0x8000_0018], &[0x8000_0018]);
        let results = port(&rows, Functions { from: 0, plan: Some(&plan) }, (&space, BUILD), None);
        assert_eq!(results[0].found.as_deref(), Ok("f_80000010"), "{results:?}");
        assert!(results[0].entry.as_ref().is_some_and(|e| e.contains("f_80000010") && e.contains("eeee0005")));
        let why = results[1].found.as_ref().expect_err("neither is an entry");
        assert!(why.contains("f_80000004 is not the entry") && why.contains("f_80000018 is not the entry"), "{why}");
        assert!(results[1].entry.is_none() && results.iter().all(|r| !r.unverified), "{results:?}");
        // (with no functions to check by, the first match is taken and said to be unverified; a site is never held)
        let results = port(&rows[..1], Functions { from: 0, plan: None }, (&space, BUILD), None);
        assert_eq!(results[0].found.as_deref(), Ok("f_80000004"));
        assert!(results[0].unverified);
        let results = port(&rows[..1], Functions { from: 1, plan: Some(&plan) }, (&space, BUILD), None);
        assert_eq!(results[0].found.as_deref(), Ok("f_80000004"));
        assert!(!results[0].unverified);
    }

    #[test]
    fn usage_and_missing_inputs() {
        let b = FakeBuilder::new("sites-usage");
        assert!(matches!(b.run(&["sites"]).0, Err(Error::Usage(_))));
        assert!(matches!(b.run(&["sites", "move"]).0, Err(Error::Usage(_))));
        assert!(matches!(b.run(&["sites", "port"]).0, Err(Error::Usage(_))), "--to is needed");
        let s = Scratch::new("sites-none");
        let dir = s.path().to_string_lossy().into_owned();
        let (r, text) = b.run(&["sites", "port", &dir, "--to", &dir]);
        assert!(matches!(r, Err(Error::Failed(_))), "no sites.toml: {text}");
    }
}
