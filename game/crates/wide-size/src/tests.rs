use super::*;

fn ratio(text: &str) -> Ratio {
    Ratio::parse(text).unwrap_or(Ratio::NONE)
}

/// A picture as `every_screens_picture` checks it: picture and scene ("0x0 0x0" for the game's own).
fn shape(p: Option<Size>) -> String {
    let (out, sc) = p.map_or(((0, 0), (0, 0)), |p| (p, scene(p)));
    format!("{}x{} {}x{}", out.0, out.1, sc.0, sc.1)
}

/// The pictures the host's C drew before the size moved to the widescreen mod and then here, each case as it was
/// (`HOS_ASPECT`'s text, an output height at 16:9): 4:3, 16:10, 5:4, a square (no shape), narrower than 5:4 (kept at
/// 5:4), 4:3 at the 4K output, 16:9 (the game's own), 21:9 (3440 x 1440), 32:9, 48:9 at 1080 and at 1440 (5120 x
/// 2160's pixels), none; at the 4K output a 21:9 screen's native picture (5120 x 2160, the most pixels), a 32:9 one
/// kept to those pixels with its shape, and 48:9 exactly.
#[test]
fn every_screens_picture() {
    let cases = [
        ("1.3333", 1440, "1920x1440 1440x1080"),
        ("1.6", 1440, "2304x1440 1728x1080"),
        ("1.25", 1440, "1800x1440 1352x1080"),
        ("1.0", 1440, "0x0 0x0"),
        ("1.1", 1440, "1800x1440 1352x1080"),
        ("1.3333", 2160, "2880x2160 2160x1620"),
        ("1.7778", 1440, "0x0 0x0"),
        ("2.3889", 1440, "3440x1440 2584x1080"),
        ("3.5556", 1440, "5120x1440 3840x1080"),
        ("5.333333", 1080, "5760x1080 4320x810"),
        ("5.333333", 1440, "7680x1440 5760x1080"),
        ("5.3333", 1440, "7680x1440 5760x1080"),
        ("0", 1440, "0x0 0x0"),
        ("2.3704", 2160, "5120x2160 3840x1620"),
        ("3.5556", 2160, "6256x1760 4696x1320"),
        ("5.333333", 2160, "7680x1440 5760x1080"),
        // (`a:b`, which C's atof read as a: 21 then, clamped to 48:9)
        ("21:9", 1440, "3360x1440 2520x1080"),
        ("16:9", 1440, "0x0 0x0"),
        ("3440:1440", 1080, "2584x1080 1936x810"),
    ];
    for (want, height, expect) in cases {
        let got = shape(picture(ratio(want), (height * 16 / 9, height), WIDE_MAX_PX, false, false));
        assert_eq!(got, expect, "shape {want} at {height}");
    }
    // (an output of a 48:9 shape of its own: a surround, whatever the screen says; #2637: an output already
    // 7680x2160, a size the game accepts, kept, not scaled to 6256x1760)
    for (out, expect) in [
        ((5760, 1080), "5760x1080 4320x810"),
        ((7680, 1440), "7680x1440 5760x1080"),
        ((7680, 2160), "7680x2160 5760x1620"),
    ] {
        assert_eq!(shape(picture(ratio("1.7778"), out, WIDE_MAX_PX, false, false)), expect, "explicit {out:?}");
    }
    // (HOS_WIDE_MAX_PX at 3840 x 2160's pixels, the cap before: 21:9 at the 4K output below native, and 48:9 at 1440
    // at its aligned 6528 x 1224)
    let old = max_pixels(Some("8294400"));
    for (want, out, expect) in [
        ("2.3704", (3840, 2160), "4416x1864 3312x1398"),
        ("5.333333", (2560, 1440), "6528x1224 4896x918"),
        ("5.3333", (2560, 1440), "6528x1224 4896x918"),
        ("1.7778", (7680, 1440), "6528x1224 4896x918"),
    ] {
        assert_eq!(
            shape(picture(ratio(want), out, old, true, false)),
            expect,
            "HOS_WIDE_MAX_PX=8294400, {want} at {out:?}"
        );
    }
}

