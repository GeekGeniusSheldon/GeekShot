//! `game/crates/host-sys/src/ffi.rs` from `host/game_host.h`: every declaration below the header's "ffi-gen" line, as
//! Rust's `unsafe extern "C"` items, each with the comment just above it as its doc.
//!
//! The header's part it reads is plain C, which this reads itself: function declarations (pointers to functions among
//! their parameters), `extern` globals, comments, `#ifdef _WIN32` (`#[cfg(windows)]`) and `#endif`. A global of an
//! integer type that is not `const` is bound as the atomic of its size (the host writes it while the game side reads
//! it); one of an array type as its first element. The C types are the standard library's or [`NAMED`]'s.

use std::collections::BTreeSet;
use std::fmt::Write as _;
use std::path::Path;

/// The file written.
pub const OUT: &str = "game/crates/host-sys/src/ffi.rs";

/// The header read.
const HEADER: &str = "host/game_host.h";

/// The comment that starts the bound part.
const MARK: &str = "/* ==== ffi-gen:";

/// The C types the header names that are not C's own: the C name, the Rust type, and whether the C name is a function
/// type (a pointer to it is the Rust function pointer).
const NAMED: &[(&str, &str, bool)] = &[
    ("Ctx", "Ctx", false),
    ("LsSettings", "crate::settings_abi::LsSettings", false),
    ("LsCapabilities", "crate::settings_link::LsCapabilities", false),
    ("LsRendererStatus", "crate::settings_link::LsRendererStatus", false),
    ("LsRendererAction", "crate::settings_link::LsRendererAction", false),
    ("LsStartupView", "crate::settings_link::LsStartupView", false),
    ("LsPipelineList", "crate::settings_link::LsPipelineList", false),
    ("LsFrameStats", "crate::settings_link::LsFrameStats", false),
    ("LsStatsColumn", "crate::settings_link::LsStatsColumn", false),
    ("LsEffectStatus", "crate::settings_link::LsEffectStatus", false),
    ("GameCallMore", "GameCallMore", false),
    ("MovieCam", "MovieCam", false),
    ("MovieMenu", "MovieMenu", false),
    ("HosRomfsFile", "HosRomfsFile", false),
    ("HosRomfsVisit", "HosRomfsVisit", false),
    ("HosPad", "HosPad", false),
    ("HosPadTransform", "HosPadTransform", false),
    ("HosNetEvent", "HosNetEvent", false),
    ("HosInputMovieStatus", "HosInputMovieStatus", false),
    ("PgStartupPlacement", "PgStartupPlacement", false),
    ("GameBinds", "GameBinds", false),
];

/// The functions of `game/game.h` (`longshot-game`'s exports) that host-sys calls back by their C names: the controls'
/// bindings, which `longshot-game` keeps and host-sys's `bindings` reads for the game side's other crates.
const GAME_EXPORTS: &[&str] = &[
    "game_binds_generation",
    "game_binds_read",
    "game_binding",
    "game_binding_is_default",
    "game_binding_reset",
    "game_rebind_control",
    "game_bind",
];

/// The cloth kernels' bindings: the file written, the headers' folder, and what the kernels' records are named in Rust.
pub const CLOTH_OUT: &str = "game/crates/cloth/src/ffi/kernels.rs";
const CLOTH_HEADERS: &str = "game/crates/cloth/kernels";

/// Rust's keywords a C parameter may be named: such a name gets a `_` after it.
const KEYWORDS: &[&str] = &[
    "as", "box", "break", "const", "continue", "crate", "dyn", "else", "enum", "extern", "false", "fn", "for", "gen",
    "if", "impl", "in", "let", "loop", "match", "mod", "move", "mut", "pub", "ref", "return", "self", "static",
    "struct", "super", "trait", "true", "type", "unsafe", "use", "where", "while", "yield",
];

/// One thing of the bound part, in order.
#[derive(Debug, PartialEq)]
enum Item {
    /// A `---- ` comment: a section's title.
    Section(String),
    /// A declaration: its doc lines, whether it is Windows' alone, and its Rust.
    Decl { doc: Vec<String>, windows: bool, rust: String },
}

