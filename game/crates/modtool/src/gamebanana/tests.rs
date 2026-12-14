//! GameBanana's API read on the fake network: the orders and the addresses each asks for, a page of the browse list
//! and of a search (mature mods, other games' mods, the files' choice), a mod's page, its pictures, and its HTML made
//! into plain text.

use serde_json::{Value, json};

use super::*;
use crate::net::FakeNet;

/// A mod as the feed lists it.
pub(crate) fn submission(id: u64, name: &str) -> Value {
    json!({"_idRow": id, "_sName": name, "_sModelName": "Mod", "_aGame": {"_idRow": GAME_ID},
           "_aSubmitter": {"_sName": "mooki"}, "_sVersion": "1.0",
           "_aPreviewMedia": {"_aImages": [{"_sBaseUrl": "https://images.gamebanana.com/img/ss/mods",
                                            "_sFile220": format!("{id}.jpg")}]}})
}

/// A mod's page, with `files` (each `(id, name, archived)`).
pub(crate) fn profile_page(id: u64, name: &str, files: &[(u64, &str, bool)]) -> Value {
    json!({"_idRow": id, "_sName": name, "_aGame": {"_idRow": GAME_ID}, "_aSubmitter": {"_sName": "mooki"},
           "_sVersion": "2.0", "_aCategory": {"_sName": "Gameplay"},
           "_sText": "<p>A <b>mod</b> &amp; more.</p><script>no</script>", "_sLicense": "Ask first.",
           "_aFiles": files.iter().map(|(f, n, a)| json!({"_idRow": f, "_sFile": n, "_nFilesize": 10,
                                                           "_sVersion": "2.0", "_bIsArchived": a})).collect::<Vec<_>>()})
}

/// `net` serving the mod `id`'s page.
pub(crate) fn serve_page(net: &FakeNet, page: &Value) {
    let id = page["_idRow"].as_u64().expect("an id");
    net.serve(&format!("https://gamebanana.com/apiv11/Mod/{id}/ProfilePage"), page.to_string());
}

#[test]
fn each_order_asks_for_its_own_and_moves_to_an_option_of_its_list() {
    let feed = browse_url("", Sort::Default, 2);
    assert!(feed.starts_with("https://gamebanana.com/apiv11/Game/26242/Subfeed?"), "{feed}");
    assert!(!feed.contains("_sSort") && feed.contains("_nPage=2"), "{feed}");
    for (sort, order) in [
        (Sort::MostDownloaded, "Generic_MostDownloaded"),
        (Sort::MostLiked, "Generic_MostLiked"),
        (Sort::Newest, "Generic_Newest"),
        (Sort::Updated, "Generic_LatestUpdated"),
    ] {
        let u = browse_url("", sort, 1);
        assert!(u.starts_with("https://gamebanana.com/apiv11/Mod/Index?"), "{u}");
        assert!(u.contains("_aFilters%5BGeneric_Game%5D=26242") && u.contains(&format!("_sSort={order}")), "{u}");
    }
    for (sort, order) in
        [(Sort::Default, "best_match"), (Sort::Popular, "popularity"), (Sort::Newest, "date"), (Sort::Updated, "udate")]
    {
        let u = browse_url("hero & sword", sort, 1);
        assert!(u.starts_with("https://gamebanana.com/apiv11/Util/Search/Results?"), "{u}");
        assert!(u.contains(&format!("_sOrder={order}")) && u.contains("_sSearchString=hero%20%26%20sword"), "{u}");
    }
    for searching in [false, true] {
        for s in [Sort::Default, Sort::MostDownloaded, Sort::MostLiked, Sort::Popular, Sort::Newest, Sort::Updated] {
            assert!(Sort::options(searching).contains(&s.fitted(searching)));
            assert_eq!(Sort::parse(s.name()), Some(s));
        }
    }
    assert_eq!(Sort::MostLiked.fitted(true), Sort::Popular);
    assert_eq!(Sort::Popular.fitted(false), Sort::MostDownloaded);
    assert_eq!(Sort::parse("best"), None);
}

