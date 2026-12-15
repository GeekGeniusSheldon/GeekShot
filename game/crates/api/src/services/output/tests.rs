use super::*;

/// One line of what the capabilities hold, as the old renderer's output engine printed it (the golden lines below were
/// taken from that C++ before it was removed): each size and its picture (`n` the screen's own), the player's own size
/// (`c`), the Aspect ratio's values (`*` the monitor's, `?` Monitor's shape) and the default size. An empty Custom (no
/// size of the player's own) is not printed: the old engine had none.
fn line(o: &Output) -> String {
    let mut c = LsCapabilities::default();
    o.capabilities(&mut c);
    let mut s = String::from("sizes:");
    for z in c.sizes() {
        if z.custom == 1 && z.w == 0 {
            continue;
        }
        if z.custom == 1 {
            s += &format!(" {}x{}c", z.w, z.h);
        } else {
            let n = if z.native == 1 { "n" } else { "" };
            s += &format!(" {}x{}>{}x{}{n}", z.w, z.h, z.picture_w, z.picture_h);
        }
    }
    s += "; aspects:";
    for (name, monitor) in c.aspects() {
        let name = if name.is_empty() { "?".to_owned() } else { name };
        s += &format!(" {name}{}", if monitor { "*" } else { "" });
    }
    s + &format!("; boot: {}x{}", c.boot_output_w, c.boot_output_h)
}

fn run(modes: &str, window: Size, main: Size, handheld: bool, ultrawide: bool, size: Size) -> Output {
    let known = |s: Size| (s.0 > 0).then_some(s);
    let start = Start { handheld, ultrawide, size, ..Start::default() };
    Output::new(start, Screens { modes: parse_list(modes), window: known(window), main: known(main) })
}

#[test]
fn the_sizes_pictures_and_shapes_are_the_renderers_before() {
    let cases: [(&str, Size, Size, bool, bool, Size, &str); 11] = [
        (
            "",
            (1920, 1080),
            (1920, 1080),
            false,
            true,
            (2560, 1440),
            "sizes: 1280x720>1280x720 1920x1080>1920x1080n 2560x1440>2560x1440 3200x1800>3200x1800 3840x1080>3840x1080 3840x2160>3840x2160 5120x1440>5120x1440 5120x2880>5120x2880; aspects: 16:9* 32:9; boot: 1920x1080",
        ),
        (
            "",
            (3440, 1440),
            (3440, 1440),
            false,
            true,
            (3440, 1440),
            "sizes: 1280x720>1720x720 1920x1080>2584x1080 2560x1080>2560x1080 2560x1440>3440x1440n 3200x1800>4304x1800 3440x1440>3440x1440n 3840x1080>3840x1080 3840x1600>3840x1600 3840x2160>5120x2144 5120x1440>5120x1440 5120x2160>5120x2160 5120x2880>5120x2144; aspects: 16:9 21:9* 32:9; boot: 2560x1440",
        ),
        (
            "1920x1080,2560x1440,5120x1440,3840x1080",
            (5120, 1440),
            (5120, 1440),
            false,
            true,
            (0, 0),
            "sizes: 1280x720>2560x720 1920x1080>3840x1080 2560x1440>5120x1440n 3200x1800>6256x1760 3840x1080>3840x1080 3840x2160>6256x1760 5120x1440>5120x1440n 5120x2880>6256x1760; aspects: 16:9 32:9*; boot: 2560x1440",
        ),
        (
            "",
            (0, 0),
            (0, 0),
            false,
            true,
            (1360, 768),
            "sizes: 1920x1080>1920x1080 2560x1440>2560x1440 3840x2160>3840x2160 5120x1440>5120x1440 5120x2880>5120x2880 1360x768c; aspects: 16:9 32:9 ?*; boot: 2560x1440",
        ),
        (
            "",
            (1280, 800),
            (1280, 800),
            false,
            true,
            (1280, 800),
            "sizes: 1280x720>1152x720 1280x800>1280x800n 1920x1080>1728x1080 1920x1200>1920x1200 2560x1440>2304x1440 2560x1600>2560x1600 2880x1800>2880x1800 3200x1800>2880x1800 3840x1080>3840x1080 3840x2160>3456x2160 3840x2400>3840x2400 5120x1440>5120x1440 5120x2880>4192x2624; aspects: 16:10* 16:9 32:9; boot: 1280x800",
        ),
        (
            "",
            (2560, 1440),
            (5120, 1440),
            false,
            false,
            (1920, 1080),
            "sizes: 1280x720>1280x720 1920x1080>1920x1080 2560x1440>2560x1440n 3200x1800>3200x1800 3840x1080>3840x1080 3840x2160>3840x2160 5120x1440>5120x1440 5120x2880>5120x2880; aspects: 16:9* 32:9; boot: 2560x1440",
        ),
        (
            "1280x720,1920x1080,2560x1440,3840x2160,7680x4320",
            (3840, 2160),
            (3840, 2160),
            false,
            true,
            (3000, 1200),
            "sizes: 1280x720>1280x720 1920x1080>1920x1080 2560x1440>2560x1440 3200x1800>3200x1800 3840x2160>3840x2160n 5120x2880>5120x2880 3000x1200c; aspects: 16:9* 5:2; boot: 2560x1440",
        ),
        (
            "",
            (5120, 1440),
            (5120, 1440),
            true,
            true,
            (3840, 2160),
            "sizes: 1280x720>1280x720 1920x1080>1920x1080 2560x1440>2560x1440 3200x1800>3200x1800 3840x1080>3840x1080 3840x2160>3840x2160 5120x1440>5120x1440 5120x2880>5120x2880; aspects: 16:9 32:9*; boot: 2560x1440",
        ),
        (
            "1920x1200,2560x1600,3840x2400",
            (2560, 1600),
            (2560, 1600),
            false,
            true,
            (3840, 2160),
            "sizes: 1280x800>1280x800 1920x1200>1920x1200 2560x1600>2560x1600n 2880x1800>2880x1800 3840x2400>3840x2400 3840x2160c; aspects: 16:10* 16:9; boot: 2560x1440",
        ),
        (
            "",
            (3440, 1440),
            (3440, 1440),
            false,
            true,
            (1920, 1200),
            "sizes: 1280x720>1280x720 1920x1080>1920x1080 2560x1080>2560x1080 2560x1440>2560x1440 3200x1800>3200x1800 3440x1440>3440x1440n 3840x1080>3840x1080 3840x1600>3840x1600 3840x2160>3840x2160 5120x1440>5120x1440 5120x2160>5120x2160 5120x2880>5120x2880 1920x1200c; aspects: 16:10 16:9 21:9* 32:9; boot: 2560x1440",
        ),
        (
            "",
            (1080, 1920),
            (1080, 1920),
            false,
            true,
            (0, 0),
            "sizes: 1280x720>1280x720 1920x1080>1920x1080 2560x1440>2560x1440 3200x1800>3200x1800 3840x1080>3840x1080 3840x2160>3840x2160 5120x1440>5120x1440 5120x2880>5120x2880; aspects: 16:9 32:9 ?*; boot: 2560x1440",
        ),
    ];
    for (modes, window, main, handheld, ultrawide, size, want) in cases {
        let got = line(&run(modes, window, main, handheld, ultrawide, size));
        assert_eq!(got, want, "modes {modes:?}, window {window:?}, size {size:?}");
    }
}