/// What the Rust names, for its `use` lines; and the Rust of the C types not C's own (`None`: [`NAMED`]'s).
#[derive(Debug, Default)]
struct Uses {
    ffi: BTreeSet<&'static str>,
    atomic: BTreeSet<&'static str>,
    ctx: bool,
    named: Option<fn(&str) -> Option<String>>,
}

/// A C type, parsed: its base (qualifiers apart), whether the base is `const`, and each pointer level outward with
/// whether that pointer is itself `const`.
#[derive(Debug)]
struct CType {
    base: String,
    base_const: bool,
    pointers: Vec<bool>,
}

/// A declaration's words and its `*`s, in order.
fn words(s: &str) -> Vec<String> {
    let mut out = Vec::new();
    let mut cur = String::new();
    for ch in s.chars() {
        if ch.is_alphanumeric() || ch == '_' {
            cur.push(ch);
            continue;
        }
        if !cur.is_empty() {
            out.push(std::mem::take(&mut cur));
        }
        if !ch.is_whitespace() {
            out.push(ch.to_string());
        }
    }
    if !cur.is_empty() {
        out.push(cur);
    }
    out
}

/// A type's words (no name, no array) parsed.
fn ctype(tokens: &[String]) -> Result<CType, String> {
    let mut base = Vec::new();
    let mut base_const = false;
    let mut pointers: Vec<bool> = Vec::new();
    for t in tokens {
        match t.as_str() {
            "*" => pointers.push(false),
            "const" => match pointers.last_mut() {
                Some(p) => *p = true,
                None => base_const = true,
            },
            // (a64.h's attribute on a context parameter, nothing to Rust)
            "volatile" | "struct" | "A64_NOESC" => {}
            w if pointers.is_empty() && w.chars().all(|c| c.is_alphanumeric() || c == '_') => base.push(w),
            _ => return Err(format!("{:?} is not a type ffi-gen reads", tokens.join(" "))),
        }
    }
    if base.is_empty() {
        return Err(format!("no type in {:?}", tokens.join(" ")));
    }
    Ok(CType { base: base.join(" "), base_const, pointers })
}

/// The Rust of a C base type (no pointer), and whether it names a C function type.
fn base_rust(base: &str, uses: &mut Uses) -> Result<(String, bool), String> {
    let ffi = |n: &'static str, uses: &mut Uses| {
        uses.ffi.insert(n);
        n.to_owned()
    };
    let r = match base {
        "void" => ffi("c_void", uses),
        "char" => ffi("c_char", uses),
        "int" | "signed int" | "signed" => ffi("c_int", uses),
        "unsigned" | "unsigned int" => ffi("c_uint", uses),
        "double" => ffi("c_double", uses),
        "float" => "f32".to_owned(),
        "long long" | "long long int" | "int64_t" => "i64".to_owned(),
        "unsigned long long" | "uint64_t" => "u64".to_owned(),
        "size_t" | "uintptr_t" => "usize".to_owned(),
        "intptr_t" => "isize".to_owned(),
        "int8_t" => "i8".to_owned(),
        "uint8_t" => "u8".to_owned(),
        "int16_t" => "i16".to_owned(),
        "uint16_t" => "u16".to_owned(),
        "int32_t" => "i32".to_owned(),
        "uint32_t" => "u32".to_owned(),
        other => {
            if let Some(named) = uses.named {
                return named(other).map(|r| (r, false)).ok_or_else(|| format!("the C type {other:?} has no Rust"));
            }
            let Some((_, rust, is_fn)) = NAMED.iter().find(|(c, _, _)| *c == other) else {
                return Err(format!("the C type {other:?} is not one ffi-gen knows: add it to host_rs.rs's NAMED"));
            };
            uses.ctx |= *rust == "Ctx";
            return Ok(((*rust).to_owned(), *is_fn));
        }
    };
    Ok((r, false))
}

/// The Rust of a C type; `array` for an array parameter's (a pointer to its first element).
fn type_rust(t: &CType, array: bool, uses: &mut Uses) -> Result<String, String> {
    let (mut r, is_fn) = base_rust(&t.base, uses)?;
    let mut pointers = t.pointers.clone();
    // (an array parameter is a pointer to its first element: the outermost level)
    if array {
        pointers.push(false);
    }
    if is_fn && pointers.is_empty() {
        return Err(format!("the function type {} not through a pointer", t.base));
    }
    if r == "c_void" && pointers.is_empty() {
        return Err("void where a value is".to_owned());
    }
    let mut pointee_const = t.base_const;
    for (k, own_const) in pointers.iter().enumerate() {
        // (a pointer to a C function type is the Rust function pointer itself)
        if !(k == 0 && is_fn) {
            r = format!("{} {r}", if pointee_const { "*const" } else { "*mut" });
        }
        pointee_const = *own_const;
    }
    Ok(r)
}