/// A width half way between two multiples of 8 is the larger, wherever it is worked out: 1080 at a 3440 x 1440
/// monitor's shape is 2580, so 2584 (a float shape a hair under 3440/1440 made it 2576 at the start).
#[test]
fn a_tie_rounds_up_exactly() {
    let monitor = Ratio::of((3440, 1440));
    assert_eq!((monitor.num(), monitor.den()), (43, 18), "in lowest terms");
    assert_eq!(width(1080, monitor), 2584);
    assert_eq!(picture(monitor, (1920, 1080), WIDE_MAX_PX, false, false), Some((2584, 1080)));
    assert_eq!(shown((1920, 1080), true, (3440, 1440), WIDE_MAX_PX, false, false), (2584, 1080));
    assert_eq!(shown((1920, 1080), false, (3440, 1440), WIDE_MAX_PX, false, false), (1920, 1080), "the game's 16:9");
    // (every height and every listed monitor: the width is the exact one, h x w / h' to the nearest 8, half up)
    for screen in [(3440, 1440), (2560, 1080), (3840, 1600), (5120, 1440), (1920, 1200), (1280, 1024), (2256, 1504)] {
        for h in (360..=2160).step_by(8) {
            let exact = u128::from(h) * u128::from(screen.0);
            let d = u128::from(screen.1) * 8;
            let want = u32::try_from((2 * exact + d) / (2 * d) * 8).unwrap();
            assert_eq!(width(h, Ratio::of(screen)), want, "{h} at {screen:?}");
        }
    }
}

#[test]
fn shapes_read_and_compare_as_whole_numbers() {
    assert_eq!(Ratio::parse("21:9"), Some(Ratio::new(7, 3)));
    assert_eq!(Ratio::parse(" 3440/1440"), Some(Ratio::new(43, 18)));
    assert_eq!(Ratio::parse("2.3889"), Some(Ratio::new(23889, 10000)));
    assert_eq!(Ratio::parse("2.3889x"), Some(Ratio::new(23889, 10000)), "the rest left out, as atof");
    assert_eq!(Ratio::parse("2"), Some(Ratio::new(2, 1)));
    assert_eq!(Ratio::parse(" +21:9"), Some(Ratio::new(7, 3)), "a sign, as atof");
    assert_eq!(Ratio::parse("21 : 9"), Some(Ratio::new(7, 3)), "blanks around the colon");
    assert_eq!(Ratio::parse("16:10"), Some(Ratio::new(8, 5)), "atof read 16");
    assert_eq!(Ratio::parse("5.333333333").map(Ratio::clamp), Some(Ratio::SURROUND), "48/9 from a calculator");
    assert_eq!(Ratio::parse("5.333333333"), Some(Ratio::new(533_333_333, 100_000_000)), "eight places: 32 bits");
    assert_eq!(Ratio::parse(".5"), Some(Ratio::new(1, 2)));
    // (an exponent, as atof read it)
    assert_eq!(Ratio::parse("24e-1"), Some(Ratio::new(12, 5)));
    assert_eq!(Ratio::parse("2.4E+0"), Some(Ratio::new(12, 5)));
    assert_eq!(Ratio::parse("0.24e1"), Some(Ratio::new(12, 5)));
    assert_eq!(Ratio::parse("2.4e"), Some(Ratio::new(12, 5)), "no digits after the e: no exponent, as atof");
    assert_eq!(Ratio::parse("1e400").map(Ratio::clamp), Some(Ratio::SURROUND), "past 32 bits: the widest");
    assert_eq!(Ratio::parse("2e-12"), None, "under 32 bits' smallest: none");
    // (any length of digits, as atof: a whole part past 32 bits, leading zeros in the fraction)
    assert_eq!(Ratio::parse("24000000000e-10"), Some(Ratio::new(12, 5)));
    assert_eq!(Ratio::parse("0.0000000024e9"), Some(Ratio::new(12, 5)));
    assert_eq!(Ratio::parse("0.000024E5"), Some(Ratio::new(12, 5)));
    // (from the first digit past 32 bits none counts, a smaller one after it neither: 4.2949672961 is 4.29496729)
    assert_eq!(Ratio::parse("4.2949672961"), Some(Ratio::new(429_496_729, 100_000_000)));
    // (the exponent summed with the fraction's places before any bound: 1000 zeros, then 24e1001, is 2.4)
    let zeros = format!("0.{}24e1001", "0".repeat(1000));
    assert_eq!(Ratio::parse(&zeros), Some(Ratio::new(12, 5)));
    assert_eq!(Ratio::parse("24e99999999999999999999").map(Ratio::clamp), Some(Ratio::SURROUND), "past i64: widest");
    assert_eq!(Ratio::parse("24e-99999999999999999999"), None, "past i64 under: none");
    assert_eq!(Ratio::parse("99999999999").map(Ratio::clamp), Some(Ratio::SURROUND), "past 32 bits: the widest");
    assert_eq!(Ratio::parse("2.1234567891234"), Some(Ratio::new(2_123_456_789, 1_000_000_000)), "nine places");
    for none in ["", "0", "0:9", "21:0", "-2", "x", ":9"] {
        assert_eq!(Ratio::parse(none), None, "{none:?}");
    }
    assert_eq!(Ratio::parse("5.3333").map(Ratio::clamp), Some(Ratio::SURROUND), "a ten-thousandth under 48:9");
    assert_eq!(Ratio::parse("5.3332").map(Ratio::clamp), Ratio::parse("5.3332"));
    assert_eq!(Ratio::new(1, 1).clamp(), Ratio::NARROWEST);
    assert!(Ratio::of((2560, 1080)).shaped() && Ratio::of((1280, 800)).shaped());
    assert!(!Ratio::of((1920, 1080)).shaped() && !Ratio::of((1366, 768)).shaped(), "within 1 % of 16:9");
    assert!(!Ratio::of((1080, 1920)).shaped(), "portrait: the game's 16:9");
    assert!(!Ratio::NONE.shaped());
    assert!(own_shape((2560, 1600)) && !own_shape((2560, 1440)) && !own_shape((0, 0)));
    assert!(Ratio::of((7680, 2160)).near((7680, 2160), 2) && !Ratio::of((7680, 2160)).near((6400, 2160), 2));
}