#[test]
fn the_browse_list_leaves_mature_and_other_games_mods_out_and_a_search_flags_them() {
    let net = FakeNet::default();
    let mut mature = submission(3, "Grown up");
    mature["_bHasContentRatings"] = true.into();
    let mut other = submission(4, "Another game's");
    other["_aGame"]["_idRow"] = 1.into();
    let feed = json!({"_aRecords": [submission(1, "Hud"), submission(2, "Sword"), mature, other],
                      "_aMetadata": {"_bIsComplete": false}});
    net.serve(&browse_url("", Sort::Default, 1), feed.to_string());
    net.serve(&browse_url("hud", Sort::Default, 1), feed.to_string());
    net.serve(
        &files_url(&[1, 2]),
        json!([
            {"Url().sProfileUrl()": "https://gamebanana.com/mods/1",
             "Files().aFiles()": {"7": {"_idRow": 7, "_sFile": "hud.zip", "_nFilesize": 9},
                                  "8": {"_idRow": 8, "_sFile": "old.zip", "_bIsArchived": true}}},
            {"Url().sProfileUrl()": "https://gamebanana.com/mods/2",
             "Files().aFiles()": [{"_idRow": 9, "_sFile": "a.rar"}, {"_idRow": 10, "_sFile": "b.7z"}]},
        ])
        .to_string(),
    );
    let r = search(&net, "", Sort::Default, 0, &Watch::none()).expect("a page");
    let ids: Vec<u64> = r["mods"].as_array().unwrap().iter().map(|m| m["mod"].as_u64().unwrap()).collect();
    assert_eq!(ids, [1, 2], "{r}");
    assert_eq!(r["page"], 1);
    assert_eq!(r["has_next"], true);
    assert_eq!(r["mods"][0]["install"], "single");
    assert_eq!(r["mods"][1]["install"], "multiple");
    assert_eq!(r["mods"][0]["preview"], "https://images.gamebanana.com/img/ss/mods/1.jpg");
    assert_eq!(r["mods"][0]["page"], "https://gamebanana.com/mods/1");
    // (a search finds the mature mod and says so; another game's never)
    net.serve(&files_url(&[1, 2, 3]), "[]");
    let r = search(&net, "hud", Sort::Default, 1, &Watch::none()).expect("a page");
    let found: Vec<(u64, bool)> =
        r["mods"].as_array().unwrap().iter().map(|m| (m["mod"].as_u64().unwrap(), m["mature"] == true)).collect();
    assert_eq!(found, [(1, false), (2, false), (3, true)]);
    assert_eq!(r["mods"][0]["install"], "unknown", "the files' request said nothing of it");
    // (a search with no match is an empty answer)
    net.serve(&browse_url("nothing", Sort::Default, 1), "");
    let r = search(&net, "nothing", Sort::Default, 1, &Watch::none()).expect("a page");
    assert_eq!(r["mods"], json!([]));
    assert_eq!(r["has_next"], false);
    // (cancelled while the files are asked for: the search is cancelled, not a page of unknown choices)
    let asked = std::cell::Cell::new(0);
    let cancelled = || {
        asked.set(asked.get() + 1);
        asked.get() > 1
    };
    let watch = Watch { cancelled: &cancelled, progress: &|_, _| {} };
    assert_eq!(search(&net, "", Sort::Default, 1, &watch).map_err(|e| e.code), Err("cancelled".into()));
}

#[test]
fn a_mods_files_choice_counts_its_current_files_of_a_name_a_mod_has() {
    let choice = |files: Value| {
        serde_json::from_value::<FileListing>(
            json!({"Url().sProfileUrl()": "https://gamebanana.com/mods/5", "Files().aFiles()": files}),
        )
        .ok()?
        .choice()
    };
    assert_eq!(choice(json!([])), Some((5, "none")));
    assert_eq!(choice(json!([{"_idRow": 1, "_sFile": "a.tar"}])), Some((5, "unsupported")));
    for name in ["a.zip", "a.RAR", "a.7z", "a.lsmod"] {
        assert_eq!(choice(json!([{"_idRow": 1, "_sFile": name, "_nFilesize": null}])), Some((5, "single")), "{name}");
    }
    assert_eq!(
        choice(json!([{"_idRow": 1, "_sFile": "a.zip"}, {"_idRow": 2, "_sFile": "b.zip", "_bIsArchived": true}])),
        Some((5, "single"))
    );
    let elsewhere = serde_json::from_value::<FileListing>(
        json!({"Url().sProfileUrl()": "https://example.com/mods/5", "Files().aFiles()": []}),
    )
    .unwrap();
    assert_eq!(elsewhere.choice(), None);
    assert!(!installable("../a.zip") && !installable(".zip") && !installable("a"));
}