/// A return type's Rust (`""` for void).
fn ret_rust(tokens: &[String], uses: &mut Uses) -> Result<String, String> {
    let t = ctype(tokens)?;
    if t.base == "void" && t.pointers.is_empty() {
        return Ok(String::new());
    }
    Ok(format!(" -> {}", type_rust(&t, false, uses)?))
}

/// A parameter's name as Rust takes it.
fn param_name(n: &str) -> String {
    if KEYWORDS.contains(&n) { format!("{n}_") } else { n.to_owned() }
}

/// `a, b, c` split at the commas outside parentheses.
fn split_top(s: &str) -> Vec<String> {
    let mut out = Vec::new();
    let mut depth = 0i32;
    let mut cur = String::new();
    for ch in s.chars() {
        match ch {
            '(' => depth += 1,
            ')' => depth -= 1,
            ',' if depth == 0 => {
                out.push(cur.trim().to_owned());
                cur.clear();
                continue;
            }
            _ => {}
        }
        cur.push(ch);
    }
    if !cur.trim().is_empty() {
        out.push(cur.trim().to_owned());
    }
    out
}

/// A parameter list's Rust (`void` or nothing: none).
fn params_rust(list: &str, uses: &mut Uses) -> Result<String, String> {
    let list = list.trim();
    if list.is_empty() || list == "void" {
        return Ok(String::new());
    }
    let mut out = Vec::new();
    for p in split_top(list) {
        if p == "..." {
            out.push("...".to_owned());
            continue;
        }
        // (a pointer to a function: ret (*name)(params))
        if let Some(open) = p.find("(*") {
            let close = p[open..].find(')').map(|c| open + c).ok_or_else(|| format!("{p:?}: no ')'"))?;
            let name = p[open + 2..close].trim();
            let inner = p[close + 1..]
                .trim()
                .strip_prefix('(')
                .and_then(|r| r.strip_suffix(')'))
                .ok_or_else(|| format!("{p:?}: not a pointer to a function"))?;
            let ret = ret_rust(&words(&p[..open]), uses)?;
            let args = params_rust(inner, uses)?;
            out.push(format!("{}: unsafe extern \"C\" fn({args}){ret}", param_name(name)));
            continue;
        }
        let (decl, array) = match p.find('[') {
            Some(at) => (&p[..at], true),
            None => (p.as_str(), false),
        };
        let mut tokens = words(decl);
        let name = tokens.pop().ok_or_else(|| format!("{p:?}: no name"))?;
        let t = ctype(&tokens).map_err(|_| format!("{p:?}: a parameter with no name"))?;
        if name == "*" || name == t.base {
            return Err(format!("{p:?}: a parameter with no name"));
        }
        out.push(format!("{}: {}", param_name(&name), type_rust(&t, array, uses)?));
    }
    Ok(out.join(", "))
}

/// An `extern` global's Rust.
fn global_rust(decl: &str, uses: &mut Uses) -> Result<String, String> {
    let body = decl.trim_start_matches("extern").trim();
    if body.contains(',') {
        return Err(format!("{decl:?}: one global a declaration"));
    }
    let (decl, array) = match body.find('[') {
        Some(at) => (&body[..at], true),
        None => (body, false),
    };
    let mut tokens = words(decl);
    let name = tokens.pop().ok_or_else(|| format!("{decl:?}: no name"))?;
    let t = ctype(&tokens)?;
    let atomic = match t.base.as_str() {
        _ if !t.pointers.is_empty() || t.base_const || array => None,
        "int" | "int32_t" => Some("AtomicI32"),
        "unsigned" | "unsigned int" | "uint32_t" => Some("AtomicU32"),
        "int64_t" | "long long" => Some("AtomicI64"),
        "uint64_t" => Some("AtomicU64"),
        "int8_t" => Some("AtomicI8"),
        "uint8_t" => Some("AtomicU8"),
        "int16_t" => Some("AtomicI16"),
        "uint16_t" => Some("AtomicU16"),
        _ => None,
    };
    let ty = match atomic {
        Some(a) => {
            uses.atomic.insert(a);
            a.to_owned()
        }
        None => type_rust(&t, false, uses)?,
    };
    Ok(format!("pub static {name}: {ty};"))
}

