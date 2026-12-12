//! The renderer's sources keep their braces balanced (gpu/vk): no `}` closes more than was opened, and each file ends
//! with every brace closed. A brace too many between two functions closes the namespace early and stops the build at
//! that file (#1105, vk_replay.cpp after present_thread_drain()), which checks that cut single functions never see.
//! Comments, string and character literals (raw strings too) and preprocessor lines are left out, and only the first
//! branch of each #if / #ifdef is counted, as one platform's build sees one branch.
use repo_checks::{read_lossy, walk};

fn ident(c: u8) -> bool {
    c.is_ascii_alphanumeric() || c == b'_'
}

/// The file's lines with preprocessor lines, and the lines of #else / #elif branches, blanked.
fn code_lines(text: &str) -> Vec<String> {
    let (mut out, mut stack, mut cont) = (Vec::new(), Vec::<bool>::new(), false);
    for line in text.split('\n') {
        let s = line.trim();
        if cont {
            cont = s.ends_with('\\');
            out.push(String::new());
            continue;
        }
        if let Some(rest) = s.strip_prefix('#') {
            cont = s.ends_with('\\');
            let word: String = rest.trim_start().chars().take_while(|c| c.is_alphanumeric() || *c == '_').collect();
            match word.as_str() {
                "if" | "ifdef" | "ifndef" => stack.push(false),
                "elif" | "else" => {
                    if let Some(top) = stack.last_mut() {
                        *top = true;
                    }
                }
                "endif" => {
                    stack.pop();
                }
                _ => {}
            }
            out.push(String::new());
            continue;
        }
        out.push(if stack.iter().any(|&b| b) { String::new() } else { line.to_owned() });
    }
    out
}

/// Whether the ' at i is a digit separator (1'000, 0x10'0000): inside a number, not a character literal (L'\\').
fn separator(src: &[u8], i: usize) -> bool {
    let mut j = i;
    while j > 0 && (ident(src[j - 1]) || src[j - 1] == b'\'') {
        j -= 1;
    }
    j < i && src[j].is_ascii_digit()
}

fn find(src: &[u8], from: usize, needle: &[u8]) -> Option<usize> {
    src.get(from..)?.windows(needle.len()).position(|w| w == needle).map(|p| p + from)
}

/// (line, +1 or -1) for each brace in the code, comments and literals left out.
fn braces(text: &str) -> Vec<(usize, i32)> {
    let joined = code_lines(text).join("\n");
    let src = joined.as_bytes();
    let n = src.len();
    let count = |a: usize, b: usize| src[a..b.min(n)].iter().filter(|&&c| c == b'\n').count();
    let (mut i, mut line, mut found) = (0, 1, Vec::new());
    while i < n {
        let c = src[i];
        if c == b'\n' {
            line += 1;
            i += 1;
        } else if src[i..].starts_with(b"//") {
            i = find(src, i, b"\n").unwrap_or(n);
        } else if src[i..].starts_with(b"/*") {
            let end = find(src, i + 2, b"*/").map_or(n, |e| e + 2);
            line += count(i, end);
            i = end;
        } else if c == b'"'
            && i > 0
            && src[i - 1] == b'R'
            && (i < 2 || !ident(src[i - 2]) || b"uUL8".contains(&src[i - 2]))
        {
            // (a raw string: R"delim( ... )delim")
            let mut d = i + 1;
            while d < n && d - i - 1 < 16 && !b"()\\ \t\n\r\x0b\x0c".contains(&src[d]) {
                d += 1;
            }
            let delim = if d < n && src[d] == b'(' { &src[i + 1..d] } else { &b""[..] };
            let close = [b")".as_slice(), delim, b"\""].concat();
            let end = find(src, i + 1, &close).map_or(n, |e| e + close.len());
            line += count(i, end);
            i = end;
        } else if c == b'"' || (c == b'\'' && !separator(src, i)) {
            let mut j = i + 1;
            while j < n && src[j] != c && src[j] != b'\n' {
                j += if src[j] == b'\\' { 2 } else { 1 };
            }
            i = j + 1;
        } else if c == b'{' || c == b'}' {
            found.push((line, if c == b'{' { 1 } else { -1 }));
            i += 1;
        } else {
            i += 1;
        }
    }
    found
}

/// None when the braces balance, else what is wrong.
fn check(text: &str) -> Option<String> {
    let mut depth = 0;
    for (line, step) in braces(text) {
        depth += step;
        if depth < 0 {
            return Some(format!("line {line}: a '}}' with nothing open (one before it closed too much)"));
        }
    }
    (depth != 0).then(|| format!("{depth} brace(s) left open at the end"))
}

#[test]
fn the_rule_itself() {
    assert_eq!(check("namespace a {\nvoid f() { if (x) { } }\n}\n"), None);
    assert!(check("namespace a {\nvoid f() { }\n}\n}\n").is_some(), "a brace too many");
    assert!(check("void f() {\n").is_some(), "a brace left open");
    assert_eq!(check("const char* s = \"{\"; char c = '}'; // }\n/* { */ int n = 1'000;\n"), None);
    assert_eq!(check("auto r = R\"x(}{)\" )x\";\n"), None);
    assert_eq!(check("#if A\nvoid f() {\n#else\nvoid g() {\n#endif\n}\n"), None, "only the first branch counts");
}

#[test]
fn the_renderer_s_braces_balance() {
    // (not gpu/vk/**/tests/: the checks, whose cuts (cut/*.inc) may open a brace the check closes)
    let files = walk("gpu/vk", &[".cpp", ".h", ".hpp"], &["tests"]);
    assert!(!files.is_empty(), "no sources under gpu/vk");
    let bad: Vec<String> =
        files.iter().filter_map(|p| check(&read_lossy(p)).map(|why| format!("{p}: {why}"))).collect();
    assert!(bad.is_empty(), "{}", bad.join("\n"));
    println!("the braces of {} renderer sources balance", files.len());
}
