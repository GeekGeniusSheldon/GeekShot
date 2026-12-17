use super::*;

/// One line of what the capabilities hold, as the old renderer's output engine printed it (the golden lines below were
/// taken from that C++ before it was removed): each size and its picture (`n` the screen's own), the player's own size
/// (`c`), the Aspect ratio's value past its own (`*` the monitor's shape, `?` Monitor's shape where it is not known:
/// the old engine listed every shape, the monitor's among them) and the default size. An empty Custom (no
/// size of the player's own) is not printed: the old engine had none. A 16:9 size's picture is its own now (the old
/// engine widened it where the Aspect ratio followed the monitor; the Aspect ratio moves the Output resolution instead),
/// and a new install's size is the default at the monitor's shape there.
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
            "sizes: 1280x720>1280x720 1920x1080>1920x1080n 2560x1080>2560x1080 2560x1440>2560x1440 3200x1800>3200x1800 3440x1440>3440x1440 3840x1080>3840x1080 3840x1600>3840x1600 3840x2160>3840x2160 5120x1440>5120x1440 5120x2160>5120x2160 5120x2880>5120x2880; aspects: 16:9* 21:9 32:9; boot: 1920x1080",
        ),
        (
            "",
            (3440, 1440),
            (3440, 1440),
            false,
            true,
            (3440, 1440),
            "sizes: 1280x720>1280x720 1920x1080>1920x1080 2560x1080>2560x1080 2560x1440>2560x1440 3200x1800>3200x1800 3440x1440>3440x1440n 3840x1080>3840x1080 3840x1600>3840x1600 3840x2160>3840x2160 5120x1440>5120x1440 5120x2160>5120x2160 5120x2880>5120x2880; aspects: 21:9* 32:9; boot: 3440x1440",
        ),
        (
            "1920x1080,2560x1440,5120x1440,3840x1080",
            (5120, 1440),
            (5120, 1440),
            false,
            true,
            (0, 0),
            "sizes: 1280x720>1280x720 1920x1080>1920x1080 2560x1080>2560x1080 2560x1440>2560x1440 3200x1800>3200x1800 3440x1440>3440x1440 3840x1080>3840x1080 3840x1600>3840x1600 3840x2160>3840x2160 5120x1440>5120x1440n 5120x2160>5120x2160 5120x2880>5120x2880; aspects: 32:9* 21:9; boot: 5120x1440",
        ),
        (
            "",
            (0, 0),
            (0, 0),
            false,
            true,
            (1360, 768),
            // (no screen and no modes: the sizes offered before, 16:9 ones too, and the common ones)
            "sizes: 1280x720>1280x720 1920x1080>1920x1080 2560x1080>2560x1080 2560x1440>2560x1440 3200x1800>3200x1800 3440x1440>3440x1440 3840x1080>3840x1080 3840x1600>3840x1600 3840x2160>3840x2160 5120x1440>5120x1440 5120x2160>5120x2160 5120x2880>5120x2880 1360x768c; aspects: ?* 21:9 32:9; boot: 2560x1440",
        ),
        (
            "",
            (1280, 800),
            (1280, 800),
            false,
            true,
            (1280, 800),
            "sizes: 1280x720>1280x720 1280x800>1280x800n 1920x1080>1920x1080 1920x1200>1920x1200 2560x1080>2560x1080 2560x1440>2560x1440 2560x1600>2560x1600 2880x1800>2880x1800 3200x1800>3200x1800 3440x1440>3440x1440 3840x1080>3840x1080 3840x1600>3840x1600 3840x2160>3840x2160 3840x2400>3840x2400 5120x1440>5120x1440 5120x2160>5120x2160 5120x2880>5120x2880; aspects: 16:10* 21:9 32:9; boot: 1280x800",
        ),
        (
            "",
            (2560, 1440),
            (5120, 1440),
            false,
            false,
            (1920, 1080),
            "sizes: 1280x720>1280x720 1920x1080>1920x1080 2560x1080>2560x1080 2560x1440>2560x1440n 3200x1800>3200x1800 3440x1440>3440x1440 3840x1080>3840x1080 3840x1600>3840x1600 3840x2160>3840x2160 5120x1440>5120x1440 5120x2160>5120x2160 5120x2880>5120x2880; aspects: 16:9* 21:9 32:9; boot: 2560x1440",
        ),
        (
            "1280x720,1920x1080,2560x1440,3840x2160,7680x4320",
            (3840, 2160),
            (3840, 2160),
            false,
            true,
            (3000, 1200),
            "sizes: 1280x720>1280x720 1920x1080>1920x1080 2560x1080>2560x1080 2560x1440>2560x1440 3200x1800>3200x1800 3440x1440>3440x1440 3840x1080>3840x1080 3840x1600>3840x1600 3840x2160>3840x2160n 5120x1440>5120x1440 5120x2160>5120x2160 5120x2880>5120x2880 3000x1200c; aspects: 16:9* 21:9 5:2 32:9; boot: 2560x1440",
        ),
        (
            "",
            (5120, 1440),
            (5120, 1440),
            true,
            true,
            (3840, 2160),
            // (the Handheld profile: the game's 16:9 and the monitor's shape alone, its own size whatever the size)
            "sizes: 1280x720>1280x720 1920x1080>1920x1080 2560x1080>2560x1080 2560x1440>2560x1440 3200x1800>3200x1800 3440x1440>3440x1440 3840x1080>3840x1080 3840x1600>3840x1600 3840x2160>3840x2160 5120x1440>5120x1440 5120x2160>5120x2160 5120x2880>5120x2880; aspects: 32:9*; boot: 2560x1440",
        ),
        (
            "1920x1200,2560x1600,3840x2400",
            (2560, 1600),
            (2560, 1600),
            false,
            true,
            (3840, 2160),
            "sizes: 1280x800>1280x800 1920x1200>1920x1200 2560x1080>2560x1080 2560x1600>2560x1600n 2880x1800>2880x1800 3440x1440>3440x1440 3840x1080>3840x1080 3840x1600>3840x1600 3840x2400>3840x2400 5120x1440>5120x1440 5120x2160>5120x2160 3840x2160c; aspects: 16:10* 21:9 32:9; boot: 2304x1440",
        ),
        (
            "",
            (3440, 1440),
            (3440, 1440),
            false,
            true,
            (1920, 1200),
            "sizes: 1280x720>1280x720 1920x1080>1920x1080 2560x1080>2560x1080 2560x1440>2560x1440 3200x1800>3200x1800 3440x1440>3440x1440n 3840x1080>3840x1080 3840x1600>3840x1600 3840x2160>3840x2160 5120x1440>5120x1440 5120x2160>5120x2160 5120x2880>5120x2880 1920x1200c; aspects: 21:9* 16:10 32:9; boot: 3440x1440",
        ),
        (
            "",
            (1080, 1920),
            (1080, 1920),
            false,
            true,
            (0, 0),
            "sizes: 1280x720>1280x720 1920x1080>1920x1080 2560x1080>2560x1080 2560x1440>2560x1440 3200x1800>3200x1800 3440x1440>3440x1440 3840x1080>3840x1080 3840x1600>3840x1600 3840x2160>3840x2160 5120x1440>5120x1440 5120x2160>5120x2160 5120x2880>5120x2880; aspects: ?* 21:9 32:9; boot: 2560x1440",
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
    assert_eq!(before.aspects()[0], ("16:9".to_owned(), true));
    // (the Aspect ratio's monitor's shape is the one the host widened to at the start, not the window's now)
    assert_eq!(after.aspects()[0], ("16:9".to_owned(), true), "started on the 16:9 one");
    assert!(o.summary().contains("shapes 16:9, 21:9, 32:9"), "{}", o.summary());
    assert_ne!(before.generation, after.generation);
    // (a size chosen while running brings its shape too)
    o.chose((1920, 1200));
    assert!(o.summary().contains("16:10"), "{}", o.summary());
}

