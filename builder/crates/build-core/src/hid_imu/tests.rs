use super::*;
use std::cell::RefCell;
use std::collections::VecDeque;

// --- the reports ---

/// A Deck state report with the six sensor fields given (raw).
fn report(raw: [i16; 6]) -> Vec<u8> {
    let mut p = vec![0u8; DECK_REPORT_BYTES];
    p[0] = 1;
    p[2] = MSG_DECK_STATE;
    p[3] = DECK_REPORT_BYTES as u8;
    for (k, v) in raw.iter().enumerate() {
        p[24 + 2 * k..26 + 2 * k].copy_from_slice(&v.to_le_bytes());
    }
    p
}

fn put16(p: &mut [u8], at: usize, v: i16) {
    p[at..at + 2].copy_from_slice(&v.to_le_bytes());
}

fn put32(p: &mut [u8], at: usize, v: u32) {
    p[at..at + 4].copy_from_slice(&v.to_le_bytes());
}

fn deck(m: Option<[f32; 6]>) -> [f32; 6] {
    m.expect("a reading")
}

/// The Deck's report as host/tests/input/hid_imu.c built it: the packet number, buttons, pads and triggers filled in beside the
/// motion.
fn deck_full(ax: i16, ay: i16, az: i16, gx: i16, gy: i16, gz: i16) -> Vec<u8> {
    let mut p = report([ax, ay, az, gx, gy, gz]);
    put16(&mut p, 4, 1234);
    put16(&mut p, 8, 4321);
    put16(&mut p, 16, 77);
    put16(&mut p, 18, -77);
    put16(&mut p, 44, 1111);
    put16(&mut p, 46, 2222);
    p
}

/// A Steam Controller state report as its receiver sends it: 54 bytes, the state from byte 1.
const TRITON_BYTES: usize = 54;
#[allow(clippy::too_many_arguments)]
fn triton(id: u8, stamp: u32, ax: i16, ay: i16, az: i16, gx: i16, gy: i16, gz: i16) -> Vec<u8> {
    let mut p = vec![0u8; TRITON_BYTES];
    p[0] = id;
    p[1] = 7;
    put32(&mut p, 2, 0x0008_0001);
    put16(&mut p, 6, 1111);
    put16(&mut p, 8, 2222);
    for (i, v) in [-300, 300, 500, -500].into_iter().enumerate() {
        put16(&mut p, 10 + 2 * i, v);
    }
    put16(&mut p, 18, 77);
    put16(&mut p, 20, -77);
    put16(&mut p, 22, 99);
    if id == TRITON_STATE_TIMESTAMP {
        put16(&mut p, 32, stamp as u16 as i16);
    } else {
        put32(&mut p, 30, stamp);
    }
    for (i, v) in [ax, ay, az, gx, gy, gz].into_iter().enumerate() {
        put16(&mut p, 34 + 2 * i, v);
    }
    p
}

fn near(a: f32, b: f32) -> bool {
    (a - b).abs() <= 0.002 + b.abs() * 0.001
}

#[test]
fn a_report_in_sdl_s_frame_and_units() {
    let p = |raw| parse(Family::Deck, &report(raw)).map(|r| r.motion);
    let m = p([16384, 0, 0, 0, 0, 0]).unwrap();
    assert!((m[0] - G).abs() < 1e-3 && m[1] == 0.0 && m[2] == 0.0, "half scale is 1 g on +X");
    let m = p([0, 16384, 0, 0, 0, 0]).unwrap();
    assert!((m[2] + G).abs() < 1e-3, "the Deck's +Y is SDL's -Z");
    let m = p([0, 0, 16384, 0, 0, 0]).unwrap();
    assert!((m[1] - G).abs() < 1e-3, "the Deck's +Z is SDL's +Y");
    let m = p([0, 0, 0, 32767, 0, 0]).unwrap();
    assert!((m[3] - 2000.0f32.to_radians()).abs() < 1e-2, "full scale is 2000 degrees a second");
    let m = p([0, 0, 0, 0, 100, 200]).unwrap();
    assert!(m[4] > 0.0 && m[5] < 0.0 && (m[4] + 2.0 * m[5]).abs() < 1e-6, "the Deck's +Z is SDL's +Y, its +Y SDL's -Z");
    let mut bad = report([1; 6]);
    bad[2] = 1;
    assert!(parse(Family::Deck, &bad).is_none(), "another report type");
    let mut bad = report([1; 6]);
    bad[3] = 63;
    assert!(parse(Family::Deck, &bad).is_none(), "another length");
    let mut bad = report([1; 6]);
    bad[0] = 2;
    assert!(parse(Family::Deck, &bad).is_none(), "another version");
    assert!(parse(Family::Deck, &report([1; 6])[..63]).is_none() && parse(Family::Deck, &[]).is_none(), "short");
}

/// host/tests/input/hid_imu.c's Deck checks: the axes, full scale, the fields where the comment says, and the input signature.
#[test]
fn the_deck_s_report_and_its_input_signature() {
    let r = parse(Family::Deck, &deck_full(0, 0, 16384, 0, 0, 0)).unwrap();
    assert!(r.stamp.is_none() && near(r.motion[0], 0.0) && near(r.motion[1], G) && near(r.motion[2], 0.0));
    let m = parse(Family::Deck, &deck_full(8192, -16384, 8192, 8192, -16384, 16384)).unwrap().motion;
    assert!(near(m[0], 4.903325) && near(m[1], 4.903325) && near(m[2], 9.80665));
    assert!(near(m[3], 8.726646) && near(m[4], 17.453292) && near(m[5], 17.453292));
    let m = parse(Family::Deck, &deck_full(32767, 32767, 32767, 32767, 32767, 32767)).unwrap().motion;
    assert!(near(m[0], 19.6133) && near(m[2], -19.6133) && near(m[3], 34.90659) && near(m[5], -34.90659));
    let p = deck_full(1, 2, 3, 4, 5, 6);
    assert!(parse(Family::Triton, &p).is_none(), "the Deck's report is not a Steam Controller's");
    let mut p = deck_full(0, 0, 0, 0, 0, 0);
    put16(&mut p, 26, 8192);
    assert!(near(parse(Family::Deck, &p).unwrap().motion[2], -4.903325));
    // (its input signature: at rest 0; the touchpads, the triggers' raw values and the motion are not input)
    let mut p = deck_full(100, 200, 16384, 300, 400, 500);
    put16(&mut p, 8, 0);
    let input = |p: &[u8]| parse(Family::Deck, p).unwrap().input;
    assert_eq!(input(&p), 0);
    p[8] = 0x80;
    assert_eq!(input(&p), 0x80, "A");
    assert!(near(parse(Family::Deck, &p).unwrap().motion[1], G), "the motion as it was");
    p[8] = 0x03;
    assert_eq!(input(&p), 0, "the triggers' bits: not input");
    p[8] = 0;
    p[14] = 0x04;
    assert_eq!(input(&p), 1 << 50, "the quick access button");
    p[14] = 0;
    put16(&mut p, 48, 20000);
    assert_eq!(input(&p), 1 << INPUT_STICKS, "the left stick right, past 40%");
    put16(&mut p, 48, 10000);
    assert_eq!(input(&p), 0, "30%: not pushed");
    put16(&mut p, 48, 0);
    put16(&mut p, 54, -20000);
    assert_eq!(input(&p), 2 << (INPUT_STICKS + 6), "the right stick's y, the other way");
}

#[test]
fn the_steam_controller_s_reports_and_its_clock() {
    for id in [TRITON_STATE, TRITON_STATE_BLE, TRITON_STATE_TIMESTAMP] {
        let r = parse(Family::Triton, &triton(id, 123_456, 0, 0, 16384, 0, 0, 0)).unwrap();
        assert!(r.stamp.is_some() && near(r.motion[0], 0.0) && near(r.motion[1], G) && near(r.motion[2], 0.0));
        assert!(r.motion[3..].iter().all(|v| near(*v, 0.0)));
        let m = parse(Family::Triton, &triton(id, 1, 8192, -16384, 8192, 8192, -16384, 16384)).unwrap().motion;
        assert!(near(m[0], 4.903325) && near(m[1], 4.903325) && near(m[2], 9.80665));
        assert!(near(m[3], 8.726646) && near(m[4], 17.453292) && near(m[5], 17.453292));
        let m = parse(Family::Triton, &triton(id, 1, 32767, 32767, 32767, 32767, 32767, 32767)).unwrap().motion;
        assert!(near(m[0], 19.6133) && near(m[2], -19.6133) && near(m[3], 34.90659) && near(m[5], -34.90659));
        let r = parse(Family::Triton, &triton(id, 0x1234_5678, 1, 2, 3, 4, 5, 6)).unwrap();
        assert_eq!(r.stamp, Some(if id == TRITON_STATE_TIMESTAMP { 0x5678 } else { 0x1234_5678 }));
        let p = triton(id, 9, 1, 2, 3, 4, 5, 6);
        assert!(parse(Family::Triton, &p[..TRITON_REPORT_MIN]).is_some(), "the shortest with the whole gyroscope");
        assert!(parse(Family::Triton, &p[..TRITON_REPORT_MIN - 1]).is_none());
        let mut p = triton(id, 9, 0, 0, 0, 0, 0, 0);
        assert!(
            parse(Family::Triton, &p).unwrap().motion.iter().all(|v| *v == 0.0),
            "a trackpad or stick is no motion"
        );
        put16(&mut p, 42, 8192);
        let m = parse(Family::Triton, &p).unwrap().motion;
        assert!(near(m[5], -8.726646) && m[3] == 0.0);
        assert!(parse(Family::Deck, &p).is_none(), "nor is it a Deck's");
        // (its input signature, at the same place in all three)
        let input = |p: &[u8]| parse(Family::Triton, p).unwrap().input;
        assert_eq!(input(&p), 0x0008_0001, "L and A held, the sticks short of 40%");
        put32(&mut p, 2, 0x3330_0000);
        assert_eq!(input(&p), 0, "the sticks', pads' and grips' touch: not input");
        put32(&mut p, 2, 0x0080_0000);
        assert_eq!(input(&p), 0x0080_0000, "the right trigger's click");
        put32(&mut p, 2, 0);
        put16(&mut p, 10, -20000);
        put16(&mut p, 16, 20000);
        assert_eq!(input(&p), 2 << INPUT_STICKS | 1 << (INPUT_STICKS + 6), "left stick left, right stick's y +");
        put16(&mut p, 10, -13000);
        put16(&mut p, 16, 0);
        assert_eq!(input(&p), 0, "just under 40%");
    }
    for other in [0x43, 0x46, 0x79, 0x01] {
        let mut p = triton(TRITON_STATE, 1, 1, 2, 3, 4, 5, 6);
        p[0] = other;
        assert!(parse(Family::Triton, &p).is_none(), "{other:#x}: no state");
    }
    assert!(parse(Family::Triton, &[]).is_none());
    // (two reports in a row from a real one, lying on a table, through its receiver (28de:1305, a Steam Machine under
    // Steam Input): gravity, a still gyroscope, the sensors' clock 3968 us on)
    let real: [[u8; TRITON_BYTES]; 2] = [
        [
            0x42, 0xcc, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xca, 0x02, 0xd2, 0x03, 0x58, 0x00, 0x31, 0x03,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x82, 0x68, 0x8f, 0x96, 0x5f, 0x00,
            0xda, 0xf4, 0x66, 0x3f, 0x05, 0x00, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe7, 0x25, 0x1d, 0xfd, 0x3f, 0xf5,
        ],
        [
            0x42, 0xcd, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xf1, 0x02, 0x73, 0x03, 0x2c, 0x00, 0x1a, 0x03,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0x78, 0x8f, 0x96, 0x6b, 0x00,
            0xcd, 0xf4, 0x6f, 0x3f, 0x05, 0x00, 0x09, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe7, 0x25, 0x1d, 0xfd, 0x3f, 0xf5,
        ],
    ];
    let (r, r2) = (parse(Family::Triton, &real[0]).unwrap(), parse(Family::Triton, &real[1]).unwrap());
    let an = r.motion[..3].iter().map(|v| v * v).sum::<f32>().sqrt();
    assert!(an > 9.5 && an < 10.1 && r.motion[1] > 9.5, "1 g, mostly on SDL's +Y: face up");
    assert!(r.motion[3..].iter().all(|v| v.abs() < 0.01), "under 0.6 degrees a second");
    assert_eq!(r2.stamp.unwrap().wrapping_sub(r.stamp.unwrap()), 3968);
    assert_eq!((r.input, r2.input), (0, 0), "at rest");
}

