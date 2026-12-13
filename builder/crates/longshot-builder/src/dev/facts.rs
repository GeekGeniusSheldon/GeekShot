//! `longshot-builder dev facts --image <dir> --out <dir>`: what the lift's discovery knows of each function, written
//! as tab-separated files for the reverse-engineering index (`scripts/re.py index`, which loads them into SQLite;
//! docs/dev/reference/reverse-engineering.md). `longshot-builder dev disasm --image <dir> <from>[-<to> | :<count>] ...`:
//! the instructions in those ranges, decoded, each branch with its target.
//!
//! Both are the `re-index` crate's (`re_index::facts`, its files' columns there), which `Longshot.exe mod re` uses too:
//! what they write is made from the game and stays on the PC (the caller's folder, under the development folder,
//! never the repository).

use image::Image;
use re_index::facts::{disasm, discovered, range, write};
use std::path::PathBuf;
use std::process::ExitCode;

/// `dev facts`; `args` are those after it.
pub fn run(args: &[String]) -> ExitCode {
    let (mut image, mut out) = (None, None);
    let mut it = args.iter();
    while let Some(a) = it.next() {
        let slot = match a.as_str() {
            "--image" => &mut image,
            "--out" => &mut out,
            other => return usage(&format!("unknown argument {other:?}")),
        };
        match it.next() {
            Some(v) => *slot = Some(PathBuf::from(v)),
            None => return usage(&format!("{a} needs a folder")),
        }
    }
    let (Some(image), Some(out)) = (image, out) else { return usage("--image and --out are each needed") };
    let result =
        discovered(&image).and_then(|(i, p)| write(&i, &p, &out).map_err(|e| format!("{}: {e}", out.display())));
    match result {
        Ok(c) => {
            crate::output::stdout(format_args!(
                "facts: {} functions, {} calls, {} refs, {} constants, {} strings, {} pointers, {} symbols in {}",
                c.functions,
                c.calls,
                c.refs,
                c.consts,
                c.strings,
                c.pointers,
                c.symbols,
                out.display()
            ));
            ExitCode::SUCCESS
        }
        Err(e) => {
            crate::output::error(format_args!("longshot-builder dev facts: {e}"));
            ExitCode::FAILURE
        }
    }
}

fn usage(why: &str) -> ExitCode {
    crate::output::error(format_args!(
        "longshot-builder dev facts: {why}\nusage: longshot-builder dev facts --image <dir> --out <dir>"
    ));
    ExitCode::from(2)
}

/// `dev disasm`; `args` are those after it.
pub fn run_disasm(args: &[String]) -> ExitCode {
    const USAGE: &str = "usage: longshot-builder dev disasm --image <dir> <from>[-<to> | :<count>] ...";
    let (mut image, mut ranges) = (None, Vec::new());
    let mut it = args.iter();
    while let Some(a) = it.next() {
        if a == "--image" {
            image = it.next().map(PathBuf::from);
        } else if let Some(r) = range(a) {
            ranges.push(r);
        } else {
            crate::output::error(format_args!("longshot-builder dev disasm: not a range: {a:?}\n{USAGE}"));
            return ExitCode::from(2);
        }
    }
    let Some(dir) = image else {
        crate::output::error(format_args!("longshot-builder dev disasm: --image is needed\n{USAGE}"));
        return ExitCode::from(2);
    };
    let image = match Image::load(&dir) {
        Ok(i) => i,
        Err(e) => {
            crate::output::error(format_args!("longshot-builder dev disasm: {}: {e}", dir.display()));
            return ExitCode::FAILURE;
        }
    };
    for (from, to) in ranges {
        crate::output::stdout(format_args!("{}", disasm(&image, from, to).trim_end()));
    }
    ExitCode::SUCCESS
}