/// The Aspect ratio's monitor's shape is the one the host widened the picture to: the window's monitor as read before
/// there was a window (the saved fullscreen monitor when Fullscreen is on, else the main one), kept while the window
/// moves to another.
#[test]
fn the_aspect_ratios_monitor_is_the_one_the_host_widened_to() {
    let shape = |o: &Output| {
        let mut c = LsCapabilities::default();
        o.capabilities(&mut c);
        c.aspects().into_iter().filter(|(_, own)| *own).collect::<Vec<_>>()
    };
    let at = |w: u32, h: u32| Screens { modes: Vec::new(), window: Some((w, h)), main: Some((1920, 1080)) };
    // (Fullscreen saved on a 21:9 monitor beside a 16:9 main one: the host widens to 21:9)
    let mut o = run("", (3440, 1440), (1920, 1080), false, true, (0, 0));
    assert_eq!(shape(&o), [("21:9".to_owned(), true)]);
    // (the window there, then moved to the 16:9 main monitor: the picture is still the one widened at the start)
    o.relist(at(3440, 1440));
    o.follow(at(1920, 1080));
    assert_eq!(shape(&o), [("21:9".to_owned(), true)], "the window moved");
    // (windowed on the 16:9 main monitor, moved to the 21:9: still 16:9)
    let mut o = run("", (1920, 1080), (1920, 1080), false, true, (0, 0));
    o.relist(at(1920, 1080));
    o.follow(at(3440, 1440));
    assert_eq!(shape(&o), [("16:9".to_owned(), true)], "the window moved to the 21:9 monitor");
}

/// A listed size chosen keeps its shape when the list is read again from a monitor that lists none of that shape: the
/// Aspect ratio still names it (BeanBot F16).
#[test]
fn a_size_chosen_stays_listed_when_the_list_is_read_again() {
    let screen = Some((1920, 1080));
    let mut o = Output::new(
        Start::default(),
        Screens { modes: vec![(1920, 1200), (1920, 1080)], window: screen, main: screen },
    );
    assert!(o.all().contains(&(1920, 1200)), "listed from the modes");
    o.chose((1920, 1200));
    o.relist(Screens { modes: vec![(1920, 1080)], window: screen, main: screen });
    assert!(o.all().contains(&(1920, 1200)), "still listed: {:?}", o.all());
    assert!(o.aspect_shapes().iter().any(|s| s == "16:10"), "{:?}", o.aspect_shapes());
    assert!(o.aspect_value((1920, 1200)).is_some());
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
    o.chose((2880, 1200));
    assert_eq!(custom(&o), (2880, 1200), "a size typed is Custom");
    o.chose((1920, 1200));
    assert_eq!(custom(&o), (1920, 1200), "the next one typed");
    assert!(o.summary().contains("21:9"), "the one before kept for its shape: {}", o.summary());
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
    // (the monitor's shape the host widened to at the start: the window's 21:9 now is not)
    assert_eq!(c.aspects()[0], ("16:9".to_owned(), true), "the started monitor's shape offered");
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
    let surround = Ratio::new(32, 9);
    assert_eq!(wide_size::wide_picture((7680, 2160), surround, wide_size::WIDE_MAX_PX, false), (7680, 2160));
    assert_eq!(wide_size::wide_picture((3840, 2160), surround, wide_size::WIDE_MAX_PX, false), (6256, 1760));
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
        "1024x768 1280x720 1280x960 1440x1080 1600x1200 1920x1080 1920x1440 2048x1536 2560x1080 2560x1440 2880x2160 \
         3200x1800 3440x1440 3840x1080 3840x1600 3840x2160 5120x1440 5120x2160 5120x2880",
        "the screen's shapes' common sizes, and the ultrawide ones whatever the screen"
    );
    assert_eq!(text(&with_common(&[(3440, 1440)])), "2560x1080 3440x1440 3840x1080 3840x1600 5120x1440 5120x2160");
    for c in COMMON {
        assert!(valid(c) && rounded(c) == c && !shape(c).contains('.'), "{c:?}");
    }
    assert!(!own_shape((1920, 1080)) && !own_shape((1600, 896)) && !own_shape((0, 0)));
    assert!(own_shape((2560, 1080)) && own_shape((1920, 1200)) && own_shape((5760, 1080)));
    assert!(valid((7680, 2160)) && !valid((7680, 4320)));
    let own = Ratio::of((5120, 2800));
    assert_eq!(wide_size::wide_picture((5120, 2800), own, wide_size::WIDE_MAX_PX, false), (5120, 2800));
    // (a run's budget caps a native output too)
    let capped = wide_size::wide_picture((7680, 2160), Ratio::new(32, 9), 8_294_400, true);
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