/// A real DualSense report on a cable (Windows 11, lying on a table).
const DS_USB: [u8; 64] = [
    0x01, 0x81, 0x82, 0x82, 0x80, 0x00, 0x00, 0xf2, 0x08, 0x00, 0x00, 0x00, 0xd8, 0x5f, 0x90, 0x2b, 0x02, 0x00, 0x00,
    0x00, 0x03, 0x00, 0xd1, 0xff, 0xe6, 0x1e, 0x47, 0x05, 0x9d, 0x85, 0xf5, 0x18, 0x06, 0x80, 0x00, 0x00, 0x00, 0x80,
    0x00, 0x00, 0x00, 0x00, 0x09, 0x09, 0x00, 0x00, 0x00, 0x00, 0x00, 0xed, 0x99, 0xf5, 0x18, 0x13, 0x08, 0x00, 0xf9,
    0xb9, 0x70, 0xd0, 0x22, 0x59, 0xa3, 0xc5,
];
/// The same state over Bluetooth: 0x31, the state from byte 2, a good CRC-32.
const DS_BT: [u8; 78] = [
    0x31, 0x10, 0x81, 0x82, 0x82, 0x80, 0x00, 0x00, 0xf2, 0x08, 0x00, 0x00, 0x00, 0xd8, 0x5f, 0x90, 0x2b, 0x02, 0x00,
    0x00, 0x00, 0x03, 0x00, 0xd1, 0xff, 0xe6, 0x1e, 0x47, 0x05, 0x9d, 0x85, 0xf5, 0x18, 0x06, 0x80, 0x00, 0x00, 0x00,
    0x80, 0x00, 0x00, 0x00, 0x00, 0x09, 0x09, 0x00, 0x00, 0x00, 0x00, 0x00, 0xed, 0x99, 0xf5, 0x18, 0x13, 0x08, 0x00,
    0xf9, 0xb9, 0x70, 0xd0, 0x22, 0x59, 0xa3, 0xc5, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0f, 0xe8,
    0x8a, 0x01,
];

#[test]
fn the_dualsense_s_reports_on_a_cable_and_over_bluetooth() {
    let pi = std::f32::consts::PI;
    let r = parse(Family::DualSense, &DS_USB).unwrap();
    assert_eq!(r.stamp, Some(0x18f5_859d));
    let m = r.motion;
    let dn = m[..3].iter().map(|v| v * v).sum::<f32>().sqrt();
    assert!(dn > 9.3 && dn < 10.1 && m[1] > 9.0);
    assert!(near(m[3], 2.0 * pi / 180.0 / 16.0) && m[4] == 0.0 && near(m[5], 3.0 * pi / 180.0 / 16.0));
    assert!(near(m[0], -47.0 * G / 8192.0) && near(m[2], 1351.0 * G / 8192.0));
    assert_eq!(r.input, 0, "at rest: the sticks near 0x80, the hat centred");
    assert!(parse(Family::DualSense, &DS_USB[..63]).is_none(), "a short read");
    assert!(parse(Family::DualSense, &DS_USB[..10]).is_none(), "Bluetooth's short 0x01: no motion in it");
    assert!(parse(Family::Triton, &DS_USB).is_none() && parse(Family::Deck, &DS_USB).is_none());
    let rb = parse(Family::DualSense, &DS_BT).unwrap();
    assert_eq!((rb.stamp, rb.motion, rb.input), (r.stamp, r.motion, 0));
    let mut bad = DS_BT;
    bad[24] ^= 1;
    assert!(parse(Family::DualSense, &bad).is_none(), "one bit of the accelerometer: the CRC fails");
    assert!(parse(Family::DualSense, &DS_BT[..77]).is_none(), "a short read");
    let mut fs = DS_USB;
    for i in 0..6 {
        (fs[16 + 2 * i], fs[17 + 2 * i]) = (0xff, 0x7f);
    }
    let m = parse(Family::DualSense, &fs).unwrap().motion;
    assert!(near(m[4], 32767.0 * pi / 180.0 / 16.0) && near(m[2], 32767.0 * G / 8192.0), "full scale");
    // (its input signature: the sticks at 1-4, the buttons at 8-10)
    let mut p = DS_USB;
    let input = |p: &[u8]| parse(Family::DualSense, p).unwrap().input;
    p[8] = 0x28;
    assert_eq!(input(&p), 0x2, "Cross");
    let r = parse(Family::DualSense, &p).unwrap();
    assert!(r.stamp == Some(0x18f5_859d) && r.motion[1] > 9.0, "the motion as it was");
    p[8] = 0x00;
    assert_eq!(input(&p), 0x10, "the d-pad up (the hat's 0)");
    p[8] = 0x06;
    assert_eq!(input(&p), 0x80, "left");
    (p[8], p[9]) = (0x08, 0x01);
    assert_eq!(input(&p), 0x100, "L1");
    (p[9], p[5], p[6]) = (0x0c, 0x80, 0xff);
    assert_eq!(input(&p), 0, "L2 and R2 pulled: not input");
    (p[9], p[10]) = (0, 0x01);
    assert_eq!(input(&p), 0x10000, "PS");
    (p[10], p[1], p[4]) = (0, 0xff, 0x00);
    assert_eq!(input(&p), 1 << INPUT_STICKS | 2 << (INPUT_STICKS + 6), "the left stick right, the right stick up");
    (p[1], p[4]) = (0xa8, 0x58);
    assert_eq!(input(&p), 0, "about 31% each way: not pushed");
}

#[test]
fn the_device_table() {
    assert_eq!(family(0x28de, 0x1205), Some(Family::Deck));
    for pid in 0x1302..=0x1305 {
        assert_eq!(family(0x28de, pid), Some(Family::Triton));
    }
    assert_eq!(family(0x28de, 0x11ff), None, "Steam's stand-in pad, when it does not say what it stands for");
    assert_eq!(family(0x28de, 0x1102), None, "the 2015 Steam Controller: another report, not read");
    assert_eq!(family(0x28de, 0x1306), None);
    assert_eq!((family(0x054c, 0x0ce6), family(0x054c, 0x0df2)), (Some(Family::DualSense), Some(Family::DualSense)));
    assert_eq!(family(0x054c, 0x09cc), None, "a DualShock 4: not a family yet");
    assert_eq!(family(0, 0), None);
    for f in Family::ALL {
        assert!(f.name().starts_with("the ") && Family::ALL[f as usize] == f && f.bit() & FAMILIES_ALL != 0);
    }
}

#[test]
fn only_known_hid_nodes_by_their_ids() {
    assert_eq!(hid_id("DRIVER=hid-steam\nHID_ID=0003:000028DE:00001205\nHID_NAME=Valve"), Some((0x28de, 0x1205)));
    assert_eq!(hid_id("HID_ID=0005:0000057E:00002009\n"), Some((0x057e, 0x2009)));
    assert_eq!(hid_id("HID_NAME=x\n"), None);
    assert_eq!(hid_id("HID_ID=0003:0001000:00001205\n"), Some((0x1000, 0x1205)));
    assert_eq!(hid_id("HID_ID=0003:00010000:00001205\n"), None, "past 16 bits");
    assert_eq!(
        hid_uniq("HID_ID=0005:0000054C:00000CE6\nHID_UNIQ=a0:5a:5e:01:02:03\nHID_PHYS=x\n"),
        "a0:5a:5e:01:02:03"
    );
    assert_eq!(hid_uniq("HID_ID=0003:000028DE:00001205\nHID_UNIQ=\n"), "", "a USB device without a serial");
    assert_eq!(hid_uniq("HID_ID=0003:000028DE:00001205\n"), "");
    let usb = r"\\?\HID#VID_28DE&PID_1304&MI_02#8&2a3b&0&0000#{4d1e55b2-f16f-11cf-88cb-001111000030}";
    assert_eq!((win_id(usb, "vid", true), win_id(usb, "pid", false)), (Some(0x28de), Some(0x1304)));
    let bt = r"\\?\HID#{00001124-0000-1000-8000-00805f9b34fb}_VID&0002054c_PID&0ce6#9&1&0000#{4d1e55b2}";
    assert_eq!((win_id(bt, "vid", true), win_id(bt, "pid", false)), (Some(0x054c), Some(0x0ce6)));
    assert_eq!(win_id(r"\\?\HID#something", "vid", true), None);
}

