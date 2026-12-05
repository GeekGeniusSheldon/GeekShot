//! The home folder and the user's name out of a line: the one rule (the game's C copies of it are gone; its answers
//! below were the C's). The home folder, as a whole, is written `~`
//! (`%USERPROFILE%` on Windows), and the user's name as a folder of any path `<user>` (/run/media/<user>,
//! D:\Users\<user>). The rest of the line stays as it is. A line redacted again comes out the same.

/// A path separator.
pub fn sep(c: u8) -> bool {
    c == b'/' || c == b'\\'
}

/// A character a file or folder name has: a name ends at any other.
fn name_char(c: u8) -> bool {
    c.is_ascii_alphanumeric() || c == b'.' || c == b'_' || c == b'-' || c >= 0x80
}

/// The byte at `s[i]` and the bytes it takes: a `%XX` escape (a URL's, hex in either case) is the byte it stands for.
fn byte_at(s: &[u8], i: usize) -> Option<(u8, usize)> {
    let c = *s.get(i)?;
    let hex = |k: usize| s.get(i + k).and_then(|&h| (h as char).to_digit(16));
    match (c, hex(1), hex(2)) {
        (b'%', Some(hi), Some(lo)) => Some(((hi * 16 + lo) as u8, 3)),
        _ => Some((c, 1)),
    }
}

/// Whether a name ends at `s[i]`: the line's end or a byte no name has (an escaped one judged as the byte it stands for).
fn name_ends(s: &[u8], i: usize) -> bool {
    byte_at(s, i).is_none_or(|(c, _)| !name_char(c))
}

/// The length of `what` at `s[at..]`, if it is there and a name ends where it does (Windows: either separator for
/// either, ASCII in any case). Each byte as it is, else a `%XX` escape for it (a name with a `%` of its own still
/// matches as it is written; a path written whole into a URL's query has its separators escaped too). When the byte as
/// it is leads nowhere, its escape is tried: a name's `%` is `%25` in a URL (`a%41b` as `a%2541b`).
fn match_at(s: &[u8], at: usize, what: &[u8], windows: bool) -> Option<usize> {
    let same = |a: u8, b: u8| {
        if sep(b) {
            sep(a) && (windows || a == b)
        } else if windows {
            a.eq_ignore_ascii_case(&b)
        } else {
            a == b
        }
    };
    // (two ways on only where the line has `%25` and the name a `%`: a name has few)
    fn from(s: &[u8], i: usize, what: &[u8], same: &impl Fn(u8, u8) -> bool) -> Option<usize> {
        let Some((&b, rest)) = what.split_first() else {
            return name_ends(s, i).then_some(i);
        };
        if same(*s.get(i)?, b)
            && let Some(end) = from(s, i + 1, rest, same)
        {
            return Some(end);
        }
        match byte_at(s, i)? {
            (a, 3) if same(a, b) => from(s, i + 3, rest, same),
            _ => None,
        }
    }
    // (most places of a line begin no name: said there without a call)
    let c = *s.get(at)?;
    if what.is_empty() || (c != b'%' && !same(c, what[0])) {
        return None;
    }
    from(s, at, what, &same).map(|end| end - at)
}

/// Whether a separator ends at `s[i]` (before it): one as it is, or escaped (`%2F`, `%5C`).
fn sep_before(s: &[u8], i: usize) -> bool {
    (i >= 1 && sep(s[i - 1])) || (i >= 3 && byte_at(s, i - 3).is_some_and(|(c, n)| n == 3 && sep(c)))
}

/// `line` with `home` and `user` taken out (either may be empty: nothing of theirs is then taken out).
pub fn line_bytes(line: &[u8], home: &str, user: &str, windows: bool) -> Vec<u8> {
    names_out(line, home, &[user], windows)
}