/// The Aspect ratio and the Output resolution move each other, one picture: a 16:9 size (the game's own too) at the
/// monitor's shape keeps its height, its width at the monitor's ratio in multiples of 8, as the host widens; the way
/// back is the 16:9 size at that height; past the widening budget the shape at fewer pixels, the host's picture.
#[test]
fn the_aspect_ratio_moves_the_output_resolution_to_its_shape_and_back() {
    const M: u64 = wide_size::WIDE_MAX_PX;
    let uw = Ratio::of((3440, 1440));
    let cases = [
        (uw, (1920, 1080), (2584, 1080)),
        (uw, (2560, 1440), (3440, 1440)),
        (uw, GAME, (2752, 1152)),
        (Ratio::of((2560, 1080)), (1920, 1080), (2560, 1080)),
        (Ratio::new(32, 9), (2560, 1440), (5120, 1440)),
        (Ratio::new(16, 10), (1920, 1080), (1728, 1080)),
        (Ratio::new(4, 3), (2560, 1440), (1920, 1440)),
        (Ratio::new(5, 4), (1920, 1080), (1352, 1080)),
    ];
    for (r, from, to) in cases {
        assert_eq!(monitor_size(from, r, M, false), Some(to), "{from:?} at {r:?}");
        assert!(valid(to), "{to:?}");
        assert_eq!(game_size(to, r), Some(from), "{to:?} back at {r:?}");
    }
    assert_eq!(monitor_size((5120, 2880), uw, M, false), Some((5120, 2144)), "6880x2880 past the budget: shorter");
    assert_eq!(monitor_size((5120, 2880), uw, 20_000_000, true), None, "6880x2880: a budget past the switch's range");
    let most = wide_size::max_pixels(Some("20000000"));
    assert!(monitor_size((5120, 2880), uw, most, true).is_some_and(valid), "the switch's budget is capped");
    // (past the widening budget: the picture the host draws, the shape at fewer pixels, and back to the same size)
    assert_eq!(monitor_size((3840, 2160), Ratio::new(32, 9), M, false), Some((6256, 1760)));
    assert_eq!(monitor_size((3840, 2160), Ratio::new(32, 9), 8_294_400, true), Some((5400, 1520)), "HOS_WIDE_MAX_PX");
    assert_eq!(monitor_size((3840, 2160), Ratio::new(32, 9), 7680 * 2160, true), Some((7680, 2160)));
    assert_eq!(monitor_size((3840, 2160), uw, M, false), Some((5120, 2144)));
    for (p, r) in [((6256, 1760), Ratio::new(32, 9)), ((5120, 2144), uw)] {
        assert_eq!(wide_size::wide_picture(p, r, M, false), p, "{p:?}: the host draws it as it is");
    }
    assert_eq!(monitor_size((1920, 1080), Ratio::GAME, M, false), None, "a 16:9 monitor: one picture");
    assert_eq!(monitor_size((1920, 1080), Ratio::NONE, M, false), None, "a monitor not known");
    assert_eq!(monitor_size((1920, 1080), Ratio::of((1080, 1920)), M, false), None, "portrait: the game's 16:9");
    assert_eq!(monitor_size((1024, 768), uw, M, false), None, "a size of another shape");
    assert_eq!(game_size((1024, 768), uw), None, "a third shape: no way back");
}

/// A file's Aspect ratio where the two rows part takes the picture its Output resolution draws; a 16:9 size with the
/// monitor's shape is left to follow the monitor each run starts on.
#[test]
fn a_files_pair_takes_the_aspect_ratio_its_size_draws() {
    const M: u64 = wide_size::WIDE_MAX_PX;
    let uw = Ratio::of((3440, 1440));
    assert_eq!(pair_move((1920, 1080), uw, true, false, M, false), None, "follows the monitor: 2584x1080 here");
    assert_eq!(pair_move((3840, 2160), uw, true, false, M, false), None, "past the budget too: 5120x2144 here");
    assert_eq!(pair_move((1920, 1080), uw, false, false, M, false), None);
    // (what the host draws for those, the menu's move: the smallest output on a 5:4 monitor 640 wide, taller)
    assert_eq!(monitor_size((1920, 1080), uw, M, false), Some((2584, 1080)));
    assert_eq!(monitor_size((640, 360), Ratio::new(5, 4), M, false), Some((640, 512)));
    let big = pair_move((5120, 2880), uw, true, false, 20_000_000, true);
    assert_eq!(big, Some(false), "past what the game draws (a budget past the switch's range)");
    assert_eq!(pair_move(GAME, uw, true, false, M, false), Some(false), "the game's own: never widened");
    assert_eq!(pair_move((0, 0), uw, true, false, M, false), Some(false), "0x0: the game's own");
    assert_eq!(pair_move((2560, 1080), uw, false, false, M, false), Some(true), "the monitor's shape");
    assert_eq!(pair_move((2560, 1080), uw, true, false, M, false), None);
    assert_eq!(
        pair_move((1024, 768), uw, true, false, M, false),
        None,
        "a third shape: its own picture, the row shows it"
    );
    assert_eq!(pair_move((1920, 1080), Ratio::GAME, true, false, M, false), None, "a 16:9 monitor");
    // (a headset at an eye's shape: a 16:9 size with the monitor's shape, the game's own too, draws the eye; a
    //  screen's 1.1 takes the game's own to 16:9 as before)
    let eye = Ratio::of((1584, 1440));
    assert_eq!(pair_move(GAME, eye, true, true, M, false), None, "the game's own: the eye's 1584x1440");
    assert_eq!(pair_move((2560, 1440), eye, true, true, M, false), None);
    assert_eq!(pair_move(GAME, eye, true, false, M, false), Some(false), "a screen's");
    assert_eq!(pair_move(GAME, Ratio::of((1296, 1440)), true, true, M, false), None, "0.9: one picture to the rows");
}

