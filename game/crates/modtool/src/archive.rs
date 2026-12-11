//! A git release fetched without git: the `.tar.gz` of the commit that its host serves (GitHub, GitLab, Codeberg,
//! Forgejo), downloaded like a package and read in memory, so a player needs no git to install a mod released as a
//! commit. Nothing is trusted for it: the install checks the files' content hash against the release's, as for any
//! fetch, and goes on to git when the archive is not the commit's files (a repository whose `.gitattributes` leaves
//! files out of archives or rewrites them, Git LFS files) or the host serves none.
//!
//! Nothing of the archive is written to disk: [`read`] keeps the mod folder's shipped files, as
//! [`crate::sources::read_folder`] would read them from a git checkout, and reads the rest of the archive past, within
//! a limit of bytes unpacked and of entries, watching the caller's cancel flag.

use std::io::Read;

use crate::ops::OpError;
use crate::sources::MOD_MAX;

/// The hosts whose archive of a commit is known, and how each names it.
#[derive(Clone, Copy)]
enum Host {
    /// `https://github.com/<owner>/<repo>/archive/<commit>.tar.gz`.
    GitHub,
    /// `https://<host>/<group>/.../<repo>/-/archive/<commit>/<repo>-<commit>.tar.gz`.
    GitLab,
    /// Forgejo and Gitea, through the API: `https://<host>/api/v1/repos/<owner>/<repo>/archive/<commit>.tar.gz` (the
    /// web page's own `/<owner>/<repo>/archive/...` is not served by every instance: git.magicbean.dev answers 404).
    Forgejo,
}

fn host(name: &str) -> Option<Host> {
    match name {
        "github.com" => Some(Host::GitHub),
        "gitlab.com" => Some(Host::GitLab),
        "codeberg.org" | "git.magicbean.dev" => Some(Host::Forgejo),
        _ => None,
    }
}

/// The URL of the archive of `commit` (a full commit id) of the git repository `git_url`, when its host is one whose
/// archives are known (`None`: fetch it with git).
#[must_use]
pub fn url(git_url: &str, commit: &str) -> Option<String> {
    if !crate::repo::commit_ok(commit) {
        return None;
    }
    let commit = commit.to_ascii_lowercase();
    if !crate::net::https_ok(git_url) {
        return None;
    }
    let rest = git_url.strip_prefix("https://")?;
    // (no user, port, query or fragment: a plain address on the host's own web server)
    if rest.contains(['@', '?', '#', '%']) {
        return None;
    }
    let (name, path) = rest.split_once('/')?;
    let path = path.trim_end_matches('/');
    let path = path.strip_suffix(".git").unwrap_or(path);
    let parts: Vec<&str> = path.split('/').collect();
    let ok = |p: &&str| !p.is_empty() && *p != "." && *p != ".." && p.chars().all(|c| c.is_ascii_graphic());
    if parts.len() < 2 || !parts.iter().all(ok) {
        return None;
    }
    let name = name.to_ascii_lowercase();
    match host(&name)? {
        Host::GitHub if parts.len() == 2 => {
            Some(format!("https://{name}/{}/{}/archive/{commit}.tar.gz", parts[0], parts[1]))
        }
        Host::Forgejo if parts.len() == 2 => {
            Some(format!("https://{name}/api/v1/repos/{}/{}/archive/{commit}.tar.gz", parts[0], parts[1]))
        }
        Host::GitLab => {
            let repo = parts[parts.len() - 1];
            Some(format!("https://{name}/{path}/-/archive/{commit}/{repo}-{commit}.tar.gz"))
        }
        Host::GitHub | Host::Forgejo => None,
    }
}

/// The most bytes [`read`] unpacks from one archive, the files it leaves out included: the whole repository is in
/// it, the mod's folder at most [`MOD_MAX`] of it.
pub const UNPACKED_MAX: u64 = 2 * MOD_MAX;

/// The most entries (files, folders, links) [`read`] reads from one archive.
pub const ENTRIES_MAX: usize = 200_000;

fn bad(why: impl std::fmt::Display) -> OpError {
    OpError::new("failed", format!("not an archive of the commit: {why}"))
}

/// The unpacked stream, cut off past [`UNPACKED_MAX`] bytes, and given up when the caller cancels.
struct Bounded<'a, R> {
    inner: R,
    read: u64,
    cancelled: &'a dyn Fn() -> bool,
}

