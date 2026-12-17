//! The build tools' recipes (builder/tools/: make.sh, pins.sh, lib.sh, <system>/<name>.sh) check every download: by its
//! SHA-256, or a tag archive by what it unpacks to (dav1d and the Vulkan, SPIR-V and VMA headers were once taken with no
//! check, issue 2045). This runs lib.sh's real tree_is on authored folders (no download, nothing built; Linux only:
//! bash, find, sort, sha256sum), and reads the recipes for the order and for the pins: each in pins.sh only.
use regex::Regex;
use repo_checks::{read, root, walk};
use sha2::{Digest, Sha256};
use std::path::{Path, PathBuf};
use std::process::Command;

const TOOLS: &str = "builder/tools";

fn hex(d: impl AsRef<[u8]>) -> String {
    d.as_ref().iter().map(|b| format!("{b:02x}")).collect()
}

fn recipes() -> Vec<String> {
    walk(TOOLS, &[".sh"], &[])
        .into_iter()
        .filter(|p| Regex::new(r"^builder/tools/[^/]+-x64/[^/]+\.sh$").unwrap().is_match(p))
        .collect()
}

fn function(name: &str) -> String {
    let lib = read("builder/tools/lib.sh");
    let start = lib.find(&format!("\n{name}() {{")).unwrap_or_else(|| panic!("lib.sh has no {name}")) + 1;
    let end = start + lib[start..].find("\n}\n").unwrap() + 3;
    lib[start..end].to_owned()
}

/// What tree_is computes, written again here: sha256sum's lines for the files in byte order of their ./names.
fn tree_sha(folder: &Path) -> String {
    let mut names = Vec::new();
    let mut todo = vec![folder.to_path_buf()];
    while let Some(d) = todo.pop() {
        for e in std::fs::read_dir(&d).unwrap().flatten() {
            if e.path().is_dir() {
                todo.push(e.path());
            } else {
                names.push(format!("./{}", e.path().strip_prefix(folder).unwrap().to_string_lossy()));
            }
        }
    }
    names.sort_by(|a, b| a.as_bytes().cmp(b.as_bytes()));
    let mut lines = String::new();
    for n in names {
        lines += &format!("{}  {n}\n", hex(Sha256::digest(std::fs::read(folder.join(&n[2..])).unwrap())));
    }
    hex(Sha256::digest(lines.as_bytes()))
}

struct Tree {
    root: PathBuf,
    tree: PathBuf,
    downloads: PathBuf,
    pin: String,
}

impl Tree {
    fn new(name: &str) -> Option<Tree> {
        if !cfg!(target_os = "linux") {
            eprintln!("skipped: runs the script's bash function with find, sort and sha256sum: checked on Linux");
            return None;
        }
        let root = Path::new(env!("CARGO_TARGET_TMPDIR")).join("tools-pins").join(name);
        let _ = std::fs::remove_dir_all(&root);
        let (tree, downloads) = (root.join("unpacked"), root.join("downloads"));
        std::fs::create_dir_all(tree.join("include/vulkan")).unwrap();
        std::fs::create_dir_all(&downloads).unwrap();
        std::fs::write(tree.join("include/vulkan/vulkan.h"), "authored header\n").unwrap();
        std::fs::write(tree.join("include/a b.h"), "authored header with a space in its name\n").unwrap();
        std::fs::write(tree.join("LICENSE"), "").unwrap();
        std::fs::write(downloads.join("headers.tar.gz"), "authored download").unwrap();
        let pin = tree_sha(&tree);
        Some(Tree { root, tree, downloads, pin })
    }

    fn check(&self, pin: Option<&str>) -> (i32, String) {
        let script = format!(
            "set -euo pipefail\nDL=\"$1\"\n{}\ntree_is \"$2\" \"$3\" headers.tar.gz\necho checked\n",
            function("tree_is")
        );
        let out = Command::new("bash")
            .args(["-c", &script, "bash"])
            .arg(&self.downloads)
            .arg(&self.tree)
            .arg(pin.unwrap_or(&self.pin))
            .output()
            .expect("bash");
        (out.status.code().unwrap_or(-1), String::from_utf8_lossy(&out.stdout).into_owned())
    }

    fn stopped(&self, why: &str) -> String {
        let (code, out) = self.check(None);
        assert_eq!(code, 1, "{why}");
        assert!(out.contains("headers.tar.gz: not the expected files"), "{why}: {out}");
        assert!(!out.contains("checked"), "{why}");
        // (as fetch does for a download that differs: neither it nor what it unpacked to is left for the next run)
        assert!(!self.tree.exists(), "{why}");
        assert!(!self.downloads.join("headers.tar.gz").exists(), "{why}");
        let _ = std::fs::remove_dir_all(&self.root);
        out
    }
}

