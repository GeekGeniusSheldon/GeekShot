//! Nothing of the mod API's own takes the player to a map (Longshot #3148: dev mode's reload entered through an entrance
//! and started a cutscene): only the world service (a mod's `world.travel`, `world.setAge`) asks game_core::travel's
//! `ask_teleport` or `ask_age`. The crate's unit tests (`tests.rs`) may ask.
use std::path::Path;

fn walk(dir: &Path, out: &mut Vec<std::path::PathBuf>) {
    for e in std::fs::read_dir(dir).unwrap() {
        let p = e.unwrap().path();
        if p.is_dir() {
            walk(&p, out);
        } else if p.extension().is_some_and(|x| x == "rs") && p.file_name().is_some_and(|n| n != "tests.rs") {
            out.push(p);
        }
    }
}

#[test]
fn only_the_world_service_asks_for_a_map_change() {
    let src = Path::new(env!("CARGO_MANIFEST_DIR")).join("src");
    let asks = regex::Regex::new(r"\bask_(teleport|age)\b").unwrap();
    let mut files = Vec::new();
    walk(&src, &mut files);
    let mut asked: Vec<String> = files
        .iter()
        .filter(|p| {
            let text = std::fs::read_to_string(p).unwrap();
            let code = text.lines().map(|l| l.split("//").next().unwrap()).collect::<Vec<_>>().join("\n");
            asks.is_match(&code)
        })
        .map(|p| p.strip_prefix(&src).unwrap().to_string_lossy().replace('\\', "/"))
        .collect();
    asked.sort();
    assert_eq!(asked, ["services/world.rs"], "a map change is asked outside world.travel and world.setAge");
}
