//! The native mouse in the player camera's other nodes (super::super::nodes): the aim, the turn functions, the locked-on
//! aim and Z-targeting, with the follow camera they hand the view to and from, against the stand-in host. The cases and
//! numbers are those tests/test_mouse_native.py checked of host/mouse_native.c before the game side moved to Rust.

use super::*;

const NODE: u64 = 0x9100_0040;
const SH: u64 = 0x9101_0000;

/// Maps the page of `a` in the fake guest.
fn page(a: u64) {
    fake::map(a & !0xfff, 0x1000);
}

/// The bytes of the pages of `at`, to see that nothing was written.
fn snapshot(at: &[u64]) -> Vec<Vec<u8>> {
    at.iter().map(|&a| fake::read(a & !0xfff, 0x1000)).collect()
}

/// An aiming node at `n` sharing the camera state at `shared`, its pitch limits -60 and 70 (both pages mapped).
fn aim_node(n: u64, shared: u64) {
    fake::write_u64(n + 0x20, shared);
    putf(n + 0x224, -60.0);
    putf(n + 0x228, 70.0);
}

impl T {
    /// One update of the aiming node at `n`, the game turning nothing in it.
    fn aim(&mut self, n: u64) {
        self.aim_turned(n, 0.0, 0.0);
    }
    /// One update of the aiming node at `n`: the mouse look at its entry, then the game's own turn (the stick's, the
    /// gyroscope's), then the view it worked out.
    fn aim_turned(&mut self, n: u64, by_pitch: f32, by_yaw: f32) {
        self.look.aim(&mut self.h, n);
        let shared = u64::from_le_bytes(fake::read(n + 0x20, 8).try_into().expect("eight bytes"));
        if by_pitch != 0.0 {
            putf(n + 0x194, getf(n + 0x194) + by_pitch);
        }
        if by_yaw != 0.0 {
            putf(shared + 0x52c, getf(shared + 0x52c) + by_yaw);
        }
        self.look.aimed(&mut self.h, n, getf(n + 0x194), getf(shared + 0x52c));
    }
    fn turn(&mut self, axis: usize) -> f32 {
        self.look.node_turn(&mut self.h, axis)
    }
    fn lock_aim(&mut self, n: u64) {
        self.look.lock_aim(&mut self.h, n);
    }
    fn lock_on(&mut self, n: u64, mode: u32, axis: usize) -> f32 {
        self.look.lock_on(&mut self.h, n, mode, axis)
    }
    fn update(&mut self) {
        self.look.update(&mut self.h, CAM);
    }
    fn moves(&mut self, x: i32, y: i32) {
        self.h.move_x = x;
        self.h.move_y = y;
    }
}