/// One declaration's Rust (`decl` without its `;`, on one line).
fn decl_rust(decl: &str, uses: &mut Uses) -> Result<String, String> {
    if decl.starts_with("extern ") {
        return global_rust(decl, uses);
    }
    let open = decl.find('(').ok_or_else(|| format!("{decl:?}: neither a function nor an extern global"))?;
    let close = decl.rfind(')').ok_or_else(|| format!("{decl:?}: no ')'"))?;
    if !decl[close + 1..].trim().is_empty() {
        return Err(format!("{decl:?}: something after the parameters"));
    }
    let mut head = words(&decl[..open]);
    let name = head.pop().ok_or_else(|| format!("{decl:?}: no name"))?;
    let ret = ret_rust(&head, uses)?;
    let params = params_rust(&decl[open + 1..close], uses)?;
    Ok(format!("pub fn {name}({params}){ret};"))
}

/// The stand-in host's body for a function's Rust (`pub fn f(a: T) -> R;`): the same signature, nothing done, 0 or null
/// back. `None` for a global, or a variadic function (Rust defines none).
fn stub(rust: &str) -> Option<String> {
    let sig = rust.strip_prefix("pub fn ")?.strip_suffix(';')?;
    let open = sig.find('(')?;
    // (the parameters' closing parenthesis: a pointer to a function among them has its own)
    let mut depth = 0;
    let close = sig.char_indices().skip(open).find_map(|(at, c)| {
        depth += match c {
            '(' => 1,
            ')' => -1,
            _ => 0,
        };
        (depth == 0).then_some(at)
    })?;
    let params = split_top(&sig[open + 1..close]);
    if params.iter().any(|p| p == "...") {
        return None;
    }
    let params: Vec<String> =
        params.iter().map(|p| format!("_: {}", p.split_once(": ").map_or(p.as_str(), |t| t.1))).collect();
    let ret = &sig[close + 1..];
    let zero = match ret.trim_start_matches(" -> ") {
        "" => "",
        t if t.starts_with("*mut") => " core::ptr::null_mut() ",
        t if t.starts_with("*const") => " core::ptr::null() ",
        "f32" | "c_double" => " 0.0 ",
        _ => " 0 ",
    };
    Some(format!("pub unsafe extern \"C\" fn {}({}){ret} {{{zero}}}", &sig[..open], params.join(", ")))
}

/// A comment's lines, its `/*` and `*/` and the continuation lines' indent taken off.
fn comment_lines(text: &str) -> Vec<String> {
    let inner = text.trim().trim_start_matches("/*").trim_end_matches("*/");
    inner.lines().map(|l| l.trim().to_owned()).filter(|l| !l.is_empty()).collect()
}