/// `line` with `home` and each of `names` taken out, at each place the longest name there (`John Doe` before `John`, so
/// none of it is left behind).
fn names_out(line: &[u8], home: &str, names: &[&str], windows: bool) -> Vec<u8> {
    let mut home = home.as_bytes();
    while home.len() > 1 && sep(home[home.len() - 1]) {
        home = &home[..home.len() - 1];
    }
    let with_home = home.len() > 1;
    let mut names: Vec<&[u8]> = names.iter().map(|n| n.as_bytes()).filter(|n| !n.is_empty()).collect();
    names.sort_by_key(|n| std::cmp::Reverse(n.len()));
    let mut out = Vec::with_capacity(line.len());
    let mut i = 0;
    while i < line.len() {
        // (the home folder as a whole: not inside a longer name, not the end of another path)
        if with_home
            && (i == 0 || (!name_char(line[i - 1]) && !sep(line[i - 1])))
            && let Some(n) = match_at(line, i, home, windows)
        {
            out.extend_from_slice(if windows { b"%USERPROFILE%" } else { b"~" });
            i += n;
            continue;
        }
        // (the user's name as a folder of any path)
        if sep_before(line, i)
            && let Some(n) = names.iter().find_map(|name| match_at(line, i, name, windows))
        {
            out.extend_from_slice(b"<user>");
            i += n;
            continue;
        }
        out.push(line[i]);
        i += 1;
    }
    out
}

/// [`line_bytes`] of a text.
pub fn line(line: &str, home: &str, user: &str, windows: bool) -> String {
    text(line_bytes(line.as_bytes(), home, user, windows))
}

/// Redacted bytes as a text (a byte that is no letter's as U+FFFD).
fn text(b: Vec<u8>) -> String {
    String::from_utf8(b).unwrap_or_else(|e| String::from_utf8_lossy(e.as_bytes()).into_owned())
}

/// Who is left out: this PC's home folder and user name, the one rule of every log and report the builder writes (the
/// game's log as it is copied, build_core::game_log; the builder's own log; the crash and bug reports).
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Who {
    /// The home folder.
    pub home: String,
    /// The user's name.
    pub user: String,
    /// The home folder's own name, when it is not the user's (an account renamed, a profile folder named `john.PC`).
    pub folder: String,
    /// Windows: the home folder's short name (`C:\Users\JOHNSM~1`, which `TEMP` often holds), when it differs.
    pub short: String,
    /// Windows' rules (`%USERPROFILE%`, either separator, any case).
    pub windows: bool,
}

impl Who {
    /// From `env`'s `USERPROFILE` and `USERNAME` (`windows`), else `HOME` and `USER` (the home's last folder when `USER`
    /// is not set).
    pub fn from_env(env: impl Fn(&str) -> Option<String>, windows: bool) -> Who {
        let (h, u) = if windows { ("USERPROFILE", "USERNAME") } else { ("HOME", "USER") };
        let home = env(h).unwrap_or_default();
        let leaf = home.trim_end_matches(['/', '\\']);
        let leaf = leaf[leaf.rfind(['/', '\\']).map_or(0, |i| i + 1)..].to_string();
        let user =
            env(u).filter(|u| !u.is_empty()).unwrap_or_else(|| if windows { String::new() } else { leaf.clone() });
        let folder = if leaf.len() >= 2 && leaf != user { leaf } else { String::new() };
        Who { home, user, folder, short: String::new(), windows }
    }

    /// This PC's.
    pub fn here() -> Who {
        let mut w = Who::from_env(|k| std::env::var(k).ok().filter(|v| !v.is_empty()), cfg!(windows));
        w.short = short_name(&w.home).filter(|s| !s.eq_ignore_ascii_case(&w.home)).unwrap_or_default();
        w
    }

    /// `s` with this one's home's short name, its home, the name and the home's own name out.
    pub fn redact(&self, s: &str) -> String {
        text(self.redact_bytes(s.as_bytes()))
    }

    /// [`Who::redact`] of bytes (a line need not be UTF-8: a byte that is no letter's stays as it is).
    pub fn redact_bytes(&self, s: &[u8]) -> Vec<u8> {
        // (the short name first: the whole home, matched before it, would leave its `~1` behind; the name, the home's
        // own name and its short one in one pass, the longer first, as one may begin the other)
        let out = if self.short.is_empty() { s.to_vec() } else { line_bytes(s, &self.short, "", self.windows) };
        let short = self.short.trim_end_matches(['/', '\\']);
        let short = &short[short.rfind(['/', '\\']).map_or(0, |i| i + 1)..];
        names_out(&out, &self.home, &[&self.user, &self.folder, short], self.windows)
    }
}