/// The Aspect ratio's shapes past its own two, and the two rows moving each other through them: a shape chosen moves
/// the Output resolution to a size of it at the height of the 16:9 size it stands for (4:3 from 1920x1080: 1440x1080),
/// and an Output resolution of a shape of its own shows that shape in the Aspect ratio; the game's 16:9 and the
/// monitor's shape bring it back. On a 16:9 monitor and on a 21:9 one.
#[test]
fn a_shape_chosen_moves_the_output_and_the_output_shows_its_shape() {
    let at = |screen: Size| {
        let start = Start { ultrawide: true, ..Start::default() };
        let modes = vec![screen, (1920, 1080), (1440, 1080), (2560, 1080), (1920, 1200), (1280, 1024)];
        Output::new(start, Screens { modes, window: Some(screen), main: Some(screen) })
    };
    let value = |o: &Output, name: &str| {
        2 + i64::try_from(o.aspect_shapes().iter().position(|s| s == name).expect(name)).expect("small")
    };

    // (a 16:9 monitor: every shape but 16:9 past the two, narrowest first)
    let o = at((1920, 1080));
    let shapes = o.aspect_shapes();
    assert!(!shapes.iter().any(|s| s == "16:9"), "16:9 is the row's own: {shapes:?}");
    for name in ["5:4", "4:3", "16:10", "21:9", "32:9"] {
        assert!(shapes.iter().any(|s| s == name), "{name} offered: {shapes:?}");
    }
    let ratios: Vec<f64> = shapes
        .iter()
        .filter_map(|s| s.split_once(':'))
        .map(|(w, h)| w.parse::<f64>().expect("w") / h.parse::<f64>().expect("h"))
        .collect();
    assert!(ratios.windows(2).all(|w| w[0] < w[1]), "narrowest first: {shapes:?}");
    let mut c = LsCapabilities::default();
    o.capabilities(&mut c);
    let listed: Vec<(String, bool)> = c.aspects();
    assert_eq!(listed[0], ("16:9".to_owned(), true), "the monitor's first, value 1");
    assert_eq!(listed[1..].iter().map(|(n, _)| n.clone()).collect::<Vec<_>>(), shapes, "then the shapes, 2 on");
    // (the menu without the run's Output, the fake game's, shows the same by the capabilities alone)
    for size in o.all().into_iter().chain([(1440, 1080), (1352, 1080), (1728, 1080), (1192, 896)]) {
        assert_eq!(caps_aspect_value(&c, size), o.aspect_value(size), "{size:?}");
    }

    // (the Aspect ratio moves the Output resolution: the user's example, 4:3 from 1920x1080)
    let four_three = value(&o, "4:3");
    assert_eq!(o.aspect_output((1920, 1080), four_three), Some((1440, 1080)), "4:3 at 1080");
    assert_eq!(o.aspect_output((1920, 1080), value(&o, "16:10")), Some((1728, 1080)), "16:10 at 1080, not listed");
    assert_eq!(o.aspect_output((1920, 1080), value(&o, "21:9")), Some((2560, 1080)), "the listed 21:9 at 1080");
    assert_eq!(o.aspect_output((2560, 1440), four_three), Some((1920, 1440)), "a common 4:3 size at 1440");
    assert_eq!(o.aspect_output((1600, 896), four_three), Some((1192, 896)), "none listed: 4:3 at 896, by 8");
    assert_eq!(o.aspect_output(GAME, four_three), Some((1536, 1152)), "the game's own: 4:3 at its 1152");
    // (and back: the game's 16:9 at the same height, either of the row's two on a 16:9 monitor)
    assert_eq!(o.aspect_output((1440, 1080), 0), Some((1920, 1080)));
    assert_eq!(o.aspect_output((1440, 1080), 1), Some((1920, 1080)), "a 16:9 monitor: its shape is the game's");
    assert_eq!(o.aspect_output((1920, 1080), 1), None, "one picture already");
    assert_eq!(o.aspect_output((1440, 1080), four_three), None, "that shape already");
    assert_eq!(o.aspect_output((1440, 1080), value(&o, "21:9")), Some((2560, 1080)), "shape to shape, its height");
    assert_eq!(o.aspect_output((1920, 1080), 2 + i64::try_from(shapes.len()).expect("small")), None, "past them");

    // (the Output resolution moves the Aspect ratio: a shape of its own shows as itself, a 16:9 size as saved)
    assert_eq!(o.aspect_value((1440, 1080)), Some(four_three));
    assert_eq!(o.aspect_value((1024, 768)), Some(four_three), "any 4:3 size");
    assert_eq!(o.aspect_value((2560, 1080)), Some(value(&o, "21:9")));
    assert_eq!(o.aspect_value((1920, 1080)), None, "16:9: the saved 0 or 1");
    assert_eq!(o.aspect_value(GAME), None);
    // (every shape offered round trips: its size shows it, and the game's 16:9 brings back the 16:9 size)
    for name in &shapes {
        let v = value(&o, name);
        let to = o.aspect_output((1920, 1080), v).unwrap_or_else(|| panic!("{name}: a size"));
        assert_eq!(o.aspect_value(to), Some(v), "{name}: {to:?} shows it");
        assert!(valid(to), "{name}: {to:?} drawn");
    }

    // (a 21:9 monitor: its shape is the row's value 1, not among the shapes; a 4:3 size reaches it and comes back)
    let o = at((3440, 1440));
    assert!(!o.aspect_shapes().iter().any(|s| s == "21:9" || s == "16:9"), "{:?}", o.aspect_shapes());
    let four_three = value(&o, "4:3");
    assert_eq!(o.aspect_output((1920, 1080), four_three), Some((1440, 1080)));
    assert_eq!(o.aspect_output((2584, 1080), four_three), Some((1440, 1080)), "from the monitor's shape: its height");
    assert_eq!(o.aspect_output((1440, 1080), 1), Some((2584, 1080)), "4:3 to the monitor's: its picture at 1080");
    assert_eq!(o.aspect_output((1440, 1080), 0), Some((1920, 1080)));
    assert_eq!(o.aspect_value((1440, 1080)), Some(four_three));
    assert_eq!(o.aspect_value((2560, 1080)), None, "the monitor's shape: the saved value, 1");
    assert_eq!(o.output_aspect((2560, 1080)), Some(true));
    assert_eq!(o.output_aspect((1440, 1080)), None, "a shape of its own: the saved line kept, the row shows it");

    // (the move kept: back from a shape to the size it came from, not the 16:9 one at its height)
    let mut o = at((1920, 1080));
    let four_three = value(&o, "4:3");
    assert_eq!(o.aspect_output((1192, 896), 0), Some((1592, 896)), "no move kept: the 16:9 width at 896");
    let to = o.aspect_output((1600, 896), four_three).expect("a 4:3 size");
    o.keep_move((1600, 896), to);
    assert_eq!(o.aspect_output(to, 0), Some((1600, 896)), "back as it went");
}