#[test]
fn the_aim_turns_by_the_mouse_and_takes_it_from_the_stick() {
    let mut t = T::new();
    page(NODE);
    page(SH);
    aim_node(NODE, SH);
    putf(NODE + 0x194, 10.0);
    putf(NODE + 0x18c, 10.0);
    putf(NODE + 0x190, 30.0);
    putf(SH + 0x52c, 30.0);
    t.h.clock_ns += 1_000_000_000;
    assert_eq!(t.h.controller(), -1, "nothing live: the stick");
    t.h.held_buttons(true, false); // (ZR goes down)
    t.h.move_x = 7;
    assert!(t.h.controller() == 1 && t.h.move_x == 7, "the motion waits for the aiming camera");
    t.h.clock_ns += FRAME_NS;
    t.moves(10, 4);
    t.aim(NODE);
    assert!(t.h.move_x == 0 && near(getf(SH + 0x52c), 29.0) && near(getf(NODE + 0x190), 29.0), "right: the yaw falls");
    assert!(near(getf(NODE + 0x194), 10.4) && near(getf(NODE + 0x18c), 10.4), "down: the pitch rises");
    assert_eq!(t.h.controller(), 1);
    // (the follow camera in the same frame leaves the motion alone while the game aims)
    state(CAM, 4);
    putf(CAM + 0x1a4, 0.0);
    t.h.move_x = 10;
    t.h.clock_ns += 1000;
    t.update();
    assert!(t.h.move_x == 10 && near(yaw(), 0.0));
    t.aim(NODE);
    assert!(near(getf(SH + 0x52c), 28.0));
    t.h.move_y = 100_000;
    t.aim(NODE);
    assert!(near(getf(NODE + 0x194), 70.0) && near(getf(NODE + 0x18c), 70.0), "the limits");
    t.h.move_y = -100_000;
    t.aim(NODE);
    assert!(near(getf(NODE + 0x194), -60.0));
    putf(SH + 0x52c, -179.5);
    putf(NODE + 0x190, -179.5);
    t.h.move_x = 10;
    t.aim(NODE);
    assert!(near(getf(SH + 0x52c), 179.5) && near(getf(NODE + 0x190), 179.5), "wrapped");
    t.h.invert_y = true;
    putf(NODE + 0x194, 0.0);
    putf(NODE + 0x18c, 0.0);
    t.h.move_y = 10;
    t.aim(NODE);
    assert!(near(getf(NODE + 0x194), -1.0), "Invert mouse vertical");
    t.h.invert_y = false;
    // (the game takes no turn: dropped)
    fake::write_u64(SH + 0x218, 1 << 30);
    putf(SH + 0x52c, 0.0);
    t.h.move_x = 10;
    t.aim(NODE);
    assert!(t.h.move_x == 0 && near(getf(SH + 0x52c), 0.0));
    fake::write_u64(SH + 0x218, 0);
    // (the item wheel: the mouse points, as the stick)
    t.h.held_buttons(true, true);
    t.h.game_free = false;
    t.h.move_x = 10;
    t.aim(NODE);
    assert!(t.h.move_x == 10 && near(getf(SH + 0x52c), 0.0) && t.h.controller() == -1);
    t.h.held_buttons(true, false);
    t.h.game_free = true;
    t.h.move_x = 0;
    t.aim(NODE);
    assert_eq!(t.h.controller(), 1);
    // (R keeps the stick even while ZR is held)
    t.h.game_free = false;
    t.h.move_x = 10;
    t.aim(NODE);
    assert!(t.h.move_x == 10 && t.h.controller() == -1);
    t.h.game_free = true;
    t.h.move_x = 0;
    // (the aim ends: 150 ms without the node and ZR up, the stick again; no camera here)
    t.h.held_buttons(false, false);
    state(CAM, 0);
    t.h.clock_ns += FRAME_NS;
    t.update();
    t.h.clock_ns += 200_000_000;
    assert_eq!(t.h.controller(), -1);
    // (ZR with nothing to aim: what waited is dropped, not pushed into the stick)
    t.h.held_buttons(true, false);
    t.h.move_x = 50;
    assert!(t.h.controller() == 1 && t.h.move_x == 50);
    t.h.clock_ns += 300_000_000;
    assert!(t.h.controller() == -1 && t.h.move_x == 0);
    t.h.move_x = 5;
    assert!(t.h.controller() == -1 && t.h.move_x == 5);
    t.h.held_buttons(false, false);
    t.h.move_x = 0;
    // (ZR held with the follow camera still the view: it keeps the mouse)
    t.h.held_buttons(true, false);
    state(CAM, 4);
    t.seed_at(0.0, 0.0);
    t.frame(10, 0);
    assert!(near(yaw(), -1.0) && t.h.controller() == 1);
    t.h.held_buttons(false, false);
    // (not a node: untouched)
    putf(NODE + 0x194, f32::NAN);
    t.h.move_x = 9;
    t.h.clock_ns += 400_000_000;
    t.aim(NODE);
    assert_eq!(t.h.move_x, 9);
}

