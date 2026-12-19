//! `longshot/map` over a stand-in map, game-free: the layers checked, kept and handed over once a frame, the
//! overrides behind their claim, a target each mod's own view of it.

use std::sync::{Mutex, PoisonError};

use serde_json::json;

use super::*;
use crate::call::{CallCx, ModId};
use crate::disk::MemDisk;
use crate::manifest::Reader;
use crate::services::host::{Drawn, Hosts};
use crate::services::together::tests::{Host, manifest};

/// What the stand-in was given and answers.
#[derive(Default)]
struct Seen {
    layers: BTreeMap<(u32, String), Vec<gm::Marker>>,
    overrides: (Vec<gm::Override>, bool),
    cursor: Vec<(u32, bool, bool)>,
    target: Option<gm::Target>,
    /// The game's icons of every page.
    icons: Vec<gm::GameIcon>,
    /// `set_layer` refuses while set.
    refuse: bool,
    /// `set_marker_room` and `set_consumers` as told, in order.
    room: Vec<bool>,
    consumers: Vec<bool>,
    /// The screens asked of it.
    screens: usize,
    /// The batches handed over: how many, and the page room enforced on their result (0: none).
    batches: usize,
    room_per_page: usize,
    /// The pages' frames given it (`None`: read, no frame).
    frames: BTreeMap<String, Option<gm::PageFrame>>,
    /// The PNGs' pictures handed it (`true`) and let go, by key, in order.
    pictures: Vec<(u64, bool)>,
    /// The pictures put to rest, by key, in order.
    rested: Vec<u64>,
}

#[derive(Default)]
struct Stand(Mutex<Seen>);

impl Stand {
    fn seen(&self) -> std::sync::MutexGuard<'_, Seen> {
        self.0.lock().unwrap_or_else(PoisonError::into_inner)
    }
}

impl MapGame for Stand {
    fn available(&self) -> bool {
        true
    }
    fn screen(&self, kind: GKind) -> Option<gm::Screen> {
        self.seen().screens += 1;
        Some(gm::Screen {
            kind,
            page: "Field".into(),
            floor: None,
            view: gm::MapView::Area,
            open: kind == GKind::Pause,
        })
    }
    fn take_changes(&self) -> Vec<gm::ScreenChange> {
        Vec::new()
    }
    fn page_at(&self, pos: [f32; 3], map: Option<&str>) -> Option<(String, Option<i32>)> {
        // (as the game's: a page with a frame holds the points within it, its floor by height; one without, any)
        let Some(m) = map else { return Some(("Field".into(), None)) };
        match self.seen().frames.get(m) {
            Some(Some(f)) => {
                let within = |v: f32, r: [f32; 2]| v >= r[0].min(r[1]) && v <= r[0].max(r[1]);
                (within(pos[0], f.x) && within(pos[2], f.z)).then(|| {
                    let floor = f.floors.iter().filter(|fl| fl.1 <= pos[1]).max_by(|a, b| a.1.total_cmp(&b.1));
                    (m.to_owned(), floor.map(|fl| fl.0))
                })
            }
            _ => Some((m.to_owned(), None)),
        }
    }
    fn set_page_frame(&self, page: &str, frame: Option<gm::PageFrame>) {
        self.seen().frames.insert(page.to_owned(), frame);
    }
    fn world_to_page(&self, page: &str, pos: [f32; 3]) -> Option<[f32; 2]> {
        (page == "Field").then_some([pos[0], pos[2]])
    }
    fn set_layer(&self, key: &LayerKey, markers: Vec<gm::Marker>) -> Result<(), &'static str> {
        if self.seen().refuse {
            return Err("no room");
        }
        self.seen().layers.insert((key.owner, key.name.clone()), markers);
        Ok(())
    }
    fn remove_layer(&self, key: &LayerKey) {
        self.seen().layers.remove(&(key.owner, key.name.clone()));
    }
    fn remove_owner(&self, owner: u32) {
        self.seen().layers.retain(|k, _| k.0 != owner);
    }
    fn game_icons(&self, _page: &str) -> Vec<gm::GameIcon> {
        self.seen().icons.clone()
    }
    fn set_overrides(&self, overrides: Vec<gm::Override>, totals: bool) {
        self.seen().overrides = (overrides, totals);
    }
    fn to_screen(&self, _kind: GKind, spot: &Spot) -> Option<[f32; 2]> {
        Some([spot.xz[0] * 2.0, spot.xz[1] * 2.0])
    }
    fn point_under(&self, point: [f32; 2]) -> Option<Spot> {
        Some(Spot { page: "Field".into(), xz: [point[0] / 2.0, point[1] / 2.0], floor: None })
    }
    fn target_at(&self, _point: [f32; 2], _radius: f32) -> Option<gm::Target> {
        self.seen().target.clone()
    }
    fn cursor_want(&self, owner: u32, on: bool, snap: bool) {
        self.seen().cursor.push((owner, on, snap));
    }
    fn cursor(&self) -> Option<[f32; 2]> {
        None
    }
    fn take_cursor_events(&self) -> Vec<gm::CursorEvent> {
        Vec::new()
    }
    fn set_floor(&self, _floor: i32) -> bool {
        false
    }
    fn navi_lines(&self) -> Vec<String> {
        vec!["hey".into(), "listen".into()]
    }
    fn navi_say(&self, _line: &str, _if_idle: bool) -> bool {
        true
    }
    fn set_layers(&self, removed: &[LayerKey], layers: Vec<(LayerKey, Vec<gm::Marker>)>) -> Result<(), &'static str> {
        let mut seen = self.seen();
        seen.batches += 1;
        if seen.refuse {
            return Err("no room");
        }
        let mut next = seen.layers.clone();
        for k in removed {
            next.remove(&(k.owner, k.name.clone()));
        }
        for (k, markers) in layers {
            next.insert((k.owner, k.name.clone()), markers);
        }
        // (the room checked on the result alone, as the game's store does)
        if seen.room_per_page > 0 {
            let mut pages: HashMap<&str, usize> = HashMap::new();
            for m in next.values().flatten() {
                *pages.entry(m.spot.page.as_str()).or_default() += 1;
            }
            if pages.values().any(|n| *n > seen.room_per_page) {
                return Err("a page is full");
            }
        }
        seen.layers = next;
        Ok(())
    }
    fn set_marker_room(&self, on: bool) {
        self.seen().room.push(on);
    }
    fn set_consumers(&self, on: bool) {
        self.seen().consumers.push(on);
    }
    fn set_picture(&self, key: u64, pixels: Option<(u32, u32, &[u8])>) {
        self.seen().pictures.push((key, pixels.is_some()));
    }
    fn rest_picture(&self, key: u64) {
        self.seen().rested.push(key);
    }
}