/// The run's Output: the Aspect ratio's moves at the monitor the host widened to, and the Aspect ratio an Output
/// resolution draws; a new install's size is the default at the monitor's shape where the Aspect ratio says so.
#[test]
fn the_output_moves_with_the_aspect_ratio_at_the_widened_to_monitor() {
    let screen = Some((3440, 1440));
    let start = Start { ultrawide: true, ..Start::default() };
    let o = Output::new(start, Screens { modes: vec![(3440, 1440)], window: screen, main: screen });
    assert_eq!(o.aspect_output((1920, 1080), 1), Some((2584, 1080)));
    assert_eq!(o.aspect_output((2584, 1080), 0), Some((1920, 1080)));
    assert_eq!(o.aspect_output((5120, 2880), 1), Some((5120, 2144)), "the budget's picture");
    // (a triple screen wider than 48:9: its pictures are 48:9, still its shape, and come back)
    let triple = Some((7680, 1080));
    let start = Start { ultrawide: true, ..Start::default() };
    let mut wide =
        Output::new(start, Screens { modes: vec![(7680, 1080), (1920, 1080)], window: triple, main: triple });
    assert_eq!(wide.aspect_output((1920, 1080), 1), Some((5760, 1080)));
    assert_eq!(wide.output_aspect((5760, 1080)), Some(true), "the monitor's shape, not a third one");
    assert_eq!(wide.aspect_output((5760, 1080), 0), Some((1920, 1080)));
    // (and, once that size is listed (Custom), never a shape of its own to pick, which would show as the monitor's)
    wide.chose((5760, 1080));
    assert!(!wide.aspect_shapes().iter().any(|s| s == "48:9"), "{:?}", wide.aspect_shapes());
    assert_eq!(wide.aspect_value((5760, 1080)), None);
    // (a 5:4 monitor at the smallest output: the row says the picture the host draws, 640x512, and comes back)
    let crt = Some((1280, 1024));
    let start = Start { ultrawide: true, ..Start::default() };
    let small = Output::new(start, Screens { modes: vec![(1280, 1024), (640, 360)], window: crt, main: crt });
    assert_eq!(small.aspect_output((640, 360), 1), Some((640, 512)), "not 448x360, under the game's 640");
    assert_eq!(small.aspect_output((640, 512), 0), Some((640, 360)));
    assert_eq!(o.output_aspect((3440, 1440)), Some(true));
    assert_eq!(o.output_aspect(GAME), Some(false));
    assert_eq!(o.output_aspect((1024, 768)), None);
    let mut c = LsCapabilities::default();
    o.capabilities(&mut c);
    assert_eq!((c.boot_output_w, c.boot_output_h), (3440, 1440), "2560x1440 at the monitor's shape");
    // (a new install's default of a shape of its own, a 16:10 main screen's, stays: the host started it as it is)
    let start = Start { ultrawide: true, ..Start::default() };
    let laptop =
        Output::new(start, Screens { modes: vec![(1280, 800), (3440, 1440)], window: screen, main: Some((1280, 800)) });
    let mut own = LsCapabilities::default();
    laptop.capabilities(&mut own);
    assert_eq!((own.boot_output_w, own.boot_output_h), (1280, 800));
    let o = Output::new(Start::default(), Screens { modes: vec![(3440, 1440)], window: screen, main: screen });
    o.capabilities(&mut c);
    assert_eq!((c.boot_output_w, c.boot_output_h), (2560, 1440), "the game's 16:9");
}