#[test]
fn the_aim_begins_at_the_views_pitch_and_the_follow_camera_keeps_its_view() {
    const N2: u64 = 0x9103_0040;
    const S2: u64 = 0x9104_0000;
    let mut t = T::new();
    t.look.mouse_last = true; // (a mouse player's aims)
    page(N2);
    page(S2);
    aim_node(N2, S2);
    t.h.clock_ns += 1_000_000_000;
    putf(N2 + 0x194, 4.0);
    putf(N2 + 0x18c, 4.0);
    putf(N2 + 0x198, 6.0);
    putf(N2 + 0x190, 40.0);
    putf(S2 + 0x52c, 40.0);
    t.aim(N2); // (the view was at 10: the game began the aim at 4)
    assert!(near(getf(N2 + 0x194), 10.0) && near(getf(N2 + 0x18c), 10.0) && near(getf(N2 + 0x198), 0.0));
    putf(N2 + 0x194, 12.0);
    putf(N2 + 0x18c, 12.0);
    t.h.clock_ns += FRAME_NS;
    t.aim(N2);
    assert!(near(getf(N2 + 0x194), 12.0), "once an aim");
    putf(N2 + 0x194, 65.0);
    putf(N2 + 0x18c, 65.0);
    putf(N2 + 0x198, 10.0);
    t.aim(N2); // (a new aim, past the limit)
    assert!(near(getf(N2 + 0x194), 70.0) && near(getf(N2 + 0x198), 5.0));
    putf(N2 + 0x194, 20.0);
    putf(N2 + 0x18c, 20.0);
    putf(N2 + 0x198, 0.0);
    t.h.move_x = 10;
    t.h.clock_ns += FRAME_NS;
    t.aim(N2);
    assert!(near(getf(S2 + 0x52c), 39.0));
    // (the aim ends: with Disable camera centering the follow camera starts from the aim's view)
    t.h.centering_disabled = true;
    t.h.clock_ns += 100_000_000;
    state(CAM, 4);
    putf(CAM + 0x18c, 0.0);
    putf(CAM + 0x1a4, 0.0);
    t.h.move_x = 0;
    t.update();
    assert!(near(yaw(), 39.0) && near(pitch(), 20.0), "(no view to measure: the aim's pitch as it is)");
    // (the follow camera's pitch is not the view's: what they differed by as the aim began is given back when it ends,
    // so an aim begun and ended with no motion leaves the view where it was)
    t.h.clock_ns += 1_000_000_000;
    state(CAM, 4);
    t.seed_at(25.0, 40.0);
    putf(N2 + 0x194, 4.0);
    putf(N2 + 0x18c, 4.0);
    putf(N2 + 0x198, 6.0);
    putf(S2 + 0x52c, 40.0);
    t.h.clock_ns += FRAME_NS;
    t.aim(N2); // (the view's pitch 10, 4 and the blend's 6; the follow camera at 25)
    assert!(near(getf(N2 + 0x194), 10.0));
    t.h.clock_ns += 100_000_000;
    putf(CAM + 0x18c, 0.0); // (the game put it back behind Link)
    t.update();
    assert!(near(pitch(), 25.0) && near(yaw(), 40.0));
    // (with no blend, the aim took back its last pitch, the view's pitch is its direction's, as f_80738800 gives it:
    // shared +0x450 less +0x45c, here (0, 1, 1), 45 degrees)
    {
        const N4: u64 = 0x9105_0040;
        const S4: u64 = 0x9106_0000;
        page(N4);
        page(S4);
        aim_node(N4, S4);
        putf(S4 + 0x450, 0.0);
        putf(S4 + 0x454, 1.0);
        putf(S4 + 0x458, 1.0);
        t.h.clock_ns += 1_000_000_000;
        state(CAM, 4);
        t.seed_at(50.0, 40.0);
        putf(N4 + 0x194, 20.0);
        putf(N4 + 0x18c, 20.0);
        putf(N4 + 0x198, 0.0);
        putf(N4 + 0x190, 40.0);
        putf(S4 + 0x52c, 40.0);
        t.h.clock_ns += FRAME_NS;
        t.aim(N4);
        assert!(near(getf(N4 + 0x194), 20.0), "the aim's own pitch is left alone");
        t.h.clock_ns += 100_000_000;
        putf(CAM + 0x18c, 0.0);
        t.update();
        assert!(near(pitch(), 25.0), "20 and the 5 the follow camera (50) was above the view (45)");
        // (and cut to the follow camera's limits, -85 and 89)
        t.h.clock_ns += 1_000_000_000;
        t.seed_at(88.0, 40.0);
        putf(S4 + 0x458, 2.0); // (a new view: (0, 1, 2) is 26.57 degrees)
        let n5 = N4 + 0x400;
        aim_node(n5, S4);
        putf(n5 + 0x194, 60.0);
        putf(n5 + 0x18c, 60.0);
        putf(n5 + 0x198, 0.0);
        t.h.clock_ns += FRAME_NS;
        t.aim(n5); // (a new node: a new aim; 88 - 26.57 above the view)
        t.h.clock_ns += 100_000_000;
        putf(CAM + 0x18c, 0.0);
        t.update();
        assert!(near(pitch(), 89.0));
    }
    // (the aim's end is kept from the very next frame, not after the aim's 50 ms yield: three frames of the game's
    // recentring first were a flick up and back, seen in play. The motion of that frame still waits for the aim)
    t.h.clock_ns += 1_000_000_000;
    state(CAM, 4);
    t.seed_at(10.0, 40.0);
    putf(N2 + 0x194, 30.0);
    putf(N2 + 0x18c, 30.0);
    putf(N2 + 0x198, 0.0);
    putf(S2 + 0x52c, 50.0);
    t.h.clock_ns += FRAME_NS;
    t.aim(N2); // (the aim's last frame, at 30)
    t.h.move_x = 7;
    t.h.clock_ns += FRAME_NS;
    putf(CAM + 0x18c, -20.0);
    putf(CAM + 0x1a4, 0.0);
    t.update(); // (the next frame)
    assert!(near(pitch(), 30.0) && near(yaw(), 50.0) && t.h.move_x == 7);
    t.h.move_x = 0;
    t.h.clock_ns += FRAME_NS;
    putf(CAM + 0x18c, -20.0);
    t.update();
    assert!(near(pitch(), 30.0), "and held there, not recentred");
    // (the drawn pitch is +0x18c plus (1 - blend) * +0x190: as the aim ends the game puts +0x18c at rest (-20) and
    // +0x190 at the last view less it (30 - -20 = 50); with +0x18c the aim's, +0x190 becomes 0, so the drawn view starts
    // and stays at 30 instead of 80 easing back)
    t.h.clock_ns += 1_000_000_000;
    t.seed_at(10.0, 40.0);
    t.h.clock_ns += FRAME_NS;
    t.aim(N2);
    t.h.clock_ns += FRAME_NS;
    putf(CAM + 0x18c, -20.0);
    putf(CAM + 0x190, 50.0);
    t.update();
    assert!(near(pitch(), 30.0) && near(getf(CAM + 0x190), 0.0));
    assert!(near(pitch() + getf(CAM + 0x190), 30.0), "where the drawn view starts: the game's own start");
    t.h.clock_ns += FRAME_NS;
    t.update();
    assert!(near(getf(CAM + 0x190), 0.0), "once: the frames after leave it to the game");
    putf(CAM + 0x190, 0.0);
    // (without Disable camera centering the follow camera still waits out the yield and leaves the game's angles)
    t.h.centering_disabled = false;
    t.h.clock_ns += 1_000_000_000;
    t.seed_at(10.0, 40.0);
    t.h.clock_ns += FRAME_NS;
    t.aim(N2);
    t.h.clock_ns += FRAME_NS;
    putf(CAM + 0x18c, -20.0);
    putf(CAM + 0x1a4, 0.0);
    t.update();
    assert!(near(pitch(), -20.0) && near(yaw(), 0.0));
}