/// The bound part of the header: its items, in order, and what their Rust names.
fn items(header: &str) -> Result<(Vec<Item>, Uses), String> {
    let at = header.find(MARK).ok_or_else(|| format!("{HEADER}: no {MARK:?} comment"))?;
    let rest = &header[at..];
    let start = rest.find("*/").ok_or_else(|| format!("{HEADER}: the ffi-gen comment is not closed"))? + 2;
    let end = rest.find("#ifdef __cplusplus").ok_or_else(|| format!("{HEADER}: no extern \"C\" end"))?;
    let line_of = |off: usize| header[..at + off].lines().count();
    let mut out = Vec::new();
    let mut uses = Uses::default();
    // (the comment waiting for its declaration, and where it is)
    let mut doc: Option<(Vec<String>, usize)> = None;
    let mut windows = false;
    let mut i = start;
    while i < end {
        let tail = &rest[i..end];
        let skip = tail.len() - tail.trim_start().len();
        if skip > 0 {
            if doc.is_some() && tail[..skip].matches('\n').count() > 1 {
                return Err(format!("{HEADER}:{}: a comment on no declaration (a blank line after it)", line_of(i)));
            }
            i += skip;
            continue;
        }
        if tail.starts_with("/*") {
            let len = tail.find("*/").ok_or_else(|| format!("{HEADER}:{}: a comment not closed", line_of(i)))? + 2;
            let lines = comment_lines(&tail[..len]);
            if doc.is_some() {
                return Err(format!("{HEADER}:{}: a comment after a comment on nothing", line_of(i)));
            }
            match lines.first().and_then(|l| l.strip_prefix("---- ")) {
                Some(title) => {
                    let mut t = title.to_owned();
                    for l in &lines[1..] {
                        t.push(' ');
                        t.push_str(l);
                    }
                    out.push(Item::Section(t));
                }
                None => doc = Some((lines, i)),
            }
            i += len;
            continue;
        }
        let eol = tail.find('\n').unwrap_or(tail.len());
        if tail.starts_with('#') {
            match tail[..eol].trim() {
                "#ifdef _WIN32" if !windows => windows = true,
                "#endif" if windows => windows = false,
                line => return Err(format!("{HEADER}:{}: {line:?} is not one ffi-gen reads", line_of(i))),
            }
            i += eol;
            continue;
        }
        let len = tail.find(';').ok_or_else(|| format!("{HEADER}:{}: a declaration with no ';'", line_of(i)))?;
        let decl = tail[..len].split_whitespace().collect::<Vec<_>>().join(" ");
        if decl.contains("/*") || decl.contains('#') {
            return Err(format!("{HEADER}:{}: a comment or a directive inside a declaration", line_of(i)));
        }
        let rust = decl_rust(&decl, &mut uses).map_err(|e| format!("{HEADER}:{}: {e}", line_of(i)))?;
        let Some((lines, _)) = doc.take() else {
            return Err(format!("{HEADER}:{}: {decl:?} has no comment above it (its doc)", line_of(i)));
        };
        out.push(Item::Decl { doc: lines, windows, rust });
        i += len + 1;
        // (a comment after it on its line would be read as the next one's doc: say it above)
        let after = &rest[i..end];
        let eol = after.find('\n').unwrap_or(after.len());
        if !after[..eol].trim().is_empty() {
            return Err(format!("{HEADER}:{}: something after the declaration on its line", line_of(i)));
        }
    }
    if windows {
        return Err(format!("{HEADER}: an #ifdef _WIN32 with no #endif"));
    }
    if let Some((_, at)) = doc {
        return Err(format!("{HEADER}:{}: a comment on no declaration", line_of(at)));
    }
    Ok((out, uses))
}

/// A header's text, its line ends as Unix's.
fn read(root: &Path, rel: &str) -> Result<String, String> {
    Ok(std::fs::read_to_string(root.join(rel)).map_err(|e| format!("{rel}: {e}"))?.replace("\r\n", "\n"))
}

/// The declarations of the functions `wanted` takes, picked by name from a whole header (`at` names it in errors): each
/// at the start of a line, to its `;`, with the comment just above it (`/* */` or `//` lines; none: no doc). Only
/// what is picked must be plain C as [`items`] reads it.
fn pick(text: &str, at: &str, wanted: impl Fn(&str) -> bool, uses: &mut Uses) -> Result<Vec<Item>, String> {
    let mut out = Vec::new();
    let mut doc: Vec<String> = Vec::new();
    let mut lines = text.lines().enumerate();
    while let Some((k, line)) = lines.next() {
        if line.starts_with("/*") {
            let mut comment = line.to_owned();
            while !comment.contains("*/") {
                let Some((_, more)) = lines.next() else { return Err(format!("{at}:{}: a comment not closed", k + 1)) };
                comment = format!("{comment}\n{more}");
            }
            doc = comment_lines(&comment);
            continue;
        }
        if let Some(rest) = line.strip_prefix("//") {
            let rest = rest.trim();
            if !rest.is_empty() {
                doc.push(rest.to_owned());
            }
            continue;
        }
        let name = line.find('(').and_then(|open| words(&line[..open]).pop());
        if line.starts_with(|c: char| c.is_ascii_alphabetic()) && name.as_deref().is_some_and(&wanted) {
            let mut decl = line.to_owned();
            while !decl.contains(';') {
                let Some((_, more)) = lines.next() else {
                    return Err(format!("{at}:{}: a declaration with no ';'", k + 1));
                };
                decl = format!("{decl} {more}");
            }
            let decl = decl[..decl.find(';').unwrap_or(decl.len())].split_whitespace().collect::<Vec<_>>().join(" ");
            let rust = decl_rust(&decl, uses).map_err(|e| format!("{at}:{}: {e}", k + 1))?;
            out.push(Item::Decl { doc: std::mem::take(&mut doc), windows: false, rust });
        }
        doc.clear();
    }
    Ok(out)
}

