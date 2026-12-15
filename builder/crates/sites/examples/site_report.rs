// A developer's report, not part of the build: two questions about the address tables and one image.
//
//   cargo build --release --example site_report -p sites
//
//   site_report --image <work>/image --tables <checkout>/game --build <a build the tables know>
//       How each hook site would be FOUND in this image. The tables are read for a build they already support,
//       which is the only way to get every row back with its signature and guards; the addresses that build's
//       entries give are ignored. Each row's words are then searched in THIS image exactly as `find_unlocated`
//       searches them, its guards checked the same way. Run it over the supported build's own image as the
//       control: every signature-bearing row must come back found exactly once with its guards holding.
//
//   site_report --image <work>/image --tables <checkout>/game --entries <a build id>
//       How complete and how sound the tables are FOR that build. Discovery runs over the image, so the lift's own
//       function set answers, which is what the build asks of an entry: a `fn` one of its functions, the point
//       inside that function, a `data` datum inside main's data. A row with no entry for the build is counted: for
//       a site that is fine when its signature places it, and for a named location it is a feature reading 0.
//
// Names and addresses come from a dump: they stay on this PC.

use image::Image;
use site_table::build_entry;
use sites::Space;
use sites::Tables;
use std::collections::BTreeMap;
use std::path::{Path, PathBuf};
use std::process::ExitCode;

struct Args {
    image: PathBuf,
    tables: PathBuf,
    /// Read the tables for this build and report how each site would be found in the image.
    build: Option<String>,
    /// Report what the tables hold for this build, checked against what the lift finds in the image.
    entries: Option<String>,
}

fn parse(args: &[String]) -> Result<Args, String> {
    let (mut image, mut tables, mut build, mut entries) = (None, None, None, None);
    let mut it = args.iter();
    while let Some(a) = it.next() {
        match a.as_str() {
            "--image" => image = Some(PathBuf::from(it.next().ok_or("--image needs a folder")?)),
            "--tables" => tables = Some(PathBuf::from(it.next().ok_or("--tables needs a folder")?)),
            "--build" => build = Some(it.next().ok_or("--build needs a build id")?.clone()),
            "--entries" => entries = Some(it.next().ok_or("--entries needs a build id")?.clone()),
            other => return Err(format!("unknown argument {other:?}")),
        }
    }
    let (Some(image), Some(tables)) = (image, tables) else {
        return Err("--image and --tables are each needed".into());
    };
    match (build, entries) {
        (Some(build), None) => Ok(Args { image, tables, build: Some(build), entries: None }),
        (None, Some(entries)) => Ok(Args { image, tables, build: None, entries: Some(entries) }),
        _ => Err("exactly one of --build (how sites would be found) and --entries (what the tables hold)".into()),
    }
}

fn main() -> ExitCode {
    let argv: Vec<String> = std::env::args().skip(1).collect();
    let args = match parse(&argv) {
        Ok(a) => a,
        Err(e) => {
            eprintln!(
                "site_report: {e}\nusage: site_report --image <dir> --tables <game> (--build <id> | --entries <id>)"
            );
            return ExitCode::from(2);
        }
    };
    let image = match Image::load(&args.image) {
        Ok(i) => i,
        Err(e) => {
            eprintln!("site_report: {}: {e}", args.image.display());
            return ExitCode::FAILURE;
        }
    };
    println!("image build id: {}", image.module("main").map(|m| m.build_id.clone()).unwrap_or_default());
    let tables = Tables::new(&args.tables);
    match (&args.build, &args.entries) {
        (Some(build), _) => how_found(&image, &tables, build),
        (None, Some(id)) => what_held(&image, &tables, id, &args.image),
        _ => ExitCode::from(2),
    }
}