// --- the reader over a fake transport ---

/// A node of the fake system: its ids, what it streams (its queue first, then its `pkt` when `pending`), and what was
/// done to it.
#[derive(Default)]
struct FakeNode {
    path: &'static str,
    vendor: u16,
    product: u16,
    /// ([`Node::uniq`]: the device's own identity, empty for none)
    uniq: &'static str,
    streams: bool,
    queue: VecDeque<Vec<u8>>,
    pkt: Vec<u8>,
    pending: bool,
    deny_write: bool,
    /// (reads with nothing in them after each open: a new queue empty until the next report)
    quiet: u32,
    quiet_left: u32,
    gone: bool,
    /// (a Steam Controller whose sensors are off: its clock doesn't move until they are turned on)
    frozen: bool,
    opens: u32,
    opens_rw: u32,
    imu_on: u32,
    imu_off: u32,
}

/// The fake system: its nodes, a Deck's IMU setting and every feature report sent or asked for.
#[derive(Default)]
struct Fake {
    nodes: RefCell<Vec<FakeNode>>,
    /// A feature reply of the test's in place of the setting's, and how many were asked.
    reply: RefCell<Option<Vec<u8>>>,
    gets: RefCell<u32>,
    mode: RefCell<u16>,
    writes: RefCell<u32>,
    unreadable: RefCell<bool>,
    opens: RefCell<u32>,
    closes: RefCell<u32>,
    open_now: RefCell<i32>,
    features: RefCell<u32>,
    refused: RefCell<u32>,
    gone_sends: RefCell<u32>,
    triton_writes: RefCell<u32>,
    triton_mode: RefCell<Option<u16>>,
    triton_setting: RefCell<u8>,
    triton_other: RefCell<u32>,
}

impl Fake {
    /// One Deck, streaming its queue (main's Deck reader's fake).
    fn deck() -> Self {
        let f = Fake::default();
        f.add("/dev/hidraw2", 0x28de, 0x1205);
        f
    }
    fn add(&self, path: &'static str, vendor: u16, product: u16) -> usize {
        let mut n = self.nodes.borrow_mut();
        n.push(FakeNode { path, vendor, product, streams: true, ..FakeNode::default() });
        n.len() - 1
    }
    fn node<T>(&self, i: usize, f: impl FnOnce(&mut FakeNode) -> T) -> T {
        f(&mut self.nodes.borrow_mut()[i])
    }
    fn push(&self, p: Vec<u8>) {
        self.node(0, |n| n.queue.push_back(p));
    }
    /// Each streaming node's next report: a Steam Controller's and a DualSense's clock moved on.
    fn tick(&self, stamp: &mut u32) {
        for n in self.nodes.borrow_mut().iter_mut().filter(|n| n.streams && !n.pkt.is_empty()) {
            if n.pkt[0] == TRITON_STATE && !n.frozen {
                put32(&mut n.pkt, 30, *stamp);
            }
            if n.vendor == 0x054c {
                put32(&mut n.pkt, 28, *stamp);
            }
            n.pending = true;
        }
        *stamp += 4000;
    }
}

impl Hid for &Fake {
    type Dev = (usize, bool);
    fn nodes(&self) -> Vec<Node> {
        let n = self.nodes.borrow();
        n.iter()
            .map(|n| Node { path: n.path.into(), vendor: n.vendor, product: n.product, uniq: n.uniq.into() })
            .collect()
    }
    fn open(&self, path: &str, writable: bool) -> Option<(usize, bool)> {
        let mut nodes = self.nodes.borrow_mut();
        let i = nodes.iter().position(|n| n.path == path)?;
        let n = &mut nodes[i];
        if n.gone || (writable && n.deny_write) {
            return None;
        }
        n.opens += 1;
        n.opens_rw += u32::from(writable);
        n.quiet_left = n.quiet;
        *self.opens.borrow_mut() += 1;
        *self.open_now.borrow_mut() += 1;
        Some((i, writable))
    }
    fn read(&self, dev: &mut (usize, bool), buf: &mut [u8]) -> Read {
        let mut nodes = self.nodes.borrow_mut();
        let n = &mut nodes[dev.0];
        if n.gone {
            return Read::Gone;
        }
        if n.quiet_left > 0 {
            n.quiet_left -= 1;
            return Read::Empty;
        }
        let p = match n.queue.pop_front() {
            Some(p) => p,
            None if n.streams && n.pending => {
                n.pending = false;
                n.pkt.clone()
            }
            None => return Read::Empty,
        };
        let k = p.len().min(buf.len());
        buf[..k].copy_from_slice(&p[..k]);
        Read::Got(k)
    }
    fn set_feature(&self, dev: &mut (usize, bool), b: &[u8]) -> bool {
        *self.features.borrow_mut() += 1;
        let mut nodes = self.nodes.borrow_mut();
        let n = &mut nodes[dev.0];
        if n.gone {
            *self.gone_sends.borrow_mut() += 1;
            return false;
        }
        if !dev.1 {
            *self.refused.borrow_mut() += 1;
            return false;
        }
        if b.len() == TRITON_FEATURE_BYTES && b[0] == 1 {
            if b[1] == ID_SET_SETTINGS_VALUES && b[2] == 3 {
                let mode = u16::from_le_bytes([b[4], b[5]]);
                *self.triton_writes.borrow_mut() += 1;
                *self.triton_setting.borrow_mut() = b[3];
                *self.triton_mode.borrow_mut() = Some(mode);
                n.frozen = mode == 0; // (on: its clock moves; off: it stops)
                if mode != 0 {
                    n.imu_on += 1;
                } else {
                    n.imu_off += 1;
                }
            } else {
                *self.triton_other.borrow_mut() += 1;
            }
            return true;
        }
        if b.len() == FEATURE_BYTES && b[0] == 0 && b[1] == ID_SET_SETTINGS_VALUES && b[3] == SETTING_IMU {
            *self.mode.borrow_mut() = u16::from_le_bytes([b[4], b[5]]);
            *self.writes.borrow_mut() += 1;
        }
        true
    }
    fn get_feature(&self, _: &mut (usize, bool), b: &mut [u8]) -> Option<usize> {
        *self.gets.borrow_mut() += 1;
        *self.features.borrow_mut() += 1;
        if let Some(r) = self.reply.borrow().as_ref() {
            let k = r.len().min(b.len());
            b[..k].copy_from_slice(&r[..k]);
            return Some(r.len());
        }
        if *self.unreadable.borrow() {
            return None;
        }
        let m = self.mode.borrow().to_le_bytes();
        b[..6].copy_from_slice(&[0, ID_GET_SETTINGS_VALUES, 3, SETTING_IMU, m[0], m[1]]);
        Some(FEATURE_BYTES)
    }
    fn close(&self, _: (usize, bool)) {
        *self.closes.borrow_mut() += 1;
        *self.open_now.borrow_mut() -= 1;
    }
}

/// The Deck's alone (main's game, `HOS_DECK_IMU` alone).
const DECK: Want = Want { families: 1, options: 0, prefer: 0 };
/// Every family, the Steam Controller's sensors may be turned on, the stand-in pad's ids.
fn all(prefer: u32) -> Want {
    Want { families: FAMILIES_ALL, options: OPTION_TRITON_ON, prefer }
}
const SC_ONLY_READ: Want = Want { families: FAMILIES_ALL, options: 0, prefer: 0 };

fn read<H: Hid>(r: &Reader<H>) -> Option<&Watch<H::Dev>> {
    r.watched.iter().find(|w| w.id == r.src_id)
}
fn family_read<H: Hid>(r: &Reader<H>) -> Option<Family> {
    read(r).map(|w| w.family)
}
fn present<H: Hid>(r: &Reader<H>, now: u64) -> bool {
    read(r).is_some_and(|w| w.live(now))
}
fn one_g(m: &[f32; 6]) -> bool {
    m[1] > 9.7 && m[1] < 9.9 && m[0] == 0.0 && m[2] == 0.0
}
fn triton_pkt() -> Vec<u8> {
    let mut p = vec![0u8; TRITON_BYTES];
    (p[0], p[38], p[39]) = (TRITON_STATE, 0x00, 0x40); // (face up: +1 g on its z)
    p
}
fn deck_pkt() -> Vec<u8> {
    let mut p = vec![0u8; DECK_REPORT_BYTES];
    (p[0], p[2], p[3], p[29]) = (1, 9, 64, 64); // (version 1, its state, 64 bytes; +1 g)
    p
}
fn ds_pkt() -> Vec<u8> {
    let mut p = vec![0u8; DS_REPORT_BYTES];
    p[0] = DS_STATE;
    p[1..5].fill(0x80); // (the sticks centred)
    p[8] = 0x08; // (the d-pad's hat centred, no button)
    p[25] = 0x20; // (+1 g on its y)
    p
}
const T_SC: u32 = 0x28de_1302;
const T_DECK: u32 = 0x28de_1205;
const T_UNNAMED: u32 = 0x28de_11ff;
const T_DS: u32 = 0x054c_0ce6;

#[test]
fn the_reader_on_a_report_stream() {
    let f = Fake::deck();
    *f.mode.borrow_mut() = 0x100;
    let mut r = Reader::new(&f);
    let still = report([16384, 0, 0, 0, 0, 0]);
    let zeros = report([0; 6]);
    // (found by its first report, then its sensors turned on, the bits already there kept)
    f.push(zeros.clone());
    assert_eq!(r.poll(1000, DECK), None, "found, the sensors still off");
    assert_eq!((*f.writes.borrow(), *f.mode.borrow()), (1, 0x118), "turned on, the other bits kept");
    f.push(still.clone());
    let m = deck(r.poll(1004, DECK).map(|m| m.m));
    assert!((m[0] - G).abs() < 1e-3);
    assert_eq!(r.poll(1005, DECK).map(|m| m.m), Some(m), "no new report: the newest again");
    // (a pad lying still: the same nonzero sample, a reading all along, no write, no new serial)
    let serial = r.serial;
    for t in 0..900u64 {
        f.push(still.clone());
        assert!(r.poll(1010 + 4 * t, DECK).is_some());
    }
    assert_eq!((*f.writes.borrow(), r.serial), (1, serial));
    // (its sensors off: six zeros, no reading once the window has passed, and the setting asked about again)
    *f.mode.borrow_mut() = 0x100;
    for t in 0..1200u64 {
        f.push(zeros.clone());
        r.poll(5000 + 4 * t, DECK);
    }
    assert_eq!(r.poll(9800, DECK), None);
    assert!(*f.writes.borrow() >= 2, "turned on again");
    // (stopped: the setting it wrote put back as found)
    r.stop();
    assert_eq!(*f.mode.borrow(), 0x100, "put back");
    assert_eq!(*f.closes.borrow(), 1);
}