impl<R: Read> Read for Bounded<'_, R> {
    fn read(&mut self, buf: &mut [u8]) -> std::io::Result<usize> {
        if (self.cancelled)() {
            return Err(std::io::Error::other("cancelled"));
        }
        let n = self.inner.read(buf)?;
        self.read += n as u64;
        if self.read > UNPACKED_MAX {
            return Err(std::io::Error::other(format!("more than {UNPACKED_MAX} bytes unpacked")));
        }
        Ok(n)
    }
}

/// The shipped files of the mod at `path` (`None`: the root) in the commit the `.tar.gz` `bytes` holds, read as
/// [`crate::sources::read_folder`] reads a checkout: [`crate::files::ships`] from the mod's folder, a link as a file
/// holding its target (git's checkout with `core.symlinks` off), sorted. Refused: an archive without exactly one top
/// folder, a name that leaves it, one of the mod's names the mod store refuses
/// ([`content::archive::check_file_name`]: a device, short or trailing-dot name, ...) or met twice (a case apart
/// included), anything but files, folders and links in the
/// mod, more than [`MOD_MAX`] bytes or [`crate::files::FILES_MAX`] files in the mod, more than [`UNPACKED_MAX`]
/// unpacked or [`ENTRIES_MAX`] entries in all. `cancelled` when the caller cancels.
pub fn read(bytes: &[u8], path: Option<&str>, cancelled: &dyn Fn() -> bool) -> Result<Vec<(String, Vec<u8>)>, OpError> {
    // (the cancel is told by the flag itself: the tar reader may wrap the stream's error in one of its own)
    let io = |e: std::io::Error| if cancelled() { OpError::new("cancelled", "cancelled") } else { bad(e) };
    let stream = Bounded { inner: flate2::read::GzDecoder::new(bytes), read: 0, cancelled };
    let mut tar = tar::Archive::new(stream);
    let mut top: Option<String> = None;
    let mut files: Vec<(String, Vec<u8>)> = Vec::new();
    let mut seen = std::collections::BTreeSet::new();
    let mut total = 0u64;
    for (n, entry) in tar.entries().map_err(io)?.enumerate() {
        if n >= ENTRIES_MAX {
            return Err(bad(format!("more than {ENTRIES_MAX} entries")));
        }
        let mut entry = entry.map_err(io)?;
        let kind = entry.header().entry_type();
        if matches!(kind, tar::EntryType::XGlobalHeader | tar::EntryType::XHeader) {
            continue;
        }
        let raw = entry.path_bytes().into_owned();
        let name = String::from_utf8_lossy(&raw);
        let name = name.trim_end_matches('/');
        let (first, rest) = name.split_once('/').unwrap_or((name, ""));
        if !build_core::fsx::relative_ok(first) || content::archive::check_file_name(first).is_err() {
            return Err(bad(format!("an entry named {name}")));
        }
        match &top {
            Some(t) if t != first => return Err(bad("more than one top folder")),
            Some(_) => {}
            None => top = Some(first.to_owned()),
        }
        if rest.is_empty() {
            continue;
        }
        if !build_core::fsx::relative_ok(rest) {
            return Err(bad(format!("an entry named {name}")));
        }
        // (the mod's own name for it; what is outside the mod's folder is read past)
        let rel = match path {
            None => rest,
            Some(p) => match rest.strip_prefix(p).and_then(|r| r.strip_prefix('/')) {
                Some(r) => r,
                None => continue,
            },
        };
        if kind == tar::EntryType::Directory || !crate::files::ships(rel) {
            continue;
        }
        if std::str::from_utf8(&raw).is_err() {
            return Err(bad(format!("{name}: a name that is not UTF-8")));
        }
        // (the mod store's own rule for a mod's file (no device, short or trailing-dot name, ...), and its key, the
        // case folded, which two files must not share)
        let key = content::archive::check_file_name(rel).map_err(|e| bad(format!("{rel}: {e}")))?;
        if rel.split('/').count() > crate::files::DEPTH_MAX + 1 {
            return Err(bad(format!("{rel}: folders deeper than {}", crate::files::DEPTH_MAX)));
        }
        if !seen.insert(key) {
            return Err(bad(format!("{rel}: two entries of one name")));
        }
        if files.len() >= crate::files::FILES_MAX {
            return Err(bad(format!("more than {} files", crate::files::FILES_MAX)));
        }
        let data = match kind {
            tar::EntryType::Regular | tar::EntryType::Continuous => {
                let mut b = Vec::new();
                (&mut entry).take(MOD_MAX.saturating_sub(total).saturating_add(1)).read_to_end(&mut b).map_err(io)?;
                b
            }
            tar::EntryType::Symlink => {
                let target = entry.link_name_bytes().ok_or_else(|| bad(format!("{rel}: a link with no target")))?;
                target.into_owned()
            }
            _ => return Err(bad(format!("{rel}: neither a file, a folder nor a link"))),
        };
        total = total.saturating_add(data.len() as u64);
        if total > MOD_MAX {
            return Err(OpError::new("failed", format!("the mod in the archive holds more than {MOD_MAX} bytes")));
        }
        files.push((rel.to_owned(), data));
    }
    if top.is_none() {
        return Err(bad("it is empty"));
    }
    files.sort_by(|a, b| a.0.as_bytes().cmp(b.0.as_bytes()));
    Ok(files)
}