#[test]
fn a_mods_page_is_read_as_plain_text_with_its_current_files_and_pictures() {
    let net = FakeNet::default();
    let mut page = profile_page(
        5,
        "Hud\u{202E}",
        &[(7, "hud.zip", false), (8, "old.zip", true), (9, "\u{202E}piz.\u{1b}[2Jx\nexe.zip", false)],
    );
    page["_aPreviewMedia"] = json!({"_aImages": [
        {"_sBaseUrl": "https://images.gamebanana.com/img/ss/mods", "_sFile530": "big.jpg", "_sFile220": "s.jpg"},
        {"_sBaseUrl": "https://evil.example/img/ss/mods", "_sFile": "a.jpg"},
        {"_sBaseUrl": "https://images.gamebanana.com/img/../x", "_sFile": "a.jpg"},
        {"_sBaseUrl": "https://images.gamebanana.com/img/ss", "_sFile": "../escape.jpg"},
    ]});
    serve_page(&net, &page);
    let d = details(&net, 5, &Watch::none()).expect("its page");
    assert_eq!(d.name, "Hud");
    assert_eq!(d.description, "A mod & more.");
    assert_eq!(d.pictures, ["https://images.gamebanana.com/img/ss/mods/big.jpg"]);
    assert_eq!(d.file(7).expect("current").name, "hud.zip");
    assert_eq!(d.file(8).map_err(|e| e.code), Err("not_found".into()), "archived");
    assert_eq!(d.file(10).map_err(|e| e.code), Err("not_found".into()), "gone");
    // (a file's name shown with no control or direction character)
    assert_eq!(d.file(9).expect("current").name, "piz.[2Jx exe.zip");
    let v = d.json();
    assert_eq!(v["files"].as_array().unwrap().len(), 2, "{v}");
    assert_eq!(v["files"][0]["url"], "https://gamebanana.com/dl/7");
    // (another game's mod, or one GameBanana does not have)
    let mut other = profile_page(6, "Other", &[]);
    other["_aGame"]["_idRow"] = 1.into();
    serve_page(&net, &other);
    assert_eq!(details(&net, 6, &Watch::none()).map_err(|e| e.code), Err("not_found".into()));
    assert_eq!(details(&net, 9, &Watch::none()).map_err(|e| e.code), Err("network".into()));
    // (an answer that does not parse is no network trouble: `failed`, which trying again does not mend)
    net.serve("https://gamebanana.com/apiv11/Mod/12/ProfilePage", "{\"_idRow\": ".to_owned());
    assert_eq!(details(&net, 12, &Watch::none()).map_err(|e| e.code), Err("failed".into()));
}

#[test]
fn html_is_plain_text_in_paragraphs() {
    assert_eq!(
        plain_text(
            "<h2>Changes</h2>\n<p>New <b>models</b> &amp; textures.<br>Choose a version.</p><script>hidden</script>"
        ),
        "Changes\n\nNew models & textures.\n\nChoose a version."
    );
    assert_eq!(plain_text("a &#233;&#x41; &unknown; b <style>x</style>c"), "a éA &unknown; b c");
    // (an entity's name is looked for in its first bytes only)
    assert_eq!(plain_text("&amp;&verylongentityname; &amp"), "&&verylongentityname; &amp");
    let many = "& ".repeat(100_000);
    assert!(plain_text(&many).starts_with("& & &"));
    assert_eq!(plain_text("unclosed <b"), "unclosed");
}

#[test]
fn the_switch_is_off_until_turned_on() {
    let dir = crate::testing::Scratch::new("gamebanana-switch");
    let s = Switch::of(dir.path());
    assert!(!s.on());
    assert_eq!(s.require().map_err(|e| e.code), Err("gamebanana_off".into()));
    s.set(true).expect("on");
    assert!(Switch::of(dir.path()).on());
    s.set(false).expect("off");
    assert!(!s.on());
    std::fs::write(dir.path().join("mods/gamebanana.json"), "{\"v\": 2, \"on\": true}").unwrap();
    assert!(!s.on(), "a file of another format is off");
}

#[test]
fn an_upload_name_drops_gamebananas_suffix_and_extension() {
    for (name, kept) in [
        ("hero_manual_guarding_lb_35db6.zip", "hero_manual_guarding_lb"),
        ("hero_manual_guarding_76439.zip", "hero_manual_guarding"),
        ("hero_sword_deflecting_rb_69442.zip", "hero_sword_deflecting_rb"),
        ("Better_Sprint_A0B1C.7z", "better_sprint"),
        ("hud_v2.zip", "hud_v2"),
        ("hud_1234.zip", "hud_1234"),
        ("hud_12345x.zip", "hud_12345x"),
        ("_35db6.zip", "_35db6"),
        ("plain", "plain"),
    ] {
        assert_eq!(upload_name(name), kept, "{name}");
    }
}

#[test]
fn a_name_is_shown_with_its_hidden_characters_escaped() {
    assert_eq!(shown("hud\u{202E}piz.exe"), "hud\\u{202e}piz.exe");
    assert_eq!(shown("a\u{1b}[2Jb\u{061C}c\u{00AD}"), "a\\u{1b}[2Jb\\u{61c}c\\u{ad}");
    assert_eq!(shown("Hud – 2.zip"), "Hud – 2.zip");
}