/// A UI that takes everything (the mods' images too) and answers nothing.
struct NoUi;

impl crate::services::ui::UiSink for NoUi {
    fn send(&self, _m: game_ui::core::Msg) {}
    fn take_events(&self) -> (Vec<game_ui::events::Event>, u64) {
        (Vec::new(), 0)
    }
}

/// A script host with no listener of any event.
#[derive(Default)]
struct Quiet;

impl ScriptHost for Quiet {
    fn start(
        &mut self,
        _: &MainThread,
        _: &mut Services,
        _: &crate::script::ScriptMod,
    ) -> Result<(), crate::script::StartError> {
        Ok(())
    }
    fn frame_begin(&mut self, _: &MainThread, _: u64) {}
    fn fire(&mut self, _: &MainThread, _: &mut Services, _: u16, _: &crate::value::Value, _: Option<&ModId>) {}
    fn settle(&mut self, _: &MainThread, _: &mut Services) {}
    fn frame_end(&mut self, _: &MainThread) {}
    fn stop(&mut self, _: &MainThread, _: &ModId, _: &str) {}
    fn reap(&mut self, _: &MainThread) -> Vec<(ModId, crate::script::Stop)> {
        Vec::new()
    }
    fn listened(&self, _: u16) -> bool {
        false
    }
}

/// Services over the stand-in with `app/a` (whose manifest claims the game's icons) and `app/b` running.
fn services(main: &MainThread) -> (Services, Arc<Stand>) {
    services_on(main, Arc::new(MemDisk::new()))
}