/// Every site's words searched in this image, exactly as the build searches them.
fn how_found(image: &Image, tables: &Tables, build: &str) -> ExitCode {
    let host = match tables.host() {
        Ok(h) => h,
        Err(e) => {
            eprintln!("site_report: the host's list: {e}");
            return ExitCode::FAILURE;
        }
    };
    let loaded = match sites::load(tables, build, host.as_ref()) {
        Ok(Some(l)) => l,
        Ok(None) => {
            eprintln!("site_report: the tables do not support build {build}");
            return ExitCode::FAILURE;
        }
        Err(e) => {
            eprintln!("site_report: the tables: {e}");
            return ExitCode::FAILURE;
        }
    };
    for l in &loaded.left_out {
        println!("mod left out by the tables: {}: {}", l.owner, l.why);
    }

    let mut once = 0usize;
    let mut once_guard_bad = 0usize;
    let mut many = 0usize;
    let mut none = 0usize;
    let mut nosig = 0usize;
    let mut nomodule = 0usize;
    let mut nocodesite = 0usize;
    let mut lost: Vec<(String, String, String)> = Vec::new();

    println!("rows read: {}", loaded.sites.len());
    for (site, owner) in loaded.sites.iter().zip(loaded.owners.iter()) {
        let space = match Space::of(image, &site.module) {
            Some(s) => s,
            None => {
                nomodule += 1;
                lost.push((owner.clone(), site.name.clone(), format!("no module {}", site.module)));
                continue;
            }
        };
        let Some(code) = site.code() else {
            nocodesite += 1;
            continue;
        };
        let Some(sig) = &code.signature else {
            nosig += 1;
            lost.push((owner.clone(), site.name.clone(), "no signature: only a builds entry places it".into()));
            continue;
        };
        let hits = sig.find(&space.code, space.base, 3);
        match hits[..] {
            [] => {
                none += 1;
                lost.push((owner.clone(), site.name.clone(), "signature not in this build's code".into()));
            }
            [hit] => {
                let entry = hit.wrapping_add_signed(-code.signature_offset);
                let bad: Vec<String> = code
                    .guards
                    .iter()
                    .filter(|g| {
                        !space
                            .index(entry.wrapping_add(g.offset))
                            .is_some_and(|k| g.signature.matches_at(&space.code, k))
                    })
                    .map(|g| format!("+{:#x}", g.offset))
                    .collect();
                if bad.is_empty() {
                    once += 1;
                    println!("  {}  {}: found f_{entry:08x}", owner, site.name);
                } else {
                    once_guard_bad += 1;
                    lost.push((
                        owner.clone(),
                        site.name.clone(),
                        format!("found f_{entry:08x}, but its guard at {} differs", bad.join(", ")),
                    ));
                }
            }
            _ => {
                many += 1;
                lost.push((owner.clone(), site.name.clone(), "signature in this build's code more than once".into()));
            }
        }
    }

    println!();
    println!("found exactly once, guards hold: {once}");
    println!("found once but a guard differs:  {once_guard_bad}");
    println!("found more than once:            {many}");
    println!("signature not in the code:       {none}");
    println!("no signature at all:             {nosig}");
    println!("no such module:                  {nomodule}");
    println!("not a code site:                 {nocodesite}");
    println!();
    println!("{} rows this image cannot place by signature alone:", lost.len());
    for (owner, name, why) in &lost {
        println!("  {owner}  {name}: {why}");
    }
    ExitCode::SUCCESS
}

