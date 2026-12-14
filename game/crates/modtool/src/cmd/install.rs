//! `mod install`, `update`, `remove`, `search`, `details`, `installed`, `add`, `import` and `gc`: the source, store
//! and profile ops ([`crate::service`]) from the command line, for a person or a launcher (`--output json`'s
//! `result` is the op's result). The command line is the player's: it may name any configured source, add a file
//! and collect the store, which the game may not.

use std::ffi::OsString;

use serde_json::Value;

use crate::args::Args;
use crate::cx::BuilderCx;
use crate::error::{Error, Result};
use crate::ops::{self, Caller, Event};
use crate::out::Out;

/// What the command does.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub(crate) enum Op {
    Install,
    Update,
    Remove,
    Search,
    Details,
    Installed,
    Pin,
    Unpin,
    Beta,
    Tags,
    Enable,
    Disable,
    Order,
    Add,
    Import,
    Gc,
    SaveProgress,
    SaveProgressMark,
}

/// Performs an op for the command line: its progress on stderr in text mode (each step once).
pub(crate) fn perform(cx: &BuilderCx<'_>, op: ops::Op) -> Result<Value> {
    let last = std::cell::RefCell::new(String::new());
    let text = cx.output == crate::OutputMode::Text;
    let events = |e: Event| {
        if let Event::Progress { text: t, .. } = e
            && text
            && *last.borrow() != t
        {
            eprintln!("{t}...");
            *last.borrow_mut() = t;
        }
    };
    let env = crate::service::Env { cx, net: crate::net::system(cx), id: 0, events: &events, cancelled: &|| false };
    Ok(crate::service::perform(Caller::Cli, op, &env)?)
}

fn one(a: &Args, cmd: &str, what: &str) -> Result<String> {
    match a.at_most(cmd, 1)? {
        [x] => Ok(x.clone()),
        _ => Err(Error::Usage(format!("mod {cmd} <{what}>"))),
    }
}

