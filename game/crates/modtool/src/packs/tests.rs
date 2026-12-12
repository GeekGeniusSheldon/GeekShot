use super::*;
use crate::testing::{FakeBuilder, Scratch, toml_of};

fn setup(name: &str) -> (Scratch, FakeBuilder) {
    let s = Scratch::new(name);
    let mut builder = FakeBuilder::new(name);
    s.write("profile/profile.json", r#"{"v":1,"name":"Ordinary","game":"my-copy","version":"v4.3.0","mods":[]}"#);
    builder.profile_dir = Some(s.path().join("profile"));
    builder.output = OutputMode::Json;
    (s, builder)
}
fn run(b: &FakeBuilder, args: &[&str]) -> Value {
    let (r, text) = b.run(args);
    assert!(r.is_ok(), "{args:?}: {text}");
    serde_json::from_str::<Value>(&text).unwrap()["result"].clone()
}

#[test]
fn private_pack_round_trip_and_update_preserve_saves_and_overrides() {
    let (s, mut b) = setup("pack-round-trip");
    let dir = s.path().join("profile");
    let profile = read(&dir.join("profile.json")).unwrap();
    let own = run(&b, &["modpack", "new", "--name", "Race Night"]);
    assert_eq!(own["folder"], "local.race-night");
    let source = resolve(&dir, "local.race-night").unwrap();
    // The builder doing the import is too new for this pack. It can still install it for v4.
    s.write("new/version.json", r#"{"version":"v5.0.0"}"#);
    b.version_dir = Some(s.path().join("new"));
    let mut author = FakeBuilder::new("pack-author");
    author.profile_dir = Some(source.clone());
    author.output = OutputMode::Json;
    s.write("timer/mod.toml",toml_of(r#"{"id":"me/timer","name":"Timer","version":"1.0.0","optionalPermissions":["memory.read"],"dependencies":["longshot < 5.0.0"],"settings":[{"id":"zoom","label":"Zoom","type":"toggle","store":"options"}]}"#));
    run(&author, &["add", s.path().join("timer").to_str().unwrap()]);
    s.write("profile/modpacks/local.race-night/settings/settings.toml", "[\"me/timer\"]\nzoom=true\n");
    let path = s.path().join("race.lsmodpack");
    let filename = path.to_str().unwrap();
    let export = |version: &str| {
        run(
            &b,
            &[
                "modpack",
                "export",
                "local.race-night",
                "--id",
                "me/race",
                "--version",
                version,
                "--out",
                filename,
                "--longshot",
                ">= 4.2.0",
                "--summary",
                "Short summary",
                "--description",
                "Different description",
                "--presets",
            ],
        )
    };
    let sent = export("1.0.0");
    assert_eq!(sent["publishable"], false);
    assert_eq!(run(&b, &["modpack", "check", filename])["presets"]["me/timer"]["zoom"], true);
    assert!(b.run(&["modpack", "check", filename, "--check-index"]).0.is_err());
    assert!(content::archive::Archive::open(&path, None).is_err(), "ordinary packages still forbid nested files");
    let preview = run(&b, &["modpack", "plan", filename]);
    assert_eq!(preview["mods"][0]["optional_permissions"], json!(["memory.read"]));
    assert_eq!(preview["mods"][0]["unsafe"], true);
    assert_eq!(preview["update"], false);
    assert_eq!(preview["added"], json!(["me/timer"]));
    assert!(!dir.join("modpacks/me.race").exists());
    assert!(b.run(&["modpack", "install", filename, "--sha256", "stale"]).0.is_err());
    assert!(!dir.join("modpacks/me.race").exists());
    let first = run(&b, &["modpack", "install", filename]);
    assert_eq!(first["origin"]["sha256"], sent["sha256"]);
    let rows = run(&b, &["modpack", "list"]);
    let row = rows["packs"].as_array().unwrap().iter().find(|row| row["folder"] == "me.race").unwrap();
    assert_eq!(row["summary"], "Short summary");
    assert_eq!(row["description"], "Different description");
    assert_eq!(row["longshot"], ">= 4.2.0");
    assert_eq!(run(&b, &["modpack", "plan", filename])["existing"], json!(["me.race"]));
    let mut player = FakeBuilder::new("pack-player");
    player.profile_dir = Some(dir.join("modpacks/me.race"));
    player.output = OutputMode::Json;
    player.version_dir = b.version_dir.clone();
    assert_eq!(run(&player, &["fits"])["versions"][0]["fits"], false);
    s.write("older/version.json", r#"{"version":"v4.3.0"}"#);
    player.version_dir = Some(s.path().join("older"));
    assert_eq!(run(&player, &["fits"])["versions"][0]["fits"], true);
    let fits = run(&player, &["fits", "--versions", "v4.1.0,v4.2.0,pr-100"]);
    assert_eq!(fits["versions"][0]["fits"], false);
    assert!(fits["versions"][1]["fits"].is_null());
    assert!(!fits["versions"][1]["reason"].as_str().unwrap().is_empty());
    assert!(fits["versions"][2]["reason"].as_str().unwrap().contains("built"));
    assert!(b.run(&["modpack", "install", filename]).0.is_err());
    let pack = resolve(&dir, "me.race").unwrap();
    assert!(!pack.join("trust.json").exists());
    let save = s.write("profile/modpacks/me.race/saves/save/0001/slot_01/progress.sav", "fixture");
    s.write("profile/modpacks/me.race/saves/save/.profiles/test/save-work/0001/slot_01/progress.sav", "pending");
    let settings = s.write("profile/modpacks/me.race/settings/settings.toml", "[\"me/timer\"]\nzoom=false\n");
    profile::edit(&pack, |p| {
        p.entry_mut("me/timer").unwrap().set_on(false);
        p.write_down("system/discord", None, false);
        p.write_down("system/menu", None, true);
        Ok(())
    })
    .unwrap();
    assert_eq!(run(&b, &["modpack", "plan", filename])["update"], false);
    export("1.1.0");
    assert_eq!(run(&b, &["modpack", "plan", filename])["update"], true);
    assert_eq!(run(&b, &["modpack", "plan", filename, "--copy"])["update"], false);
    assert_eq!(run(&b, &["modpack", "install", filename, "--copy"])["folder"], "me.race-2");
    assert_eq!(run(&b, &["modpack", "plan", filename])["update"], false, "multiple copies need an explicit target");
    assert_eq!(run(&b, &["modpack", "plan", filename, "--pack", "me.race"])["update"], true);
    #[cfg(unix)]
    {
        let unsupported = pack.join("link");
        std::os::unix::fs::symlink(&save, &unsupported).unwrap();
        assert!(b.run(&["modpack", "update", filename, "--pack", "me.race"]).0.is_err());
        assert_eq!(metadata(&pack).unwrap()["origin"]["sha256"], sent["sha256"]);
        assert!(settings.is_file());
        fs::remove_file(unsupported).unwrap();
    }
    let update = run(&b, &["modpack", "update", filename, "--pack", "me.race"]);
    assert_eq!(update["mods"][0]["on"], false);
    assert_eq!(update["saves"], 1);
    let updated = Profile::read(&pack).unwrap();
    assert!(!updated.entry("system/discord").unwrap().on());
    assert!(updated.entry("system/menu").unwrap().on());
    let again = s.path().join("again.lsmodpack");
    run(
        &b,
        &["modpack", "export", "me.race", "--id", "me/again", "--version", "1.0.0", "--out", again.to_str().unwrap()],
    );
    let checked = run(&b, &["modpack", "check", again.to_str().unwrap()]);
    assert_eq!(checked["mods"].as_array().unwrap().len(), 1);
    assert_eq!(checked["mods"][0]["id"], "me/timer");
    assert!(settings.is_file());
    let scopes = ["modstore/global", "modstore/profile/default", "saves/modstore/save/0001/slot_01"];
    for scope in scopes {
        s.write(&format!("profile/modpacks/me.race/{scope}/me~timer+settings.json"), "override");
        s.write(&format!("profile/modpacks/me.race/{scope}/me~timer.json"), "data");
    }
    s.write("profile/modpacks/me.race/mods/extra/my-file", "keep my edits");
    profile::edit(&pack, |p| {
        p.remove("me/timer")?;
        Ok(())
    })
    .unwrap();
    s.write(
        "profile/modpacks/me.race/trust.json",
        r#"{"v":1,"mods":[{"id":"me/timer","from":"old","granted":["memory.read"]}]}"#,
    );
    let reset = run(&b, &["modpack", "reset", "me.race"]);
    assert_eq!(
        read(&Path::new(reset["backup"].as_str().unwrap()).join("mods/extra/my-file")).unwrap(),
        b"keep my edits"
    );
    assert!(!pack.join("mods/extra").exists());
    assert!(profile::Trust::read(&pack).unwrap().granted("me/timer", "old").is_empty());
    for scope in scopes {
        assert!(!pack.join(scope).join("me~timer+settings.json").exists());
        assert_eq!(read(&pack.join(scope).join("me~timer.json")).unwrap(), b"data");
    }
    assert_eq!(reset["mods"][0]["on"], true);
    assert!(!settings.exists());
    assert_eq!(read(&save).unwrap(), b"fixture");
    let mut meta = metadata(&pack).unwrap();
    meta["save_names"] = json!({"slot_01":"Practice"});
    write_json(&pack, &meta).unwrap();
    let fresh = run(&b, &["modpack", "duplicate", "me.race", "--name", "Fresh"]);
    assert!(fresh.get("save_names").is_none());
    let copy = run(&b, &["modpack", "duplicate", "me.race", "--name", "Another", "--with-saves"]);
    assert_eq!(copy["saves"], 1);
    assert_eq!(copy["save_names"], meta["save_names"]);
    assert!(b.run(&["modpack", "remove", "../profile", "--yes"]).0.is_err());
    assert!(b.run(&["modpack", "remove", "me.race"]).0.is_err());
    run(&b, &["modpack", "remove", "me.race", "--yes"]);
    assert!(!pack.exists());
    assert_eq!(profile, read(&dir.join("profile.json")).unwrap());
}

#[test]
fn reject_unknown_fields_duplicate_pins_and_unrelated_tables() {
    let manifest = "v=1\nid='me/a'\nname='A'\nversion='1.0.0'\nlongshot='>= 4'\nsummary=''\ndescription=''\n";
    let pin = format!("[[mods]]\nid='me/timer'\nversion='1.0.0'\nsha256='{}'\n", "a".repeat(64));
    for extra in [
        "unknown=1\n",
        "[[mods]]\nid='me/timer'",
        "[trust]",
        &format!("{pin}{pin}"),
        &format!("{pin}repo='https://example.org/index'"),
    ] {
        assert!(Manifest::parse(format!("{manifest}{extra}").as_bytes(), false).is_err(), "{extra}");
    }
    for id in ["system/video", "lines", "not/listed"] {
        assert!(
            Package::check(
                [
                    ("modpack.toml".into(), format!("{manifest}{pin}").into_bytes()),
                    ("settings.toml".into(), format!("[\"{id}\"]\nspeed=1").into_bytes())
                ]
                .into(),
                false
            )
            .is_err()
        );
    }
}

#[test]
fn failed_staging_leaves_no_install_or_partial_update() {
    let (s, _) = setup("pack-atomic");
    let path = s.path().join("profile/modpacks/local.one");
    let fail = |stage: &Path| {
        fs::write(stage.join("profile.json"), "new").unwrap();
        Err(failed("interrupted"))
    };
    assert!(disk::stage(&path, &[], fail).is_err());
    assert!(!path.exists());
    fs::create_dir(&path).unwrap();
    fs::write(path.join("profile.json"), "old").unwrap();
    assert!(disk::stage(&path, &["profile.json"], fail).is_err());
    assert_eq!(read(&path.join("profile.json")).unwrap(), b"old");
    // The first file has already gone live when the second rename finds no parent.
    assert!(
        disk::stage(&path, &["profile.json", "missing/field"], |stage| {
            fs::write(stage.join("profile.json"), "new").unwrap();
            fs::create_dir(stage.join("missing")).unwrap();
            fs::write(stage.join("missing/field"), "data").unwrap();
            Ok(())
        })
        .is_err()
    );
    assert_eq!(read(&path.join("profile.json")).unwrap(), b"old");
}

#[test]
fn signed_pack_index_rejects_a_changed_list_and_unknown_format() {
    let (sk, key) = repo::tests::keys(7);
    let bytes = serde_json::to_vec(&json!({"v":1,"name":"Example","key":key,"packs":[]})).unwrap();
    let sig = repo::tests::sign(&sk, &bytes);
    assert!(catalog::verified(&bytes, &sig, &key).is_ok());
    let bad = serde_json::to_vec(&json!({"v":2,"name":"Example","key":key,"packs":[]})).unwrap();
    assert!(catalog::verified(&bad, &sig, &key).is_err());
    assert!(catalog::verified(&bad, &repo::tests::sign(&sk, &bad), &key).is_err());
}

#[test]
fn version_record_omits_preview_only_services() {
    let (_, b) = setup("pack-features");
    let info = run(&b, &["version-info"]);
    let names = info["features"].as_array().unwrap();
    assert!(info["system_mods"]["system/discord"].is_string());
    assert!(names.iter().any(|f| f == "gfx.world"));
    assert!(!names.iter().any(|f| f == "game.textShown" || f == "camera.override.collide"));
}

#[test]
fn publishing_fields_belong_to_the_export_and_are_checked_before_replacing_a_file() {
    let (s, b) = setup("pack-listing");
    run(&b, &["modpack", "new", "--name", "Draft"]);
    let file = s.path().join("practice.lsmodpack");
    let md = s.write("about.md", "# Practice\n\nTake turns.");
    let args = [
        "modpack",
        "export",
        "local.draft",
        "--name",
        "Practice",
        "--id",
        "me/practice",
        "--version",
        "1.0.0",
        "--description",
        "Take turns",
        "--long-description",
        md.to_str().unwrap(),
        "--out",
        file.to_str().unwrap(),
    ];
    run(&b, &args);
    let row = run(&b, &["modpack", "check", file.to_str().unwrap()]);
    assert_eq!(row["name"], "Practice");
    assert_eq!(row["description"], "Take turns");
    assert_eq!(row["long_description"], "# Practice\n\nTake turns.");
    assert_eq!(run(&b, &["modpack", "list"])["packs"][0]["name"], "Draft");
    let before = read(&file).unwrap();
    for bad in [vec![0xff], vec![b'a'; 65537]] {
        fs::write(&md, bad).unwrap();
        assert!(b.run(&args).0.is_err());
        assert_eq!(read(&file).unwrap(), before);
    }
}

#[test]
fn simultaneous_addition_offers_both_pins_and_switches() {
    let (s, b) = setup("pack-add-both");
    let old = "v=1\nid='me/a'\nname='A'\nversion='1.0.0'\nsummary=''\ndescription=''\nlongshot='>= 1'\n";
    let zip = |manifest: &str| crate::zip::make([("modpack.toml", manifest.as_bytes())].into_iter()).unwrap();
    let path = s.write("one.lsmodpack", zip(old));
    run(&b, &["modpack", "install", path.to_str().unwrap()]);
    let dir = s.path().join("profile/modpacks/me.a");
    s.write("profile/modpacks/me.a/mods/local/mod.toml", "id='me/hud'\nname='Hud'\nversion='2.0.0'\n");
    profile::edit(&dir, |p| p.add("me/hud", &Pin::Manual { path: "mods/local".into() }, true)).unwrap();
    let files = [("mod.toml", b"id='me/hud'\nname='Hud'\nversion='1.0.0'\n".as_slice())];
    let bundle = crate::zip::make(files.into_iter()).unwrap();
    let next = format!(
        "{}[[mods]]\nid='me/hud'\nversion='1.0.0'\non=false\nsha256='{}'\nbundled='mods/hud.lsmod'\n",
        old.replace("1.0.0", "1.1.0"),
        crate::hash::of_files(files)
    );
    let pack = [("modpack.toml", next.as_bytes()), ("mods/hud.lsmod", bundle.as_slice())];
    let path = s.write("two.lsmodpack", crate::zip::make(pack.into_iter()).unwrap());
    let file = path.to_str().unwrap();
    let plan = run(&b, &["modpack", "plan", file]);
    assert_eq!(plan["conflicts"], json!(["me/hud"]));
    assert_eq!(plan["resulting_mods"][0]["on"], false);
    let copy = run(&b, &["modpack", "duplicate", "me.a", "--name", "Use release"]);
    let target = copy["folder"].as_str().unwrap();
    let updated = run(&b, &["modpack", "update", file, "--pack", target]);
    let installed = resolve(&s.path().join("profile"), target).unwrap();
    assert!(installed.join("mods/hud.lsmod").is_file());
    assert!(!installed.join("mods/local").exists(), "the loader would pick this folder over the release");
    assert!(Path::new(updated["backup"].as_str().unwrap()).join("mods/local/mod.toml").is_file());
    // Two independent additions can also have the same filename and switch. The local
    // hash still differs. Keeping that file must not write the release's bytes over it.
    let copy = run(&b, &["modpack", "duplicate", "me.a", "--name", "Same name"]);
    let target = copy["folder"].as_str().unwrap();
    let same = resolve(&s.path().join("profile"), target).unwrap();
    let local =
        crate::zip::make([("mod.toml", read(&same.join("mods/local/mod.toml")).unwrap().as_slice())].into_iter())
            .unwrap();
    fs::rename(same.join("mods/local"), same.join("original")).unwrap();
    let path = same.join("mods/hud.lsmod");
    fs::write(&path, &local).unwrap();
    profile::edit(&same, |p| {
        let entry = p.entry_mut("me/hud").unwrap();
        entry.set_pin(&Pin::Manual { path: "mods/hud.lsmod".into() });
        entry.set_on(false);
        Ok(())
    })
    .unwrap();
    let plan = run(&b, &["modpack", "plan", file, "--pack", target]);
    assert_eq!(plan["conflicts"], json!(["me/hud"]));
    run(&b, &["modpack", "update", file, "--pack", target, "--keep", "me/hud"]);
    assert_eq!(read(&path).unwrap(), local);
    assert_eq!(read(&same.join("release/mods/hud.lsmod")).unwrap(), bundle);
    let kept = run(&b, &["modpack", "update", file, "--pack", "me.a", "--keep", "me/hud"]);
    assert_eq!(kept["mods"][0], json!({"id":"me/hud","on":true,"path":"mods/local"}));
    // The next release reuses its old bundle name but changes the content.
    // The player still points at a completely different local folder.
    let revised = [("mod.toml", b"id='me/hud'\nname='New Hud'\nversion='1.0.0'\n".as_slice())];
    let newer = next.replace("1.1.0", "1.2.0").replace(&crate::hash::of_files(files), &crate::hash::of_files(revised));
    let data = crate::zip::make(revised.into_iter()).unwrap();
    let pack = [("modpack.toml", newer.as_bytes()), ("mods/hud.lsmod", data.as_slice())];
    let path = s.write("three.lsmodpack", crate::zip::make(pack.into_iter()).unwrap());
    let file = path.to_str().unwrap();
    let plan = run(&b, &["modpack", "plan", file, "--pack", "me.a"]);
    assert_eq!(plan["conflicts"], json!(["me/hud"]));
    let copy = run(&b, &["modpack", "duplicate", "me.a", "--name", "Hold"]);
    let held = run(&b, &["modpack", "update", file, "--pack", copy["folder"].as_str().unwrap(), "--keep", "me/hud"]);
    assert_eq!(held["mods"][0]["path"], "mods/local");
    let replaced = run(&b, &["modpack", "update", file, "--pack", "me.a"]);
    assert_eq!(replaced["mods"][0]["path"], "mods/hud.lsmod");
    assert!(Path::new(replaced["backup"].as_str().unwrap()).join("mods/local/mod.toml").is_file());
}

fn offered_pin(version: &str, key: &str) -> String {
    format!(
        "v=1\nid='me/a'\nname='A'\nversion='{version}'\nsummary=''\ndescription=''\nlongshot='>= 1'\n\
         [[mods]]\nid='me/hud'\nversion='{version}'\nsha256='{}'\nrepo='https://site.example/longshot-repo.json'\nkey='{key}'\n",
        "a".repeat(64)
    )
}

#[test]
fn a_declined_source_does_not_remove_a_kept_local_pin() {
    let (s, b) = setup("pack-declined");
    let (_, key) = repo::tests::keys(3);
    let file = |version| {
        let manifest = offered_pin(version, &key);
        s.write("file.lsmodpack", crate::zip::make([("modpack.toml", manifest.as_bytes())].into_iter()).unwrap())
    };
    run(&b, &["modpack", "install", file("1.0.0").to_str().unwrap()]);
    let dir = s.path().join("profile/modpacks/me.a");
    s.write("profile/modpacks/me.a/mods/local/mod.toml", "id='me/hud'\nname='Hud'\nversion='3.0.0'\n");
    profile::edit(&dir, |p| p.add("me/hud", &Pin::Manual { path: "mods/local".into() }, true)).unwrap();
    let path = file("2.0.0");
    let path = path.to_str().unwrap();
    let ordinary = run(&b, &["modpack", "plan", path]);
    assert_eq!(ordinary["missing"], json!(["me/hud"]));
    let plan = run(&b, &["modpack", "plan", path, "--keep", "me/hud"]);
    assert_eq!(plan["removed"], json!([]));
    assert_eq!(plan["missing"], json!([]));
    let result = run(&b, &["modpack", "update", path, "--keep", "me/hud"]);
    assert_eq!(result["mods"][0]["path"], "mods/local");
    assert_eq!(result["missing"], json!([]));
}

#[test]
fn adding_and_removing_a_bundled_sites_file_requires_a_build() {
    let (s, b) = setup("pack-sites");
    let files =
        [("mod.toml", b"id='me/hud'\nname='Hud'\nversion='1.0.0'\n".as_slice()), ("sites.toml", b"x = 1\n".as_slice())];
    let bundle = crate::zip::make(files.into_iter()).unwrap();
    let header = "v=1\nid='me/a'\nname='A'\nversion='1.0.0'\nsummary=''\ndescription=''\nlongshot='>= 1'\n";
    let manifest = format!(
        "{header}[[mods]]\nid='me/hud'\nversion='1.0.0'\nsha256='{}'\nbundled='mods/hud.lsmod'\n",
        crate::hash::of_files(files)
    );
    let pack = [("modpack.toml", manifest.as_bytes()), ("mods/hud.lsmod", bundle.as_slice())];
    let path = s.write("one.lsmodpack", crate::zip::make(pack.into_iter()).unwrap());
    let plan = run(&b, &["modpack", "plan", path.to_str().unwrap()]);
    assert_eq!(plan["mods"][0]["code"], true);
    assert_eq!(plan["mods"][0]["code_changed"], true);
    assert_eq!(plan["rebuild"], true);
    run(&b, &["modpack", "install", path.to_str().unwrap()]);
    // Keeping the package filename but removing its code is a build change too.
    let plain = crate::zip::make([files[0]].into_iter()).unwrap();
    let updated = manifest
        .replacen("1.0.0", "2.0.0", 1)
        .replace(&crate::hash::of_files(files), &crate::hash::of_files([files[0]]));
    let pack = [("modpack.toml", updated.as_bytes()), ("mods/hud.lsmod", plain.as_slice())];
    let path = s.write("plain.lsmodpack", crate::zip::make(pack.into_iter()).unwrap());
    let plan = run(&b, &["modpack", "plan", path.to_str().unwrap()]);
    assert_eq!(plan["mods"][0]["code"], false);
    assert_eq!(plan["rebuild"], true);
    let next = header.replace("1.0.0", "2.0.0");
    let path = s.write("two.lsmodpack", crate::zip::make([("modpack.toml", next.as_bytes())].into_iter()).unwrap());
    assert_eq!(run(&b, &["modpack", "plan", path.to_str().unwrap()])["rebuild"], true);
}

fn accepted_source(b: &FakeBuilder, key: &str) -> sources::Source {
    let source = sources::Source {
        url: "https://site.example/longshot-repo.json".into(),
        key: Some(key.into()),
        name: "Example".into(),
        kind: sources::Kind::Repo,
        path: None,
        follow_branch: false,
        fetched: None,
        error: None,
    };
    sources::Place::new(b.cache.path()).write(&sources::SourcesFile { v: 1, sources: vec![source.clone()] }).unwrap();
    source
}

#[test]
fn a_listing_without_the_mod_files_cannot_rule_out_hook_sites() {
    let (s, b) = setup("pack-sites-unknown");
    let (_, key) = repo::tests::keys(3);
    let source = accepted_source(&b, &key);
    let mut listing = sources::Listing::default();
    listing.mods.push(repo::RepoMod {
        id: "me/hud".into(),
        releases: vec![repo::Release { version: "1.0.0".into(), sha256: "a".repeat(64), ..Default::default() }],
        ..Default::default()
    });
    sources::Place::new(b.cache.path()).write_listing(&source, &listing).unwrap();
    let manifest = offered_pin("1.0.0", &key);
    let path = s.write("one.lsmodpack", crate::zip::make([("modpack.toml", manifest.as_bytes())].into_iter()).unwrap());
    net::with_test(std::rc::Rc::new(net::FakeNet::default()), || {
        let plan = run(&b, &["modpack", "plan", path.to_str().unwrap()]);
        assert_eq!(plan["mods"][0]["code_unknown"], true);
    });
}

#[test]
fn failed_refresh_keeps_local_packs_and_the_verified_catalogue() {
    let (_s, b) = setup("pack-refresh");
    let (sk, key) = repo::tests::keys(3);
    let source = accepted_source(&b, &key);
    let net = std::rc::Rc::new(net::FakeNet::default());
    let url = "https://site.example/longshot-packs.json";
    let sig = format!("{url}.sig");
    let bytes = serde_json::to_vec(&json!({"v":1,"name":"Example","key":key,"packs":[]})).unwrap();
    net.serve(&sig, repo::tests::sign(&sk, &bytes));
    net.serve(url, bytes);
    net::with_test(net.clone(), || {
        run(&b, &["modpack", "new", "--name", "Practice"]);
        run(&b, &["modpack", "list", "--refresh"]);
        let cache = sources::Place::new(b.cache.path()).dir_of(&source).join("packs.cache");
        let before = read(&cache).unwrap();
        net.serve(&sig, b"bad signature".to_vec());
        let (r, text) = b.run(&["modpack", "list", "--refresh"]);
        assert!(r.is_ok(), "{text}");
        let doc: Value = serde_json::from_str(&text).unwrap();
        assert_eq!(doc["result"]["packs"][0]["name"], "Practice");
        assert!(!doc["notes"].as_array().unwrap().is_empty());
        assert_eq!(read(&cache).unwrap(), before);
    });
}

#[test]
fn pack_dependencies_on_system_mods_follow_the_target_build() {
    let (s, b) = setup("pack-systems");
    run(&b, &["modpack", "new", "--name", "System"]);
    let mut player = FakeBuilder::new("pack-system-player");
    player.profile_dir = Some(s.path().join("profile/modpacks/local.system"));
    player.output = OutputMode::Json;
    s.write(
        "tool/mod.toml",
        toml_of(r#"{"id":"me/tool","name":"Tool","version":"1.0.0","dependencies":["system/discord >= 0.1.0"]}"#),
    );
    run(&player, &["add", s.path().join("tool").to_str().unwrap()]);
    let file = s.path().join("system.lsmodpack");
    run(
        &b,
        &[
            "modpack",
            "export",
            "local.system",
            "--id",
            "me/system",
            "--version",
            "1.0.0",
            "--out",
            file.to_str().unwrap(),
        ],
    );
    assert_eq!(run(&player, &["fits"])["versions"][0]["fits"], true);
    let mut info = run(&b, &["version-info", "--version", "v5.0.0"]);
    info["system_mods"] = json!({"system/discord":"0.0.1"});
    let path = s.write("report.json", info.to_string());
    let row = &run(&player, &["fits", "--version-info", path.to_str().unwrap()])["versions"][0];
    assert_eq!(row["fits"], false);
    assert!(row["reason"].as_str().unwrap().contains("system/discord"));
    info.as_object_mut().unwrap().remove("system_mods");
    s.write("report.json", info.to_string());
    assert!(run(&player, &["fits", "--version-info", path.to_str().unwrap()])["versions"][0]["fits"].is_null());
    let file = player.profile_dir.as_ref().unwrap().join("profile.json");
    let mut profile: Value = serde_json::from_slice(&read(&file).unwrap()).unwrap();
    profile["mods"].as_array_mut().unwrap().push(json!({"id":"system/discord","on":false}));
    fs::write(&file, profile.to_string()).unwrap();
    assert_eq!(run(&player, &["fits"])["versions"][0]["fits"], false);
}

#[test]
fn pack_preparation_holds_a_build_without_switching_the_selected_version() {
    let (s, b) = setup("pack-prepare");
    run(&b, &["modpack", "new", "--name", "Practice"]);
    let pack = s.path().join("profile/modpacks/local.practice");
    let version = s.path().join("versions/new");
    remember(&pack, &version, "default", false).unwrap();
    let meta = metadata(&pack).unwrap();
    assert_eq!(meta["build"]["version"], "new");
    assert_eq!(meta["version"], "v4.3.0");
    assert!(meta["played"].is_null());
    remember(&pack, &version, "default", true).unwrap();
    assert_eq!(metadata(&pack).unwrap()["version"], "new");
}

#[test]
fn removed_packs_cannot_be_recreated_by_stale_edits() {
    let (s, b) = setup("pack-edit-lock");
    run(&b, &["modpack", "new", "--name", "Temporary"]);
    let dir = s.path().join("profile/modpacks/local.temporary");
    let save = disk::saves_lock(&dir).unwrap();
    assert!(b.run(&["modpack", "remove", "local.temporary", "--yes"]).0.is_err());
    assert!(dir.join("modpack.json").is_file());
    drop(save);
    let held = profile::edit_lock(&dir).unwrap();
    assert!(b.run(&["modpack", "remove", "local.temporary", "--yes"]).0.is_err());
    drop(held);
    run(&b, &["modpack", "remove", "local.temporary", "--yes"]);
    assert!(profile::edit_lock(&dir).is_err());
    // (a command that found the pack before its removal and takes its saves after: refused, the folder not made again)
    assert!(disk::saves_lock(&dir).is_err());
    assert!(!dir.exists());
}
