// A developer's report, not part of the build: for every hook site in the tables, how it would be found in the image
// given. The tables are read for a build they already support, which is the only way to get every row back with its
// signature and guards; the addresses that build's entries give are ignored. Each row's words are then searched in
// THIS image exactly as `sites::find_unlocated` searches them, its guards checked the same way. One line per site that
// would not place, then the counts. Names and addresses come from a dump: they stay on this PC.
//
//   cargo build --release --example site_report -p sites
//   site_report --image <work>/image --tables <checkout>/game --build <a build the tables know>

use image::Image;
use sites::Space;
use sites::Tables;
use std::path::PathBuf;
use std::process::ExitCode;

struct Args {
    image: PathBuf,
    tables: PathBuf,
    build: String,
}

fn parse(args: &[String]) -> Result<Args, String> {
    let (mut image, mut tables, mut build) = (None, None, None);
    let mut it = args.iter();
    while let Some(a) = it.next() {
        match a.as_str() {
            "--image" => image = Some(PathBuf::from(it.next().ok_or("--image needs a folder")?)),
            "--tables" => tables = Some(PathBuf::from(it.next().ok_or("--tables needs a folder")?)),
            "--build" => build = Some(it.next().ok_or("--build needs a build id")?.clone()),
            other => return Err(format!("unknown argument {other:?}")),
        }
    }
    match (image, tables, build) {
        (Some(image), Some(tables), Some(build)) => Ok(Args { image, tables, build }),
        _ => Err("--image, --tables and --build are each needed".into()),
    }
}

fn main() -> ExitCode {
    let argv: Vec<String> = std::env::args().skip(1).collect();
    let args = match parse(&argv) {
        Ok(a) => a,
        Err(e) => {
            eprintln!("site_report: {e}\nusage: site_report --image <dir> --tables <game> --build <id>");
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
    let host = match tables.host() {
        Ok(h) => h,
        Err(e) => {
            eprintln!("site_report: the host's list: {e}");
            return ExitCode::FAILURE;
        }
    };
    let loaded = match sites::load(&tables, &args.build, host.as_ref()) {
        Ok(Some(l)) => l,
        Ok(None) => {
            eprintln!("site_report: the tables do not support build {}", args.build);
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

    println!("rows read: {}", loaded.sites.len());
    let mut lost: Vec<(String, String, String)> = Vec::new();

    for (site, owner) in loaded.sites.iter().zip(loaded.owners.iter()) {
        let space = match Space::of(&image, &site.module) {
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