/// ffi.rs's text, from the header in the repository at `root`, and the game's own exports it calls from `game_h`
/// (game.h's text, as ffi-gen makes it).
pub fn make(root: &Path, game_h: &str) -> Result<String, String> {
    let (mut items, mut uses) = items(&read(root, HEADER)?)?;
    items.push(Item::Section(
        "the game's own exports host-sys calls back by their C names (`game/game.h`, `longshot-game`'s)".to_owned(),
    ));
    let exports = pick(game_h, "game/game.h", |n| GAME_EXPORTS.contains(&n), &mut uses)?;
    if exports.len() != GAME_EXPORTS.len() {
        return Err(format!("game/game.h: not every one of {GAME_EXPORTS:?} declared once"));
    }
    items.extend(exports);
    Ok(render(&items, &uses))
}

/// The cloth kernels' entry points (`cloth_*`, each `kernels/cloth_*.h`'s), their records named in Rust as in C less
/// `Cloth` (`ClothBendPass` `BendPass`, cloth's `ffi.rs`).
pub fn cloth(root: &Path) -> Result<String, String> {
    let dir = root.join(CLOTH_HEADERS);
    let mut headers: Vec<String> = std::fs::read_dir(&dir)
        .map_err(|e| format!("{CLOTH_HEADERS}: {e}"))?
        .filter_map(|e| e.ok()?.file_name().into_string().ok())
        .filter(|n| n.starts_with("cloth_") && n.ends_with(".h"))
        .collect();
    headers.sort();
    let mut uses = Uses { named: Some(|c| c.strip_prefix("Cloth").map(str::to_owned)), ..Uses::default() };
    let mut items = Vec::new();
    for h in &headers {
        let rel = format!("{CLOTH_HEADERS}/{h}");
        items.push(Item::Section(h.clone()));
        items.extend(pick(&read(root, &rel)?, &rel, |n| n.starts_with("cloth_"), &mut uses)?);
    }
    let mut s = format!(
        "// Generated by game/tools/ffi-gen from {CLOTH_HEADERS}/cloth_*.h. Do not edit: change the headers and run\n\
         // cargo run -p ffi-gen (docs/dev/reference/ffi.md).\n\
         \n\
         //! The kernels' entry points, by their own names and signatures, each with its header's comment as its doc. The\n\
         //! records they take are [`crate::ffi`]'s, laid out by hand and checked against the compiler's layout.\n\
         \n"
    );
    use_line(&mut s, "core::ffi", &uses.ffi);
    s.push_str("\nuse super::*;\n");
    blocks(&mut s, &items);
    Ok(s)
}

/// A `use` line of `path`'s names (in braces when more than one).
fn use_line(s: &mut String, path: &str, names: &BTreeSet<&str>) {
    let list: Vec<&str> = names.iter().copied().collect();
    let _ = match list.as_slice() {
        [] => Ok(()),
        [one] => writeln!(s, "use {path}::{one};"),
        many => writeln!(s, "use {path}::{{{}}};", many.join(", ")),
    };
}

/// The items as `unsafe extern "C"` blocks: a new one where a Windows-only part starts or ends.
fn blocks(s: &mut String, items: &[Item]) {
    // (the block open now: whether it is Windows' alone)
    let mut open: Option<bool> = None;
    let mut first = true;
    for item in items {
        let windows = match item {
            Item::Decl { windows, .. } => *windows,
            Item::Section(_) => open.unwrap_or(false),
        };
        if open != Some(windows) {
            if open.is_some() {
                s.push_str("}\n");
            }
            s.push('\n');
            if windows {
                s.push_str("#[cfg(windows)]\n");
            }
            s.push_str("unsafe extern \"C\" {\n");
            open = Some(windows);
            first = true;
        }
        match item {
            Item::Section(title) => {
                if !first {
                    s.push('\n');
                }
                let _ = writeln!(s, "    // ---- {title} ----");
            }
            Item::Decl { doc, rust, .. } => {
                for l in doc {
                    let _ = writeln!(s, "    /// {l}");
                }
                let _ = writeln!(s, "    {rust}");
            }
        }
        first = false;
    }
    if open.is_some() {
        s.push_str("}\n");
    }
}