/// A controller's aim: it begins as the game has it (Native moved its start to the view's pitch for a pad too), and with
/// Disable camera centering the follow camera starts where the aim looked, with every Mouse camera, then is the game's.
#[test]
fn a_controllers_aim_begins_as_the_games_and_its_view_is_kept_without_centering() {
    const N6: u64 = 0x9110_0040;
    const S6: u64 = 0x9111_0000;
    for native in [true, false] {
        let mut t = T::new();
        t.h.native = native;
        page(N6);
        page(S6);
        aim_node(N6, S6);
        let aims = |t: &mut T| {
            t.h.clock_ns += 1_000_000_000;
            putf(N6 + 0x194, 4.0);
            putf(N6 + 0x18c, 4.0);
            putf(N6 + 0x198, 6.0);
            putf(S6 + 0x52c, 40.0);
            t.aim(N6);
            assert!(near(getf(N6 + 0x194), 4.0) && near(getf(N6 + 0x198), 6.0), "the game's own start ({native})");
            t.h.clock_ns += FRAME_NS;
            t.aim_turned(N6, 0.0, 20.0);
            t.h.clock_ns += FRAME_NS;
            t.aim_turned(N6, 0.0, 5.0); // (the stick still turns it in the aim's last update, after the look's entry)
            assert!(near(getf(S6 + 0x52c), 65.0));
        };
        // (Disable camera centering off: the game puts the camera back behind Link)
        aims(&mut t);
        t.game_turns(5.0);
        assert!(near(yaw(), 5.0), "centering on: the game's ({native}): {}", yaw());
        // (on: where the aim looked, from the next frame and through the yield)
        t.h.centering_disabled = true;
        aims(&mut t);
        // (two frames: a third at 60 fps is past the yield's 50 ms)
        for _ in 0..2 {
            t.game_turns(5.0);
            assert!(near(yaw(), 65.0), "the aim's view ({native}): {}", yaw());
        }
        t.h.clock_ns += 60_000_000;
        t.game_turns(66.0);
        t.game_turns(67.0);
        assert!(near(yaw(), 67.0), "then the game's camera ({native}): {}", yaw());
        // (the stick turns the camera at once: its turn is not written over)
        aims(&mut t);
        t.game_turns(5.0);
        t.h.stick_held = true;
        t.game_turns(70.0);
        t.h.stick_held = false;
        t.game_turns(72.0);
        assert!(near(yaw(), 72.0), "the stick's ({native}): {}", yaw());
        // (another camera has the view as the aim ends: nothing is written into this one)
        aims(&mut t);
        state(CAM, 0);
        t.game_turns(5.0);
        assert!(near(yaw(), 5.0), "not the view ({native}): {}", yaw());
        state(CAM, 3);
    }
}

/// Two aims at the same node with the same bits at +0x198, a controller's and then the mouse's: the second is a new aim,
/// which begins at the view's pitch. The same without a follow camera's update between its own: one aim.
#[test]
fn the_next_aim_is_a_new_one_with_the_same_blend() {
    const N7: u64 = 0x9112_0040;
    const S7: u64 = 0x9113_0000;
    let mut t = T::new();
    page(N7);
    page(S7);
    aim_node(N7, S7);
    let begins = |t: &mut T| {
        putf(N7 + 0x194, 4.0);
        putf(N7 + 0x18c, 4.0);
        putf(N7 + 0x198, 6.0);
        t.h.clock_ns += FRAME_NS;
        t.aim(N7);
    };
    t.h.clock_ns += 1_000_000_000;
    begins(&mut t);
    assert!(near(getf(N7 + 0x194), 4.0) && near(getf(N7 + 0x198), 6.0), "the controller's: the game's own start");
    // (the follow camera still updates in a frame the game aims in: the same aim, once the mouse moved too)
    state(CAM, 0);
    t.frame(0, 0);
    t.h.move_x = 10;
    t.aim(N7);
    t.aim(N7);
    assert!(near(getf(N7 + 0x194), 4.0), "not begun again in the middle: {}", getf(N7 + 0x194));
    t.frame(0, 0);
    state(CAM, 3);
    t.h.clock_ns += 60_000_000;
    t.frame(10, 0); // (the aim is over, and the mouse has the follow camera)
    begins(&mut t);
    assert!(near(getf(N7 + 0x194), 10.0) && near(getf(N7 + 0x198), 0.0), "the mouse's: at the view's pitch");
}