#[test]
fn a_setting_another_changed_is_left_and_one_unreadable_never_written() {
    let f = Fake::deck();
    let mut r = Reader::new(&f);
    f.push(report([0; 6]));
    r.poll(1000, DECK);
    assert_eq!(*f.mode.borrow(), 0x18);
    *f.mode.borrow_mut() = 0x20; // (Steam's layout changed it)
    let w = *f.writes.borrow();
    r.stop();
    assert_eq!((*f.mode.borrow(), *f.writes.borrow()), (0x20, w), "not ours any more: left");
    let f = Fake::deck();
    *f.unreadable.borrow_mut() = true;
    let mut r = Reader::new(&f);
    f.push(report([0; 6]));
    r.poll(1000, DECK);
    r.stop();
    assert_eq!(*f.writes.borrow(), 0, "a setting that could not be read is never written");
}

#[test]
fn a_node_that_stops_is_opened_again_and_other_reports_are_not_the_deck() {
    let f = Fake::deck();
    let mut r = Reader::new(&f);
    let mut other = report([1; 6]);
    other[2] = 1;
    f.push(other);
    assert_eq!(r.poll(1000, DECK), None, "another interface's report");
    assert!(r.watched.is_empty());
    f.push(report([100; 6]));
    r.poll(1200, DECK);
    assert!(!r.watched.is_empty(), "the next try takes the Deck's");
    assert_eq!(r.poll(5000, DECK), None, "no report for 3 s: closed");
    assert!(r.watched.is_empty());
    f.push(report([100; 6]));
    assert_eq!(r.poll(5500, DECK), None, "not before a second");
    r.poll(6100, DECK);
    assert!(!r.watched.is_empty(), "opened again");
    assert_eq!(*f.opens.borrow(), 2, "the probe held its node across polls, then once more");
}

/// The settings reply's framing (SDL's GetSettingsValues): the setting's value only from a well-formed reply that names
/// it; one that cannot be read asked again only every 3 s.
#[test]
fn the_setting_s_reply_is_taken_only_when_whole() {
    let f = Fake::deck();
    let r = Reader::new(&f);
    let ask = |reply: &[u8]| {
        *f.reply.borrow_mut() = Some(reply.to_vec());
        read_setting(&r.hid, &mut (0, true))
    };
    let g = ID_GET_SETTINGS_VALUES;
    assert_eq!(ask(&[0, g, 3, SETTING_IMU, 0x18, 0]), Some(0x18), "hidraw's leading zero");
    assert_eq!(ask(&[g, 3, SETTING_IMU, 0x18, 1]), Some(0x118), "no leading zero");
    assert_eq!(ask(&[0, g, 6, 47, 1, 0, SETTING_IMU, 2, 0]), Some(2), "found among others");
    let mut whole = vec![0u8; FEATURE_BYTES];
    whole[..6].copy_from_slice(&[0, g, 3, SETTING_IMU, 0, 1]);
    assert_eq!(ask(&whole), Some(0x100), "the whole report's length");
    assert_eq!(ask(&[0, g]), None, "too short");
    assert_eq!(ask(&[g, 3, SETTING_IMU, 0]), None, "fewer bytes than it says");
    assert_eq!(ask(&[0, g, 6, SETTING_IMU, 2, 0]), None, "fewer bytes than it says");
    assert_eq!(ask(&[0, g, 4, SETTING_IMU, 2, 0, 0]), None, "a byte count not a multiple of 3");
    assert_eq!(ask(&[0, g, 2, SETTING_IMU, 2, 0]), None, "a byte count not a multiple of 3");
    assert_eq!(ask(&[0, g, 3, 47, 2, 0]), None, "another setting alone");
    assert_eq!(ask(&[0, g, 3, 1, 2, 0]), None, "another setting alone");
    assert_eq!(ask(&[0, g + 1, 3, SETTING_IMU, 2, 0]), None, "another reply");
    assert_eq!(SETTING_IMU, 48);
    // (unreadable: asked once, then not again before 3 s)
    let f = Fake::deck();
    *f.unreadable.borrow_mut() = true;
    let mut r = Reader::new(&f);
    for t in 0..700u64 {
        f.push(report([0; 6]));
        r.poll(1000 + 4 * t, DECK);
    }
    assert_eq!(*f.gets.borrow(), 1, "asked only once in 2.8 s");
    f.push(report([0; 6]));
    r.poll(4001, DECK);
    assert_eq!(*f.gets.borrow(), 2, "again after 3 s");
}

/// One reader a builder's life, each run's poll clock its own: a run after one that ran long probes at once, and a game
/// that asks and stops at once is not let make the builder write the setting every other poll.
#[test]
fn a_new_run_s_clock_and_a_reader_stopped_at_once() {
    let f = Fake::deck();
    let mut r = Reader::new(&f);
    // (two reports: the probe's, then the poll's reading)
    f.push(report([100; 6]));
    f.push(report([100; 6]));
    assert!(r.poll(100_000, DECK).is_some());
    r.stop();
    assert_eq!(*f.opens.borrow(), 1);
    f.push(report([100; 6]));
    f.push(report([100; 6]));
    assert!(r.poll(10, DECK).is_some(), "the next run's first poll, its clock at 10: a probe at once");
    assert_eq!(*f.opens.borrow(), 2);
    // (asked and stopped every poll: a probe, and the setting written, once a second at most)
    let f = Fake::deck();
    let mut r = Reader::new(&f);
    for t in 0..1000u64 {
        f.push(report([0; 6]));
        r.poll(1000 + 4 * t, DECK);
        r.poll(1000 + 4 * t, Want::default());
    }
    assert!(
        *f.opens.borrow() <= 5 && *f.writes.borrow() <= 10,
        "{} opens, {} writes in 4 s",
        f.opens.borrow(),
        f.writes.borrow()
    );
    assert!(*f.opens.borrow() >= 3, "still read when asked");
}

/// The Deck's setting unreadable at first: nothing written; readable later: turned on then, and read.
#[test]
fn the_deck_s_setting_unreadable_then_readable() {
    let f = Fake::deck();
    *f.unreadable.borrow_mut() = true;
    let mut r = Reader::new(&f);
    let mut zeros = report([0; 6]);
    for i in 0..50u64 {
        f.push(zeros.clone());
        assert!(r.poll(2000 + i * 4, DECK).is_none());
    }
    assert!(!present(&r, 2300) && *f.writes.borrow() == 0 && *f.gets.borrow() == 1);
    *f.unreadable.borrow_mut() = false;
    *f.mode.borrow_mut() = 0x100;
    f.push(zeros.clone());
    assert!(r.poll(5500, DECK).is_none());
    assert_eq!((*f.writes.borrow(), *f.mode.borrow()), (1, 0x118));
    zeros[29] = 64;
    f.push(zeros);
    assert!(r.poll(5504, DECK).is_some() && present(&r, 5504));
    r.stop();
    assert_eq!((*f.mode.borrow(), *f.open_now.borrow()), (0x100, 0));
}

/// A Steam Controller read only (its option off): its clock, a stalled stream, motion back, other reports ignored, and
/// nothing ever sent to it.
#[test]
fn the_steam_controller_read_only() {
    let f = Fake::default();
    let sc = f.add("sc", 0x28de, 0x1304);
    let mut r = Reader::new(&f);
    let mut pkt = triton_pkt();
    let (mut t, mut stamp) = (20_000u64, 1000u32);
    let send = |pkt: &[u8]| f.node(sc, |n| (n.pkt, n.pending) = (pkt.to_vec(), true));
    for _ in 0..500 {
        put32(&mut pkt, 30, stamp);
        stamp += 4000;
        send(&pkt);
        r.poll(t, SC_ONLY_READ);
        t += 4;
    }
    let m = r.poll(t, SC_ONLY_READ).expect("a reading");
    assert!(present(&r, t) && one_g(&m.m));
    assert_eq!((*f.features.borrow(), m.family), (0, Family::Triton), "nothing was ever sent to it");
    assert_eq!(m.device, device_id("sc", "", 1), "its device: its node's first");
    assert_eq!((m.node, m.pad), (node_id("sc"), 0), "its node; the pad SDL opened on it is the pads' to fill in");
    assert_eq!(read(&r).map(|w| w.writable), Some(false));
    // (a turn: the gyroscope's x, read as SDL's x)
    put16(&mut pkt, 40, 8192);
    put32(&mut pkt, 30, stamp);
    stamp += 4000;
    send(&pkt);
    t += 4;
    let m = r.poll(t, SC_ONLY_READ).expect("a reading");
    assert!(m.m[3] > 8.7 && m.m[3] < 8.8);
    // (the same stamp again is the sample before it again: no reading once the window has passed, the device kept)
    put16(&mut pkt, 40, 0);
    for _ in 0..1200 {
        send(&pkt);
        r.poll(t, SC_ONLY_READ);
        t += 4;
    }
    assert!(!present(&r, t) && r.watched.len() == 1 && r.watched[0].told_empty);
    assert!(r.poll(t, SC_ONLY_READ).is_none());
    // (the clock moves again: motion is back)
    for _ in 0..3 {
        put32(&mut pkt, 30, stamp);
        stamp += 4000;
        send(&pkt);
        r.poll(t, SC_ONLY_READ);
        t += 4;
    }
    assert!(present(&r, t) && !r.watched[0].told_empty);
    // (a battery report between state reports is not a reading and does not stop the stream)
    let mut battery = pkt.clone();
    battery[0] = 0x43;
    send(&battery);
    t += 4;
    assert!(r.poll(t, SC_ONLY_READ).is_some_and(|m| one_g(&m.m)));
    r.stop();
    assert!(r.watched.is_empty() && *f.features.borrow() == 0 && *f.open_now.borrow() == 0);
    assert!(family_read(&r).is_none() && !present(&r, t));
}