#[test]
fn shapes_are_named_as_screens_are_sold() {
    for (size, name) in [
        ((1360, 768), "16:9"),
        ((3440, 1440), "21:9"),
        ((2560, 1080), "21:9"),
        ((1920, 1200), "16:10"),
        ((1280, 1024), "5:4"),
        ((7680, 1440), "48:9"),
        ((1600, 1024), "25:16"),
        ((1856, 1000), "1.86:1"),
    ] {
        assert_eq!(shape(size), name, "{size:?}");
    }
    assert_eq!(parse_list("1920x1080, 2560X1080;junk 800x600"), [(1920, 1080), (2560, 1080), (800, 600)]);
}

#[test]
fn the_default_is_the_games_or_a_smaller_screens_own() {
    for (screen, want) in [
        ((1280, 800), (1280, 800)),
        ((1366, 768), (1360, 768)),
        ((2560, 1080), (2560, 1080)),
        ((3840, 2160), (2560, 1440)),
        ((3440, 1440), (2560, 1440)),
        ((800, 1280), (2560, 1440)),
    ] {
        assert_eq!(default_size(Some(screen)), want, "{screen:?}");
    }
    assert_eq!(default_size(None), (2560, 1440));
}

#[test]
fn another_monitors_shapes_are_offered_and_the_sizes_stay() {
    let mut o = run("", (1920, 1080), (1920, 1080), false, true, (0, 0));
    let (mut before, mut after) = (LsCapabilities::default(), LsCapabilities::default());
    o.capabilities(&mut before);
    o.follow(Screens { modes: Vec::new(), window: Some((3440, 1440)), main: Some((1920, 1080)) });
    o.capabilities(&mut after);
    assert_eq!(before.sizes().len(), after.sizes().len());
    let names: Vec<String> = after.aspects().into_iter().map(|a| a.0).collect();
    assert_eq!(names, ["16:9", "21:9", "32:9"]);
    assert_eq!(after.aspect_monitors, 0b010, "the window's monitor is the 21:9 one");
    assert_ne!(before.generation, after.generation);
    // (a size chosen while running brings its shape too)
    o.chose((1920, 1200));
    o.capabilities(&mut after);
    assert!(after.aspects().iter().any(|a| a.0 == "16:10"));
}