/// [`services`] over `disk`.
fn services_on(main: &MainThread, disk: Arc<MemDisk>) -> (Services, Arc<Stand>) {
    host_sys::fake::reset();
    let mut s = Services::for_tests(disk);
    let stand = Arc::new(Stand::default());
    s.set_hosts(Hosts {
        map: Some(Arc::clone(&stand) as Arc<dyn MapGame>),
        drawn: Drawn { map: true, ..Drawn::default() },
        ..Hosts::default()
    });
    let a = manifest(
        r#"{"id":"app/a","name":"A","version":"1.0.0","permissions":["map.draw"],"claims":["map.game-icons"]}"#,
        Reader::Player,
    );
    let b = manifest(r#"{"id":"app/b","name":"B","version":"1.0.0","permissions":["map.draw"]}"#, Reader::Player);
    for (id, m) in [("app/a", &a), ("app/b", &b)] {
        s.mod_starting(main, &ModId::new(id), m, &m.permissions.iter().cloned().collect(), false);
    }
    (s, stand)
}

/// [`services`] with a UI ([`NoUi`]) and `app/b`'s folder holding a PNG of each name, `icons/<name>.png`.
fn with_pngs(main: &MainThread, names: &[String]) -> (Services, Arc<Stand>) {
    let disk = Arc::new(MemDisk::new());
    let px = content::assets::png::encode_rgba(2, 2, &[255; 16]).expect("a PNG");
    for n in names {
        disk.put(format!("mods/b/icons/{n}.png"), px.clone());
    }
    let (s, stand) = services_on(main, disk);
    let map = s.hosts.borrow().map.clone();
    s.set_hosts(Hosts {
        map,
        ui: Some(Arc::new(NoUi) as Arc<dyn crate::services::ui::UiSink>),
        drawn: Drawn { map: true, ..Drawn::default() },
        ..Hosts::default()
    });
    s.set_mod_root(&ModId::new("app/b"), Some("mods/b".into()));
    (s, stand)
}

/// A marker on `Field` whose picture is `icons/<name>.png`, its id the name.
fn png(name: &str) -> serde_json::Value {
    json!({ "id": name, "at": { "page": "Field", "xz": [0, 0] }, "icon": { "file": format!("icons/{name}.png") } })
}

/// A frame's ends, its PNGs' decoding waited for: the layers handed over, then the pictures decoded.
fn frame(s: &mut Services, main: &MainThread) {
    s.map_frame_end(main);
    s.ui_frame_end(main);
    s.ui_images_settle();
    s.ui_frame_end(main);
    s.map_frame_end(main);
}

fn j(v: serde_json::Value) -> Json {
    Json::from_value(&v).expect("a value")
}

fn note(id: &str, x: f64) -> serde_json::Value {
    json!({ "id": id, "at": { "page": "Field", "xz": [x, 2.0] }, "icon": { "game": "MapIconTreasure_00" }, "data": { "n": x } })
}

fn marker(id: &str, extra: serde_json::Value) -> serde_json::Value {
    let mut m = json!({ "id": id, "at": { "page": "Field", "xz": [0, 0] }, "icon": { "game": "MapIconA" } });
    for (k, v) in extra.as_object().into_iter().flatten() {
        m[k] = v.clone();
    }
    m
}

#[test]
fn a_layers_markers_are_checked_kept_and_handed_over_at_the_frames_end() {
    let main = MainThread::for_tests();
    let (s, stand) = services(&main);
    let id = ModId::new("app/a");
    let mut host = Host::new();
    let mut cx = CallCx::on_main(&main, &id, &mut host);
    let l = MapApi::layer(&s, &mut cx, "notes", &MapLayerOptions::default()).unwrap();
    assert_eq!(MapApi::layer(&s, &mut cx, "notes", &MapLayerOptions { order: Some(3) }).unwrap(), l, "the same layer");
    MapLayerApi::set(&s, &mut cx, l, &j(json!([note("a", 1.0), note("b", 2.0)]))).unwrap();
    assert!(stand.seen().layers.is_empty(), "handed over at the frame's end");
    s.map_frame_end(&main);
    {
        let seen = stand.seen();
        let ms = seen.layers.values().next().expect("the layer");
        assert_eq!(ms.iter().map(|m| m.id.as_str()).collect::<Vec<_>>(), ["a", "b"]);
        assert_eq!(ms[0].picture, Picture::Game("MapIconTreasure_00".into()));
        assert_eq!(ms[1].spot.xz, [2.0, 2.0]);
        assert!(ms[0].on_pause && ms[0].on_minimap && ms[0].state == gm::MarkerState::Todo);
    }
    // (a marker's handle: changed in place, its other fields kept; `add` of its id is the same handle)
    let m = MapApi::add(&s, &mut cx, l, &j(note("c", 3.0))).unwrap();
    let moved = json!({ "state": "done", "at": { "page": "Field", "pos": { "x": 5, "y": 0, "z": 6 } } });
    MapMarkerApi::set(&s, &mut cx, m, &j(moved)).unwrap();
    assert_eq!(MapApi::add(&s, &mut cx, l, &j(note("c", 4.0))).unwrap(), m);
    MapMarkerApi::set(&s, &mut cx, m, &j(json!({ "state": "hidden" }))).unwrap();
    s.map_frame_end(&main);
    {
        let seen = stand.seen();
        let c = seen.layers.values().next().unwrap().iter().find(|x| x.id == "c").cloned().unwrap();
        assert_eq!((c.state, c.spot.xz), (gm::MarkerState::Hidden, [4.0, 2.0]));
    }
    let e = MapMarkerApi::set(&s, &mut cx, m, &j(json!({ "id": "d" }))).unwrap_err();
    assert_eq!(e.class, ErrorClass::Argument, "an id never changes");
    // (a set leaving a marker out lets its handle go)
    MapLayerApi::set(&s, &mut cx, l, &j(json!([note("a", 1.0)]))).unwrap();
    assert_eq!(MapMarkerApi::set(&s, &mut cx, m, &j(json!({}))).unwrap_err().class, ErrorClass::StaleHandle);
    // (any of the game's UI textures, not its map icons alone: a song's note)
    let song = json!([marker("song", json!({ "icon": { "game": "OcarinaMelodyIcon_00" } }))]);
    MapLayerApi::set(&s, &mut cx, l, &j(song)).unwrap();
    // (each refused whole, nothing changed)
    let nowhere = json!({ "at": { "page": "Nowhere", "pos": { "x": 0, "y": 0, "z": 0 } } });
    for (bad, why) in [
        (json!([note("a", 1.0), note("a", 2.0)]), "a duplicate id"),
        (json!([marker("x", json!({ "icon": { "game": "MapIcon Treasure" } }))]), "a space in a texture's name"),
        (json!([marker("x", json!({ "icon": { "game": "MapIconA/MapIconB" } }))]), "an Icon's frame"),
        (json!([marker("x", json!({ "icon": { "game": "A".repeat(56) } }))]), "56 bytes, more than the map binds"),
        (json!([marker("x", json!({ "at": { "page": "Field", "xz": [0] } }))]), "xz short"),
        (json!([marker("x", nowhere)]), "no map of the page"),
        (json!([marker("x", json!({ "icon": { "file": "../x.png" } }))]), "outside the folder"),
        (json!([marker("x", json!({ "scale": 9 }))]), "scale"),
        (json!([marker("x", json!({ "colour": 1 }))]), "a field"),
        (json!([marker("", json!({}))]), "an empty id"),
    ] {
        assert_eq!(MapLayerApi::set(&s, &mut cx, l, &j(bad)).unwrap_err().class, ErrorClass::Argument, "{why}");
    }
    assert_eq!(s.map.borrow().layers.get(&id, l).unwrap().marks.len(), 1);
    // (a mod's PNG: no UI thread here, so not available)
    let png = json!([marker("p", json!({ "icon": { "file": "icons/p.png" } }))]);
    assert_eq!(MapLayerApi::set(&s, &mut cx, l, &j(png)).unwrap_err().class, ErrorClass::NotAvailable);
    // (disposed: handed to the game side as gone at the frame's end)
    MapLayerApi::dispose(&s, &mut cx, l).unwrap();
    MapLayerApi::dispose(&s, &mut cx, l).unwrap();
    s.map_frame_end(&main);
    assert!(stand.seen().layers.is_empty());
    assert_eq!(MapLayerApi::clear(&s, &mut cx, l).unwrap_err().class, ErrorClass::StaleHandle);
}

#[test]
fn a_page_has_512_markers_all_mods_together_and_a_mod_32_layers() {
    let main = MainThread::for_tests();
    let (s, _) = services(&main);
    let (a, id) = (ModId::new("app/a"), ModId::new("app/b"));
    let many =
        |n: usize, tag: &str| serde_json::Value::Array((0..n).map(|i| note(&format!("{tag}{i}"), i as f64)).collect());
    {
        let mut host = Host::new();
        let mut cx = CallCx::on_main(&main, &a, &mut host);
        let theirs = MapApi::layer(&s, &mut cx, "theirs", &MapLayerOptions::default()).unwrap();
        MapLayerApi::set(&s, &mut cx, theirs, &j(many(300, "t"))).unwrap();
    }
    let mut host = Host::new();
    let mut cx = CallCx::on_main(&main, &id, &mut host);
    let one = MapApi::layer(&s, &mut cx, "one", &MapLayerOptions::default()).unwrap();
    let two = MapApi::layer(&s, &mut cx, "two", &MapLayerOptions::default()).unwrap();
    MapLayerApi::set(&s, &mut cx, one, &j(many(200, "a"))).unwrap();
    MapLayerApi::set(&s, &mut cx, two, &j(many(12, "b"))).unwrap();
    let e = MapLayerApi::set(&s, &mut cx, two, &j(many(13, "b"))).unwrap_err();
    assert_eq!(e.class, ErrorClass::Limit, "every mod's layers on one page together");
    let e = MapApi::add(&s, &mut cx, two, &j(note("b12", 1.0))).unwrap_err();
    assert_eq!(e.class, ErrorClass::Limit, "add too");
    // (replacing a layer counts its new markers, not its old)
    MapLayerApi::set(&s, &mut cx, one, &j(many(200, "c"))).unwrap();
    for i in 2..gm::MAX_LAYERS_PER_MOD {
        MapApi::layer(&s, &mut cx, &format!("l{i}"), &MapLayerOptions::default()).unwrap();
    }
    let e = MapApi::layer(&s, &mut cx, "past", &MapLayerOptions::default()).unwrap_err();
    assert_eq!(e.class, ErrorClass::Limit);
}

#[test]
fn overrides_need_the_claim_in_the_manifest_and_the_mods_stop_lets_them_go() {
    let main = MainThread::for_tests();
    let (mut s, stand) = services(&main);
    let (a, b) = (ModId::new("app/a"), ModId::new("app/b"));
    let always = MapOverrideOptions { show: Some(MapShow::Always), ..MapOverrideOptions::default() };
    {
        let mut host = Host::new();
        let mut cx = CallCx::on_main(&main, &b, &mut host);
        let e = MapApi::r#override(&s, &mut cx, &j(json!("chest")), &always).unwrap_err();
        assert_eq!((e.class, e.fields[0].as_deref()), (ErrorClass::Claim, Some(ICONS_CLAIM)));
    }
    {
        let mut host = Host::new();
        let mut cx = CallCx::on_main(&main, &a, &mut host);
        MapApi::r#override(&s, &mut cx, &j(json!("chest")), &always).unwrap();
        let never =
            MapOverrideOptions { show: Some(MapShow::Never), done: Some(true), ..MapOverrideOptions::default() };
        MapApi::r#override(&s, &mut cx, &j(json!({ "placement": "0x00112233445566AA" })), &never).unwrap();
        let totals = MapOverrideOptions { totals: Some(true), ..MapOverrideOptions::default() };
        MapApi::r#override(&s, &mut cx, &j(json!("counters")), &totals).unwrap();
        {
            let seen = stand.seen();
            assert_eq!(seen.overrides.0.len(), 2);
            assert_eq!(seen.overrides.0[1].select, gm::IconSelector::Placement("00112233445566aa".into()));
            assert!(seen.overrides.1, "the counters' totals");
        }
        // (`game` with no done lets one go; nonsense refused)
        MapApi::r#override(&s, &mut cx, &j(json!("chest")), &MapOverrideOptions::default()).unwrap();
        assert_eq!(stand.seen().overrides.0.len(), 1);
        for bad in [json!("chests"), json!({ "placement": "12" }), json!(3)] {
            let e = MapApi::r#override(&s, &mut cx, &j(bad), &always).unwrap_err();
            assert_eq!(e.class, ErrorClass::Argument);
        }
    }
    assert_eq!(s.claims.borrow().holder(ICONS_CLAIM), Some("app/a"));
    s.mod_stopped(&main, &a);
    assert_eq!(stand.seen().overrides, (Vec::new(), false));
    assert_eq!(s.claims.borrow().holder(ICONS_CLAIM), None);
}

#[test]
fn a_target_is_the_mods_own_marker_in_full_and_another_mods_as_other() {
    let main = MainThread::for_tests();
    let (s, stand) = services(&main);
    let (a, b) = (ModId::new("app/a"), ModId::new("app/b"));
    let at = ScreenPoint { x: 1.0, y: 1.0 };
    assert_eq!(s.map_owner(&a), None, "no number before a layer or the cursor");
    {
        let mut host = Host::new();
        let mut cx = CallCx::on_main(&main, &a, &mut host);
        let l = MapApi::layer(&s, &mut cx, "notes", &MapLayerOptions::default()).unwrap();
        MapLayerApi::set(&s, &mut cx, l, &j(json!([note("n1", 7.0)]))).unwrap();
        MapCursorApi::enable(&s, &mut cx, &MapCursorOptions { snap: Some(false) }).unwrap();
        let owner = s.map_owner(&a).expect("its number");
        assert_eq!(stand.seen().cursor, [(owner, true, false)]);
        let key = LayerKey { owner, name: "notes".into(), order: 0 };
        stand.seen().target = Some(gm::Target::Marker { layer: key, id: "n1".into() });
        let mine = MapApi::marker_at(&s, &mut cx, &at, &MarkerAtOptions::default()).unwrap().unwrap();
        assert_eq!(
            (mine.target, mine.layer.as_deref(), mine.id.as_deref()),
            (MapTargetKind::Marker, Some("notes"), Some("n1"))
        );
        assert_eq!(mine.data.to_value().unwrap(), json!({ "n": 7.0 }));
    }
    let mut host = Host::new();
    let mut cx = CallCx::on_main(&main, &b, &mut host);
    let theirs = MapApi::marker_at(&s, &mut cx, &at, &MarkerAtOptions::default()).unwrap().unwrap();
    assert_eq!((theirs.target, theirs.layer, theirs.id), (MapTargetKind::Other, None, None));
    let far = MarkerAtOptions { radius: Some(1000.0) };
    assert_eq!(MapApi::marker_at(&s, &mut cx, &at, &far).unwrap_err().class, ErrorClass::Argument);
    // (the screen asked for, and the pause map's when it is open)
    let p = MapApi::to_screen(&s, &mut cx, &j(json!({ "page": "Field", "xz": [3, 4] })), &MapScreenOptions::default());
    assert_eq!(p.unwrap(), Some(ScreenPoint { x: 6.0, y: 8.0 }));
    let back = MapApi::from_screen(&s, &mut cx, &ScreenPoint { x: 6.0, y: 8.0 }).unwrap().unwrap();
    assert_eq!(back.xz, [3.0, 4.0]);
    assert_eq!(MapApi::screen(&s, &mut cx, &MapScreenOptions::default()).unwrap().unwrap().kind, MapKind::Pause);
}

#[test]
fn navis_lines_are_by_name() {
    let main = MainThread::for_tests();
    let (s, _) = services(&main);
    let a = ModId::new("app/a");
    let mut host = Host::new();
    let mut cx = CallCx::on_main(&main, &a, &mut host);
    assert_eq!(NaviApi::lines(&s, &mut cx).unwrap(), ["hey", "listen"]);
    let e = NaviApi::say(&s, &mut cx, "Hello", &NaviSayOptions::default()).unwrap_err();
    assert_eq!(e.class, ErrorClass::UnknownName);
    // (not in play: nothing said)
    assert!(!NaviApi::say(&s, &mut cx, "hey", &NaviSayOptions::default()).unwrap());
}

/// `screen` keeps an override to one screen: one for both and one for a screen stand together (the screen's last, so it
/// wins there), a screen's let go leaves the one for both, one for both replaces them all (#4048).
#[test]
fn an_override_for_one_screen_stands_over_one_for_both() {
    let main = MainThread::for_tests();
    let (s, stand) = services(&main);
    let a = ModId::new("app/a");
    let mut host = Host::new();
    let mut cx = CallCx::on_main(&main, &a, &mut host);
    let o =
        |show: Option<MapShow>, on: Option<MapKind>| MapOverrideOptions { show, done: None, totals: None, screen: on };
    let set = |cx: &mut CallCx<'_>, opts: MapOverrideOptions| MapApi::r#override(&s, cx, &j(json!("chest")), &opts);
    let seen = || stand.seen().overrides.0.iter().map(|o| (o.show, o.on)).collect::<Vec<_>>();
    set(&mut cx, o(Some(MapShow::Never), None)).unwrap();
    set(&mut cx, o(Some(MapShow::Always), Some(MapKind::Minimap))).unwrap();
    assert_eq!(seen(), [(gm::Show::Never, None), (gm::Show::Always, Some(gm::MapKind::Minimap))]);
    set(&mut cx, o(Some(MapShow::Game), Some(MapKind::Minimap))).unwrap();
    assert_eq!(
        seen(),
        [(gm::Show::Never, None), (gm::Show::Game, Some(gm::MapKind::Minimap))],
        "let go on the minimap: the game's there, the one for both kept"
    );
    set(&mut cx, o(Some(MapShow::Always), None)).unwrap();
    assert_eq!(seen(), [(gm::Show::Always, None)], "one for both replaces every one");
    set(&mut cx, o(None, None)).unwrap();
    set(&mut cx, o(None, Some(MapKind::Pause))).unwrap();
    assert_eq!(seen(), [], "let go everywhere: nothing kept");
    let e = MapApi::r#override(&s, &mut cx, &j(json!("counters")), &o(None, Some(MapKind::Pause))).unwrap_err();
    assert_eq!(e.class, ErrorClass::Argument, "the counters are both screens'");
}

#[test]
fn an_override_the_game_cannot_draw_is_refused() {
    let main = MainThread::for_tests();
    let (s, stand) = services(&main);
    let a = ModId::new("app/a");
    let mut host = Host::new();
    let mut cx = CallCx::on_main(&main, &a, &mut host);
    let opts =
        |show: MapShow, done: Option<bool>| MapOverrideOptions { show: Some(show), done, totals: None, screen: None };
    for (kind, done, ok) in [
        ("chest", Some(true), true),
        ("skull", None, true),
        ("heart", Some(true), false),
        ("boss", Some(false), false),
        ("tablet", None, true),
        ("tablet", Some(true), false),
        ("facility", None, true),
        ("facility", Some(true), false),
        ("other", None, false),
    ] {
        let r = MapApi::r#override(&s, &mut cx, &j(json!(kind)), &opts(MapShow::Never, done));
        assert_eq!(r.is_ok(), ok, "{kind} {done:?}: {r:?}");
        if let Err(e) = r {
            assert_eq!(e.class, ErrorClass::Argument);
            assert!(e.message.contains("chest: show and done"), "{}", e.message);
        }
    }
    // (a place shown always, found or not)
    MapApi::r#override(&s, &mut cx, &j(json!("facility")), &opts(MapShow::Always, None)).unwrap();
    // (a placement's icon by its kind, once a page the game loaded has it: a tablet's by its kind only)
    stand.seen().icons = vec![gm::GameIcon {
        kind: gm::GameIconKind::Tablet,
        placement: Some("00000000000000a1".into()),
        spot: Spot { page: "Field".into(), xz: [0.0, 0.0], floor: None },
        shown: true,
        done: false,
        drawn: None,
    }];
    let tablet = j(json!({ "placement": "00000000000000a1" }));
    let unseen = j(json!({ "placement": "00000000000000b2" }));
    MapApi::r#override(&s, &mut cx, &tablet, &opts(MapShow::Never, None)).unwrap();
    MapApi::r#override(&s, &mut cx, &unseen, &opts(MapShow::Never, Some(true))).unwrap();
    let mut s = s;
    s.map_step(&main, &mut crate::services::together::tests::Engine::default());
    let e = MapApi::r#override(&s, &mut cx, &tablet, &opts(MapShow::Never, None)).unwrap_err();
    assert_eq!(e.class, ErrorClass::Argument);
}

#[test]
fn a_refused_layer_is_handed_over_again_and_the_marker_room_follows_the_mods() {
    let main = MainThread::for_tests();
    let (mut s, stand) = services(&main);
    let mut engine = crate::services::together::tests::Engine::default();
    s.map_step(&main, &mut engine);
    {
        let seen = stand.seen();
        assert_eq!(seen.room, [true], "a running mod holds map.draw");
        assert_eq!(seen.consumers, [true], "a listener (this engine listens to every event)");
    }
    let b = ModId::new("app/b");
    {
        let mut host = Host::new();
        let mut cx = CallCx::on_main(&main, &b, &mut host);
        let l = MapApi::layer(&s, &mut cx, "notes", &MapLayerOptions::default()).unwrap();
        MapLayerApi::set(&s, &mut cx, l, &j(json!([note("n1", 1.0)]))).unwrap();
    }
    stand.seen().refuse = true;
    s.map_frame_end(&main);
    assert!(stand.seen().layers.is_empty());
    stand.seen().refuse = false;
    s.map_frame_end(&main);
    assert_eq!(stand.seen().layers.len(), 1, "handed over again at the next frame's end");
    s.mod_stopped(&main, &b);
    s.mod_stopped(&main, &ModId::new("app/a"));
    s.map_step(&main, &mut engine);
    let seen = stand.seen();
    assert_eq!(seen.consumers, [true], "told only as it changes");
    assert_eq!(seen.room, [true, false], "no running mod holds map.draw");
}

#[test]
fn a_pages_frame_is_read_from_the_maps_files_answer() {
    let f = frame_of(
        r#"{"location":"Deku","picture":"D","left":-50,"right":50,"top":-20,"bottom":30,
            "floors":[{"name":"B1","y":-10},{"name":"1F","y":0},{"name":"2F","y":null}]}"#,
    )
    .expect("a frame");
    assert_eq!((f.x, f.z), ([-50.0, 50.0], [-20.0, 30.0]));
    assert_eq!(f.floors, [(-1, -10.0), (0, 0.0)], "a floor with no height left out");
    assert_eq!(frame_of(r#"{"left":1}"#), None);
    assert_eq!((floor_number("3F"), floor_number("B2"), floor_number("F")), (Some(2), Some(-2), None));
}

#[test]
fn a_markers_badges_are_handed_over_and_checked() {
    let main = MainThread::for_tests();
    let (s, stand) = services(&main);
    let b = ModId::new("app/b");
    let mut host = Host::new();
    let mut cx = CallCx::on_main(&main, &b, &mut host);
    let l = MapApi::layer(&s, &mut cx, "hearts", &MapLayerOptions::default()).unwrap();
    let two = marker("h", json!({ "badges": [{ "done": true }, { "done": false }] }));
    MapLayerApi::set(&s, &mut cx, l, &j(json!([two]))).unwrap();
    s.map_frame_end(&main);
    let got = stand.seen().layers.values().next().map(|m| m[0].badges.clone()).unwrap();
    assert_eq!(got, [gm::Badge { done: true }, gm::Badge { done: false }]);
    for bad in [
        json!([{ "done": true }, { "done": true }, { "done": true }]),
        json!([{ "done": 1 }]),
        json!([{ "done": true, "x": 1 }]),
        json!({ "done": true }),
    ] {
        let e = MapLayerApi::set(&s, &mut cx, l, &j(json!([marker("h", json!({ "badges": bad }))]))).unwrap_err();
        assert_eq!(e.class, ErrorClass::Argument);
    }
}

#[test]
fn a_markers_shadow_is_handed_over_and_checked() {
    let main = MainThread::for_tests();
    let (s, stand) = services(&main);
    let b = ModId::new("app/b");
    let mut host = Host::new();
    let mut cx = CallCx::on_main(&main, &b, &mut host);
    let l = MapApi::layer(&s, &mut cx, "plain", &MapLayerOptions::default()).unwrap();
    let both = json!([marker("off", json!({ "shadow": false })), marker("on", json!({}))]);
    MapLayerApi::set(&s, &mut cx, l, &j(both)).unwrap();
    s.map_frame_end(&main);
    let got: Vec<bool> = stand.seen().layers.values().next().unwrap().iter().map(|m| m.shadow).collect();
    assert_eq!(got, [false, true], "left out, drawn");
    let e = MapLayerApi::set(&s, &mut cx, l, &j(json!([marker("x", json!({ "shadow": 0 }))]))).unwrap_err();
    assert_eq!(e.class, ErrorClass::Argument);
}

#[test]
fn layers_changed_in_one_frame_are_handed_over_as_one_batch() {
    let main = MainThread::for_tests();
    let (s, stand) = services(&main);
    stand.seen().room_per_page = gm::MAX_MARKERS_PER_PAGE;
    let b = ModId::new("app/b");
    let mut host = Host::new();
    let mut cx = CallCx::on_main(&main, &b, &mut host);
    let full = |page: &str, tag: &str| {
        serde_json::Value::Array(
            (0..gm::MAX_MARKERS_PER_PAGE)
                .map(|i| json!({ "id": format!("{tag}{i}"), "at": { "page": page, "xz": [0, 0] }, "icon": { "game": "MapIconA" } }))
                .collect(),
        )
    };
    let one = MapApi::layer(&s, &mut cx, "one", &MapLayerOptions::default()).unwrap();
    let two = MapApi::layer(&s, &mut cx, "two", &MapLayerOptions::default()).unwrap();
    MapLayerApi::set(&s, &mut cx, one, &j(full("Field", "a"))).unwrap();
    MapLayerApi::set(&s, &mut cx, two, &j(full("Lake", "b"))).unwrap();
    s.map_frame_end(&main);
    assert_eq!(stand.seen().batches, 1);
    // (in one frame: the first cleared, the second moved to the page it left, the first filled on the other; each
    //  call fits, and one at a time the game would see a page over its room)
    MapLayerApi::clear(&s, &mut cx, one).unwrap();
    MapLayerApi::set(&s, &mut cx, two, &j(full("Field", "c"))).unwrap();
    MapLayerApi::set(&s, &mut cx, one, &j(full("Lake", "d"))).unwrap();
    s.map_frame_end(&main);
    {
        let seen = stand.seen();
        assert_eq!(seen.batches, 2, "one batch");
        let pages: BTreeSet<(&str, &str)> =
            seen.layers.iter().map(|((_, name), ms)| (name.as_str(), ms[0].spot.page.as_str())).collect();
        assert_eq!(pages, BTreeSet::from([("one", "Lake"), ("two", "Field")]));
    }
    s.map_frame_end(&main);
    assert_eq!(stand.seen().batches, 2, "nothing left to hand over: nothing retried");
}

#[test]
fn a_layers_pngs_are_let_go_when_it_is_cleared_or_disposed() {
    let main = MainThread::for_tests();
    let (s, _) = with_pngs(&main, &["a".to_owned(), "b".to_owned()]);
    let b = ModId::new("app/b");
    let mut host = Host::new();
    let mut cx = CallCx::on_main(&main, &b, &mut host);
    let sets = |s: &Services| s.map.borrow().image_sets.get(&b).cloned().unwrap_or_default();
    let one = MapApi::layer(&s, &mut cx, "one", &MapLayerOptions::default()).unwrap();
    let two = MapApi::layer(&s, &mut cx, "two", &MapLayerOptions::default()).unwrap();
    MapLayerApi::set(&s, &mut cx, one, &j(json!([png("a")]))).unwrap();
    MapLayerApi::set(&s, &mut cx, two, &j(json!([png("b")]))).unwrap();
    s.map_frame_end(&main);
    assert_eq!(sets(&s), BTreeSet::from(["icons/a.png".to_owned(), "icons/b.png".to_owned()]));
    MapLayerApi::clear(&s, &mut cx, one).unwrap();
    s.map_frame_end(&main);
    assert_eq!(sets(&s), BTreeSet::from(["icons/b.png".to_owned()]), "the cleared layer's");
    MapLayerApi::dispose(&s, &mut cx, two).unwrap();
    s.map_frame_end(&main);
    assert!(sets(&s).is_empty(), "the last one's, disposed: the set handed empty");
}

/// A PNG the game side has is held once no layer names it: a layer naming it again names that picture, shown at once
/// (not read, decoded and made again, the game's place icon until then); the mod's stop lets it go.
#[test]
fn a_png_named_again_is_the_picture_the_game_side_holds_until_the_mods_stop() {
    let main = MainThread::for_tests();
    let (mut s, stand) = with_pngs(&main, &["a".to_owned()]);
    let b = ModId::new("app/b");
    let mut host = Host::new();
    let mut cx = CallCx::on_main(&main, &b, &mut host);
    let one = MapApi::layer(&s, &mut cx, "one", &MapLayerOptions::default()).unwrap();
    MapLayerApi::set(&s, &mut cx, one, &j(json!([png("a")]))).unwrap();
    frame(&mut s, &main);
    let handed = stand.seen().pictures.clone();
    let [(key, true)] = handed[..] else { panic!("one picture handed: {handed:?}") };
    MapLayerApi::clear(&s, &mut cx, one).unwrap();
    frame(&mut s, &main);
    assert_eq!(stand.seen().rested, [key], "named by no layer: at rest, its textures for other pictures");
    MapLayerApi::set(&s, &mut cx, one, &j(json!([png("a")]))).unwrap();
    frame(&mut s, &main);
    let named: Vec<Picture> = stand.seen().layers.values().flatten().map(|m| m.picture.clone()).collect();
    assert_eq!(named, [Picture::Texture(key)], "named again: the picture it had");
    assert_eq!(stand.seen().pictures, [(key, true)], "neither let go nor handed again");
    s.mod_stopped(&main, &b);
    s.map_frame_end(&main);
    assert_eq!(stand.seen().pictures, [(key, true), (key, false)], "let go at the mod's stop");
}

/// A mod holds at most [`MAX_PICTURES`] PNGs, those its layers name with them: one more named lets go of the one named
/// longest ago.
#[test]
fn a_mod_holds_16_pngs_and_lets_go_of_the_one_named_longest_ago_first() {
    let names: Vec<String> = (0..=MAX_PICTURES).map(|i| format!("p{i}")).collect();
    let main = MainThread::for_tests();
    let (mut s, stand) = with_pngs(&main, &names);
    let b = ModId::new("app/b");
    let mut host = Host::new();
    let mut cx = CallCx::on_main(&main, &b, &mut host);
    let one = MapApi::layer(&s, &mut cx, "one", &MapLayerOptions::default()).unwrap();
    for n in &names[..MAX_PICTURES] {
        MapLayerApi::set(&s, &mut cx, one, &j(json!([png(n)]))).unwrap();
        frame(&mut s, &main);
    }
    let handed = stand.seen().pictures.clone();
    assert_eq!(handed.len(), MAX_PICTURES, "each handed once, none let go: {handed:?}");
    MapLayerApi::set(&s, &mut cx, one, &j(json!([png(&names[MAX_PICTURES])]))).unwrap();
    frame(&mut s, &main);
    let pictures = stand.seen().pictures.clone();
    assert_eq!(pictures[MAX_PICTURES], (handed[0].0, false), "p0, named longest ago, let go: {pictures:?}");
    assert!(matches!(pictures[MAX_PICTURES + 1..], [(_, true)]), "then p16 handed: {pictures:?}");
}

/// A held PNG named again is made the most recently named: past the room, the one named longest ago goes, not it.
#[test]
fn a_held_png_named_again_is_let_go_last() {
    let names: Vec<String> = (0..=MAX_PICTURES).map(|i| format!("p{i}")).collect();
    let main = MainThread::for_tests();
    let (mut s, stand) = with_pngs(&main, &names);
    let b = ModId::new("app/b");
    let mut host = Host::new();
    let mut cx = CallCx::on_main(&main, &b, &mut host);
    let one = MapApi::layer(&s, &mut cx, "one", &MapLayerOptions::default()).unwrap();
    for n in &names[..MAX_PICTURES] {
        MapLayerApi::set(&s, &mut cx, one, &j(json!([png(n)]))).unwrap();
        frame(&mut s, &main);
    }
    let handed = stand.seen().pictures.clone();
    MapLayerApi::set(&s, &mut cx, one, &j(json!([png("p0")]))).unwrap();
    frame(&mut s, &main);
    MapLayerApi::set(&s, &mut cx, one, &j(json!([png(&names[MAX_PICTURES])]))).unwrap();
    frame(&mut s, &main);
    let pictures = stand.seen().pictures.clone();
    assert_eq!(pictures[MAX_PICTURES], (handed[1].0, false), "p1 let go, p0 named since: {pictures:?}");
    MapLayerApi::set(&s, &mut cx, one, &j(json!([png("p0")]))).unwrap();
    frame(&mut s, &main);
    let named: Vec<Picture> = stand.seen().layers.values().flatten().map(|m| m.picture.clone()).collect();
    assert_eq!(named, [Picture::Texture(handed[0].0)], "p0 keeps its key");
}

/// A PNG decoded just before its layer is cleared, within one frame, is held: named again, it is that picture.
#[test]
fn a_png_decoded_just_before_its_layer_is_cleared_is_held() {
    let main = MainThread::for_tests();
    let (mut s, stand) = with_pngs(&main, &["a".to_owned()]);
    let b = ModId::new("app/b");
    let mut host = Host::new();
    let mut cx = CallCx::on_main(&main, &b, &mut host);
    let one = MapApi::layer(&s, &mut cx, "one", &MapLayerOptions::default()).unwrap();
    MapLayerApi::set(&s, &mut cx, one, &j(json!([png("a")]))).unwrap();
    s.map_frame_end(&main);
    s.ui_frame_end(&main);
    s.ui_images_settle();
    s.ui_frame_end(&main);
    // (decoded, not yet handed to the game side: the layer cleared before the frame's end)
    MapLayerApi::clear(&s, &mut cx, one).unwrap();
    s.map_frame_end(&main);
    let handed = stand.seen().pictures.clone();
    let [(key, true)] = handed[..] else { panic!("handed at that frame's end: {handed:?}") };
    MapLayerApi::set(&s, &mut cx, one, &j(json!([png("a")]))).unwrap();
    frame(&mut s, &main);
    let named: Vec<Picture> = stand.seen().layers.values().flatten().map(|m| m.picture.clone()).collect();
    assert_eq!(named, [Picture::Texture(key)], "named again: the picture held");
    assert_eq!(stand.seen().pictures, [(key, true)], "handed once");
}

#[test]
fn with_nothing_of_a_mods_reading_the_map_its_step_polls_no_screen() {
    let main = MainThread::for_tests();
    let (mut s, stand) = services(&main);
    let mut quiet = Quiet;
    s.map_step(&main, &mut quiet);
    s.map_step(&main, &mut quiet);
    let polled = stand.seen().screens;
    s.map_step(&main, &mut quiet);
    assert_eq!(stand.seen().screens, polled, "no consumer: no screen asked");
    assert_eq!(stand.seen().consumers, [false]);
    let b = ModId::new("app/b");
    {
        let mut host = Host::new();
        let mut cx = CallCx::on_main(&main, &b, &mut host);
        MapCursorApi::enable(&s, &mut cx, &MapCursorOptions::default()).unwrap();
    }
    s.map_step(&main, &mut quiet);
    assert_eq!(stand.seen().consumers, [false, true]);
    assert!(stand.seen().screens > polled, "the cursor on: the screens polled");
}

/// The maps' files as a reader of them answers: a frame of `Deku`, and no page `Nowhere`.
struct Frames;

impl crate::services::host::ContentReader for Frames {
    fn read(&self, job: &crate::services::host::ReadJob) -> Result<Option<String>, (crate::error::ErrorClass, String)> {
        match job {
            crate::services::host::ReadJob::MapFrame { map } if map == "Deku" => Ok(Some(
                r#"{"left":-50,"right":50,"top":-20,"bottom":30,"floors":[{"name":"B1","y":-10},{"name":"1F","y":0}]}"#
                    .into(),
            )),
            _ => Ok(None),
        }
    }
}

#[test]
fn a_mod_that_only_asks_page_at_gets_the_pages_frames_read() {
    let main = MainThread::for_tests();
    let (mut s, stand) = services(&main);
    let map = s.hosts.borrow().map.clone();
    s.set_hosts(Hosts {
        map,
        reader: Some(Arc::new(Frames) as Arc<dyn crate::services::host::ContentReader>),
        drawn: Drawn { map: true, ..Drawn::default() },
        ..Hosts::default()
    });
    let b = ModId::new("app/b");
    let at = |s: &Services, x: f64, y: f64, map: &str| {
        let mut host = Host::new();
        let mut cx = CallCx::on_main(&main, &b, &mut host);
        let opts = PageAtOptions { map: Some(map.into()) };
        MapApi::page_at(s, &mut cx, &Vec3 { x, y, z: 0.0 }, &opts).unwrap().map(|p| (p.page, p.floor))
    };
    // (no listener, no layer: no consumer; the frames are asked by the calls, not yet read)
    let mut quiet = Quiet;
    s.map_step(&main, &mut quiet);
    assert_eq!(at(&s, 0.0, -5.0, "Deku"), Some(("Deku".into(), None)), "not read yet: taken to be on it");
    assert_eq!(at(&s, 0.0, 0.0, "Nowhere"), Some(("Nowhere".into(), None)));
    let t0 = std::time::Instant::now();
    while stand.seen().frames.len() < 2 {
        assert!(t0.elapsed() < std::time::Duration::from_secs(10), "the reader's thread answers");
        std::thread::sleep(std::time::Duration::from_millis(2));
        s.map_step(&main, &mut quiet);
    }
    assert_eq!(stand.seen().consumers, [false], "never a consumer");
    assert_eq!(at(&s, 0.0, -5.0, "Deku"), Some(("Deku".into(), Some(-1))), "on it, on its floor by height");
    assert_eq!(at(&s, 0.0, 5.0, "Deku"), Some(("Deku".into(), Some(0))));
    assert_eq!(at(&s, 400.0, 0.0, "Deku"), None, "outside its frame");
    assert_eq!(at(&s, 0.0, 0.0, "Nowhere"), None, "the maps' files have no such page");
}