#[test]
fn the_pinned_files_pass_and_are_kept() {
    let Some(t) = Tree::new("pass") else { return };
    assert_eq!(t.check(None), (0, "checked\n".to_owned()));
    assert!(t.tree.join("include/vulkan/vulkan.h").is_file());
    assert!(t.downloads.join("headers.tar.gz").is_file());
}

#[test]
fn a_changed_byte_stops() {
    let Some(t) = Tree::new("changed") else { return };
    std::fs::write(t.tree.join("include/vulkan/vulkan.h"), "authored header.\n").unwrap();
    let pin = t.pin.clone();
    assert!(t.stopped("a changed file").contains(&format!("expected {pin}")));
}

#[test]
fn an_added_file_stops() {
    let Some(t) = Tree::new("added") else { return };
    std::fs::write(t.tree.join("include/vulkan/extra.h"), "").unwrap();
    t.stopped("an added file");
}

#[test]
fn a_missing_file_stops() {
    let Some(t) = Tree::new("missing") else { return };
    std::fs::remove_file(t.tree.join("LICENSE")).unwrap();
    t.stopped("a missing file");
}

#[test]
fn a_moved_file_stops() {
    let Some(t) = Tree::new("moved") else { return };
    std::fs::rename(t.tree.join("include/a b.h"), t.tree.join("include/vulkan/a b.h")).unwrap();
    t.stopped("the same contents under another name");
}

#[test]
fn a_link_stops_even_with_the_files_unchanged() {
    let Some(t) = Tree::new("link") else { return };
    #[cfg(unix)]
    std::os::unix::fs::symlink("/etc/hostname", t.tree.join("include/link.h")).unwrap();
    assert!(t.stopped("a link beside the pinned files").contains("link.h is not a file"));
}

#[test]
fn the_message_gives_the_new_pin_for_a_version_change() {
    let Some(t) = Tree::new("version") else { return };
    let zeros = "0".repeat(64);
    let (code, out) = t.check(Some(&zeros));
    assert_eq!(code, 1);
    assert!(out.contains(&format!("unpacks to is {}, expected {zeros}", t.pin)), "{out}");
}