/// What the game drops turned no camera: the mouse moved while the aim, the locked-on aim or Z-targeting takes no turn
/// does not get a controller's camera, and the stick then does not take the mouse's.
#[test]
fn a_dropped_turn_is_nobodys() {
    const N8: u64 = 0x9114_0040;
    const S8: u64 = 0x9115_0000;
    const L8: u64 = 0x9116_0000;
    let mut t = T::new();
    for p in [N8, S8, L8] {
        page(p);
    }
    aim_node(N8, S8);
    fake::write_u64(L8 + 0x20, S8);
    t.h.clock_ns += 1_000_000_000;
    let drops = |on: bool| {
        fake::write_u64(S8 + 0x218, if on { 1 << 30 } else { 0 });
        fake::write(S8 + 0x7db, &[if on { 0x10 } else { 0 }]);
        fake::write(S8 + 0x7d5, &[if on { 0x40 } else { 0 }]);
    };
    let each: [fn(&mut T); 3] = [|t| t.aim(N8), |t| t.lock_aim(L8), |t| _ = t.lock_on(L8, 1, 0)];
    for (i, node) in each.into_iter().enumerate() {
        for mouse in [false, true] {
            t.look.mouse_last = !mouse;
            drops(true);
            (t.h.move_x, t.h.stick_held) = (if mouse { 10 } else { 0 }, !mouse);
            node(&mut t);
            assert!(t.look.mouse_last != mouse && t.h.move_x == 0, "dropped: node {i}, the mouse {mouse}");
            drops(false);
            (t.h.move_x, t.h.stick_held) = (if mouse { 10 } else { 0 }, !mouse);
            node(&mut t);
            assert_eq!(t.look.mouse_last, mouse, "taken: node {i}, the mouse {mouse}");
            t.h.stick_held = false;
        }
    }
}

#[test]
fn the_turned_cameras_and_the_locked_on_aim_turn_by_the_mouse() {
    const LN: u64 = 0x9107_0000;
    const LS: u64 = 0x9108_0000;
    let mut t = T::new();
    page(LN);
    page(LS);
    t.h.clock_ns += 1_000_000_000;
    state(CAM, 0);
    t.update();
    assert_eq!(t.h.controller(), -1);
    t.moves(10, 4);
    assert!(near(t.turn(0), -1.0) && t.h.move_x == 0, "the first call takes the frame's motion");
    assert!(near(t.turn(1), 0.4), "the other axis kept for the second");
    assert!(near(t.turn(1), 0.0) && t.h.controller() == 1);
    t.h.move_y = 5;
    assert!(near(t.turn(0), 0.0));
    t.h.clock_ns += 200_000_000;
    assert!(near(t.turn(1), 0.0), "kept too long: dropped");
    t.h.game_free = false;
    t.moves(10, 4);
    assert!(t.turn(0) == 0.0 && t.h.controller() == -1 && t.h.move_x == 10 && t.h.move_y == 4);
    putf(LN + 0x1d0, 1.0);
    putf(LN + 0x1d4, 2.0);
    t.lock_aim(LN);
    assert!(t.h.move_x == 10 && t.h.move_y == 4 && near(getf(LN + 0x1d4), 2.0));
    t.h.game_free = true;
    putf(LN + 0x1d0, 1.0);
    putf(LN + 0x1d4, 2.0);
    t.moves(10, 10);
    t.lock_aim(LN);
    assert!(near(getf(LN + 0x1d0), 2.0) && near(getf(LN + 0x1d4), 1.0) && t.h.move_x == 0);
    // (the view's own angles turn with the offsets; the game's limits cut both)
    putf(LN + 0x1d8, -20.0);
    putf(LN + 0x1dc, 20.0);
    putf(LN + 0x1e0, -30.0);
    putf(LN + 0x1e4, 30.0);
    putf(LN + 0x1a4, -60.0);
    putf(LN + 0x1a8, 10.0);
    putf(LN + 0x1ac, 5.0);
    putf(LN + 0x1d0, 0.0);
    putf(LN + 0x1d4, 0.0);
    putf(LN + 0x1c0, 3.0);
    putf(LN + 0x1c4, 100.0);
    t.moves(-50, 20);
    t.lock_aim(LN);
    assert!(near(getf(LN + 0x1d0), 2.0) && near(getf(LN + 0x1d4), 5.0));
    assert!(near(getf(LN + 0x1c0), 5.0) && near(getf(LN + 0x1c4), 105.0));
    t.moves(-1000, 1000);
    t.lock_aim(LN); // (the target's 5 plus the offset at most 10; the yaw's at most 30)
    assert!(near(getf(LN + 0x1d0), 5.0) && near(getf(LN + 0x1d4), 30.0));
    assert!(near(getf(LN + 0x1c0), 8.0) && near(getf(LN + 0x1c4), 130.0));
    t.h.move_y = -1000;
    t.lock_aim(LN);
    assert!(near(getf(LN + 0x1d0), -20.0) && near(getf(LN + 0x1c0), -17.0));
    // (the game masks the stick: dropped)
    fake::write_u64(LN + 0x20, LS);
    fake::write(LS + 0x7db, &[0x10]);
    fake::write(LS + 0x7d5, &[0x40]);
    t.h.move_x = 100;
    t.lock_aim(LN);
    assert!(t.h.move_x == 0 && near(getf(LN + 0x1d4), 30.0) && near(getf(LN + 0x1c4), 130.0));
    fake::write(LS + 0x7db, &[0]);
    t.h.move_x = 100;
    t.lock_aim(LN);
    assert!(near(getf(LN + 0x1d4), 20.0) && near(getf(LN + 0x1c4), 120.0));
    t.h.clock_ns += 200_000_000;
    assert_eq!(t.h.controller(), -1);
}