/// Custom is always the list's last entry: the player's own size (the one started with, or one typed since: the one
/// before kept for its shape), else empty; a size the list has is never Custom.
#[test]
fn custom_is_last_empty_or_the_players_own_size() {
    let custom = |o: &Output| {
        let mut c = LsCapabilities::default();
        o.capabilities(&mut c);
        let last = *c.sizes().last().expect("a Custom entry");
        assert_eq!(last.custom, 1, "Custom last");
        assert_eq!(c.sizes().iter().filter(|z| z.custom == 1).count(), 1, "one Custom");
        (u32::from(last.w), u32::from(last.h))
    };
    let mut o = run("", (1920, 1080), (1920, 1080), false, true, (0, 0));
    assert_eq!(custom(&o), (0, 0), "none of the player's own: empty");
    o.chose((2560, 1440));
    assert_eq!(custom(&o), (0, 0), "a listed size is not Custom");
    o.chose((3440, 1440));
    assert_eq!(custom(&o), (3440, 1440), "a size typed is Custom");
    o.chose((1920, 1200));
    assert_eq!(custom(&o), (1920, 1200), "the next one typed");
    let mut c = LsCapabilities::default();
    o.capabilities(&mut c);
    assert!(c.aspects().iter().any(|a| a.0 == "21:9"), "the one before kept for its shape");
    let started = run("", (1920, 1080), (1920, 1080), false, true, (3000, 1250));
    assert_eq!(custom(&started), (3000, 1248), "the size started with, rounded down to 8");
}

/// The window moved to another monitor: its shapes are offered, Custom stays as it was (a size of the player's own
/// its size, an empty one empty), whatever modes that monitor has.
#[test]
fn a_monitor_followed_leaves_custom_as_it_was() {
    let custom = |o: &Output| {
        let mut c = LsCapabilities::default();
        o.capabilities(&mut c);
        let last = *c.sizes().last().expect("a Custom entry");
        (u32::from(last.w), u32::from(last.h))
    };
    let other = || Screens {
        modes: parse_list("3440x1440,2560x1080,3840x1600"),
        window: Some((3440, 1440)),
        main: Some((1920, 1080)),
    };
    let mut set = run("", (1920, 1080), (1920, 1080), false, true, (3000, 1250));
    set.follow(other());
    assert_eq!(custom(&set), (3000, 1248), "a size of the player's own keeps its size");
    let mut empty = run("", (1920, 1080), (1920, 1080), false, true, (0, 0));
    empty.follow(other());
    assert_eq!(custom(&empty), (0, 0), "an empty Custom stays empty");
    let mut c = LsCapabilities::default();
    empty.capabilities(&mut c);
    assert!(c.aspects().iter().any(|a| a.0 == "21:9"), "the monitor's shape offered");
}

/// More sizes than the menu's 64 choices hold (the game's own and Custom with them): the largest LISTED kept, and a
/// size chosen past them is Custom.
#[test]
fn past_the_menus_choices_the_largest_are_listed_and_a_size_past_them_is_custom() {
    let list: Vec<String> =
        (0..80).map(|i| format!("{}x{}", 1280 + 32 * i, (1280 + 32 * i) * 9 / 16 / 8 * 8)).collect();
    let smallest = (1280, 720);
    let start = Start { ultrawide: true, size: smallest, forced_modes: Some(list.join(",")), ..Start::default() };
    let o = Output::new(start, Screens { modes: Vec::new(), window: Some((1920, 1080)), main: Some((1920, 1080)) });
    let mut c = LsCapabilities::default();
    o.capabilities(&mut c);
    assert_eq!(c.sizes().len(), LISTED + 1, "the sizes listed and Custom");
    let last = c.sizes()[LISTED];
    assert_eq!(
        (last.custom, u32::from(last.w), u32::from(last.h)),
        (1, smallest.0, smallest.1),
        "the size cut is Custom"
    );
    assert!(c.sizes()[..LISTED].iter().all(|z| u32::from(z.w) > 1280 + 32 * 17), "the largest kept");
}

#[test]
fn a_wide_picture_keeps_a_native_size_past_the_budget() {
    assert_eq!(wide_picture((7680, 2160), 32.0 / 9.0, 5120.0 * 2160.0, false), (7680, 2160));
    assert_eq!(wide_picture((3840, 2160), 32.0 / 9.0, 5120.0 * 2160.0, false), (6256, 1760));
}