/// Windows: `path`'s short name (GetShortPathNameW); None elsewhere, or when it has none.
#[cfg(windows)]
#[allow(unsafe_code)]
fn short_name(path: &str) -> Option<String> {
    use windows_sys::Win32::Storage::FileSystem::GetShortPathNameW;
    if path.is_empty() {
        return None;
    }
    let wide: Vec<u16> = path.encode_utf16().chain([0]).collect();
    let mut out = [0u16; 1024];
    // SAFETY: a NUL-ended path and a buffer of the size given.
    let n = unsafe { GetShortPathNameW(wide.as_ptr(), out.as_mut_ptr(), out.len() as u32) } as usize;
    (n > 0 && n < out.len()).then(|| String::from_utf16_lossy(&out[..n]))
}

#[cfg(not(windows))]
fn short_name(_: &str) -> Option<String> {
    None
}

#[cfg(test)]
mod tests {
    use super::*;

    /// (input, home, user, windows, what the game's old C rule, longshot_redact_line, wrote for it: each row's answer was
    /// taken from the C, compiled and run on the same input)
    const C_SAID: &[(&str, &str, &str, bool, &str)] = &include!("redact_cases.in");

    #[test]
    fn it_matches_the_c_rule_on_the_same_inputs() {
        for (input, home, user, windows, want) in C_SAID {
            assert_eq!(line(input, home, user, *windows), *want, "{input:?} {home:?} {user:?} {windows}");
        }
    }

    #[test]
    fn who_names_the_home_folder_when_it_is_not_the_user() {
        let env = |k: &str| match k {
            "USERPROFILE" => Some("C:\\Users\\anab".to_string()),
            "USERNAME" => Some("Ana".to_string()),
            _ => None,
        };
        let w = Who::from_env(env, true);
        assert_eq!(w.folder, "anab");
        assert_eq!(w.redact("E:\\Users\\anab\\x and C:\\Users\\anab\\y"), "E:\\Users\\<user>\\x and %USERPROFILE%\\y");
        let w = Who { short: "C:\\Users\\ANAB~1".into(), ..w };
        assert_eq!(w.redact("TEMP=C:\\Users\\ANAB~1\\AppData"), "TEMP=%USERPROFILE%\\AppData");
        let l = Who::from_env(|k| (k == "HOME").then(|| "/home/ana".to_string()), false);
        assert_eq!((l.user.as_str(), l.folder.as_str()), ("ana", ""), "no USER: the home's own name");
        assert_eq!(l.redact_bytes(b"/home/ana/\xff"), b"~/\xff");
    }

