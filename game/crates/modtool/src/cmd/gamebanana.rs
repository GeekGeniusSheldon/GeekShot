//! `mod gamebanana`: GameBanana turned on or off, searched, a mod's page, a file installed, updates. Each is the op
//! `gamebanana*` ([`crate::service`]); `--output json`'s `result` is the op's result.

use std::ffi::OsString;

use serde_json::Value;

use crate::args::Args;
use crate::cx::BuilderCx;
use crate::error::{Error, Result};
use crate::gamebanana::Sort;
use crate::ops::{
    GamebananaAdopt, GamebananaInstall, GamebananaMod, GamebananaSearch, GamebananaSwitch, GamebananaUpdates, Op,
};
use crate::out::Out;

const USAGE: &str = "mod gamebanana on | off | status | search [words] | details <mod> | install <mod> <file> | updates | adopt <id> <mod> <file>";

fn id(text: &str, what: &str) -> Result<u64> {
    text.parse().map_err(|_| Error::Usage(format!("mod gamebanana: {what} {text:?} is not GameBanana's number of one")))
}

/// Runs `mod gamebanana`.
pub(crate) fn run(args: &[OsString], cx: &BuilderCx<'_>, out: &mut Out) -> Result<()> {
    let (sub, rest) = match args.split_first() {
        Some((s, rest)) => (s.to_string_lossy().into_owned(), rest),
        None => ("status".to_owned(), &[][..]),
    };
    let cmd = format!("gamebanana {sub}");
    let s = |v: &Value, k: &str| v[k].as_str().unwrap_or_default().to_owned();
    let perform = |op| super::install::perform(cx, op);
    match sub.as_str() {
        "on" | "off" | "status" => {
            Args::parse(&cmd, rest, &[], &[])?.at_most(&cmd, 0)?;
            let on = match sub.as_str() {
                "on" => Some(true),
                "off" => Some(false),
                _ => None,
            };
            let r = perform(Op::Gamebanana(GamebananaSwitch { on }))?;
            out.line(if r["on"] == true { "GameBanana is on" } else { "GameBanana is off" });
            out.result(r);
        }
        "search" => {
            let a = Args::parse(&cmd, rest, &[], &["--sort", "--page"])?;
            let sort = match a.value("--sort") {
                None => Sort::Default,
                Some(v) => Sort::parse(v).ok_or_else(|| {
                    Error::Usage(format!(
                        "mod gamebanana search: --sort {v}: default, most_downloaded, most_liked, popular, newest or \
                         updated"
                    ))
                })?,
            };
            let page = match a.value("--page") {
                None => 1,
                Some(v) => v.parse().map_err(|_| Error::Usage("mod gamebanana search: --page N".into()))?,
            };
            let r = perform(Op::GamebananaSearch(GamebananaSearch { text: a.plain.join(" "), sort, page }))?;
            for m in r["mods"].as_array().into_iter().flatten() {
                let by = m["author"].as_str().map(|a| format!(" by {a}")).unwrap_or_default();
                let mature = if m["mature"] == true { " (mature)" } else { "" };
                out.line(format!(
                    "{}: {}{by} {}{mature} [{}]",
                    m["mod"],
                    s(m, "name"),
                    s(m, "version"),
                    s(m, "install")
                ));
            }
            if r["has_next"] == true {
                out.line(format!("more: --page {}", r["page"].as_u64().unwrap_or(1) + 1));
            }
            out.result(r);
        }
        "details" => {
            let a = Args::parse(&cmd, rest, &[], &[])?;
            let [m] = a.at_most(&cmd, 1)? else { return Err(Error::Usage("mod gamebanana details <mod>".into())) };
            let r = perform(Op::GamebananaDetails(GamebananaMod { mod_id: id(m, "mod")? }))?;
            out.line(format!("{} {} by {} ({})", s(&r, "name"), s(&r, "version"), s(&r, "author"), s(&r, "page")));
            // (the mod's own words and its licence: what a player reads before installing it)
            for (title, key) in [("", "description"), ("Licence:", "licence")] {
                let text = s(&r, key);
                if !text.is_empty() {
                    out.line("");
                    if !title.is_empty() {
                        out.line(title);
                    }
                    for line in text.lines() {
                        out.line(format!("  {line}"));
                    }
                }
            }
            out.line("");
            for f in r["files"].as_array().into_iter().flatten() {
                let can = if f["installable"] == true { "" } else { " (not a mod Longshot reads)" };
                out.line(format!(
                    "  file {}: {} {} ({} bytes){can}",
                    f["file"],
                    s(f, "name"),
                    s(f, "version"),
                    f["size"]
                ));
            }
            out.result(r);
        }
        "install" => {
            let a = Args::parse_with(&cmd, rest, &["--plan"], &["--mod", "--sha256"], &["--replace"])?;
            let [m, f] = a.at_most(&cmd, 2)? else {
                return Err(Error::Usage(
                    "mod gamebanana install <mod> <file> [--mod ID] [--plan] [--replace [ID]]... [--sha256 ID=HASH]..."
                        .into(),
                ));
            };
            let mut sha256 = std::collections::BTreeMap::new();
            for v in a.values("--sha256") {
                let (id, hash) = v
                    .split_once('=')
                    .ok_or_else(|| Error::Usage(format!("mod {cmd}: --sha256 takes ID=HASH, not {v}")))?;
                sha256.insert(id.to_owned(), hash.to_owned());
            }
            let op = GamebananaInstall {
                mod_id: id(m, "mod")?,
                file: id(f, "file")?,
                id: a.value("--mod").map(str::to_owned),
                plan: a.has("--plan"),
                replace: crate::cmd::install::replace_of(&a),
                sha256,
            };
            let plan = op.plan;
            let r = perform(Op::GamebananaInstall(op))?;
            for m in r["mods"].as_array().into_iter().flatten() {
                let verb = if plan { "would add" } else { "added" };
                out.line(format!(
                    "{verb} {} ({}){}",
                    s(m, "id"),
                    s(m, "kind"),
                    if m["replaces"] == true || m["replaced"] == true { ", replacing the profile's" } else { "" }
                ));
            }
            // (installed in part: those added stay; the command fails with what stopped it)
            let stopped =
                r["failed"].is_object().then(|| format!("{}: {}", s(&r["failed"], "id"), s(&r["failed"], "text")));
            out.result(r);
            if let Some(why) = stopped {
                return Err(Error::Failed(why));
            }
        }
        "updates" => {
            Args::parse(&cmd, rest, &[], &[])?.at_most(&cmd, 0)?;
            let r = perform(Op::GamebananaUpdates(GamebananaUpdates {}))?;
            let list = r.as_array().cloned().unwrap_or_default();
            if list.is_empty() {
                out.line("every mod from GameBanana is up to date");
            }
            for u in &list {
                let newest = u["files"][0]["file"].as_u64().map(|f| format!("newer: file {f}")).unwrap_or_default();
                let gone = if u["gone"] == true { " (its file is gone from GameBanana)" } else { "" };
                out.line(format!("{}: {newest}{gone}", s(u, "id")));
            }
            out.result(r);
        }
        "adopt" => {
            let a = Args::parse(&cmd, rest, &[], &[])?;
            let [i, m, f] = a.at_most(&cmd, 3)? else {
                return Err(Error::Usage("mod gamebanana adopt <id> <mod> <file>".into()));
            };
            let r = perform(Op::GamebananaAdopt(GamebananaAdopt {
                id: i.clone(),
                mod_id: id(m, "mod")?,
                file: id(f, "file")?,
            }))?;
            out.line(format!(
                "{} is from GameBanana: {} (file {})",
                s(&r, "id"),
                r["gamebanana"]["name"].as_str().unwrap_or_default(),
                f
            ));
            out.result(r);
        }
        other => return Err(Error::Usage(format!("mod gamebanana {other}: {USAGE}"))),
    }
    Ok(())
}