#[test]
fn a_screens_modes_become_the_sizes_the_game_takes() {
    // (a 21:9 monitor's list as Windows gives it: every refresh rate again, a portrait mode, odd sizes, too small)
    let modes = parse_list(
        "640x480,800x600,1024x768,1280x720,1280x1024,1366x768,1600x900,1680x1050,1920x1080,1920x1080,1920x1200,\
         2560x1080,3440x1440,3440x1440,1080x1920,320x240,7680x4320,5120x1440;3840x1600 2560x1440,junk,720x576",
    );
    assert_eq!(modes.len(), 21);
    let want = "640x480 720x576 800x600 1024x768 1280x720 1280x1024 1360x768 1600x896 1680x1048 1920x1080 1920x1200 \
                2560x1080 2560x1440 3440x1440 3840x1600 5120x1440";
    let text = |v: &[Size]| v.iter().map(|(w, h)| format!("{w}x{h}")).collect::<Vec<_>>().join(" ");
    assert_eq!(text(&offered(&modes)), want);
    assert_eq!(shapes(&offered(&modes)), ["5:4", "4:3", "16:10", "16:9", "21:9", "32:9"]);
    assert_eq!(
        text(&with_common(&offered(&parse_list("1024x768,1280x720,1920x1080")))),
        "1024x768 1280x720 1280x960 1440x1080 1600x1200 1920x1080 1920x1440 2048x1536 2560x1440 2880x2160 3200x1800 \
         3840x2160 5120x2880"
    );
    assert_eq!(text(&with_common(&[(3440, 1440)])), "2560x1080 3440x1440 3840x1600 5120x2160");
    for c in COMMON {
        assert!(valid(c) && rounded(c) == c && !shape(c).contains('.'), "{c:?}");
    }
    assert!(!own_shape((1920, 1080)) && !own_shape((1600, 896)) && !own_shape((0, 0)));
    assert!(own_shape((2560, 1080)) && own_shape((1920, 1200)) && own_shape((5760, 1080)));
    assert!(valid((7680, 2160)) && !valid((7680, 4320)));
    assert_eq!(wide_picture((5120, 2800), 5120.0 / 2800.0, 5120.0 * 2160.0, false), (5120, 2800));
    // (a run's budget caps a native output too)
    let capped = wide_picture((7680, 2160), 32.0 / 9.0, 8_294_400.0, true);
    assert!(u64::from(capped.0) * u64::from(capped.1) <= 8_294_400);
}

#[test]
fn ultrawide_on_is_the_screens_shape_as_the_aspect_ratio_has_it() {
    let o = run("1920x1080,2560x1080", (1920, 1080), (1920, 1080), false, false, (0, 0));
    assert!(o.follows_screen((0, 0), false), "16:9 on a 16:9 screen");
    assert!(!o.follows_screen((2560, 1080), true), "21:9 chosen on a 16:9 screen");
    let o = run("1920x1080,3440x1440", (3440, 1440), (3440, 1440), false, false, (0, 0));
    assert!(!o.follows_screen((1920, 1080), false), "16:9 chosen on a 21:9 screen");
    assert!(o.follows_screen((1920, 1080), true));
    assert!(o.follows_screen((3440, 1440), false));
}

/// A size offered and its picture.
type Listed = ((u16, u16), (u16, u16));

/// Each size offered and its picture, Custom left out.
fn pictures(o: &Output) -> Vec<Listed> {
    let mut c = LsCapabilities::default();
    o.capabilities(&mut c);
    c.sizes().iter().filter(|z| z.custom == 0).map(|z| ((z.w, z.h), (z.picture_w, z.picture_h))).collect()
}

#[test]
fn a_headsets_pictures_take_an_eyes_shape_and_its_sizes_stay() {
    // (a 0.9 display, Monitor's shape: with the VR Headset row on, 2560 x 1440 makes the 1296 x 1440 picture the run
    // makes; a screen's stays 2560 x 1440, none narrower than 5:4. The sizes offered are the same)
    let list = |headset: bool| {
        let start = Start { headset, ultrawide: true, size: (2560, 1440), ..Start::default() };
        pictures(&Output::new(
            start,
            Screens { modes: Vec::new(), window: Some((1296, 1440)), main: Some((1296, 1440)) },
        ))
    };
    let (eye, screen) = (list(true), list(false));
    let sizes = |l: &[Listed]| l.iter().map(|z| z.0).collect::<Vec<_>>();
    assert_eq!(sizes(&eye), sizes(&screen));
    let at = |l: &[Listed]| l.iter().find(|z| z.0 == (2560, 1440)).map(|z| z.1);
    assert_eq!(at(&eye), Some((1296, 1440)));
    assert_eq!(at(&screen), Some((2560, 1440)));
}