#[test]
fn outputs_the_game_takes_and_the_default() {
    assert!(output_size_valid((640, 360)) && output_size_valid((7680, 2160)) && output_size_valid((5120, 2880)));
    assert!(!output_size_valid((7680, 4320)) && !output_size_valid((632, 360)) && !output_size_valid((1000, 900)));
    assert_eq!(output_default((1280, 800)), (1280, 800), "a Steam Deck");
    assert_eq!(output_default((1921, 1081)), (1920, 1080), "rounded down to 8");
    assert_eq!(output_default((3840, 2160)), (2560, 1440));
    assert_eq!(output_default((0, 0)), (2560, 1440));
    assert_eq!(max_pixels(Some("8294400")), 8_294_400);
    assert_eq!(max_pixels(Some("1.2e7")), 12_000_000, "read as atof");
    assert_eq!(max_pixels(Some("12")), WIDE_MAX_PX, "too small");
    assert_eq!(max_pixels(None), WIDE_MAX_PX);
    assert_eq!(max_switch(Some("8294400.5")), Some(8_294_400));
    // (past the most pixels the game draws: capped, and said so)
    assert_eq!(max_pixels(Some("20000000")), MOST_PX);
    assert_eq!(max_of(1e300), Some(MOST_PX));
    assert!(max_capped(Some("20000000")) && max_capped(Some("1e300")));
    assert!(!max_capped(Some("16588800")) && !max_capped(Some("8294400")) && !max_capped(None));
    assert_eq!(max_pixels(Some("300000")), LEAST_PX, "under 360 rows at 48:9: raised");
    // (a narrower shape at the smallest outputs: 640 wide, taller, not under the game's 640)
    assert_eq!(wide_size(360, Ratio::new(5, 4), WIDE_MAX_PX), (640, 512));
    assert_eq!(wide_size(360, Ratio::new(4, 3), WIDE_MAX_PX), (640, 480));
    assert_eq!(wide_size(360, Ratio::new(8, 5), WIDE_MAX_PX), (640, 400));
    assert_eq!(
        wide_size(720, Ratio::new(5, 4), WIDE_MAX_PX),
        (904, 720),
        "wide enough: its height (900 is 904, not 896, narrower than 5:4)"
    );
    assert_eq!(wide_size(0, Ratio::new(5, 4), WIDE_MAX_PX), (0, 0), "no output height");
    assert!(max_capped(Some("300000")) && !max_capped(Some("691200")) && !max_capped(Some("12")));
    // (5:4 at 1800 high rounds to 2248, narrower than 5:4: kept at 2256; 48:9 at 1000 high: 5328, not 5336)
    assert_eq!(wide_size(1800, Ratio::new(5, 4), WIDE_MAX_PX), (2256, 1800));
    assert_eq!(wide_size(1000, Ratio::SURROUND, u64::MAX), (5328, 1000));
}

/// Every 16:9 output the game takes, at every shape from 5:4 to 48:9 and under any budget the switch sets, widens or
/// narrows to a picture the game draws: the menu shows it as the Output resolution, and the start draws the same.
#[test]
fn every_16x9_size_has_a_picture_the_game_draws() {
    let shapes = [(5, 4), (4, 3), (8, 5), (16, 10), (64, 27), (43, 18), (12, 5), (32, 9), (48, 9), (2, 1), (51, 40)];
    let budgets = [None, Some("20000000"), Some("16588800"), Some("8294400"), Some("700000"), Some("300000")];
    for h in (360..=2880).step_by(8) {
        let out = (width(h, Ratio::GAME), h);
        if !output_size_valid(out) {
            continue;
        }
        for (n, d) in shapes {
            for budget in budgets {
                let p = picture(Ratio::new(n, d), out, max_pixels(budget), budget.is_some(), false).expect("a picture");
                assert!(output_size_valid(p), "{out:?} at {n}:{d} under {budget:?}: {p:?}");
            }
        }
    }
}