#[test]
fn a_mouse_at_rest_writes_nothing() {
    const N3: u64 = 0x9109_0040;
    const S3: u64 = 0x910a_0000;
    const L3: u64 = 0x910b_0000;
    let mut t = T::new();
    page(N3);
    page(S3);
    aim_node(N3, S3);
    page(L3);
    putf(N3 + 0x194, 12.5);
    putf(N3 + 0x18c, 13.25);
    putf(N3 + 0x190, -0.0);
    putf(S3 + 0x52c, 179.99);
    putf(L3 + 0x1d0, 1.5);
    putf(L3 + 0x1d4, -0.0);
    putf(L3 + 0x1c0, 3.0);
    putf(L3 + 0x1c4, 100.0);
    putf(L3 + 0x1d8, -20.0);
    putf(L3 + 0x1dc, 20.0);
    putf(L3 + 0x1e0, -30.0);
    putf(L3 + 0x1e4, 30.0);
    let pages = [N3, S3, L3, CAM];
    let before = snapshot(&pages);
    t.h.clock_ns += 1_000_000_000;
    for _ in 0..3 {
        t.h.clock_ns += FRAME_NS;
        t.aim(N3); // (+0x198 is 0: no blend to take over, the one write the aim makes by itself)
        assert!(t.turn(0).to_bits() == 0 && t.turn(1).to_bits() == 0, "exactly +0: the lifted code adds nothing");
        t.lock_aim(L3);
        assert_eq!(snapshot(&pages), before);
    }
    // (a mouse the game has not captured is at rest too, whatever it reports)
    t.h.captured = false;
    t.moves(40, -30);
    t.h.clock_ns += FRAME_NS;
    t.aim(N3);
    assert!(t.turn(0).to_bits() == 0 && t.turn(1).to_bits() == 0);
    t.lock_aim(L3);
    assert_eq!(snapshot(&pages), before);
    t.h.captured = true;
    // (Mouse camera not Native: nothing at all, with motion)
    t.h.native = false;
    t.moves(40, -30);
    t.h.clock_ns += FRAME_NS;
    t.aim(N3);
    assert!(t.turn(0).to_bits() == 0 && t.turn(1).to_bits() == 0);
    t.lock_aim(L3);
    t.update();
    assert!(snapshot(&pages) == before && t.h.move_x == 40 && t.h.move_y == -30);
}