/// Runs the command.
pub(crate) fn run(op: Op, args: &[OsString], cx: &BuilderCx<'_>, out: &mut Out) -> Result<()> {
    let s = |v: &Value, k: &str| v[k].as_str().unwrap_or_default().to_owned();
    match op {
        Op::Install => {
            let a = Args::parse("install", args, &["--plan"], &["--version", "--source", "--sha256"])?;
            let id = one(&a, "install", "id")?;
            let r = perform(cx, ops::Op::Install(pick(&a, id)))?;
            out.line(format!("installed {} {} ({})", s(&r, "id"), s(&r, "version"), s(&r, "sha256")));
            if r["code"] == true {
                out.line("it changes code: the next start builds it");
            }
            out.result(r);
        }
        Op::Update => {
            let a = Args::parse("update", args, &["--refresh"], &["--version", "--source", "--sha256"])?;
            let ids: Vec<String> = match a.at_most("update", 1)? {
                [id] => vec![id.clone()],
                _ => {
                    let ups = perform(cx, ops::Op::CheckUpdates(ops::SourcesArgs { refresh: a.has("--refresh") }))?;
                    ups.as_array().map(|u| u.iter().map(|x| s(x, "id")).collect()).unwrap_or_default()
                }
            };
            if ids.is_empty() {
                out.line("every mod is up to date");
            }
            let mut done = Vec::new();
            for id in ids {
                let r = perform(cx, ops::Op::Update(pick(&a, id)))?;
                out.line(format!("{}: {} -> {}", s(&r, "id"), s(&r, "from"), s(&r, "to")));
                done.push(r);
            }
            out.result(Value::Array(done));
        }
        Op::Remove => {
            let a = Args::parse("remove", args, &["--all-profiles", "--keep-files"], &[])?;
            let id = one(&a, "remove", "id")?;
            let r = perform(
                cx,
                ops::Op::Remove(ops::RemoveArgs {
                    id,
                    all_profiles: a.has("--all-profiles"),
                    keep_files: a.has("--keep-files"),
                }),
            )?;
            out.line(format!("removed {}", s(&r, "id")));
            out.result(r);
        }
        Op::Search => {
            let a = Args::parse(
                "search",
                args,
                &["--unsafe", "--fits"],
                &["--tag", "--sort", "--page", "--per-page", "--source"],
            )?;
            let num = |k: &str| -> Result<u32> {
                a.value(k).map_or(Ok(0), |v| v.parse().map_err(|_| Error::Usage(format!("mod search: {k} N"))))
            };
            let sort = match a.value("--sort").unwrap_or("relevance") {
                "relevance" => ops::Sort::Relevance,
                "name" => ops::Sort::Name,
                "updated" => ops::Sort::Updated,
                o => return Err(Error::Usage(format!("mod search: --sort {o}: relevance, name or updated"))),
            };
            let r = perform(
                cx,
                ops::Op::Search(ops::SearchArgs {
                    text: a.plain.join(" "),
                    tags: a.values("--tag").map(str::to_owned).collect(),
                    sort,
                    page: num("--page")?,
                    per_page: num("--per-page")?,
                    source: a.value("--source").map(str::to_owned),
                    include_unsafe: a.has("--unsafe"),
                    fits: a.has("--fits"),
                }),
            )?;
            for m in r["mods"].as_array().into_iter().flatten() {
                let latest = marked(&m["latest"]);
                let note = if m["from_repo"] == true { String::new() } else { " (not from a repo)".into() };
                out.line(format!("{} {latest}: {}, from {}{note}", s(m, "id"), s(m, "name"), s(m, "source")));
                if let Some(why) = m["held"]["why"].as_str() {
                    out.line(format!("  held back: {why}"));
                }
                if let Some(c) = m["clash"].as_array().filter(|c| !c.is_empty()) {
                    out.line(format!(
                        "  also offered by {} (your source order uses the first)",
                        Value::Array(c.clone())
                    ));
                }
            }
            out.line(format!("{} found", r["total"]));
            out.result(r);
        }
        Op::Details => {
            let a = Args::parse("details", args, &[], &["--source"])?;
            let id = one(&a, "details", "id")?;
            let r =
                perform(cx, ops::Op::Details(ops::DetailsArgs { id, source: a.value("--source").map(str::to_owned) }))?;
            out.line(format!("{} ({}), from {}", s(&r, "name"), s(&r, "id"), s(&r, "source")));
            for v in r["versions"].as_array().into_iter().flatten() {
                let why = v["why"].as_str().map(|w| format!(" (does not load here: {w})")).unwrap_or_default();
                let gone = if v["withdrawn"] == true { " [withdrawn]" } else { "" };
                out.line(format!("  {} {}{gone}{why}", marked(v), s(v, "sha256")));
            }
            out.result(r);
        }
        Op::Tags => {
            let a = Args::parse("tags", args, &[], &["--source"])?;
            a.at_most("tags", 0)?;
            let r = perform(cx, ops::Op::Tags(ops::TagsArgs { source: a.value("--source").map(str::to_owned) }))?;
            for (k, label) in [("categories", "categories"), ("tags", "tags")] {
                let names: Vec<String> = r[k]
                    .as_array()
                    .into_iter()
                    .flatten()
                    .map(|t| format!("{} ({})", t["name"].as_str().unwrap_or_default(), t["mods"]))
                    .collect();
                out.line(format!("{label}: {}", if names.is_empty() { "none".to_owned() } else { names.join(", ") }));
            }
            out.result(r);
        }
        Op::Pin => {
            let a = Args::parse("pin", args, &[], &[])?;
            let [id, version] = a.at_most("pin", 2)? else { return Err(Error::Usage("mod pin <id> <version>".into())) };
            let r = perform(cx, ops::Op::Pin(ops::PinArgs { id: id.clone(), version: version.clone() }))?;
            out.line(format!("{id} pinned at {version}: updates leave it there"));
            out.result(r);
        }
        Op::Order => {
            let a = Args::parse("order", args, &["--up", "--down"], &["--to"])?;
            let id = one(&a, "order", "id")?;
            let to = match a.value("--to") {
                Some(n) => Some(n.parse::<usize>().map_err(|_| Error::Usage(format!("--to {n}: a place, from 1")))?),
                None => None,
            };
            let r = perform(
                cx,
                ops::Op::Order(ops::OrderArgs { id: id.clone(), up: a.has("--up"), down: a.has("--down"), to }),
            )?;
            out.line(format!("{id}: place {} of {}", r["to"], r["order"].as_array().map_or(0, Vec::len)));
            out.result(r);
        }
        Op::Enable | Op::Disable => {
            let cmd = if op == Op::Enable { "enable" } else { "disable" };
            let a = Args::parse(cmd, args, &[], &[])?;
            let id = one(&a, cmd, "id")?;
            let arg = ops::IdArgs { id: id.clone() };
            let r = perform(cx, if op == Op::Enable { ops::Op::Enable(arg) } else { ops::Op::Disable(arg) })?;
            let state = if op == Op::Enable { "on" } else { "off" };
            let restart = if r["restart"] == true { " (its code: the game restarts for it)" } else { "" };
            out.line(format!("{id} {state}{restart}"));
            out.result(r);
        }
        Op::Unpin => {
            let a = Args::parse("unpin", args, &[], &[])?;
            let id = one(&a, "unpin", "id")?;
            let r = perform(cx, ops::Op::Unpin(ops::IdArgs { id: id.clone() }))?;
            out.line(format!("{id} unpinned: updates move it again"));
            out.result(r);
        }
        Op::Beta => {
            let a = Args::parse("beta", args, &[], &[])?;
            let (id, on) = match a.at_most("beta", 2)? {
                [id, w] if w == "on" || w == "off" => (id.clone(), w == "on"),
                _ => return Err(Error::Usage("mod beta <id> on|off".into())),
            };
            let r = perform(cx, ops::Op::Beta(ops::BetaArgs { id: id.clone(), on }))?;
            out.line(if on {
                format!(
                    "{id}: betas on (an install or an update takes the newest release that loads here, beta or not)"
                )
            } else {
                format!("{id}: betas off (stable releases only)")
            });
            out.result(r);
        }
        Op::Installed => {
            let a = Args::parse("installed", args, &[], &[])?;
            a.at_most("installed", 0)?;
            // (the profile's entries, with what the game's next start makes of every mod: cmd::state)
            return crate::cmd::state::installed(cx, out);
        }
        Op::Add | Op::Import => {
            let cmd = if op == Op::Add { "add" } else { "import" };
            let flags: &[&'static str] = &["--plan"];
            let valued: &[&'static str] = if op == Op::Import { &["--name"] } else { &[] };
            let a = Args::parse_with(cmd, args, flags, valued, &["--replace"])?;
            let path = one(&a, cmd, "path")?;
            let arg = ops::PathArgs {
                path,
                plan: a.has("--plan"),
                replace: replace_of(&a),
                name: a.value("--name").map(str::to_owned),
            };
            let r = perform(cx, if op == Op::Add { ops::Op::AddFile(arg) } else { ops::Op::Import(arg) })?;
            if a.has("--plan") {
                for m in r.as_array().cloned().unwrap_or_else(|| vec![r.clone()]) {
                    let replaces = if m["replaces"] == true {
                        format!(", replacing the profile's ({cmd} it with --replace {})", s(&m, "id"))
                    } else {
                        String::new()
                    };
                    let code = if m["code"] == true { ", with code" } else { "" };
                    let what = if m["version"].is_string() { s(&m, "version") } else { s(&m, "sha256") };
                    out.line(format!("would add {} {what}{code}{replaces}", s(&m, "id")));
                }
                out.result(r);
                return Ok(());
            }
            for m in r.as_array().cloned().unwrap_or_else(|| vec![r.clone()]) {
                let replaced = if m["replaced"] == true { ", replacing the profile's mod of that id" } else { "" };
                out.line(format!("added {} ({}){replaced}", s(&m, "id"), s(&m, "sha256")));
                if let Some(l) = m["left_out"].as_array().filter(|l| !l.is_empty()) {
                    out.line(format!("  left out: {} (a manifest mod does not run cheats)", Value::Array(l.clone())));
                }
            }
            out.result(r);
        }
        Op::Gc => {
            let a = Args::parse("gc", args, &["--dry-run"], &[])?;
            a.at_most("gc", 0)?;
            let r = perform(cx, ops::Op::StoreGc(ops::GcArgs { dry_run: a.has("--dry-run") }))?;
            let n = r["removed"].as_array().map_or(0, Vec::len);
            let verb = if a.has("--dry-run") { "would remove" } else { "removed" };
            out.line(format!("{verb} {n} versions, {} bytes", r["freed"]));
            out.result(r);
        }
        Op::SaveProgress => {
            let a = Args::parse("save-progress", args, &[], &[])?;
            let (slot, language) = match a.at_most("save-progress", 2)? {
                [slot] => (slot, None),
                [slot, language] => (slot, Some(language.clone())),
                _ => return Err(Error::Usage("mod save-progress <slot> [language]".into())),
            };
            let slot = number(slot, "slot")?;
            let r = perform(cx, ops::Op::SaveProgress(ops::SaveProgressArgs { slot, language }))?;
            let lines = r["lines"].as_array().map_or(&[][..], Vec::as_slice);
            let done = lines.iter().filter(|l| l["state"] == "done").count();
            out.line(format!("slot {slot}: {done} of {} done ({})", lines.len(), s(&r, "file")));
            out.result(r);
        }
        Op::SaveProgressMark => {
            let a = Args::parse("save-progress-mark", args, &[], &[])?;
            let [slot, line, revision] = a.at_most("save-progress-mark", 3)? else {
                return Err(Error::Usage("mod save-progress-mark <slot> <line> <revision>".into()));
            };
            let slot = number(slot, "slot")?;
            let (line, revision) = (line.clone(), revision.clone());
            let args = ops::SaveProgressMarkArgs { slot, line: line.clone(), revision };
            let r = perform(cx, ops::Op::SaveProgressMark(args))?;
            out.line(format!("line {line} marked done in slot {slot}; the save before is {}", s(&r, "backup")));
            if let Some(why) = r["unconfirmed"].as_str() {
                out.line(why.to_owned());
            }
            out.result(r);
        }
    }
    Ok(())
}

fn number<T: std::str::FromStr>(text: &str, what: &str) -> Result<T> {
    text.parse().map_err(|_| Error::Usage(format!("{what} {text}: a number")))
}

fn pick(a: &Args, id: String) -> ops::Pick {
    ops::Pick {
        id,
        source: a.value("--source").map(str::to_owned),
        version: a.value("--version").map(str::to_owned),
        sha256: a.value("--sha256").map(str::to_owned),
        plan: a.has("--plan"),
    }
}

/// A release's version as a line says it, `-` for none: `1.3.0 [beta]` for a beta.
pub(crate) fn marked(release: &Value) -> String {
    match release["version"].as_str() {
        None => "-".into(),
        Some(v) if release["prerelease"] == true => format!("{v} [beta]"),
        Some(v) => v.to_owned(),
    }
}

/// The `--replace` given: bare (any of the profile's mods), with ids (those), or none.
pub(crate) fn replace_of(a: &Args) -> ops::Replace {
    let ids: Vec<String> = a.values("--replace").map(str::to_owned).collect();
    if a.has("--replace") {
        ops::Replace::Any
    } else if ids.is_empty() {
        ops::Replace::Unset
    } else {
        ops::Replace::Only(ids)
    }
}