/// Its sensors turned on: only when no motion has come for a while, its IMU mode alone, at most every 3 s, never while
/// motion arrives; never turned off again.
#[test]
fn the_steam_controller_s_sensors_turned_on_and_never_off() {
    let f = Fake::default();
    let sc = f.add("sc", 0x28de, 0x1302);
    let mut r = Reader::new(&f);
    let mut pkt = triton_pkt();
    let (mut t, mut stamp) = (40_000u64, 1000u32);
    let send = |pkt: &[u8]| f.node(sc, |n| (n.pkt, n.pending) = (pkt.to_vec(), true));
    for _ in 0..500 {
        put32(&mut pkt, 30, stamp);
        stamp += 4000;
        send(&pkt);
        r.poll(t, all(0));
        t += 4;
    }
    assert!(present(&r, t) && *f.features.borrow() == 0, "2 s of live motion: nothing sent");
    // (Steam turns them off: the clock stops. The reading lapses after 3 s, then one write)
    let stalled = t;
    let mut first = None;
    for _ in 0..1000 {
        send(&pkt);
        r.poll(t, all(0));
        if *f.triton_writes.borrow() > 0 && first.is_none() {
            first = Some(t - stalled);
        }
        t += 4;
    }
    assert_eq!(*f.triton_writes.borrow(), 1);
    assert!(first.is_some_and(|ms| (1000..=3100).contains(&ms)), "{first:?}");
    assert_eq!((*f.triton_setting.borrow(), *f.triton_mode.borrow()), (48, Some(0x18)));
    assert_eq!((*f.triton_other.borrow(), *f.writes.borrow(), *f.gets.borrow()), (0, 0, 0));
    for _ in 0..1500 {
        send(&pkt);
        r.poll(t, all(0));
        t += 4;
    }
    assert!((2..=4).contains(&*f.triton_writes.borrow()), "again, at most every 3 s");
    // (they come on: motion again, and nothing more is sent)
    let sent = *f.triton_writes.borrow();
    for _ in 0..1500 {
        put32(&mut pkt, 30, stamp);
        stamp += 4000;
        send(&pkt);
        r.poll(t, all(0));
        t += 4;
    }
    assert!(present(&r, t) && *f.triton_writes.borrow() == sent && !r.watched[0].told_empty);
    // (the end: nothing sent, nothing asked for: its receiver can't answer, and the setting is Steam's)
    r.stop();
    assert!(r.watched.is_empty() && *f.open_now.borrow() == 0);
    assert_eq!((*f.triton_writes.borrow(), *f.triton_mode.borrow()), (sent, Some(0x18)));
    assert_eq!((*f.triton_other.borrow(), *f.writes.borrow(), *f.gets.borrow()), (0, 0, 0));
}

/// Turned on by the reader, then Steam's layout takes the gyro up (Steam sets the mode itself, its clock runs): the end
/// writes nothing to it, so Steam's stream goes on; nor does dropping the reader.
#[test]
fn a_steam_controller_steam_took_over_is_not_turned_off() {
    let f = Fake::default();
    let sc = f.add("sc", 0x28de, 0x1302);
    f.node(sc, |n| (n.pkt, n.frozen) = (triton_pkt(), true));
    let mut r = Reader::new(&f);
    let (mut t, mut stamp) = (60_000u64, 1000u32);
    run(&f, &mut r, &mut t, &mut stamp, 500, all(T_SC), |_| *f.triton_writes.borrow() > 0);
    assert_eq!((f.node(sc, |n| n.imu_on), *f.triton_mode.borrow()), (1, Some(0x18)), "turned on by the reader");
    // (Steam applies a layout that uses the gyro: its own mode write, which the fake doesn't count, and the clock runs)
    *f.triton_mode.borrow_mut() = Some(0x1c);
    run(&f, &mut r, &mut t, &mut stamp, 500, all(T_SC), |_| false);
    assert!(present(&r, t) && *f.triton_writes.borrow() == 1);
    r.stop();
    assert_eq!((f.node(sc, |n| n.imu_off), *f.triton_writes.borrow(), *f.triton_mode.borrow()), (0, 1, Some(0x1c)));
    assert_eq!(*f.open_now.borrow(), 0);
    run(&f, &mut r, &mut t, &mut stamp, 500, all(T_SC), |_| false);
    assert!(r.watched.len() == 1 && *f.triton_writes.borrow() == 1, "read again, live: nothing sent");
    drop(r);
    assert_eq!((f.node(sc, |n| n.imu_off), *f.triton_writes.borrow(), *f.open_now.borrow()), (0, 1, 0), "dropped");
}

/// The device gone: out of the set at once, nothing sent to it then or at the end. One that goes quiet (still there):
/// out of the set after 3 s, nothing sent then or at the end, and not opened again for it.
#[test]
fn a_steam_controller_gone_or_gone_quiet() {
    let f = Fake::default();
    let sc = f.add("sc", 0x28de, 0x1302);
    f.node(sc, |n| (n.pkt, n.pending) = (triton_pkt(), true));
    let mut r = Reader::new(&f);
    let mut t = 80_000u64;
    for _ in 0..1000 {
        f.node(sc, |n| n.pending = true);
        r.poll(t, all(0));
        t += 4;
    }
    assert!(*f.triton_writes.borrow() >= 1 && *f.triton_mode.borrow() == Some(0x18));
    let before = *f.triton_writes.borrow();
    f.node(sc, |n| n.gone = true);
    assert!(r.poll(t, all(0)).is_none(), "a read says it is gone");
    assert!(r.watched.is_empty() && *f.gone_sends.borrow() == 0 && *f.open_now.borrow() == 0);
    r.stop();
    assert_eq!((*f.gone_sends.borrow(), *f.triton_writes.borrow(), *f.open_now.borrow()), (0, before, 0));
    // (gone quiet)
    let f = Fake::default();
    let sc = f.add("sc", 0x28de, 0x1302);
    f.node(sc, |n| n.pkt = triton_pkt());
    let mut r = Reader::new(&f);
    for _ in 0..1000 {
        f.node(sc, |n| n.pending = true);
        r.poll(t, all(0));
        t += 4;
    }
    assert_eq!(*f.triton_mode.borrow(), Some(0x18));
    let before = *f.triton_writes.borrow();
    r.watched[0].set_ms = Some(t); // (its next turning on not due before 3 s)
    f.node(sc, |n| n.streams = false);
    for _ in 0..700 {
        r.poll(t, all(0));
        t += 4;
    }
    assert!(r.watched.len() == 1 && *f.triton_writes.borrow() == before, "2.8 s");
    for _ in 0..100 {
        if r.watched.is_empty() {
            break;
        }
        r.poll(t, all(0));
        t += 4;
    }
    assert!(r.watched.is_empty() && *f.triton_writes.borrow() == before);
    let opens = f.node(sc, |n| n.opens);
    r.stop();
    assert_eq!((*f.triton_writes.borrow(), *f.triton_mode.borrow()), (before, Some(0x18)));
    assert_eq!((f.node(sc, |n| n.opens), *f.open_now.borrow()), (opens, 0));
}

/// A receiver with four slots, one controller in the third; a mouse and Steam's stand-in pad beside it: the silent
/// slots passed over, the streaming one read, other ids never opened, one probe at a time.
#[test]
fn the_silent_slots_passed_over_and_the_streaming_one_read() {
    let f = Fake::default();
    let mouse = f.add("mouse", 0x046d, 0xc077);
    f.node(mouse, |n| n.pkt = deck_pkt()); // (it streams, but its ids are not known)
    let standin = f.add("standin", 0x28de, 0x11ff);
    f.node(standin, |n| n.pkt = triton_pkt());
    let slots: Vec<usize> = ["slot0", "slot1", "slot2", "slot3"].iter().map(|p| f.add(p, 0x28de, 0x1304)).collect();
    f.node(slots[2], |n| (n.pkt, n.quiet) = (triton_pkt(), 3)); // (its first report 12 ms in)
    let mut r = Reader::new(&f);
    let (t0, mut stamp) = (100_000u64, 1000u32);
    let mut t = t0;
    for _ in 0..250 {
        if !r.watched.is_empty() {
            break;
        }
        f.tick(&mut stamp);
        r.poll(t, all(0));
        t += 4;
    }
    assert_eq!(r.watched.len(), 1);
    assert!(r.watched[0].path == "slot2" && r.watched[0].family == Family::Triton && r.watched[0].writable);
    assert_eq!(r.serial, 1);
    assert!(t - t0 <= 400, "two silent slots of 100 ms each, then it");
    let opens = |i| f.node(i, |n| n.opens);
    assert_eq!((opens(mouse), opens(standin), opens(slots[3])), (0, 0, 0), "other ids never opened");
    assert_eq!((opens(slots[0]), opens(slots[1]), opens(slots[2]), *f.open_now.borrow()), (1, 1, 1, 1));
    assert_eq!((f.node(slots[0], |n| n.opens_rw), f.node(slots[2], |n| n.opens_rw)), (1, 1), "writable first");
    // (read while the rest are tried, one at a time beside it, each once a look (every 2 s), never the watched one)
    let mut most = 0;
    for _ in 0..1000 {
        f.tick(&mut stamp);
        assert!(r.poll(t, all(0)).is_some_and(|m| one_g(&m.m)));
        most = most.max(*f.open_now.borrow());
        t += 4;
    }
    assert_eq!((most, opens(slots[2]), r.serial), (2, 1, 1));
    assert!((2..=3).contains(&opens(slots[0])) && (2..=3).contains(&opens(slots[3])));
    assert_eq!((opens(mouse), opens(standin)), (0, 0));
    r.stop();
    assert_eq!((*f.features.borrow(), *f.open_now.borrow()), (0, 0), "live from the start: nothing to turn off");
}

/// A writable open refused: read only, so nothing is ever sent.
#[test]
fn a_node_that_can_t_be_written_is_read_only() {
    let f = Fake::default();
    let rx = f.add("rx", 0x28de, 0x1305);
    f.node(rx, |n| (n.pkt, n.deny_write) = (triton_pkt(), true));
    let mut r = Reader::new(&f);
    let (mut t, mut stamp) = (110_000u64, 1000u32);
    for _ in 0..50 {
        if !r.watched.is_empty() {
            break;
        }
        f.tick(&mut stamp);
        r.poll(t, all(0));
        t += 4;
    }
    assert!(r.watched.len() == 1 && !r.watched[0].writable);
    assert_eq!((f.node(rx, |n| n.opens), f.node(rx, |n| n.opens_rw)), (1, 0));
    for _ in 0..1500 {
        f.node(rx, |n| n.pending = true); // (a stalled clock, 6 s)
        r.poll(t, all(0));
        t += 4;
    }
    assert!(!present(&r, t) && r.watched[0].told_empty);
    r.stop();
    assert_eq!((*f.features.borrow(), *f.open_now.borrow()), (0, 0));
}