#[cfg(test)]
pub(crate) mod tests {
    use super::{read, url};

    /// A `.tar.gz` of `entries` (a name; `Some` a file's bytes, `None` a folder), as a host's archive lays one out.
    pub(crate) fn targz(entries: &[(&str, Option<&[u8]>)]) -> Vec<u8> {
        let mut b = tar::Builder::new(flate2::write::GzEncoder::new(Vec::new(), flate2::Compression::fast()));
        for (name, data) in entries {
            let mut h = tar::Header::new_gnu();
            h.set_mode(0o644);
            match data {
                Some(d) => {
                    h.set_entry_type(tar::EntryType::Regular);
                    h.set_size(d.len() as u64);
                    b.append_data(&mut h, name, *d).unwrap();
                }
                None => {
                    h.set_entry_type(tar::EntryType::Directory);
                    h.set_size(0);
                    b.append_data(&mut h, name, &[][..]).unwrap();
                }
            }
        }
        b.into_inner().unwrap().finish().unwrap()
    }

    #[test]
    fn each_known_host_names_its_archive_and_others_none() {
        let c = "0123456789abcdef0123456789abcdef01234567";
        assert_eq!(
            url("https://github.com/o/r.git", c).as_deref(),
            Some(format!("https://github.com/o/r/archive/{c}.tar.gz").as_str())
        );
        assert_eq!(
            url("https://GitHub.com/o/r/", c).as_deref(),
            Some(format!("https://github.com/o/r/archive/{c}.tar.gz").as_str())
        );
        assert_eq!(
            url("https://gitlab.com/g/sub/r.git", c).as_deref(),
            Some(format!("https://gitlab.com/g/sub/r/-/archive/{c}/r-{c}.tar.gz").as_str())
        );
        assert_eq!(
            url("https://codeberg.org/o/r", c).as_deref(),
            Some(format!("https://codeberg.org/api/v1/repos/o/r/archive/{c}.tar.gz").as_str())
        );
        assert_eq!(
            url("https://git.magicbean.dev/HumanBean/Demo.git", c).as_deref(),
            Some(format!("https://git.magicbean.dev/api/v1/repos/HumanBean/Demo/archive/{c}.tar.gz").as_str())
        );
        for (git, commit) in [
            ("https://forge.example/o/r.git", c),
            ("ssh://git@github.com/o/r.git", c),
            ("git@github.com:o/r.git", c),
            ("http://github.com/o/r.git", c),
            ("https://github.com/o/r/tree/main", c),
            ("https://github.com/o", c),
            ("https://github.com/o/../r", c),
            ("https://user@github.com/o/r", c),
            ("https://github.com/o/r?x=1", c),
            ("https://github.com/o/r", "v1.0.0"),
            ("https://github.com/o/r", "0123456"),
        ] {
            assert_eq!(url(git, commit), None, "{git} {commit}");
        }
    }

    fn names(files: &[(String, Vec<u8>)]) -> Vec<&str> {
        files.iter().map(|(n, _)| n.as_str()).collect()
    }