/// An options line's Output resolution as the host reads it (sscanf's "%u%*[xX]%u", then atoi), and the way back to 16:9 by a listed size: a size comes
/// back as it went (1360x768 at 21:9 is 1832x768, back 1360x768, not 1368x768), and none the game cannot draw.
#[test]
fn a_size_comes_back_as_it_went_and_lines_read_as_the_host_reads_them() {
    for (line, size) in [
        ("1920x1080", (1920, 1080)),
        (" 2584x 1080", (2584, 1080)),
        ("2584 x1080", GAME),
        ("1920xX1080", (1920, 1080)),
        ("1920x1080junk", (1920, 1080)),
        ("3abc", (1920, 1080)),
        ("x1080", GAME),
        ("+1920x+1080", (1920, 1080)),
        ("+3", (1920, 1080)),
        ("-3", GAME),
        ("-1920x1080", GAME),
        ("2583x1081", (2576, 1080)),
        ("0x0", GAME),
        ("100x100", GAME),
        ("0", GAME),
        ("1", (2560, 1440)),
        ("3", (1920, 1080)),
        ("9", GAME),
        ("", GAME),
    ] {
        assert_eq!(line_size(line), size, "{line:?}");
    }
    let screen = Some((3440, 1440));
    let o =
        Output::new(Start::default(), Screens { modes: vec![(3440, 1440), (1360, 768)], window: screen, main: screen });
    let wide = o.aspect_output((1360, 768), 1).expect("a 16:9 size");
    assert_eq!(wide, (1832, 768));
    assert_eq!(o.aspect_output(wide, 0), Some((1360, 768)), "the listed size, not 1368x768");
    let o = Output::new(
        Start::default(),
        Screens { modes: vec![(3440, 1440), (1360, 768), (1368, 768)], window: screen, main: screen },
    );
    assert_eq!(o.aspect_output(wide, 0), Some((1368, 768)), "its own size where that is listed");
    // (past the widening budget: the host's shorter picture, and back at its height, or as it went where the move is
    // kept: devices::aspect_output)
    let o = Output::new(
        Start::default(),
        Screens { modes: vec![(3440, 1440), (3840, 2160), (1920, 1080)], window: screen, main: screen },
    );
    assert_eq!(o.aspect_output((3840, 2160), 1), Some((5120, 2144)));
    assert_eq!(o.aspect_output((5120, 2144), 0), Some((3840, 2160)), "no move kept: the listed size nearest it");
    let surround = Some((5120, 1440));
    let mut o = Output::new(
        Start::default(),
        Screens { modes: vec![(5120, 1440), (3840, 2160), (3200, 1800)], window: surround, main: surround },
    );
    assert_eq!(o.aspect_output((3840, 2160), 1), Some((6256, 1760)));
    assert_eq!(o.aspect_output((3200, 1800), 1), Some((6256, 1760)), "the same picture");
    assert_eq!(o.aspect_output((6256, 1760), 0), Some((3840, 2160)), "no move kept: the listed size nearest it");
    assert_eq!(o.aspect_output((3128, 1760), 1), Some((6256, 1760)));
    for from in [(3200, 1800), (3840, 2160)] {
        o.keep_move(from, (6256, 1760));
        assert_eq!(o.aspect_output((6256, 1760), 0), Some(from), "{from:?}: back as it went");
    }
    assert_eq!(o.aspect_output((5120, 1440), 0), Some((2560, 1440)), "another size: the move kept is not its");
    // (the other way: 7680x2160 to the game's 16:9 and back, not to the budget's picture of 3840x2160)
    o.keep_move((7680, 2160), (3840, 2160));
    assert_eq!(o.aspect_output((3840, 2160), 1), Some((7680, 2160)), "back as it went");
    o.forget_move();
    assert_eq!(o.aspect_output((3840, 2160), 1), Some((6256, 1760)), "the player chose: no move kept");
    o.keep_move((3200, 1800), (6256, 1760));
    o.relist(Screens { modes: vec![(5120, 1440), (3840, 2160)], window: surround, main: surround });
    assert_eq!(o.aspect_output((6256, 1760), 0), Some((3200, 1800)), "kept as the list is read again");
    assert_eq!(o.aspect_output((2560, 1440), 1), Some((5120, 1440)), "within the budget: its height");
    assert_eq!(o.aspect_output((5120, 1440), 0), Some((2560, 1440)));
    let o =
        Output::new(Start::default(), Screens { modes: vec![(1600, 1200)], window: Some((1600, 1200)), main: None });
    // (5872x3304 is none the game draws: the largest listed 16:9 size under it, on a 4:3 monitor the game's own)
    assert_eq!(o.aspect_output((4400, 3304), 0), Some(GAME));
    let start = Start { ultrawide: true, aspect_set: true, ..Start::default() };
    let o = Output::new(start, Screens { modes: vec![(3440, 1440)], window: screen, main: screen });
    let mut c = LsCapabilities::default();
    o.capabilities(&mut c);
    assert_eq!((c.boot_output_w, c.boot_output_h), (2560, 1440), "HOS_ASPECT: no monitor's shape for a new install");
}