/// What the tables hold for build `id`, each held address checked against what the lift finds in `image`.
/// `image_dir` is the folder the image was read from: discovery asks it for the bytes the plan is made of.
fn what_held(image: &Image, tables: &Tables, id: &str, image_dir: &Path) -> ExitCode {
    // The lift's own view of the image: the same discovery the build places its sites from.
    let inputs = match cfg::entries::inputs(image) {
        Ok(i) => i,
        Err(e) => {
            eprintln!("site_report: the image's modules: {e}");
            return ExitCode::FAILURE;
        }
    };
    let mut d = cfg::Discovery::new(image, inputs);
    d.run();
    let plan = d.plan(&image_dir.join("image.bin"));
    println!("functions the lift finds: {}", plan.functions.len());
    match tables.builds() {
        Ok(b) => println!("builds the core's sites name: {}", b.join(", ")),
        Err(e) => eprintln!("site_report: the builds the core names: {e}"),
    }

    // The names the game's Rust reads: a location the game never reads is a fault of its own.
    let list_path = tables.game_list();
    let list: Option<BTreeMap<String, String>> =
        if list_path.is_file() { Some(sites::game_list(&tables.read(&list_path).unwrap_or_default())) } else { None };
    let data = sites::main_data(image);
    // Every run of every function, in address order: which function an address lies in.
    let mut runs: Vec<(std::ops::Range<u64>, u64)> =
        plan.functions.iter().flat_map(|(e, f)| f.runs.iter().map(move |r| (r.clone(), *e))).collect();
    runs.sort_by_key(|(r, _)| r.start);

    let mut with_by_owner: BTreeMap<String, usize> = BTreeMap::new();
    let mut without_by_owner: BTreeMap<String, usize> = BTreeMap::new();
    let (mut with, mut without, mut faults) = (0usize, 0usize, Vec::new());
    for (owner, path) in tables.definition_files() {
        let shown = tables.shown(&path);
        let text = match tables.read(&path) {
            Ok(t) => t,
            Err(e) => {
                eprintln!("site_report: {shown}: {e}");
                return ExitCode::FAILURE;
            }
        };
        let doc: toml::Table = match toml::from_str::<toml::Table>(&text) {
            Ok(t) => t,
            Err(e) => {
                eprintln!("site_report: {shown}: {e}");
                return ExitCode::FAILURE;
            }
        };
        for (kind, rows) in [("site", doc.get("site")), ("location", doc.get("location"))] {
            let Some(rows) = rows.and_then(|v| v.as_array()) else { continue };
            for row in rows.iter().filter_map(|r| r.as_table()) {
                let name = row.get("name").and_then(|v| v.as_str()).unwrap_or("?").to_string();
                let Some(entry) = build_entry(row, id) else {
                    without += 1;
                    *without_by_owner.entry(owner.clone()).or_default() += 1;
                    continue;
                };
                with += 1;
                *with_by_owner.entry(owner.clone()).or_default() += 1;
                let what = match (entry.get("fn"), entry.get("data")) {
                    (Some(f), None) => {
                        let Some(a) = f.as_str().and_then(function_address) else {
                            faults.push(format!("  {owner} {name}: fn is not f_ and 8 hex digits"));
                            continue;
                        };
                        check_fn(&plan, &runs, a, entry)
                    }
                    (None, Some(d)) => {
                        let a = d.as_integer().unwrap_or_default().unsigned_abs();
                        if data.iter().any(|r| r.contains(&a)) {
                            None
                        } else {
                            Some(format!("{a:#x} is not in main's data (read-only data, data or bss)"))
                        }
                    }
                    _ => Some("neither fn nor data".into()),
                };
                if let Some(what) = what {
                    faults.push(format!("  {owner} {name} ({kind}): {what}"));
                }
                if kind == "location" {
                    if let Some(list) = &list
                        && !list.values().any(|n| *n == name)
                    {
                        faults.push(format!("  {owner} {name} (location): the game's locations list has no \"{name}\""));
                    }
                }
            }
        }
    }

    println!();
    println!("rows with an entry for build {id}: {with}");
    for (owner, n) in &with_by_owner {
        println!("  {owner}: {n}");
    }
    println!("rows without one:                 {without}");
    for (owner, n) in &without_by_owner {
        println!("  {owner}: {n}");
    }
    println!("faults:                           {}", faults.len());
    for f in &faults {
        println!("{f}");
    }
    if !faults.is_empty() || !without_by_owner.is_empty() {
        println!();
        println!("(a row without an entry is not itself a fault: a site's signature may place it, and a named");
        println!(" location without one is written as 0, which is a feature the game reads as off)");
    }
    ExitCode::SUCCESS
}