/// The Rust file.
fn render(items: &[Item], uses: &Uses) -> String {
    let mut s = String::from(
        "// Generated by game/tools/ffi-gen from host/game_host.h. Do not edit: change the header and run\n\
         // cargo run -p ffi-gen (docs/dev/reference/ffi.md).\n\
         \n\
         //! The C declarations of `host/game_host.h` that the game side calls, by their own names and signatures, each\n\
         //! with the header's comment as its doc. The C records they take are [`crate::ffi_types`]'s, re-exported here.\n\
         //!\n\
         //! Every function here may be called from any thread unless its doc says otherwise. None of them unwinds.\n\
         \n",
    );
    use_line(&mut s, "core::ffi", &uses.ffi);
    use_line(&mut s, "core::sync::atomic", &uses.atomic);
    s.push('\n');
    if uses.ctx {
        s.push_str("use crate::ctx::Ctx;\n");
    }
    s.push_str("pub use crate::ffi_types::*;\n");
    blocks(&mut s, items);
    s.push_str(
        "\n/// The stand-in host's answer to each function above (the feature `fake`): nothing done, 0 or null back. \
         `fake::host`\n/// puts its own in place of those it plays. A global and a variadic function have none.\n\
         #[cfg(feature = \"fake\")]\n\
         #[allow(dead_code, reason = \"the stand-in's own and the functions no wrapper calls\")]\n\
         pub(crate) mod stub {\n    use super::*;\n\n",
    );
    for item in items {
        if let Item::Decl { windows, rust, .. } = item
            && let Some(body) = stub(rust)
        {
            let _ = writeln!(s, "    {}{body}", if *windows { "#[cfg(windows)] " } else { "" });
        }
    }
    s.push_str("}\n");
    s
}

#[cfg(test)]
mod tests {
    use super::*;

    fn rust(decl: &str) -> String {
        decl_rust(decl, &mut Uses::default()).unwrap()
    }

    #[test]
    fn functions_and_their_parameters() {
        assert_eq!(rust("void hos_quit(int code)"), "pub fn hos_quit(code: c_int);");
        assert_eq!(rust("uint64_t hos_guest_end(void)"), "pub fn hos_guest_end() -> u64;");
        assert_eq!(
            rust("const char *const *hos_locations_resolved(const uint64_t **at)"),
            "pub fn hos_locations_resolved(at: *mut *const u64) -> *const *const c_char;"
        );
        assert_eq!(
            rust("int hos_net_grant(uint32_t mod, const char *const *origins, int n)"),
            "pub fn hos_net_grant(mod_: u32, origins: *const *const c_char, n: c_int) -> c_int;"
        );
        assert_eq!(
            rust("int f(float out[2], const float pos[3])"),
            "pub fn f(out: *mut f32, pos: *const f32) -> c_int;"
        );
        assert_eq!(
            rust("void hos_log_at(int level, const char *fmt, ...)"),
            "pub fn hos_log_at(level: c_int, fmt: *const c_char, ...);"
        );
        assert_eq!(
            rust("int s(const char *rel, int (*fn)(void *arg, const uint8_t *piece, size_t n), void *arg)"),
            "pub fn s(rel: *const c_char, fn_: unsafe extern \"C\" fn(arg: *mut c_void, piece: *const u8, n: usize) \
             -> c_int, arg: *mut c_void) -> c_int;"
        );
        assert_eq!(
            rust("int w(HosPad *p, HosNetEvent *fn)"),
            "pub fn w(p: *mut HosPad, fn_: *mut HosNetEvent) -> c_int;"
        );
        assert_eq!(rust("void hos_wake_all(volatile uint32_t *word)"), "pub fn hos_wake_all(word: *mut u32);");
        assert_eq!(rust("int hos_control_adopt(intptr_t h)"), "pub fn hos_control_adopt(h: isize) -> c_int;");
        assert_eq!(
            rust("uint64_t recomp_fpe_div32(Ctx *A64_NOESC c, uint64_t a)"),
            "pub fn recomp_fpe_div32(c: *mut Ctx, a: u64) -> u64;"
        );
    }