#[test]
fn another_node_that_is_the_view_takes_the_motion_from_the_follow_camera() {
    const L4: u64 = 0x910c_0000;
    let mut t = T::new();
    page(L4);
    t.h.clock_ns += 1_000_000_000;
    state(CAM, 4);
    t.seed_at(10.0, 30.0);
    t.frame(0, 0); // (the stick let go: that update starts from the camera's angles again, the seed's, #3365)
    for i in 0..3u8 {
        // (the follow camera first in the frame, then the view's turn functions)
        t.h.clock_ns += FRAME_NS;
        t.moves(10, 4);
        let (p, y) = (11.0 + f32::from(i), 31.0 + f32::from(i));
        putf(CAM + 0x18c, p); // (the game's own angles: not put back, not turned)
        putf(CAM + 0x1a4, y);
        t.update();
        if i == 0 {
            // (the first frame is still the follow camera's: no other node had run yet)
            assert!(near(yaw(), 29.0) && t.turn(0) == 0.0 && t.turn(1) == 0.0);
        } else {
            assert!(t.h.move_x == 10 && t.h.move_y == 4 && near(pitch(), p) && near(yaw(), y));
            assert!(near(t.turn(0), -1.0) && near(t.turn(1), 0.4));
        }
        assert_eq!(t.h.controller(), 1);
    }
    // (the locked-on aim counts the same)
    t.h.clock_ns += 1_000_000_000;
    t.moves(0, 0);
    state(CAM, 4);
    t.seed_at(10.0, 30.0);
    t.h.clock_ns += FRAME_NS;
    t.lock_aim(L4);
    t.h.clock_ns += 1000;
    t.h.move_x = 10;
    putf(CAM + 0x1a4, 50.0);
    t.update();
    assert!(t.h.move_x == 10 && near(yaw(), 50.0));
    t.h.move_x = 0;
    // (the view is the follow camera's again: it starts from the game's angles, 50 ms after the other node's last turn)
    t.h.clock_ns += 60_000_000;
    putf(CAM + 0x18c, 5.0);
    putf(CAM + 0x1a4, 60.0);
    t.h.move_x = 10;
    t.update();
    assert!(near(yaw(), 59.0) && near(pitch(), 5.0) && t.h.move_x == 0);
    t.h.clock_ns += 200_000_000;
    assert_eq!(t.h.controller(), -1);
}

#[test]
fn z_targeting_turns_by_the_mouse_in_the_players_mode_only() {
    const ZN: u64 = 0x910d_0000;
    const ZS: u64 = 0x910e_0000;
    let mut t = T::new();
    page(ZN);
    page(ZS);
    fake::write_u64(ZN + 0x20, ZS);
    t.h.clock_ns += 1_000_000_000;
    state(CAM, 0);
    t.update();
    putf(ZN + 0xec, 5.0);
    putf(ZN + 0xd8, -3.0);
    fake::write_u32(ZN + 0x164, 2);
    t.look.lock_on_seen(&mut t.h, ZN);
    // (as it begins, 2, and while the game turns it, 0: the right stick's, which is what enters the player's mode)
    for mode in [0, 2] {
        t.moves(10, 4);
        t.h.clock_ns += FRAME_NS;
        assert!(t.lock_on(ZN, mode, 0) == 0.0 && t.lock_on(ZN, mode, 1) == 0.0);
        assert!(t.h.move_x == 10 && t.h.move_y == 4 && near(getf(ZN + 0xec), 5.0) && near(getf(ZN + 0xd8), -3.0));
        assert_eq!(t.h.controller(), -1);
    }
    // (the player's, 1: right, the yaw's offset falls; down, the pitch rises; the degrees go back to the game's turn)
    fake::write_u32(ZN + 0x164, 1);
    t.look.lock_on_seen(&mut t.h, ZN);
    t.moves(10, 4);
    t.h.clock_ns += FRAME_NS;
    assert!(near(t.lock_on(ZN, 1, 0), -1.0) && t.h.move_x == 0 && near(getf(ZN + 0xec), 4.0));
    assert!(near(t.lock_on(ZN, 1, 1), 0.4) && near(getf(ZN + 0xd8), -2.6));
    assert_eq!(t.h.controller(), 1, "not the stick's: the stick stays at rest and the game stays in the mode");
    // (at rest: nothing written, exactly 0)
    t.h.clock_ns += FRAME_NS;
    assert!(t.lock_on(ZN, 1, 0).to_bits() == 0 && t.lock_on(ZN, 1, 1).to_bits() == 0);
    assert!(near(getf(ZN + 0xec), 4.0) && near(getf(ZN + 0xd8), -2.6));
    putf(ZN + 0xec, -179.5);
    t.h.move_x = 10;
    t.h.clock_ns += FRAME_NS;
    assert!(near(t.lock_on(ZN, 1, 0), -1.0) && near(getf(ZN + 0xec), 179.5), "wrapped");
    t.h.invert_y = true;
    putf(ZN + 0xd8, 0.0);
    t.h.move_y = 10;
    t.h.clock_ns += FRAME_NS;
    assert!(t.lock_on(ZN, 1, 0) == 0.0 && near(t.lock_on(ZN, 1, 1), -1.0) && near(getf(ZN + 0xd8), -1.0));
    t.h.invert_y = false;
    // (the game masks the stick: dropped)
    fake::write(ZS + 0x7db, &[0x10]);
    fake::write(ZS + 0x7d5, &[0x08]);
    putf(ZN + 0xec, 0.0);
    t.h.move_x = 10;
    t.h.clock_ns += FRAME_NS;
    assert!(t.lock_on(ZN, 1, 0) == 0.0 && t.h.move_x == 0 && near(getf(ZN + 0xec), 0.0));
    fake::write(ZS + 0x7db, &[0]);
    // (the item wheel: the mouse points, as the stick)
    t.h.held_buttons(false, true);
    t.h.move_x = 10;
    t.h.clock_ns += FRAME_NS;
    assert!(t.lock_on(ZN, 1, 0) == 0.0 && t.h.move_x == 10 && near(getf(ZN + 0xec), 0.0));
    assert_eq!(t.h.controller(), -1);
    t.h.held_buttons(false, false);
    t.h.game_free = false;
    t.h.move_x = 10;
    assert!(t.lock_on(ZN, 1, 0) == 0.0 && t.h.move_x == 10 && t.h.controller() == -1);
    t.h.game_free = true;
    // (Mouse camera not Native, or not a node: nothing)
    t.h.native = false;
    assert!(t.lock_on(ZN, 1, 0) == 0.0 && t.h.move_x == 10);
    t.h.native = true;
    putf(ZN + 0xec, f32::NAN);
    assert!(t.lock_on(ZN, 1, 0) == 0.0 && t.h.move_x == 10);
    t.h.move_x = 0;
    t.h.clock_ns += 200_000_000;
    assert_eq!(t.h.controller(), -1);
}