/// Sizes past any screen's are answered, not overflowed: a panic in the C ABI would end the game.
#[test]
fn sizes_past_any_screens_do_not_overflow() {
    let odd = Ratio::new(u32::MAX, u32::MAX - 1);
    assert_eq!(width(u32::MAX, odd), !7);
    assert!(odd.near((u32::MAX, u32::MAX), 2));
    let p = shown((u32::MAX, 8), true, (u32::MAX, 1), u64::from(u32::MAX), true, false);
    assert!(u64::from(p.0) * u64::from(p.1) <= u64::from(u32::MAX), "{p:?}");
    assert_eq!(scene((u32::MAX, u32::MAX)), (3_221_225_472, 3_221_225_471));
}

/// The C side gives the crate's own answers.
#[test]
#[allow(unsafe_code, reason = "the C ABI's functions, called as the C does")]
fn the_c_side_is_the_crates() {
    use ffi::*;
    assert_eq!(hos_output_size_valid(7680, 2160), 1);
    let (mut w, mut h) = (0u32, 0u32);
    // SAFETY: test: locals.
    unsafe { hos_output_default(1280, 800, &raw mut w, &raw mut h) };
    assert_eq!((w, h), (1280, 800));
    // SAFETY: test: locals.
    unsafe { hos_wide_shown(1920, 1080, 1, 0, 3440, 1440, 0.0, &raw mut w, &raw mut h) };
    assert_eq!((w, h), (2584, 1080));
    // SAFETY: test: locals.
    unsafe { hos_wide_shown(3840, 2160, 1, 0, 5120, 1440, 8_294_400.0, &raw mut w, &raw mut h) };
    assert_eq!((w, h), shown((3840, 2160), true, (5120, 1440), 8_294_400, true, false));
    let (mut n, mut d) = (9u32, 9u32);
    // SAFETY: test: a C string and locals.
    assert_eq!(unsafe { hos_wide_ratio_parse(c"21:9".as_ptr(), &raw mut n, &raw mut d) }, 1);
    assert_eq!((n, d), (7, 3));
    // SAFETY: test: null text, locals.
    assert_eq!(unsafe { hos_wide_ratio_parse(core::ptr::null(), &raw mut n, &raw mut d) }, 0);
    assert_eq!((n, d), (0, 0));
}

/// Only a headset's picture is narrower than 5:4 (the VR Headset row on as the run starts: an eye's shape, down to
/// 3:4); every shape from 5:4 up is the same either way. A 2560x1440 output with the Aspect ratio at the screen's
/// shape, as main's `host/tests/output/resolution.cpp` had it for the C before the picture moved here.
#[test]
fn only_a_headsets_picture_is_narrower_than_5_4() {
    let cases = [
        ((1296, 1440), false, (2560, 1440)),
        ((1296, 1440), true, (1296, 1440)),
        ((1440, 1440), false, (2560, 1440)),
        ((1440, 1440), true, (1440, 1440)),
        ((720, 1440), true, (1080, 1440)),
        ((1584, 1440), false, (1800, 1440)),
        ((1584, 1440), true, (1584, 1440)),
        ((1920, 1440), false, (1920, 1440)),
        ((1920, 1440), true, (1920, 1440)),
        ((3440, 1440), false, (3440, 1440)),
        ((3440, 1440), true, (3440, 1440)),
    ];
    for (screen, headset, want) in cases {
        assert_eq!(
            shown((2560, 1440), true, screen, WIDE_MAX_PX, false, headset),
            want,
            "{screen:?} headset {headset}"
        );
    }
    assert_eq!(Ratio::new(9, 10).clamp_for(true), Ratio::new(9, 10));
    assert_eq!(Ratio::new(1, 2).clamp_for(true), Ratio::HEADSET_NARROWEST);
    assert_eq!(Ratio::new(1, 2).clamp(), Ratio::NARROWEST);
    assert!(Ratio::new(9, 10).shaped_for(true) && !Ratio::new(9, 10).shaped());
    assert!(!Ratio::NONE.shaped_for(true), "no shape known");
    for r in
        [Ratio::NARROWEST, Ratio::new(4, 3), Ratio::new(8, 5), Ratio::new(21, 9), Ratio::SURROUND, Ratio::new(6, 1)]
    {
        assert_eq!(r.clamp_for(true), r.clamp(), "{r:?}");
        assert_eq!(r.shaped_for(true), r.shaped(), "{r:?}");
    }
    // (an eye's 0.9 is 1296x1440 at the 1440 output, as the start makes it: within 3:4 to 48:9, whole 8s)
    assert_eq!(picture(Ratio::new(9, 10), (2560, 1440), WIDE_MAX_PX, false, true), Some((1296, 1440)));
    assert_eq!(picture(Ratio::new(9, 10), (2560, 1440), WIDE_MAX_PX, false, false), None, "a screen: the game's own");
}