/// A Deck (read only) and a Steam Controller.
fn deck_and_sc() -> (Fake, usize, usize) {
    let f = Fake::default();
    let d = f.add("deck", 0x28de, 0x1205);
    f.node(d, |n| (n.pkt, n.deny_write) = (deck_pkt(), true));
    let s = f.add("sc", 0x28de, 0x1302);
    f.node(s, |n| n.pkt = triton_pkt());
    (f, d, s)
}

/// Polls until `until` holds or `n` polls have gone by.
fn run<H: Hid>(
    f: &Fake,
    r: &mut Reader<H>,
    t: &mut u64,
    stamp: &mut u32,
    n: u32,
    want: Want,
    until: impl Fn(&Reader<H>) -> bool,
) {
    for _ in 0..n {
        if until(r) {
            return;
        }
        f.tick(stamp);
        r.poll(*t, want);
        *t += 4;
    }
}

/// Before any controller's input has moved: the hinted family read, probed first; another hint read at once; a hinted
/// node that never streams leaves the other read, never let go of.
#[test]
fn before_any_input_moved_the_hint() {
    let (f, d, s) = deck_and_sc();
    let mut r = Reader::new(&f);
    let (mut t, mut stamp) = (120_000u64, 1000u32);
    run(&f, &mut r, &mut t, &mut stamp, 50, all(T_SC), |r| !r.watched.is_empty());
    assert!(r.watched.len() == 1 && r.watched[0].path == "sc" && f.node(d, |n| n.opens) == 0);
    run(&f, &mut r, &mut t, &mut stamp, 50, all(T_SC), |r| r.watched.len() >= 2);
    assert!(r.watched.len() == 2 && family_read(&r) == Some(Family::Triton));
    drop(r);
    // (no hint: the first found, the Deck; then the stand-in pad says Steam Controller: read at the next poll, nothing
    // let go or opened again)
    let mut r = Reader::new(&f);
    run(&f, &mut r, &mut t, &mut stamp, 100, all(0), |r| r.watched.len() >= 2);
    assert!(r.watched.len() == 2 && family_read(&r) == Some(Family::Deck));
    let serial = r.serial;
    let (deck_opens, sc_opens) = (f.node(d, |n| n.opens), f.node(s, |n| n.opens));
    f.tick(&mut stamp);
    assert!(r.poll(t, all(0x28de_1304)).is_some());
    t += 4;
    assert_eq!((family_read(&r), r.serial, *f.open_now.borrow()), (Some(Family::Triton), serial + 1, 2));
    f.tick(&mut stamp);
    assert!(r.poll(t, all(T_DECK)).is_some());
    t += 4;
    assert_eq!((family_read(&r), r.serial), (Some(Family::Deck), serial + 2));
    assert_eq!((f.node(d, |n| n.opens), f.node(s, |n| n.opens)), (deck_opens, sc_opens));
    drop(r);
    // (a hinted node that never streams: the Deck read all along, never let go of; the other tried once a look)
    f.node(s, |n| n.streams = false);
    f.node(d, |n| n.opens = 0);
    f.node(s, |n| n.opens = 0);
    let mut r = Reader::new(&f);
    let at = t;
    while t < at + 31_000 {
        f.tick(&mut stamp);
        r.poll(t, all(T_SC));
        t += 4;
    }
    assert!(f.node(d, |n| n.opens) == 1 && family_read(&r) == Some(Family::Deck) && present(&r, t));
    let sc_opens = f.node(s, |n| n.opens);
    assert!((14..=17).contains(&sc_opens), "31 s, a look every 2 s: {sc_opens}");
    drop(r);
    assert_eq!(*f.open_now.borrow(), 0);
}

/// A Steam Controller picked up on a Deck: its stand-in pad doesn't say what it stands for (28de:11ff), so another
/// controller than the Deck's built-in controls is read, at once; the Deck's own stand-in again: back at once.
#[test]
fn a_stand_in_that_doesn_t_say() {
    let (f, _, _) = deck_and_sc();
    let mut r = Reader::new(&f);
    let (mut t, mut stamp) = (130_000u64, 1000u32);
    run(&f, &mut r, &mut t, &mut stamp, 100, all(T_DECK), |r| r.watched.len() >= 2);
    assert!(r.watched.len() == 2 && family_read(&r) == Some(Family::Deck));
    for (hint, want) in [(T_UNNAMED, Family::Triton), (T_DECK, Family::Deck)] {
        f.tick(&mut stamp);
        r.poll(t, all(hint));
        t += 4;
        assert_eq!(family_read(&r), Some(want));
    }
    r.stop();
    assert_eq!(*f.open_now.borrow(), 0);
}

/// Switching between controllers by the hint: a Steam Controller whose sensors Steam has off is turned on within a
/// fraction of a second of being read; reading the Deck leaves them on, so coming back needs no second wait; the end
/// leaves them on too.
#[test]
fn switching_leaves_a_steam_controller_on() {
    let (f, _, s) = deck_and_sc();
    f.node(s, |n| n.frozen = true);
    let mut r = Reader::new(&f);
    let (mut t, mut stamp) = (140_000u64, 1000u32);
    let mut read_at = None;
    for _ in 0..200 {
        if *f.triton_writes.borrow() > 0 {
            break;
        }
        f.tick(&mut stamp);
        r.poll(t, all(T_SC));
        if read_at.is_none() && family_read(&r) == Some(Family::Triton) {
            read_at = Some(t);
        }
        t += 4;
    }
    assert_eq!((*f.triton_writes.borrow(), *f.triton_mode.borrow()), (1, Some(0x18)));
    assert!(read_at.is_some_and(|at| t - at <= 300));
    run(&f, &mut r, &mut t, &mut stamp, 20, all(T_SC), |_| false);
    assert!(present(&r, t) && family_read(&r) == Some(Family::Triton));
    run(&f, &mut r, &mut t, &mut stamp, 50, all(T_DECK), |r| {
        r.watched.len() >= 2 && family_read(r) == Some(Family::Deck)
    });
    assert_eq!(family_read(&r), Some(Family::Deck));
    assert!(*f.triton_writes.borrow() == 1 && !f.node(s, |n| n.frozen), "left on");
    f.tick(&mut stamp);
    assert!(r.poll(t, all(T_SC)).is_some(), "and back: motion at once, nothing sent");
    t += 4;
    assert!(present(&r, t) && family_read(&r) == Some(Family::Triton) && *f.triton_writes.borrow() == 1);
    f.tick(&mut stamp);
    r.poll(t, all(T_DECK));
    assert_eq!(family_read(&r), Some(Family::Deck));
    let opens = f.node(s, |n| n.opens);
    r.stop();
    assert_eq!((*f.triton_writes.borrow(), *f.triton_mode.borrow()), (1, Some(0x18)));
    assert_eq!((f.node(s, |n| n.opens), *f.open_now.borrow()), (opens, 0));
}

/// Three controllers streaming, Steam's sensors on for each; the hint says Steam Controller, the player holds the
/// DualSense (the stand-in pads' ids drifted): the controller whose buttons or sticks moved is read at once, over the
/// hint; small stick moves are not input.
#[test]
fn the_controller_whose_input_moved_last_is_read() {
    let (f, d, _) = deck_and_sc();
    let ds = f.add("ds", 0x054c, 0x0ce6);
    f.node(ds, |n| n.pkt = ds_pkt());
    let mut r = Reader::new(&f);
    let (mut t, mut stamp) = (150_000u64, 1000u32);
    run(&f, &mut r, &mut t, &mut stamp, 100, all(T_SC), |r| r.watched.len() >= 3);
    assert!(r.watched.len() == 3 && family_read(&r) == Some(Family::Triton));
    run(&f, &mut r, &mut t, &mut stamp, 250, all(T_SC), |_| false);
    assert_eq!(family_read(&r), Some(Family::Triton), "no input moved: the hint holds");
    let s0 = r.serial;
    let mut step = |r: &mut Reader<&Fake>| {
        f.tick(&mut stamp);
        let m = r.poll(t, all(T_SC));
        t += 4;
        m
    };
    f.node(ds, |n| n.pkt[8] = 0x28); // (Cross pressed)
    let m = step(&mut r).expect("a reading");
    assert_eq!((m.family, m.serial, family_read(&r)), (Family::DualSense, s0 + 1, Some(Family::DualSense)));
    assert!(one_g(&m.m) && m.input_age_ms == 0, "its reading, not another's");
    f.node(ds, |n| n.pkt[8] = 0x08); // (let go: still it)
    for _ in 0..1250 {
        assert!(step(&mut r).is_some());
    }
    assert_eq!((family_read(&r), r.serial), (Some(Family::DualSense), s0 + 1));
    let m = step(&mut r).unwrap();
    assert!((4900..=5100).contains(&m.input_age_ms), "{}", m.input_age_ms);
    f.node(d, |n| put16(&mut n.pkt, 48, 10000)); // (a small deflection of another's stick: no input)
    for _ in 0..10 {
        step(&mut r);
    }
    assert_eq!((family_read(&r), r.serial), (Some(Family::DualSense), s0 + 1));
    f.node(d, |n| put16(&mut n.pkt, 48, 20000)); // (the Deck's stick pushed: the Deck, at once)
    step(&mut r);
    assert_eq!((family_read(&r), r.serial), (Some(Family::Deck), s0 + 2));
    f.node(d, |n| put16(&mut n.pkt, 48, 0));
    f.node(ds, |n| n.pkt[1] = 0xa8); // (the DualSense's stick under 40%: no)
    for _ in 0..10 {
        step(&mut r);
    }
    assert_eq!(family_read(&r), Some(Family::Deck));
    f.node(ds, |n| n.pkt[1] = 0x10); // (past it: the DualSense)
    step(&mut r);
    assert_eq!((family_read(&r), r.serial), (Some(Family::DualSense), s0 + 3));
    assert_eq!((*f.triton_writes.borrow(), *f.features.borrow()), (0, 0), "Steam had every controller's sensors on");
    f.node(ds, |n| n.gone = true); // (the DualSense gone: the one moved before it, the Deck)
    step(&mut r);
    assert_eq!((r.watched.len(), family_read(&r), r.serial), (2, Some(Family::Deck), s0 + 4));
    r.stop();
    assert_eq!(*f.open_now.borrow(), 0);
}