    /// A folder in a `file://` URL has its name percent-encoded (`%20`, `%C3%A9` or `%c3%a9`, `%23`): it comes out as
    /// it does on disk. A user's name that begins the home folder's own name (`John`, `John Doe`) leaves none of the
    /// longer name behind, in a URL or not (#3199; the review of #3184).
    #[test]
    fn a_name_in_a_file_url_is_taken_out_though_it_is_percent_encoded() {
        let john = Who {
            home: r"C:\Users\John Doe".into(),
            user: "John".into(),
            folder: "John Doe".into(),
            windows: true,
            ..Who::default()
        };
        let jose = Who { home: "/home/josé".into(), user: "josé".into(), ..Who::default() };
        let jane = Who { home: r"C:\Users\Jane#Doe".into(), user: "Jane#Doe".into(), windows: true, ..Who::default() };
        let ana = Who { home: "/home/ana".into(), user: "ana".into(), ..Who::default() };
        let pct = Who { home: r"C:\Users\a%41b".into(), user: "a%41b".into(), windows: true, ..Who::default() };
        let short = Who { short: r"C:\Users\JOHNDO~1".into(), ..john.clone() };
        let cases: &[(&Who, &str, &str)] = &[
            (&john, "file:///C:/Users/John%20Doe/AppData/Local/Temp/x", "file:///C:/Users/<user>/AppData/Local/Temp/x"),
            (&john, "file:///D:/games/john%20doe/x.dll", "file:///D:/games/<user>/x.dll"),
            (&john, r"D:\Users\John Doe\x", r"D:\Users\<user>\x"),
            (&john, "file:///D:/John/x", "file:///D:/<user>/x"),
            (&jose, "file:///home/jos%C3%A9/x", "file:///home/<user>/x"),
            (&jose, "file:///home/jos%c3%a9/x", "file:///home/<user>/x"),
            // (as on disk, a space ends a name)
            (&jose, "file:///home/jos%C3%A9%20backup/x", "file:///home/<user>%20backup/x"),
            (&jane, "file:///C:/Users/Jane%23Doe/x", "file:///C:/Users/<user>/x"),
            (&jane, "file:///C:/Users/jane%23doe/x", "file:///C:/Users/<user>/x"),
            // (an escaped letter goes on with the name: anaïs is someone else)
            (&ana, "file:///home/ana%C3%AFs/x", "file:///home/ana%C3%AFs/x"),
            (&ana, "file:///srv/ana%2Fx", "file:///srv/<user>%2Fx"),
            (&ana, "/xyana", "/xyana"),
            (&ana, "file:///home/%61na/x", "file:///home/<user>/x"),
            // (Windows' 8.3 short name of the home, in a URL too)
            (&short, r"TEMP=C:\Users\JOHNDO~1\x", r"TEMP=%USERPROFILE%\x"),
            (&short, "file:///C:/Users/JOHNDO~1/AppData/Local/Temp/x", "file:///C:/Users/<user>/AppData/Local/Temp/x"),
            // (a name with a `%` of its own matches as it is written)
            (&pct, r"C:\Users\a%41b\x", r"%USERPROFILE%\x"),
            (&pct, r"D:\x\a%41b\y", r"D:\x\<user>\y"),
            // (and in a URL, where its `%` is written `%25`)
            (&pct, "file:///C:/Users/a%2541b/x", "file:///C:/Users/<user>/x"),
            (&pct, "file:///D:/x/a%2541b/y", "file:///D:/x/<user>/y"),
            (&pct, "open?path=C%3A%5CUsers%5Ca%2541b%5Cx", "open?path=%USERPROFILE%%5Cx"),
            // (a path written whole into a query: its separators escaped too)
            (&ana, "open?path=%2Fsrv%2Fana%2Fx", "open?path=%2Fsrv%2F<user>%2Fx"),
            (&john, "open?path=C%3A%5CUsers%5CJohn%20Doe%5Cx", "open?path=%USERPROFILE%%5Cx"),
            (&john, "open?path=D%3A%5Cjohn%20doe%5Cx", "open?path=D%3A%5C<user>%5Cx"),
        ];
        let mut wrong = Vec::new();
        for (who, input, want) in cases {
            let got = who.redact(input);
            if got != *want || who.redact_bytes(input.as_bytes()) != want.as_bytes() || who.redact(want) != *want {
                wrong.push(format!("{input:?}: {got:?}, not {want:?}"));
            }
        }
        assert!(wrong.is_empty(), "{}", wrong.join("\n"));
    }

    #[test]
    fn a_line_redacted_again_comes_out_the_same() {
        for (input, home, user, windows, _) in C_SAID {
            let once = line(input, home, user, *windows);
            assert_eq!(line(&once, home, user, *windows), once);
        }
    }

    /// What the builder's tee spends on its lines (build_core::game_log: each line of the game's log through this
    /// rule): 100,000 lines of a mod logging every frame, a path under the home in one of ten. Printed for the record;
    /// held under a generous bound.
    #[test]
    fn a_hundred_thousand_lines_a_second_are_cheap() {
        let w = Who { home: "/home/ann".into(), user: "ann".into(), folder: "ann.pc".into(), ..Who::default() };
        let line = b"[mod example] frame 123456: actor 42 at (12.5, 7.25, -3.0), state walking, speed 1.23 - tick ok\n";
        let home = b"[mod example] loaded /home/ann/.local/share/longshot/mods/example/data.json at 12:00:00\n";
        let t = std::time::Instant::now();
        let mut n = 0;
        for k in 0..100_000 {
            n += w.redact_bytes(if k % 10 == 0 { home } else { line }).len();
        }
        let took = t.elapsed();
        eprintln!("redact: 100k lines ({n} bytes) in {took:?}");
        assert!(took < std::time::Duration::from_secs(5), "{took:?}");
    }
}
