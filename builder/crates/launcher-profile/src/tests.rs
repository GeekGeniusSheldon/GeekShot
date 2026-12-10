use super::*;

/// A scratch folder of the test's own (`<target>/test-scratch/launcher-profile-<name>-<pid>`: on the disk, never the
/// system's temporary folder, which may be memory).
fn scratch(name: &str) -> PathBuf {
    let root = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../..");
    let target = std::env::var_os("CARGO_TARGET_DIR").map_or_else(|| root.join("target"), |t| root.join(t));
    let d = target.join("test-scratch").join(format!("launcher-profile-{name}-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&d);
    std::fs::create_dir_all(&d).unwrap();
    d
}

/// The launcher's own check file's profile (LongshotLauncher's ProfileModelChecks), with a key of the builder's and
/// the Mod API's `"mods"` (a key this crate keeps without reading).
const ANA: &str = r##"{ "v": 1, "name": "Ana", "builder_note": {"kept": [1, 2], "z": 0, "a": 1}, "mods": [ {"id": "local/a", "on": false, "granted": ["network"]}, {"id": "b"} ],
  "upscalers": ["dlss", "xess"], "game": "/games/game.nup", "start_slot": "slot_02" }"##;

#[test]
fn the_known_keys_are_read() {
    let p = Profile::parse(ANA).unwrap();
    assert_eq!(p.name().as_deref(), Some("Ana"));
    assert_eq!(p.game().as_deref(), Some("/games/game.nup"));
    assert_eq!(p.start_slot(), Some(Ok(2)));
    assert_eq!(p.upscalers(), Ok(vec![Upscaler::Dlss, Upscaler::Xess]));
    assert_eq!(p.version(), None, "none: the launcher's default");
    assert_eq!((p.color(), p.last_played(), p.copy_of()), (None, None, None));
}

#[test]
fn a_round_trip_keeps_unknown_keys_and_their_order() {
    let mut p = Profile::parse(ANA).unwrap();
    let out = p.to_text();
    assert_eq!(Profile::parse(&out).unwrap().to_text(), out, "written again: the same");
    let order: Vec<&str> = p.keys().collect();
    assert_eq!(order, ["v", "name", "builder_note", "mods", "upscalers", "game", "start_slot"]);
    assert!(out.contains(r#""builder_note": {"kept": [1, 2], "z": 0, "a": 1}"#), "an unknown value as written: {out}");
    // (what is changed changes in its place; a new key goes last)
    p.set_string("name", Some("Ana B"));
    p.set_string("color", Some("#7CC242"));
    p.set_upscalers(&[Upscaler::Fsr4, Upscaler::Fsr4]);
    let again = Profile::parse(&p.to_text()).unwrap();
    let order: Vec<&str> = again.keys().collect();
    assert_eq!(order, ["v", "name", "builder_note", "mods", "upscalers", "game", "start_slot", "color"]);
    assert_eq!(again.upscaler_names(), ["fsr4"]);
    assert_eq!(again.raw("builder_note").unwrap().get(), r#"{"kept": [1, 2], "z": 0, "a": 1}"#);
    assert_eq!(
        again.raw("mods").unwrap().get(),
        r#"[ {"id": "local/a", "on": false, "granted": ["network"]}, {"id": "b"} ]"#,
        "the Mod API's mods as they were"
    );
    p.set_string("color", None);
    assert!(!p.keys().any(|k| k == "color"));
    // (a key of another's put as its JSON, in its place)
    p.put("mods", serde_json::value::RawValue::from_string("[]".into()).unwrap());
    assert_eq!(p.keys().position(|k| k == "mods"), Some(3));
    assert_eq!(p.raw("mods").unwrap().get(), "[]");
}

#[test]
fn not_a_profile() {
    for (t, want) in [
        ("[]", None),
        ("{\"v\": 1, \"v\": 1}", Some(Error::Twice("v".into()))),
        ("{\"v\": 2}", Some(Error::Newer(2))),
        ("{\"v\": \"1\"}", Some(Error::Shape("\"v\" is not 1".into()))),
    ] {
        let got = Profile::parse(t).unwrap_err();
        if let Some(w) = want {
            assert_eq!(got, w, "{t}");
        } else {
            assert!(matches!(got, Error::Json(_)), "{t}: {got:?}");
        }
    }
    assert!(Profile::parse("\u{feff}{\"v\": 1}").is_ok(), "a byte order mark before it");
    assert!(Profile::parse("{\"name\": \"x\"}").is_ok(), "no \"v\": v1");
    // (a key it does not know is never checked: the Mod API's mods, of whatever shape)
    assert!(Profile::parse("{\"v\": 1, \"mods\": {}}").is_ok());
    assert_eq!(
        Profile::parse("{\"v\": 1, \"upscalers\": [\"dlss\", \"dlss5\"]}").unwrap().upscalers(),
        Err("dlss5".into())
    );
    assert_eq!(Error::Newer(2).to_string(), "it is a newer profile (\"v\": 2) than this one reads");
}

#[test]
fn start_slots() {
    let slot = |v: &str| Profile::parse(&format!("{{\"v\": 1, \"start_slot\": {v}}}")).unwrap().start_slot();
    assert_eq!(slot("\"slot_07\""), Some(Ok(7)));
    assert_eq!(slot("\"SLOT_99\""), Some(Ok(99)));
    assert_eq!(slot("\" slot_05 \""), Some(Ok(5)));
    assert_eq!(slot("\"3\""), Some(Ok(3)));
    assert_eq!(slot("12"), Some(Ok(12)));
    assert_eq!(slot("null"), None);
    assert!(matches!(slot("\"slot_100\""), Some(Err(_))));
    assert!(matches!(slot("\"slot_\""), Some(Err(_))));
    assert!(matches!(slot("-1"), Some(Err(_))));
    assert!(matches!(slot("2.0"), Some(Err(_))));
    assert!(matches!(slot("true"), Some(Err(_))));
    assert_eq!(Profile::new().start_slot(), None);
}

#[test]
fn written_whole_and_read_back() {
    let d = scratch("write");
    let l = Layout::new(&d);
    assert_eq!(l.read(), Err(Error::Missing));
    let mut p = Profile::new();
    p.set_string("name", Some("Default"));
    p.set_string("game", Some("/g/game.nup"));
    p.write(&l.file()).unwrap();
    assert_eq!(l.read().unwrap(), Profile::parse(&p.to_text()).unwrap());
    assert!(!d.join("profile.json.bak").exists(), "the backup taken away once written");
    // (written in place: the same file, which a confined game's grant names, and shorter text cut to its length)
    #[cfg(unix)]
    {
        use std::os::unix::fs::MetadataExt as _;
        let ino = std::fs::metadata(l.file()).unwrap().ino();
        let mut q = p.clone();
        q.set_string("game", None);
        q.write(&l.file()).unwrap();
        assert_eq!(std::fs::metadata(l.file()).unwrap().ino(), ino, "never a file moved over it");
        assert_eq!(l.read().unwrap(), Profile::parse(&q.to_text()).unwrap());
        p.write(&l.file()).unwrap();
    }
    assert_eq!(p.to_text(), "{\n  \"v\": 1,\n  \"name\": \"Default\",\n  \"game\": \"/g/game.nup\"\n}\n");
    std::fs::write(l.file(), vec![b' '; FILE_MAX as usize]).unwrap();
    assert_eq!(l.read(), Err(Error::TooLarge));
    std::fs::remove_dir_all(&d).unwrap();
}

#[test]
fn licences_are_set_in_place_and_keep_what_they_do_not_know() {
    let mut p = Profile::parse(r#"{"v": 1, "licenses": {"acme": "p0", "amd": 3}, "name": "Ana"}"#).unwrap();
    assert_eq!(p.licenses().into_iter().collect::<Vec<_>>(), [("acme".to_string(), "p0".to_string())], "text only");
    p.set_license("nvidia", "pin1");
    p.set_license("nvidia", "pin2");
    let again = Profile::parse(&p.to_text()).unwrap();
    assert_eq!(again.keys().collect::<Vec<_>>(), ["v", "licenses", "name"], "in its place");
    let l = again.licenses();
    assert_eq!((l.get("nvidia").map(String::as_str), l.get("acme").map(String::as_str)), (Some("pin2"), Some("p0")));
    assert!(again.raw("licenses").unwrap().get().contains(r#""amd":3"#), "a value it can't read kept");
    let mut q = Profile::new();
    q.set_license("intel", "x");
    assert_eq!(q.licenses().len(), 1);
}

#[test]
fn the_layout() {
    let l = Layout::new("/p/ana");
    assert!(l.dir().is_absolute());
    assert_eq!(l.file(), l.dir().join("profile.json"));
    assert_eq!(l.settings(), l.dir().join("settings").join("settings.toml"));
    assert_eq!(l.settings_old(), l.dir().join("settings").join("settings.ini"));
    assert_eq!(l.saves(), l.dir().join("saves"));
    assert_eq!(l.mods(), l.dir().join("mods"));
    assert!(Layout::new("rel").dir().is_absolute(), "made whole");
}

/// A file in memory whose writing fails once, after `fail_after` bytes of it.
struct Failing {
    bytes: Vec<u8>,
    at: usize,
    written: usize,
    fail_after: Option<usize>,
}

impl Failing {
    fn new(bytes: &[u8], fail_after: Option<usize>) -> Self {
        Failing { bytes: bytes.to_vec(), at: 0, written: 0, fail_after }
    }
}

impl std::io::Read for Failing {
    fn read(&mut self, buf: &mut [u8]) -> std::io::Result<usize> {
        let n = buf.len().min(self.bytes.len().saturating_sub(self.at));
        buf[..n].copy_from_slice(&self.bytes[self.at..self.at + n]);
        self.at += n;
        Ok(n)
    }
}

impl std::io::Write for Failing {
    fn write(&mut self, buf: &[u8]) -> std::io::Result<usize> {
        if buf.is_empty() {
            return Ok(0);
        }
        if self.fail_after == Some(self.written) {
            self.fail_after = None;
            return Err(std::io::Error::other("the disk is full"));
        }
        if self.at == self.bytes.len() {
            self.bytes.push(buf[0]);
        } else {
            self.bytes[self.at] = buf[0];
        }
        self.at += 1;
        self.written += 1;
        Ok(1)
    }
    fn flush(&mut self) -> std::io::Result<()> {
        Ok(())
    }
}

impl std::io::Seek for Failing {
    fn seek(&mut self, to: std::io::SeekFrom) -> std::io::Result<u64> {
        let std::io::SeekFrom::Start(n) = to else { return Err(std::io::Error::other("only from the start")) };
        self.at = usize::try_from(n).unwrap();
        Ok(n)
    }
}

impl InPlace for Failing {
    fn cut(&mut self, len: u64) -> std::io::Result<()> {
        self.bytes.resize(usize::try_from(len).unwrap(), 0);
        Ok(())
    }
    fn sync(&mut self) -> std::io::Result<()> {
        Ok(())
    }
}

/// A write in place that fails part way leaves the file as it was, never part old and part new; one that lands is
/// the new bytes alone, cut to their length.
#[test]
fn a_write_in_place_that_fails_part_way_puts_back_what_was_there() {
    // (their first bytes differ: part of each shows however soon the write fails)
    let old = b"OLD: the file as it was, its bytes all kept";
    let new = b"new: what was asked to be written, longer than what it was";
    for after in [0, 1, 10, old.len(), new.len() - 1] {
        let mut f = Failing::new(old, Some(after));
        assert!(replace_in_place(&mut f, new).is_err(), "failed after {after} bytes");
        assert_eq!(f.bytes, old, "failed after {after} bytes: as it was");
    }
    let mut f = Failing::new(new, None);
    replace_in_place(&mut f, old).unwrap();
    assert_eq!(f.bytes, old, "the new bytes alone, cut to their length");
    // (a file made for the write: empty again when it fails)
    let mut f = Failing::new(b"", Some(3));
    assert!(replace_in_place(&mut f, new).is_err());
    assert!(f.bytes.is_empty());
}

/// A file on the disk whose cut always fails.
struct CutFails(std::fs::File);

impl std::io::Read for CutFails {
    fn read(&mut self, buf: &mut [u8]) -> std::io::Result<usize> {
        self.0.read(buf)
    }
}

impl std::io::Write for CutFails {
    fn write(&mut self, buf: &[u8]) -> std::io::Result<usize> {
        self.0.write(buf)
    }
    fn flush(&mut self) -> std::io::Result<()> {
        self.0.flush()
    }
}

impl std::io::Seek for CutFails {
    fn seek(&mut self, to: std::io::SeekFrom) -> std::io::Result<u64> {
        self.0.seek(to)
    }
}

impl InPlace for CutFails {
    fn cut(&mut self, _len: u64) -> std::io::Result<()> {
        Err(std::io::Error::other("the cut failed"))
    }
    fn sync(&mut self) -> std::io::Result<()> {
        self.0.sync_all()
    }
}

/// A write in place that fails takes away a file it made (none is left where there was none), and says so when what
/// the file held could not be put back either.
#[test]
fn a_failed_write_in_place_takes_away_the_file_it_made_and_says_when_nothing_was_put_back() {
    let d = scratch("in-place");
    let path = d.join("trust.json");
    let cut_fails = |p: &Path, make: bool| open_in_place(p, make).map(CutFails);
    assert!(write_file_in_place_by(&path, b"{\"mods\": []}", cut_fails).is_err());
    assert!(!path.exists(), "none was there: none left");
    std::fs::write(&path, b"{\"mods\": [1]}").unwrap();
    let e = write_file_in_place_by(&path, b"{\"mods\": [1, 2, 3]}", cut_fails).unwrap_err();
    assert!(e.to_string().contains("could not be put back"), "{e}");
    assert!(path.exists(), "one there before: kept");
    write_file_in_place(&path, b"{}").unwrap();
    assert_eq!(std::fs::read(&path).unwrap(), b"{}");
    std::fs::remove_dir_all(&d).unwrap();
}

/// A write in place asked once its `.bak` is flushed whether to go on (a caller whose deadline may have passed
/// meanwhile, the `.bak`'s flush stalling): told no, it leaves the file as it was and takes the `.bak` away; told yes, it
/// writes as ever.
#[test]
fn a_write_in_place_told_to_stop_after_its_bak_leaves_the_file_as_it_was() {
    let d = scratch("in-place-stop");
    let (path, bak) = (d.join("trust.json"), d.join("trust.json.bak"));
    std::fs::write(&path, b"{\"mods\": [1]}").unwrap();
    let asked = std::cell::Cell::new(false);
    let stop = || {
        assert_eq!(std::fs::read(&bak).unwrap(), b"{}", "asked once the .bak holds the new text");
        asked.set(true);
        false
    };
    assert!(!write_in_place_if(&path, b"{}", &stop).unwrap(), "not written");
    assert!(asked.get());
    assert_eq!(std::fs::read(&path).unwrap(), b"{\"mods\": [1]}", "as it was");
    assert!(!bak.exists(), "the .bak taken away");
    assert!(write_in_place_if(&path, b"{}", &|| true).unwrap());
    assert_eq!(std::fs::read(&path).unwrap(), b"{}");
    assert!(!bak.exists());
    std::fs::remove_dir_all(&d).unwrap();
}

/// A file with more bytes than a copy is kept of is not written: nothing of it changes.
#[test]
fn a_file_too_large_to_keep_a_copy_of_is_not_written() {
    let d = scratch("in-place-large");
    let path = d.join("settings.toml");
    let big = vec![b'#'; usize::try_from(KEPT_MAX).unwrap() + 1];
    std::fs::write(&path, &big).unwrap();
    let e = write_file_in_place(&path, b"x = 1\n").unwrap_err();
    assert_eq!(e.kind(), std::io::ErrorKind::InvalidData, "{e}");
    assert!(std::fs::read(&path).unwrap() == big, "as it was");
    std::fs::remove_dir_all(&d).unwrap();
}

/// A link whose target is not there is written through, its target made, as a write that follows links makes it;
/// the link stays a link, and a failed write takes away the target it made, never the link.
#[cfg(unix)]
#[test]
fn a_link_to_a_missing_file_is_written_through() {
    let d = scratch("in-place-link");
    let (link, target) = (d.join("settings.toml"), d.join("elsewhere.toml"));
    std::os::unix::fs::symlink("elsewhere.toml", &link).unwrap();
    let cut_fails = |p: &Path, make: bool| open_in_place(p, make).map(CutFails);
    assert!(write_file_in_place_by(&link, b"x = 1\n", cut_fails).is_err());
    assert!(!target.exists(), "the target it made taken away");
    assert!(std::fs::symlink_metadata(&link).unwrap().file_type().is_symlink(), "the link kept");
    write_file_in_place(&link, b"x = 1\n").unwrap();
    assert_eq!(std::fs::read(&target).unwrap(), b"x = 1\n");
    assert!(std::fs::symlink_metadata(&link).unwrap().file_type().is_symlink(), "still a link");
    std::fs::remove_dir_all(&d).unwrap();
}