    #[test]
    fn the_stand_ins_bodies() {
        let stub_of = |decl: &str| stub(&rust(decl));
        assert_eq!(stub_of("void hos_quit(int code)").unwrap(), "pub unsafe extern \"C\" fn hos_quit(_: c_int) {}");
        assert_eq!(
            stub_of("const char *hos_switch(const char *name)").unwrap(),
            "pub unsafe extern \"C\" fn hos_switch(_: *const c_char) -> *const c_char { core::ptr::null() }"
        );
        assert_eq!(stub_of("double f(void)").unwrap(), "pub unsafe extern \"C\" fn f() -> c_double { 0.0 }");
        assert_eq!(
            stub_of("int s(int (*fn)(void *arg, size_t n), void *arg)").unwrap(),
            "pub unsafe extern \"C\" fn s(_: unsafe extern \"C\" fn(arg: *mut c_void, n: usize) -> c_int, _: *mut c_void) \
             -> c_int { 0 }"
        );
        assert_eq!(stub_of("void hos_log_at(int level, const char *fmt, ...)"), None, "variadic");
        assert_eq!(stub_of("extern uint64_t g"), None, "a global");
    }

    #[test]
    fn globals() {
        assert_eq!(rust("extern volatile int hos_control_on"), "pub static hos_control_on: AtomicI32;");
        assert_eq!(rust("extern int hos_ab_side_now"), "pub static hos_ab_side_now: AtomicI32;");
        assert_eq!(rust("extern uint64_t hos_main_base"), "pub static hos_main_base: AtomicU64;");
        assert_eq!(rust("extern float hos_aspect_ratio"), "pub static hos_aspect_ratio: f32;");
        assert_eq!(rust("extern const char *hos_romfs_dir"), "pub static hos_romfs_dir: *const c_char;");
        assert_eq!(rust("extern char hos_main_build_id[HOS_BUILD_ID_MAX]"), "pub static hos_main_build_id: c_char;");
    }

    #[test]
    fn what_it_refuses() {
        let mut u = Uses::default();
        assert!(decl_rust("int f(Unknown *u)", &mut u).unwrap_err().contains("NAMED"));
        assert!(decl_rust("extern int a, b", &mut u).is_err());
        assert!(decl_rust("int f(int)", &mut u).is_err());
        let h = |body: &str| format!("x\n{MARK} x */\n{body}\n#ifdef __cplusplus\n}}\n#endif\n");
        assert!(items(&h("int f(void);")).unwrap_err().contains("no comment above it"));
        assert!(items(&h("/* a */\n\nint f(void);")).unwrap_err().contains("on no declaration"));
        assert!(items(&h("/* a */\nint f(void);   /* b */")).unwrap_err().contains("after the declaration"));
        assert!(items(&h("#if FOO\n/* a */\nint f(void);\n#endif")).is_err());
        assert!(items(&h("/* a */\nint f(void);")).is_ok());
    }

    #[test]
    fn a_header_made_into_rust() {
        let header = format!(
            "/* top */\n{MARK} the rule */\n/* ---- one */\n/* Does it.\n   Twice. */\nint f(int a);\n#ifdef _WIN32\n\
             /* W. */\nvoid w(void);\n#endif\n/* G. */\nextern volatile uint64_t g;\n#ifdef __cplusplus\n}}\n#endif\n"
        );
        let (items, uses) = items(&header).unwrap();
        let text = render(&items, &uses);
        assert!(
            text.contains(
                "unsafe extern \"C\" {\n    // ---- one ----\n    /// Does it.\n    /// Twice.\n    pub fn f(a: c_int) -> \
                 c_int;\n}\n\n#[cfg(windows)]\nunsafe extern \"C\" {\n    /// W.\n    pub fn w();\n}\n\nunsafe extern \"C\" \
                 {\n    /// G.\n    pub static g: AtomicU64;\n}\n"
            ),
            "{text}"
        );
        assert!(text.contains("use core::ffi::c_int;\nuse core::sync::atomic::AtomicU64;\n"), "{text}");
    }
}