/// An entry's `fn` is a function the lift found, and each point it names by an offset from that function's entry
/// (`offset`, and the anchors `to` and `from`) lies in it. `runs` is every function's runs in address order, to say
/// which function holds an address that is not one.
fn check_fn(
    plan: &cfg::plan::Plan,
    runs: &[(std::ops::Range<u64>, u64)],
    at: u64,
    entry: &toml::Table,
) -> Option<String> {
    /// The keys that count from the function's entry to an instruction.
    const STEPS: [&str; 3] = ["offset", "to", "from"];
    let steps: Vec<(&str, u64)> = STEPS
        .iter()
        .filter_map(|k| entry.get(*k).and_then(|v| v.as_integer()).map(|o| (*k, at.wrapping_add(o as u64))))
        .collect();

    if let Some(f) = plan.functions.get(&at) {
        if plan.plt.contains_key(&at) {
            return Some(format!("f_{at:08x} is a PLT stub, not a function"));
        }
        if let Some((k, p)) = steps.iter().find(|(_, p)| !f.runs.iter().any(|r| r.contains(p))) {
            return Some(format!(
                "its {k} f_{p:08x} is not inside the function (its runs are {})",
                show(&f.runs)
            ));
        }
        return None;
    }

    // Not a function the lift found. Say which one holds it, and, when its points are sound, what the entry wants:
    // the points do not move, the functions holding them may, and an entry's fn is always a function's first
    // address, so a function that begins earlier takes a bigger offset (and its anchors move with it).
    let here = containing(runs, at);
    let said = match here {
        Some((r, e)) => format!(
            "f_{at:08x} is not a function the lift found (it is inside f_{e:08x}, {:#x}..{:#x})",
            r.start,
            r.end
        ),
        None => format!("f_{at:08x} is not a function the lift found"),
    };
    let Some((_, p)) = steps.iter().find(|(k, _)| *k == "offset").or(steps.first()) else { return Some(said) };
    match containing(runs, *p) {
        Some((r2, e2)) => {
            let moved = format!("fn = \"f_{e2:08x}\"");
            let wanted: Vec<String> = STEPS
                .iter()
                .filter_map(|k| {
                    entry.get(*k).and_then(|v| v.as_integer()).map(|o| {
                        format!("{k} = {:#x}", (o as u64).wrapping_add(at.wrapping_sub(e2)))
                    })
                })
                .collect();
            Some(format!(
                "{said}; its point f_{p:08x} lies in f_{e2:08x} ({:#x}..{:#x}), so the entry wants {moved}, {}",
                r2.start,
                r2.end,
                wanted.join(", ")
            ))
        }
        None => Some(said),
    }
}

/// The function holding `at`: its first address and the run it lies in.
fn containing(runs: &[(std::ops::Range<u64>, u64)], at: u64) -> Option<(&std::ops::Range<u64>, u64)> {
    let i = runs.partition_point(|(r, _)| r.start <= at);
    let (r, e) = runs.get(i.checked_sub(1)?)?;
    r.contains(&at).then(|| (r, *e))
}

fn show(runs: &[std::ops::Range<u64>]) -> String {
    runs.iter().map(|r| format!("{:#x}..{:#x}", r.start, r.end)).collect::<Vec<_>>().join(", ")
}

/// `f_<8 hex>` as an address, as a builds entry names a function.
fn function_address(s: &str) -> Option<u64> {
    let hex = s.strip_prefix("f_").or(s.strip_prefix("F_"))?;
    if hex.len() != 8 || !hex.chars().all(|c| c.is_ascii_hexdigit()) {
        return None;
    }
    u64::from_str_radix(hex, 16).ok()
}