    #[test]
    fn the_mods_files_are_read_from_its_folder_as_a_checkout_ships_them() {
        let never = &|| false;
        let tgz = targz(&[
            ("r-1/", None),
            ("r-1/mod.toml", Some(b"root")),
            ("r-1/src/main.ts", Some(b"x")),
            ("r-1/src/main.test.ts", Some(b"t")),
            ("r-1/.github/ci.yml", Some(b"y")),
            ("r-1/.mod/mod.toml", Some(b"dot")),
            ("r-1/.mod/assets/a.png", Some(b"p")),
            ("r-1/sub/mod.toml", Some(b"sub")),
        ]);
        let root = read(&tgz, None, never).unwrap();
        assert_eq!(names(&root), ["mod.toml", "src/main.ts", "sub/mod.toml"], "dot folders and tests left out");
        assert_eq!(root[1].1, b"x");
        // (a release whose folder is a dot folder: the rules apply from inside it, as read_folder's)
        let dot = read(&tgz, Some(".mod"), never).unwrap();
        assert_eq!(names(&dot), ["assets/a.png", "mod.toml"]);
        assert_eq!(names(&read(&tgz, Some("sub"), never).unwrap()), ["mod.toml"]);
    }

    #[test]
    fn an_archive_is_refused_for_what_leaves_it_aliases_or_exceeds_it() {
        let never = &|| false;
        // (the tar crate's builder refuses `..` itself: the name is written into the header by hand)
        let mut h = tar::Header::new_gnu();
        h.set_entry_type(tar::EntryType::Regular);
        h.set_size(1);
        h.as_gnu_mut().unwrap().name[..12].copy_from_slice(b"r-1/../evil\0");
        h.set_cksum();
        let mut raw = Vec::new();
        raw.extend_from_slice(h.as_bytes());
        raw.extend_from_slice(&[b'e'; 512]);
        raw.extend_from_slice(&[0; 1024]);
        let mut gz = flate2::write::GzEncoder::new(Vec::new(), flate2::Compression::fast());
        std::io::Write::write_all(&mut gz, &raw).unwrap();
        assert!(read(&gz.finish().unwrap(), None, never).is_err(), "..");

        for (why, entries) in [
            ("two top folders", vec![("a/mod.toml", &b"1"[..]), ("b/mod.toml", b"2")]),
            ("a trailing dot", vec![("r/README.md", b"1"), ("r/README.md.", b"2")]),
            ("one name in two cases", vec![("r/Mod.ts", b"1"), ("r/mod.ts", b"2")]),
            ("a device name", vec![("r/mod.toml", b"1"), ("r/assets/con.png", b"2")]),
            ("a short name", vec![("r/mod.toml", b"1"), ("r/assets/PROGRA~1.png", b"2")]),
            ("twice", vec![("r/a.ts", b"1"), ("r/a.ts", b"2")]),
        ] {
            let e: Vec<(&str, Option<&[u8]>)> = entries.iter().map(|(n, b)| (*n, Some(*b))).collect();
            assert!(read(&targz(&e), None, never).is_err(), "{why}");
        }
        assert!(read(b"not gzip", None, never).is_err());

        // (a cancel stops the read and says so)
        let e = read(&targz(&[("r/mod.toml", Some(b"1"))]), None, &|| true).unwrap_err();
        assert_eq!(e.code, "cancelled");
    }

    #[test]
    fn unpacked_bytes_are_bounded_before_the_hash_is_checked() {
        // (files the mod never keeps (a dot folder) still count: zeros just past UNPACKED_MAX, refused before the end)
        let zeros = vec![0u8; 64 << 20];
        let mut b = tar::Builder::new(flate2::write::GzEncoder::new(Vec::new(), flate2::Compression::fast()));
        for i in 0..(super::UNPACKED_MAX / zeros.len() as u64 + 1) {
            let mut h = tar::Header::new_gnu();
            h.set_entry_type(tar::EntryType::Regular);
            h.set_size(zeros.len() as u64);
            h.set_mode(0o644);
            b.append_data(&mut h, format!("r/.big/{i}"), &zeros[..]).unwrap();
        }
        let tgz = b.into_inner().unwrap().finish().unwrap();
        let e = read(&tgz, None, &|| false).unwrap_err();
        assert_eq!(e.code, "failed", "{}", e.text);
    }
}