#[test]
fn the_aim_sensitivity_scales_the_aims_alone() {
    const N7: u64 = 0x910f_0040;
    const S7: u64 = 0x910f_0800;
    let mut t = T::new();
    page(N7);
    aim_node(N7, S7);
    putf(N7 + 0x194, 0.0);
    putf(N7 + 0x18c, 0.0);
    putf(N7 + 0x190, 0.0);
    putf(S7 + 0x52c, 0.0);
    t.h.clock_ns += 1_000_000_000;
    t.aim(N7); // (a new aim: its start, no motion)
    t.h.aim_percent = 200;
    t.moves(10, 4);
    t.h.clock_ns += FRAME_NS;
    t.aim(N7);
    assert!(near(getf(S7 + 0x52c), -2.0) && near(getf(N7 + 0x194), 0.8));
    t.h.aim_percent = 25;
    t.h.move_x = 10;
    t.h.clock_ns += FRAME_NS;
    t.aim(N7);
    assert!(near(getf(S7 + 0x52c), -2.25));
    for bad in [0, 24, 401] {
        // (outside 25 to 400: the camera's)
        t.h.aim_percent = bad;
        putf(S7 + 0x52c, 0.0);
        t.h.move_x = 10;
        t.h.clock_ns += FRAME_NS;
        t.aim(N7);
        assert!(near(getf(S7 + 0x52c), -1.0), "{bad}");
    }
    // (the follow camera keeps the Mouse sensitivity alone)
    t.h.aim_percent = 400;
    t.h.clock_ns += 1_000_000_000;
    state(CAM, 4);
    t.seed_at(0.0, 0.0);
    t.frame(10, 0);
    assert!(near(yaw(), -1.0));
}

#[test]
fn an_input_recording_leaves_the_other_nodes_to_the_stick() {
    const N6: u64 = 0x9110_0040;
    const S6: u64 = 0x9111_0000;
    let mut t = T::new();
    page(N6);
    page(S6);
    aim_node(N6, S6);
    putf(N6 + 0x194, 10.0);
    putf(N6 + 0x18c, 10.0);
    putf(N6 + 0x190, 30.0);
    putf(N6 + 0x198, 6.0);
    putf(S6 + 0x52c, 30.0);
    putf(N6 + 0xec, 5.0);
    putf(N6 + 0x1d0, 1.0);
    putf(N6 + 0x1d4, 2.0);
    t.h.clock_ns += 1_000_000_000;
    t.h.movie = 0; // (one is recorded)
    let pages = [N6, S6];
    let before = snapshot(&pages);
    t.h.held_buttons(true, false); // (ZR goes down)
    t.moves(10, 4);
    t.h.clock_ns += FRAME_NS;
    t.aim(N6); // (nothing taken, nothing written: not even the aim's start at the view's pitch)
    assert!(t.h.move_x == 10 && t.h.move_y == 4 && snapshot(&pages) == before);
    assert!(t.turn(0) == 0.0 && t.turn(1) == 0.0 && t.h.move_x == 10 && t.h.move_y == 4);
    t.lock_aim(N6);
    assert!(t.lock_on(N6, 1, 0) == 0.0 && t.h.move_x == 10 && snapshot(&pages) == before);
    assert!(t.h.controller() == -1 && t.h.move_x == 10, "the stick's at once: no wait for an aiming camera");
    t.moves(0, 0);
    // (the follow camera, still in state 4 while ZR aims: the game's, the motion the stick's, as before)
    state(CAM, 4);
    putf(CAM + 0x1a4, 0.0);
    t.h.move_x = 10;
    t.h.clock_ns += FRAME_NS;
    t.update();
    assert!(t.h.move_x == 10 && near(yaw(), 0.0) && t.h.controller() == -1);
    t.h.move_x = 0;
    t.h.held_buttons(false, false); // (ZR up: the follow camera's again)
    t.frame(10, 0);
    assert!(near(yaw(), -1.0) && t.h.controller() == 1);
}