#[test]
fn each_tag_archive_is_checked_after_it_is_unpacked_and_before_it_is_used() {
    let ffmpeg = read("builder/tools/linux-x64/ffmpeg.sh");
    let headers_sh = read("builder/tools/linux-x64/headers.sh");
    let at = |text: &str, s: &str| text.find(s).unwrap_or_else(|| panic!("no {s:?}"));
    assert!(
        at(&ffmpeg, "tar -xzf \"$DL/dav1d.tar.gz\"")
            < at(&ffmpeg, "tree_is \"$DEPS/src-dav1d\" \"$DAV1D_TREE\" dav1d.tar.gz")
    );
    assert!(at(&ffmpeg, "tree_is \"$DEPS/src-dav1d\"") < at(&ffmpeg, "meson setup build"));
    let openxr = read("builder/tools/linux-x64/openxr.sh");
    assert!(
        at(&openxr, "tar -xzf \"$DL/openxr-sdk-$OPENXR_VER.tar.gz\"")
            < at(&openxr, "tree_is \"$DEPS/src-openxr\" \"$OPENXR_SDK_TREE\" \"openxr-sdk-$OPENXR_VER.tar.gz\"")
    );
    assert!(at(&openxr, "tree_is \"$DEPS/src-openxr\"") < at(&openxr, "cmake -S"));
    let headers = &headers_sh[at(&headers_sh, "get_headers() {")..at(&headers_sh, "STAGE=")];
    assert!(at(headers, "tar -xzf") < at(headers, "tree_is \"$DEPS/headers/$3/$2\" \"$4\" \"$3-$2.tar.gz\""));
    let calls: Vec<String> = Regex::new(r#"(?m)^get_headers \S+ "\$\w+" \S+(.*)$"#)
        .unwrap()
        .captures_iter(&headers_sh)
        .map(|m| m[1].to_owned())
        .collect();
    assert_eq!(calls.len(), 3);
    let tree = Regex::new(r#"^ "\$\w+_TREE"$"#).unwrap();
    for rest in calls {
        assert!(tree.is_match(&rest), "{rest}");
    }
}

#[test]
fn shaderc_is_the_crate_s() {
    // (the shaderc archive is made from the shaderc-sys Cargo.lock pins, so the library is the one the crate binds)
    let lock = read("Cargo.lock");
    let lock = lock.split("name = \"shaderc-sys\"").nth(1).unwrap().split("[[package]]").next().unwrap();
    let pins = read("builder/tools/pins.sh");
    for (name, key) in [("SHADERC_SYS_VER", "version"), ("SHADERC_SYS_SHA256", "checksum")] {
        let pin = &Regex::new(&format!(r"(?m)^{name}=(\S+)$")).unwrap().captures(&pins).expect(name)[1];
        assert!(lock.contains(&format!("{key} = \"{pin}\"")), "{name}");
    }
}

#[test]
fn every_pin_is_a_sha256() {
    let pins_sh = read("builder/tools/pins.sh");
    let sha = Regex::new(r"^[0-9a-f]{64}$").unwrap();
    let pins: std::collections::BTreeMap<String, String> = Regex::new(r"(?m)^(\w+_TREE)=(\S+)$")
        .unwrap()
        .captures_iter(&pins_sh)
        .map(|m| (m[1].to_owned(), m[2].to_owned()))
        .collect();
    assert_eq!(
        pins.keys().collect::<Vec<_>>(),
        ["DAV1D_TREE", "OPENXR_SDK_TREE", "SPIRV_HEADERS_TREE", "VK_HEADERS_TREE", "VMA_TREE"]
    );
    for (name, value) in &pins {
        assert!(sha.is_match(value), "{name}");
    }
    assert_eq!(pins.values().collect::<std::collections::BTreeSet<_>>().len(), 5);
    for m in Regex::new(r"(?m)^(\w+_SHA256)=(\S+)$").unwrap().captures_iter(&pins_sh) {
        assert!(sha.is_match(&m[2]), "{}", &m[1]);
    }
}

#[test]
fn the_pins_are_pins_sh_s_alone() {
    // (a version or SHA-256 is set in pins.sh only: no recipe, nor lib.sh or make.sh, sets one of its own)
    let names: std::collections::BTreeSet<String> = Regex::new(r"(?m)^([A-Z0-9_]+)=")
        .unwrap()
        .captures_iter(&read("builder/tools/pins.sh"))
        .map(|m| m[1].to_owned())
        .collect();
    assert!(names.contains("LLVM_MINGW_LINUX_SHA256"));
    let set = Regex::new(r"(?m)^\s*([A-Z0-9_]+)=").unwrap();
    let own = Regex::new(r"(?m)^\s*\w+_(VER|SHA256|TREE)=").unwrap();
    let mut files = vec!["builder/tools/lib.sh".to_owned(), "builder/tools/make.sh".to_owned()];
    files.extend(recipes());
    for f in files {
        let text = read(&f);
        let both: Vec<String> =
            set.captures_iter(&text).map(|m| m[1].to_owned()).filter(|n| names.contains(n)).collect();
        assert!(both.is_empty(), "{f}: {both:?}");
        assert!(!own.is_match(&text), "{f}");
    }
}

#[test]
fn every_tool_has_its_recipe() {
    let make = read("builder/tools/make.sh");
    let listed: std::collections::BTreeSet<String> =
        Regex::new(r#"(?m)^ALL="([^"]+)"$"#).unwrap().captures(&make).expect("ALL=")[1]
            .split_whitespace()
            .map(str::to_owned)
            .collect();
    // (an archive of ours is a line of Longshot's store; upstream's need no recipe. The headers are one archive, both
    // systems': linux-x64's recipe)
    let mut ours = std::collections::BTreeSet::new();
    for l in read("tools.lock").lines() {
        let w: Vec<&str> = l.split_whitespace().collect();
        if w.first() == Some(&"tool") && w[8].starts_with("https://git-cdn.magicbean.dev/") {
            ours.insert(format!("{}/{}", w[3], w[1]));
        }
    }
    ours.remove("windows-x64/headers");
    assert_eq!(listed, ours, "make.sh's ALL is tools.lock's archives of ours");
    let (pack, version) = (Regex::new(r"(?m)^PACK=").unwrap(), Regex::new(r"(?m)^VERSION=").unwrap());
    for t in &listed {
        let recipe = read(&format!("{TOOLS}/{t}.sh"));
        assert!(pack.is_match(&recipe), "{t}");
        assert!(version.is_match(&recipe), "{t}");
    }
}

#[test]
fn no_download_is_left_without_a_check() {
    // (every fetch names its SHA-256, or the lines after it check the file or what it unpacks to)
    let cont = Regex::new(r"\\\n\s*").unwrap();
    let fetch = Regex::new(r#"^\s*fetch "https://"#).unwrap();
    let named = Regex::new(r#""\$\w+_SHA256"$"#).unwrap();
    let mut files = vec!["builder/tools/lib.sh".to_owned()];
    files.extend(recipes());
    assert!(root().join(TOOLS).is_dir());
    for f in files {
        let text = cont.replace_all(&read(&f), " ").into_owned();
        let lines: Vec<&str> = text.split('\n').collect();
        for (i, line) in lines.iter().enumerate() {
            if !fetch.is_match(line) {
                continue;
            }
            let following = lines[i + 1..(i + 5).min(lines.len())].join("\n");
            let checked = named.is_match(line) || following.contains("sha256sum -c") || following.contains("tree_is ");
            assert!(checked, "{f} line {}: {}", i + 1, line.trim());
        }
    }
}