/// BeanBot's review of the pair: a tall size goes back to a 16:9 size the game takes (F2), a size past 1 % of 16:9 is a
/// shape of its own by name too, so its choice moves to it (F3), and the shapes cut to what the capabilities hold keep
/// the start's and the player's own (F7).
#[test]
fn every_shape_offered_is_one_the_moves_reach_and_a_tall_size_comes_back() {
    let at = |screen: Size, size: Size| {
        let start = Start { ultrawide: true, size, ..Start::default() };
        let modes = vec![screen, (1920, 1080), (1440, 1080), (2560, 1080), (1920, 1200), (1280, 1024)];
        Output::new(start, Screens { modes, window: Some(screen), main: Some(screen) })
    };
    let value = |o: &Output, name: &str| {
        2 + i64::try_from(o.aspect_shapes().iter().position(|s| s == name).expect(name)).expect("small")
    };

    // (F2: 4400x3304, a 4:3 size the game takes; the 16:9 one at its height, 5872x3304, is past its pixels)
    let mut o = at((1920, 1080), (0, 0));
    assert!(valid((4400, 3304)) && !valid((5872, 3304)));
    o.chose((4400, 3304));
    assert_eq!(o.aspect_output((4400, 3304), 0), Some((5120, 2880)), "the largest listed 16:9 size under it");
    let wide = at((3440, 1440), (0, 0));
    let mut wide = wide;
    wide.chose((4400, 3304));
    let to = wide.aspect_output((4400, 3304), 1).expect("the monitor's shape");
    assert!(valid(to) && wide.output_aspect(to) == Some(true), "{to:?}");
    // (no size the move reaches: the Aspect ratio back to the picture drawn)
    assert_eq!(o.aspect_kept((4400, 3304), 0), Some(value(&o, "4:3")), "a shape of its own");
    assert_eq!(o.aspect_kept((1920, 1080), value(&o, "4:3")), Some(0), "a 16:9 size");
    assert_eq!(wide.aspect_kept((2560, 1080), 0), Some(1), "the monitor's shape");
    assert_eq!(o.aspect_kept((1440, 1080), value(&o, "4:3")), None, "that picture already");
    assert_eq!(o.aspect_kept((1440, 1080), 99), None, "no such value");

    // (F3: 1600x912, 1.3 % off 16:9, its own picture: named by its ratio, and its choice moves to it)
    assert!(own_shape((1600, 912)));
    assert_eq!(shape((1600, 912)), "1.75:1");
    assert_eq!(shape((1920, 1080)), "16:9");
    assert_eq!(shape((1368, 768)), "16:9", "within 1 %: 16:9");
    let mut o = at((1920, 1080), (0, 0));
    o.chose((1600, 912));
    let v = value(&o, "1.75:1");
    let to = o.aspect_output((1920, 1080), v).expect("a size of it");
    assert!(own_shape(to) && o.aspect_value(to) == Some(v), "{to:?} draws the shape chosen");
    assert!(!o.aspect_shapes().iter().any(|s| s == "16:9"), "{:?}", o.aspect_shapes());

    // (F7: more shapes than the capabilities hold, the narrowest first; the start's 21:9 and the player's own stay)
    let mut o = at((1920, 1080), (3440, 1440));
    for w in (1360..=1880).step_by(8) {
        o.chose((w, 1080));
    }
    let shapes = o.aspect_shapes();
    assert_eq!(shapes.len(), CAPS_LIST - 1, "{shapes:?}");
    assert!(shapes.iter().any(|s| s == "21:9"), "the start's: {shapes:?}");
    assert!(!shapes.iter().any(|s| s == "32:9"), "a wider one cut: {shapes:?}");
    assert!(o.aspect_value((3440, 1440)).is_some());
    assert!(o.aspect_value((1880, 1080)).is_some(), "the player's own");
    // (a listed size chosen in the menu: its shape stays too, 32:9 for 5120x1440)
    o.chose((5120, 1440));
    let shapes = o.aspect_shapes();
    assert_eq!(shapes.len(), CAPS_LIST - 1, "{shapes:?}");
    assert!(shapes.iter().any(|s| s == "32:9"), "the size chosen: {shapes:?}");
    assert!(o.aspect_value((5120, 1440)).is_some());
    let ratios: Vec<f64> = shapes
        .iter()
        .filter_map(|n| o.all().into_iter().find(|&s| own_shape(s) && shape(s) == *n))
        .map(|(w, h)| f64::from(w) / f64::from(h))
        .collect();
    assert!(ratios.windows(2).all(|w| w[0] < w[1]), "narrowest first: {shapes:?}");
}

/// No screen and no modes: the sizes offered before, the 16:9 ones among them, then the common wider ones (F1).
#[test]
fn no_screen_known_offers_the_sizes_before_with_their_16_9_ones() {
    let o = run("", (0, 0), (0, 0), false, true, (0, 0));
    let all = o.all();
    for s in [(1920, 1080), (2560, 1440), (3840, 2160), (2560, 1080), (5120, 1440)] {
        assert!(all.contains(&s), "{s:?} in {all:?}");
    }
}

/// The picture a 16:9 size draws at the monitor's shape, the closed Output resolution's for a file that follows its
/// monitor (F4): widened on a 21:9 monitor, itself on a 16:9 one, and a size of its own shape or the game's own as is.
#[test]
fn a_16_9_size_with_the_monitors_shape_draws_the_widened_picture() {
    let o = run("", (3440, 1440), (3440, 1440), false, true, (1920, 1080));
    assert_eq!(o.widened_picture((1920, 1080)), Some((2584, 1080)));
    assert_eq!(o.widened_picture((2560, 1080)), None, "its own shape");
    assert_eq!(o.widened_picture(GAME), None, "the game's own, never widened");
    let tv = run("", (1920, 1080), (1920, 1080), false, true, (1920, 1080));
    assert_eq!(tv.widened_picture((1920, 1080)), None, "a 16:9 monitor");
    let screens = || Screens { modes: Vec::new(), window: Some((3440, 1440)), main: Some((3440, 1440)) };
    for (start, why) in [
        (Start { handheld: true, ultrawide: true, ..Start::default() }, "the Handheld profile: docked only"),
        (Start { aspect_set: true, ultrawide: true, ..Start::default() }, "HOS_ASPECT's shape"),
    ] {
        assert_eq!(Output::new(start, screens()).widened_picture((1920, 1080)), None, "{why}");
    }
}