/// No input yet, a stand-in that doesn't say (28de:11ff): another controller than the Deck's, though the Deck was
/// found first; a controller's first report is its rest, however it reads (a button held, a stick pushed).
#[test]
fn no_input_yet_and_a_first_report_is_rest() {
    let (f, _, s) = deck_and_sc();
    let ds = f.add("ds", 0x054c, 0x0ce6);
    f.node(ds, |n| {
        n.pkt = ds_pkt();
        (n.pkt[8], n.pkt[2]) = (0x28, 0xff); // (held as it is found)
    });
    f.node(s, |n| put16(&mut n.pkt, 10, -30000));
    let mut r = Reader::new(&f);
    let (mut t, mut stamp) = (160_000u64, 1000u32);
    run(&f, &mut r, &mut t, &mut stamp, 100, all(0), |r| r.watched.len() >= 3);
    assert!(r.watched.len() == 3 && family_read(&r) == Some(Family::Deck), "no hint: the first found");
    run(&f, &mut r, &mut t, &mut stamp, 100, all(0), |_| false);
    assert!(family_read(&r) == Some(Family::Deck) && r.watched.iter().all(|w| w.moved == 0));
    for (hint, want) in [(T_UNNAMED, Family::Triton), (T_DS, Family::DualSense), (T_DECK, Family::Deck)] {
        f.tick(&mut stamp);
        r.poll(t, all(hint));
        t += 4;
        assert_eq!(family_read(&r), Some(want), "{hint:#x}");
    }
    f.node(ds, |n| n.pkt[8] = 0x08); // (the DualSense let go of: that is input)
    f.tick(&mut stamp);
    r.poll(t, all(T_DECK));
    assert_eq!(family_read(&r), Some(Family::DualSense));
    r.stop();
    assert_eq!(*f.open_now.borrow(), 0);
}

/// A watched Steam Controller with its sensors off, not the one read, is never written to; its buttons pressed, it is
/// read and turned on at once; another read after it leaves it on; the end leaves every one on, the watched ones and
/// one closed since.
#[test]
fn a_steam_controller_not_read_is_never_written() {
    let (f, d, s) = deck_and_sc();
    f.node(s, |n| n.frozen = true);
    let ds = f.add("ds", 0x054c, 0x0ce6);
    f.node(ds, |n| n.pkt = ds_pkt());
    let s2 = f.add("sc2", 0x28de, 0x1303);
    f.node(s2, |n| (n.pkt, n.frozen) = (triton_pkt(), true));
    let mut r = Reader::new(&f);
    let (mut t, mut stamp) = (170_000u64, 1000u32);
    run(&f, &mut r, &mut t, &mut stamp, 1250, all(T_DECK), |_| false);
    assert!(r.watched.len() == 4 && family_read(&r) == Some(Family::Deck));
    assert_eq!((*f.triton_writes.borrow(), *f.features.borrow()), (0, 0));
    let mut step = |r: &mut Reader<&Fake>| {
        f.tick(&mut stamp);
        r.poll(t, all(T_DECK));
        t += 4;
    };
    f.node(s, |n| put16(&mut n.pkt, 2, 1)); // (A on the first Steam Controller)
    step(&mut r);
    assert_eq!(family_read(&r), Some(Family::Triton));
    assert_eq!((f.node(s, |n| n.imu_on), *f.triton_writes.borrow()), (1, 1));
    for _ in 0..20 {
        step(&mut r);
    }
    assert_eq!(*f.triton_writes.borrow(), 1, "its clock moves: motion");
    assert!(r.watched.iter().any(|w| w.path == "sc" && w.live_ms.is_some()));
    f.node(s2, |n| put16(&mut n.pkt, 10, 30000)); // (the other one's stick)
    step(&mut r);
    assert!(read(&r).is_some_and(|w| w.path == "sc2"));
    assert_eq!((f.node(s2, |n| n.imu_on), *f.triton_writes.borrow()), (1, 2));
    f.node(ds, |n| n.pkt[8] = 0x18); // (Square on the DualSense: read, the Steam Controllers left on)
    step(&mut r);
    assert_eq!((family_read(&r), *f.triton_writes.borrow()), (Some(Family::DualSense), 2));
    assert!(!f.node(s, |n| n.frozen) && !f.node(s2, |n| n.frozen));
    f.node(s2, |n| n.streams = false); // (the second goes quiet: out of the set, remembered)
    for _ in 0..800 {
        if r.watched.len() < 4 {
            break;
        }
        step(&mut r);
    }
    assert_eq!((r.watched.len(), *f.triton_writes.borrow()), (3, 2));
    r.stop();
    assert_eq!((f.node(s, |n| n.imu_off), f.node(s2, |n| n.imu_off), *f.triton_writes.borrow()), (0, 0, 2));
    assert_eq!(*f.open_now.borrow(), 0);
    assert_eq!((f.node(d, |n| n.opens_rw), *f.refused.borrow()), (0, 0), "the Deck read only: nothing tried on it");
}

/// Which controller is probed first: the preferred family's nodes, the rest in the order found; the hint from the
/// stand-in pad's ids.
#[test]
fn the_hinted_controller_is_looked_for_first() {
    let c = |p: &str, family| Cand { path: p.into(), uniq: String::new(), family };
    let mut cs = vec![
        c("0", Family::Deck),
        c("1", Family::Triton),
        c("2", Family::Deck),
        c("3", Family::Triton),
        c("4", Family::Triton),
    ];
    let paths = |cs: &[Cand]| cs.iter().map(|c| c.path.as_str()).collect::<Vec<_>>().join("");
    order(&mut cs, Some(Pref::Family(Family::Triton)));
    assert_eq!(paths(&cs), "13402");
    order(&mut cs, Some(Pref::Family(Family::Deck)));
    assert_eq!(paths(&cs), "02134");
    order(&mut cs, None);
    assert_eq!(paths(&cs), "02134", "none known: as they are");
    order(&mut cs, Some(Pref::External));
    assert_eq!(paths(&cs), "13402", "any family but the Deck's, first");
    let f = Fake::default();
    let mut r = Reader::new(&f);
    for (id, want) in [
        (0x28de_1304, Some(Pref::Family(Family::Triton))),
        (T_UNNAMED, Some(Pref::External)),
        (T_DECK, Some(Pref::Family(Family::Deck))),
        (0x054c_0df2, Some(Pref::Family(Family::DualSense))),
        (0x1234_5678, None),
        (0, None),
    ] {
        r.prefer(id);
        assert_eq!(r.pref, want, "{id:#x}");
    }
}

/// The families the game wants: another family's nodes are never opened; one no longer wanted is let go of (a Steam
/// Controller turned on left on), and none wanted stops the reader.
#[test]
fn only_the_families_wanted() {
    let (f, d, s) = deck_and_sc();
    f.node(s, |n| n.frozen = true);
    let mut r = Reader::new(&f);
    let (mut t, mut stamp) = (180_000u64, 1000u32);
    let deck_only = Want { families: Family::Deck.bit(), ..all(T_SC) };
    run(&f, &mut r, &mut t, &mut stamp, 1000, deck_only, |_| false);
    assert!(r.watched.len() == 1 && family_read(&r) == Some(Family::Deck) && f.node(s, |n| n.opens) == 0);
    run(&f, &mut r, &mut t, &mut stamp, 200, all(T_SC), |_| *f.triton_writes.borrow() > 0);
    assert_eq!((family_read(&r), *f.triton_mode.borrow()), (Some(Family::Triton), Some(0x18)));
    run(&f, &mut r, &mut t, &mut stamp, 2, deck_only, |_| false);
    assert!(r.watched.len() == 1 && family_read(&r) == Some(Family::Deck));
    assert_eq!(*f.triton_mode.borrow(), Some(0x18), "let go of: its sensors left on");
    assert!(r.poll(t, Want { families: 0, ..all(0) }).is_none());
    assert!(r.watched.is_empty() && *f.open_now.borrow() == 0 && f.node(d, |n| n.opens) == 1);
}

/// A node's id: FNV-1a of its path (the published test vectors), stable, another for another path, never 0; Windows'
/// paths case blind (SDL's hidapi and cfgmgr32 spell one node in other cases). A device's id: its node's, its own
/// identity and its count there, another for each; without an identity, the node's and the count's alone.
#[test]
fn a_node_s_id_is_its_path_s_hash_and_a_device_s_its_count_on_it() {
    assert_eq!(node_id(""), 0x811c_9dc5);
    assert_eq!(node_id("a"), 0xe40c_292c);
    assert_eq!(node_id("foobar"), 0xbf9c_f968);
    assert_eq!(node_id("/dev/hidraw3"), node_id("/dev/hidraw3"));
    assert_ne!(node_id("/dev/hidraw3"), node_id("/dev/hidraw4"));
    assert!((0..10_000).all(|i| node_id(&format!("/dev/hidraw{i}")) != 0));
    let (upper, lower) = (r"\\?\HID#VID_28DE&PID_1302&MI_02#8&1a2b", r"\\?\hid#vid_28de&pid_1302&mi_02#8&1a2b");
    assert_eq!(node_id(upper) == node_id(lower), cfg!(windows));
    assert_eq!(device_id("/dev/hidraw3", "", 1), device_id("/dev/hidraw3", "", 1));
    assert_ne!(device_id("/dev/hidraw3", "", 1), device_id("/dev/hidraw3", "", 2));
    assert_ne!(device_id("/dev/hidraw3", "", 1), node_id("/dev/hidraw3"));
    assert!((0..10_000).all(|i| device_id("/dev/hidraw3", "", i) != 0));
    let (a, b) = ("a0:5a:5e:01:02:03", "a0:5a:5e:01:02:04");
    assert_eq!(device_id("/dev/hidraw3", a, 1), device_id("/dev/hidraw3", a, 1));
    assert_ne!(device_id("/dev/hidraw3", a, 1), device_id("/dev/hidraw3", b, 1));
    assert_ne!(device_id("/dev/hidraw3", a, 1), device_id("/dev/hidraw3", "", 1));
    assert_ne!(device_id("/dev/hidraw3", a, 1), device_id("/dev/hidraw3", a, 2));
    // (no identity: the id the path and the count gave before there was one, so a device without one keeps it)
    assert_eq!(device_id("/dev/hidraw3", "", 1), fnv(node_id("/dev/hidraw3"), 1u32.to_le_bytes()));
}

/// One controller unplugged and another given its node (Linux hands `/dev/hidrawN` on): another device id, so it
/// doesn't take the first one's learned bias; the same controller kept across Motion controls off and on, and while it
/// stays plugged in.
#[test]
fn another_controller_on_a_node_reused_is_another_device() {
    let f = Fake::default();
    let ds = f.add("/dev/hidraw5", 0x054c, 0x0ce6);
    f.node(ds, |n| n.pkt = ds_pkt());
    let mut r = Reader::new(&f);
    let (mut t, mut stamp) = (50_000u64, 1000u32);
    let mut reading = |r: &mut Reader<&Fake>, t: &mut u64| {
        let mut m = None;
        for _ in 0..200 {
            f.tick(&mut stamp);
            m = r.poll(*t, all(0)).or(m);
            *t += 4;
        }
        m.expect("a reading")
    };
    let first = reading(&mut r, &mut t);
    assert_eq!(first.device, device_id("/dev/hidraw5", "", 1));
    // (Motion controls off and on: the same device)
    r.stop();
    t += 2000;
    assert_eq!(reading(&mut r, &mut t).device, first.device, "kept across a stop");
    // (unplugged, a read says so; another controller on the same node)
    f.node(ds, |n| n.gone = true);
    r.poll(t, all(0));
    assert!(r.watched.is_empty());
    f.node(ds, |n| n.gone = false);
    t += 3000;
    let second = reading(&mut r, &mut t);
    assert_eq!(second.node, first.node, "the same node");
    assert_ne!(second.device, first.device, "another device");
    // (unplugged between two looks, no read to say so: the look that no longer finds the node forgets it)
    let mut r = Reader::new(&f);
    let third = reading(&mut r, &mut t);
    r.stop();
    let path = f.node(ds, |n| std::mem::replace(&mut n.path, "/dev/hidraw9"));
    t += 3000;
    let _ = reading(&mut r, &mut t);
    f.node(ds, |n| n.path = path);
    r.stop();
    t += 3000;
    assert_ne!(reading(&mut r, &mut t).device, third.device, "back on the node after a look missed it: another");
}

/// A controller unplugged and another given its node while the reader doesn't look (Motion controls off, #3276): the
/// count can't tell them apart, the device's own identity (`HID_UNIQ`) does, so the second doesn't take the first one's
/// learned bias. One that keeps its identity keeps its id across Motion controls off and on, and the first one back on
/// the node is itself again.
#[test]
fn a_controller_swapped_onto_a_node_while_motion_is_off_is_another_device() {
    let f = Fake::default();
    let ds = f.add("/dev/hidraw5", 0x054c, 0x0ce6);
    f.node(ds, |n| (n.pkt, n.uniq) = (ds_pkt(), "a0:5a:5e:01:02:03"));
    let mut r = Reader::new(&f);
    let (mut t, mut stamp) = (50_000u64, 1000u32);
    let mut reading = |r: &mut Reader<&Fake>, t: &mut u64| {
        let mut m = None;
        for _ in 0..200 {
            f.tick(&mut stamp);
            m = r.poll(*t, all(0)).or(m);
            *t += 4;
        }
        m.expect("a reading")
    };
    let first = reading(&mut r, &mut t);
    assert_eq!(first.device, device_id("/dev/hidraw5", "a0:5a:5e:01:02:03", 1));
    // (Motion controls off and on, the same controller: the same device)
    r.stop();
    t += 3000;
    assert_eq!(reading(&mut r, &mut t).device, first.device, "kept across a stop");
    // (Motion controls off; the controller unplugged and another given its node; Motion controls on)
    r.stop();
    f.node(ds, |n| n.uniq = "a0:5a:5e:0a:0b:0c");
    t += 3000;
    let second = reading(&mut r, &mut t);
    assert_eq!(second.node, first.node, "the same node");
    assert_ne!(second.device, first.device, "another device");
    // (and the first one back the same way: itself)
    r.stop();
    f.node(ds, |n| n.uniq = "a0:5a:5e:01:02:03");
    t += 3000;
    assert_eq!(reading(&mut r, &mut t).device, first.device, "the first controller again");
}

// --- the reader on its own thread ---

/// A Deck whose feature reports take 200 ms each (a device slow to answer, Windows' wait): its sensors off until set.
#[derive(Clone, Default)]
struct SlowHid {
    /// Its IMU setting, and how many feature reports were sent or asked for.
    state: std::sync::Arc<std::sync::Mutex<(u16, u32)>>,
}

impl Hid for SlowHid {
    type Dev = ();
    fn nodes(&self) -> Vec<Node> {
        vec![Node { path: "deck".into(), vendor: 0x28de, product: 0x1205, uniq: String::new() }]
    }
    fn open(&self, _: &str, _: bool) -> Option<()> {
        Some(())
    }
    fn read(&self, _: &mut (), buf: &mut [u8]) -> Read {
        let on = self.state.lock().unwrap().0 & RAW_ACCEL_GYRO == RAW_ACCEL_GYRO;
        let p = report(if on { [16384, 0, 0, 0, 0, 0] } else { [0; 6] });
        buf[..p.len()].copy_from_slice(&p);
        Read::Got(p.len())
    }
    fn set_feature(&self, _: &mut (), b: &[u8]) -> bool {
        std::thread::sleep(std::time::Duration::from_millis(200));
        let mut s = self.state.lock().unwrap();
        s.1 += 1;
        if b[1] == ID_SET_SETTINGS_VALUES && b[3] == SETTING_IMU {
            s.0 = u16::from_le_bytes([b[4], b[5]]);
        }
        true
    }
    fn get_feature(&self, _: &mut (), b: &mut [u8]) -> Option<usize> {
        std::thread::sleep(std::time::Duration::from_millis(200));
        let mut s = self.state.lock().unwrap();
        s.1 += 1;
        let m = s.0.to_le_bytes();
        b[..6].copy_from_slice(&[0, ID_GET_SETTINGS_VALUES, 3, SETTING_IMU, m[0], m[1]]);
        Some(FEATURE_BYTES)
    }
    fn close(&self, _: ()) {}
}

/// A Deck slow to answer its feature reports: every request returns at once, the reading arrives once the thread has
/// turned the sensors on, and the session's end puts the setting back before it returns.
#[test]
fn a_slow_device_never_holds_a_request_back() {
    let hid = SlowHid::default();
    let bg = Background::new(Reader::new(hid.clone()));
    let began = std::time::Instant::now();
    let (mut slowest, mut got) = (std::time::Duration::ZERO, None);
    while got.is_none() && began.elapsed() < std::time::Duration::from_secs(5) {
        let t = std::time::Instant::now();
        got = bg.motion(DECK);
        slowest = slowest.max(t.elapsed());
        std::thread::sleep(std::time::Duration::from_millis(4));
    }
    let m = got.expect("a reading, once the sensors are on");
    assert!((m.m[0] - G).abs() < 1e-3 && m.family == Family::Deck);
    assert!(hid.state.lock().unwrap().1 >= 3, "the setting asked for and written, 200 ms each");
    assert!(slowest < std::time::Duration::from_millis(100), "a request waited {slowest:?}");
    bg.end(std::time::Duration::from_secs(5));
    assert_eq!(hid.state.lock().unwrap().0, 0, "put back as found before the end returned");
}

/// A poller that counts its polls and stops, sleeps 30 ms a poll, and says its controller's input moved at its first
/// poll.
#[derive(Clone, Default)]
struct Counted {
    polls: std::sync::Arc<std::sync::atomic::AtomicU32>,
    stops: std::sync::Arc<std::sync::atomic::AtomicU32>,
    moved: Option<u64>,
}

impl Poller for Counted {
    fn poll(&mut self, now_ms: u64, _: Want) -> Option<Motion> {
        std::thread::sleep(std::time::Duration::from_millis(30));
        self.polls.fetch_add(1, std::sync::atomic::Ordering::SeqCst);
        let moved = *self.moved.get_or_insert(now_ms);
        let input_age_ms = u32::try_from(now_ms - moved).unwrap();
        Some(Motion { family: Family::Triton, serial: 1, device: 5, node: 6, pad: 0, input_age_ms, m: [1.0; 6] })
    }
    fn stop(&mut self) {
        self.stops.fetch_add(1, std::sync::atomic::Ordering::SeqCst);
    }
}

/// The thread polls with the newest want while there is one; the input's age is worked out at each request, so it
/// grows between polls; a family not asked for is not handed out; the want 0 stops the poller once, and it sleeps.
#[test]
fn the_reader_s_thread_polls_publishes_and_stops_once() {
    use std::sync::atomic::Ordering::SeqCst;
    let p = Counted::default();
    let bg = Background::new(p.clone());
    let sc = Want { families: Family::Triton.bit(), ..Want::default() };
    let ms = |n| std::thread::sleep(std::time::Duration::from_millis(n));
    assert_eq!(p.polls.load(SeqCst), 0, "not started before it is wanted");
    let mut first = None;
    for _ in 0..200 {
        first = bg.motion(sc);
        if first.is_some() {
            break;
        }
        ms(5);
    }
    assert!(first.is_some_and(|m| m.family == Family::Triton && m.input_age_ms < 1000));
    ms(300);
    let later = bg.motion(sc).expect("a reading");
    assert!(later.input_age_ms >= 300, "its age at the reply: {}", later.input_age_ms);
    assert!(bg.motion(Want { families: Family::Deck.bit(), ..sc }).is_none(), "another family's: none");
    assert!(bg.motion(Want::default()).is_none());
    for _ in 0..200 {
        if p.stops.load(SeqCst) > 0 {
            break;
        }
        ms(5);
    }
    let polls = p.polls.load(SeqCst);
    ms(200);
    assert_eq!((p.stops.load(SeqCst), p.polls.load(SeqCst)), (1, polls), "stopped once, then asleep");
    bg.end(std::time::Duration::from_secs(1));
    assert!(bg.motion(Want::default()).is_none());
    assert_eq!(p.stops.load(SeqCst), 1, "once");
    let mut again = None;
    for _ in 0..200 {
        again = bg.motion(sc);
        if again.is_some() {
            break;
        }
        ms(5);
    }
    assert!(again.is_some() && p.polls.load(SeqCst) > polls, "wanted again: polled again");
    drop(bg);
    assert_eq!(p.stops.load(SeqCst), 2, "dropped: stopped, the thread ended");
}