/// Under the Handheld profile the Aspect ratio is the game's 16:9 or the monitor's shape, at the handheld size whatever
/// the Output resolution (docked only, as v4.1.0 drew it): no other shapes are offered, a size of a shape of its own
/// shows the saved line (1 at most: a saved shape, `ultrawide=2` on, is the monitor's shape the host draws), and the
/// Output resolution's sizes and pictures are the docked ones.
#[test]
fn the_handheld_profile_offers_the_games_16_9_and_the_monitors_shape_alone() {
    let at = |handheld: bool| run("", (3440, 1440), (3440, 1440), handheld, true, (1920, 1080));
    let (handheld, docked) = (at(true), at(false));
    assert!(handheld.aspect_shapes().is_empty(), "{:?}", handheld.aspect_shapes());
    assert!(!docked.aspect_shapes().is_empty(), "docked: the other shapes");
    let mut c = LsCapabilities::default();
    handheld.capabilities(&mut c);
    assert_eq!(c.aspects(), [("21:9".to_owned(), true)], "the monitor's shape alone past the game's 16:9");
    assert_eq!(handheld.aspect_value((5120, 1440)), None, "a 32:9 size: the saved line shows");
    assert_eq!(docked.aspect_value((5120, 1440)), Some(2), "docked: its own shape, 32:9");
    // (no value past the monitor's shape moves anything: none is offered)
    assert_eq!(handheld.aspect_output((1920, 1080), 2), None);
    assert_eq!(pictures(&handheld).len(), pictures(&docked).len(), "the Output resolution's list as docked");
    assert_eq!(handheld.widened_picture((1920, 1080)), None, "the Output resolution: docked only");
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
    // makes, which the closed row names with the Aspect ratio at the monitor's shape (`widened_picture`); the list
    // names each 16:9 size itself, as for a screen's widening, since the Aspect ratio says which it draws. A screen's
    // stays 2560 x 1440, none narrower than 5:4. The sizes offered are the same)
    let at = |headset: bool| {
        let start = Start { headset, ultrawide: true, size: (2560, 1440), ..Start::default() };
        Output::new(start, Screens { modes: Vec::new(), window: Some((1296, 1440)), main: Some((1296, 1440)) })
    };
    assert_eq!(at(true).widened_picture((2560, 1440)), Some((1296, 1440)));
    assert_eq!(at(false).widened_picture((2560, 1440)), None);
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
    assert_eq!(at(&eye), Some((2560, 1440)));
    assert_eq!(at(&screen), Some((2560, 1440)));
    assert_eq!(eye, screen);
}

/// A headset at an eye's shape picks between its two pictures with the Aspect ratio, as a screen does: the game's
/// 16:9 and back to the monitor's shape keep the 16:9 size, which draws either, and the Aspect ratio stays as picked
/// (1.1 and 0.9); a start at the game's 16:9 has the eye too. A screen at 1.1 moves the size to 5:4.
#[test]
fn a_headset_picks_the_eye_and_back_with_the_aspect_ratio() {
    let at = |screen: Size, headset: bool, ultrawide: bool| {
        let start = Start { headset, ultrawide, size: (2560, 1440), ..Start::default() };
        Output::new(start, Screens { modes: Vec::new(), window: Some(screen), main: Some(screen) })
    };
    for screen in [(1584, 1440), (1296, 1440)] {
        for started in [true, false] {
            let o = at(screen, true, started);
            for value in [0, 1] {
                assert_eq!(o.aspect_output((2560, 1440), value), None, "{screen:?} {started} {value}");
                assert_eq!(o.aspect_kept((2560, 1440), value), None, "{screen:?} {started} {value}: as picked");
            }
            assert!(o.widened_picture((2560, 1440)).is_some(), "{screen:?} {started}: the eye at the monitor's shape");
        }
    }
    let screen = at((1584, 1440), false, true);
    assert_eq!(screen.aspect_output((2560, 1440), 1), Some((1800, 1440)));
    // (from a size of a shape of its own, the monitor's shape at an eye: its 16:9 twin, which draws the eye)
    for screen in [(1584, 1440), (1296, 1440)] {
        let o = at(screen, true, true);
        assert_eq!(o.aspect_output((2560, 1080), 1), Some((1920, 1080)), "{screen:?}: 21:9");
        assert_eq!(o.aspect_output((1440, 1080), 1), Some((1920, 1080)), "{screen:?}: 4:3");
    }
}

/// The closed row's picture for a headset is the one the start makes (host/hos_main.c): the eye's shape at the size's
/// height, the game's own 2048x1152 from 2560x1440 (the host's output size then); a headset monitor between 1:1 and
/// 5:4 its own shape, where a screen's is 5:4.
#[test]
fn a_headsets_closed_row_is_the_picture_the_start_makes() {
    let at = |screen: Size, headset: bool| {
        let start = Start { headset, ultrawide: true, size: (2560, 1440), ..Start::default() };
        Output::new(start, Screens { modes: Vec::new(), window: Some(screen), main: Some(screen) })
    };
    let eye = at((1296, 1440), true);
    assert_eq!(eye.widened_picture((1920, 1080)), Some((976, 1080)));
    assert_eq!(eye.widened_picture(GAME), Some((1296, 1440)), "the game's own, as the start makes it");
    assert_eq!(at((1296, 1440), false).widened_picture((1920, 1080)), None, "a screen: the game's 16:9");
    assert_eq!(at((1584, 1440), true).widened_picture((2560, 1440)), Some((1584, 1440)), "1.1: its own");
    assert_eq!(at((1584, 1440), false).widened_picture((2560, 1440)), Some((1800, 1440)), "1.1: 5:4 for a screen");
    assert_eq!(at((3440, 1440), true).widened_picture((1920, 1080)), Some((2584, 1080)), "21:9: as for a screen");
    // (the monitor's shape picked: a 1.1 eye keeps the 16:9 size, which draws it; a screen's 1.1 moves it to 5:4)
    assert_eq!(at((1584, 1440), true).aspect_output((2560, 1440), 1), None);
    assert_eq!(at((1584, 1440), false).aspect_output((2560, 1440), 1), Some((1800, 1440)));
}
