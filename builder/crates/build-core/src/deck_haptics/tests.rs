use super::*;
use crate::hid_imu::{DECK_REPORT_BYTES, Node};
use std::cell::RefCell;
use std::rc::Rc;

/// A Deck state report: version 1, message type 9, its length.
fn state() -> Vec<u8> {
    let mut p = vec![0u8; DECK_REPORT_BYTES];
    p[0] = 1;
    p[2] = 9;
    p[3] = DECK_REPORT_BYTES as u8;
    p
}

#[derive(Default)]
struct Log {
    opened: Vec<String>,
    closed: usize,
    sent: Vec<Vec<u8>>,
    refuse: bool,
}

/// The Deck's three nodes (its mouse, its keyboard, its controls; only the last streams the state report) and an
/// Xbox pad's.
#[derive(Clone, Default)]
struct Fake {
    log: Rc<RefCell<Log>>,
    none: bool,
}

impl Hid for Fake {
    type Dev = String;
    fn nodes(&self) -> Vec<Node> {
        if self.none {
            return vec![];
        }
        let node = |path: &str, vendor, product| Node { path: path.into(), vendor, product, uniq: String::new() };
        vec![
            node("/dev/hidraw0", 0x045e, 0x0b12),
            node("/dev/hidraw1", 0x28de, 0x1205),
            node("/dev/hidraw2", 0x28de, 0x1205),
            node("/dev/hidraw3", 0x28de, 0x1205),
        ]
    }
    fn open(&self, path: &str, writable: bool) -> Option<String> {
        assert!(writable, "opened for feature reports");
        self.log.borrow_mut().opened.push(path.into());
        Some(path.into())
    }
    fn read(&self, dev: &mut String, buf: &mut [u8]) -> Read {
        if dev == "/dev/hidraw2" {
            let p = state();
            buf[..p.len()].copy_from_slice(&p);
            Read::Got(p.len())
        } else {
            Read::Empty
        }
    }
    fn set_feature(&self, dev: &mut String, buf: &[u8]) -> bool {
        assert_eq!(dev, "/dev/hidraw2", "written only to the node that streams the Deck's state");
        let mut l = self.log.borrow_mut();
        l.sent.push(buf.to_vec());
        !l.refuse
    }
    fn get_feature(&self, _: &mut String, _: &mut [u8]) -> Option<usize> {
        None
    }
    fn close(&self, _: String) {
        self.log.borrow_mut().closed += 1;
    }
}

fn target(v: [f32; 4], percent: u32) -> Target {
    Target { sides: [v, v], percent }
}

/// (pad, gain byte, frequency, duration) of a sent report.
fn decode(r: &[u8]) -> (u8, u8, u16, u16) {
    assert_eq!((r.len(), r[0], r[1], r[2], r[4], r[5]), (FEATURE_BYTES, 0, 0xEA, 8, 3, 0), "a tone command: {r:?}");
    (r[3], r[6], u16::from_le_bytes([r[7], r[8]]), u16::from_le_bytes([r[9], r[10]]))
}

#[test]
fn the_game_s_bands_as_a_tone() {
    assert_eq!(tone([0.0, 160.0, 0.0, 320.0], 100), None, "the game's rest is silence");
    assert_eq!(tone([0.002, 160.0, 0.001, 320.0], 100), None, "below the felt curve's floor");
    // (a heart caught: 0.06 at 55 Hz, low band only. Lifted to about 0.23, -13 dB; its frequency kept to the tones')
    let t = tone([0.06, 55.0, 0.0, 320.0], 100).unwrap();
    assert_eq!(t, Tone { gain_db: -13, freq: 100 });
    // (the high band felt more: its frequency)
    let t = tone([0.02, 130.0, 0.1, 280.0], 100).unwrap();
    assert_eq!(t.freq, 280);
    let high = tone([0.0, 130.0, 0.1, 280.0], 100).unwrap();
    assert!(
        t.gain_db > high.gain_db && t.gain_db < 0,
        "both bands' power, more than the high band's alone: {t:?}, {high:?}"
    );
    // (a full one is the top, never more, whatever the strength)
    assert_eq!(tone([1.0, 160.0, 1.0, 320.0], 200).unwrap().gain_db, 0);
    assert_eq!(tone([2.0, 160.0, 0.0, 320.0], 100).unwrap().gain_db, 0, "an amplitude past 1 is 1");
    // (the strength: half as much is 6 dB less; Off is silence)
    let full = tone([0.2, 160.0, 0.0, 320.0], 100).unwrap().gain_db;
    assert_eq!(tone([0.2, 160.0, 0.0, 320.0], 50).unwrap().gain_db, full - 6);
    assert_eq!(tone([0.2, 160.0, 0.0, 320.0], 0), None);
    // (a band with no frequency gets the game's default; nonsense is no tone)
    assert_eq!(tone([0.3, 0.0, 0.0, 0.0], 100).unwrap().freq, 160);
    assert_eq!(tone([0.0, 0.0, 0.3, f32::NAN], 100).unwrap().freq, 320);
    assert_eq!(tone([0.3, 5000.0, 0.0, 0.0], 100).unwrap().freq, 1000);
    assert_eq!(tone([f32::NAN, 160.0, f32::NAN, 320.0], 100), None);
    assert_eq!(tone([f32::INFINITY, 160.0, 0.0, 320.0], 100).unwrap().gain_db, 0);
}

#[test]
fn the_reports_bytes() {
    let r = report(1, Some(Tone { gain_db: -12, freq: 300 }));
    assert_eq!(decode(&r), (1, (-12i8) as u8, 300, TONE_MS));
    assert!(r[11..].iter().all(|&b| b == 0));
    let r = report(0, None);
    assert_eq!((r[3], r[6], r[10]), (0, 0x80, 0x80), "silence: -128 dB, as the Deck's players stop a note");
    assert_eq!(report(0, Some(Tone { gain_db: 5, freq: 160 }))[6], 0, "never past 0 dB");
}

#[test]
fn the_output_s_values() {
    let mut b = Vec::new();
    for v in [0.5f32, 160.0, 0.25, 320.0, 0.0, 41.0, 1.0, 1253.0] {
        b.extend_from_slice(&v.to_le_bytes());
    }
    let t = Target::parse(&b, 150).unwrap();
    assert_eq!(t.sides, [[0.5, 160.0, 0.25, 320.0], [0.0, 41.0, 1.0, 1253.0]]);
    assert_eq!(t.percent, 150);
    assert_eq!(Target::parse(&b, 900).unwrap().percent, PERCENT_MAX);
    assert!(Target::parse(&b[..28], 100).is_none() && Target::parse(&[0; 36], 100).is_none());
}

/// A clock that reads `ms` every time.
fn at(ms: u64) -> impl FnMut() -> u64 {
    move || ms
}

#[test]
fn played_on_the_deck_s_controls_resent_and_let_go() {
    let fake = Fake::default();
    let log = Rc::clone(&fake.log);
    let mut w = Writer::new(fake);
    let mut waits = 0;
    let mut wait = || waits += 1;
    assert!(
        !w.step(&mut at(0), &mut wait) && log.borrow().opened.is_empty(),
        "nothing looked for before the game asks"
    );
    w.set(target([0.3, 160.0, 0.0, 320.0], 100), 0);
    assert!(w.step(&mut at(0), &mut wait));
    assert!(w.found());
    assert_eq!(
        log.borrow().opened,
        ["/dev/hidraw1", "/dev/hidraw2"],
        "the Xbox pad's node never opened; the Deck's mouse tried and let go"
    );
    assert_eq!(log.borrow().closed, 1);
    let sent = |l: &Rc<RefCell<Log>>| l.borrow().sent.iter().map(|r| decode(r)).collect::<Vec<_>>();
    let g = tone([0.3, 160.0, 0.0, 320.0], 100).unwrap().gain_db as u8;
    let quiet = (0x80, 0, 0x8000);
    assert_eq!(
        sent(&log),
        [(0, quiet.0, quiet.1, quiet.2), (1, quiet.0, quiet.1, quiet.2), (0, g, 160, TONE_MS), (1, g, 160, TONE_MS)],
        "the node taken once it took both pads' silence, then the tone on both"
    );
    log.borrow_mut().sent.clear();
    // (the same again soon: nothing; due again: sent again)
    w.set(target([0.3, 160.0, 0.0, 320.0], 100), 30);
    assert!(w.step(&mut at(30), &mut wait));
    assert_eq!(log.borrow().sent.len(), 0);
    w.set(target([0.3, 160.0, 0.0, 320.0], 100), 60);
    w.step(&mut at(RESEND_MS), &mut wait);
    assert_eq!(log.borrow().sent.len(), 2);
    // (a change: at once; one side only)
    w.set(Target { sides: [[0.3, 160.0, 0.0, 320.0], [0.0, 160.0, 0.6, 250.0]], percent: 100 }, 70);
    w.step(&mut at(70), &mut wait);
    let s = sent(&log);
    assert_eq!(s.len(), 3);
    assert_eq!((s[2].0, s[2].2), (1, 250));
    // (the game stops asking: silence once both are stale, then nothing more)
    log.borrow_mut().sent.clear();
    assert!(!w.step(&mut at(70 + STALE_MS + 1), &mut wait));
    assert_eq!(sent(&log), [(0, 0x80, 0, 0x8000), (1, 0x80, 0, 0x8000)]);
    assert!(!w.step(&mut at(1000), &mut wait));
    assert_eq!(log.borrow().sent.len(), 2);
}

#[test]
fn a_node_that_refuses_the_report_is_not_taken() {
    let fake = Fake::default();
    let log = Rc::clone(&fake.log);
    log.borrow_mut().refuse = true;
    let mut w = Writer::new(fake);
    w.set(target([0.5, 160.0, 0.0, 320.0], 100), 0);
    assert!(!w.step(&mut at(0), &mut || {}) && !w.found(), "it reads, but takes no report: Steam's rumble stays");
    assert_eq!(log.borrow().closed, log.borrow().opened.len(), "every Deck node tried, let go");
}

#[test]
fn values_that_aged_while_the_nodes_were_looked_at_are_not_played() {
    let fake = Fake::default();
    let log = Rc::clone(&fake.log);
    let mut w = Writer::new(fake);
    w.set(target([0.5, 160.0, 0.0, 320.0], 100), 0);
    // (the clock read before the look, then after it: the look took longer than the values hold)
    let mut reads = [0, STALE_MS + 1].into_iter();
    assert!(!w.step(&mut || reads.next().unwrap_or(1000), &mut || {}));
    assert!(w.found());
    assert!(log.borrow().sent.iter().all(|r| r[6] == 0x80), "only the silence that confirmed the node");
}

#[test]
fn a_session_s_end_silences_and_a_refusal_looks_again() {
    let fake = Fake::default();
    let log = Rc::clone(&fake.log);
    let mut w = Writer::new(fake);
    let mut wait = || {};
    w.set(target([0.5, 160.0, 0.0, 320.0], 100), 0);
    w.step(&mut at(0), &mut wait);
    log.borrow_mut().sent.clear();
    w.silence();
    assert_eq!(log.borrow().sent.len(), 2, "both pads silenced");
    w.silence();
    assert_eq!(log.borrow().sent.len(), 2, "silence not sent twice");
    // (a refused report: the node let go, looked for again no sooner than 2 s after the last look)
    log.borrow_mut().refuse = true;
    w.set(target([0.5, 160.0, 0.0, 320.0], 100), 100);
    assert!(!w.step(&mut at(100), &mut wait) && !w.found());
    log.borrow_mut().refuse = false;
    w.set(target([0.5, 160.0, 0.0, 320.0], 100), 500);
    assert!(!w.step(&mut at(500), &mut wait), "not looked for again yet");
    w.set(target([0.5, 160.0, 0.0, 320.0], 100), 2000);
    assert!(w.step(&mut at(2000), &mut wait) && w.found());
}

#[test]
fn a_refused_stop_lets_the_node_go() {
    let fake = Fake::default();
    let log = Rc::clone(&fake.log);
    let mut w = Writer::new(fake);
    w.set(target([0.5, 160.0, 0.0, 320.0], 100), 0);
    assert!(w.step(&mut at(0), &mut || {}) && w.found());
    log.borrow_mut().sent.clear();
    log.borrow_mut().refuse = true;
    w.silence();
    assert!(!w.found(), "not called found until a new look confirms it takes reports");
    assert_eq!(log.borrow().sent.iter().filter(|r| r[6] == 0x80).count(), 2, "both stops still tried");
}

#[test]
fn no_deck_no_writes() {
    let fake = Fake { none: true, ..Fake::default() };
    let log = Rc::clone(&fake.log);
    let mut w = Writer::new(fake);
    w.set(target([0.5, 160.0, 0.0, 320.0], 100), 0);
    assert!(!w.step(&mut at(0), &mut || {}) && !w.found());
    assert!(log.borrow().opened.is_empty() && log.borrow().sent.is_empty());
}

#[test]
fn the_thread_takes_the_values_and_says_whether_the_deck_is_there() {
    /// The fake, sendable: the log behind a mutex.
    #[derive(Clone, Default)]
    struct SendFake(std::sync::Arc<std::sync::Mutex<Vec<Vec<u8>>>>);
    impl Hid for SendFake {
        type Dev = ();
        fn nodes(&self) -> Vec<Node> {
            vec![Node { path: "/dev/hidraw2".into(), vendor: 0x28de, product: 0x1205, uniq: String::new() }]
        }
        fn open(&self, _: &str, _: bool) -> Option<()> {
            Some(())
        }
        fn read(&self, _: &mut (), buf: &mut [u8]) -> Read {
            let p = state();
            buf[..p.len()].copy_from_slice(&p);
            Read::Got(p.len())
        }
        fn set_feature(&self, _: &mut (), buf: &[u8]) -> bool {
            self.0.lock().unwrap().push(buf.to_vec());
            true
        }
        fn get_feature(&self, _: &mut (), _: &mut [u8]) -> Option<usize> {
            None
        }
        fn close(&self, _: ()) {}
    }
    let fake = SendFake::default();
    let sent = std::sync::Arc::clone(&fake.0);
    let bg = Background::new(fake);
    let t = target([0.4, 160.0, 0.0, 320.0], 100);
    let mut found = bg.set(t);
    for _ in 0..200 {
        if found {
            break;
        }
        std::thread::sleep(std::time::Duration::from_millis(5));
        found = bg.set(t);
    }
    assert!(found, "the Deck found by the thread");
    let deadline = std::time::Instant::now() + std::time::Duration::from_secs(2);
    while std::time::Instant::now() < deadline && !sent.lock().unwrap().iter().any(|r| r[6] != 0x80) {
        std::thread::sleep(std::time::Duration::from_millis(5));
    }
    assert!(sent.lock().unwrap().iter().any(|r| r[6] != 0x80), "a tone played");
    // (the session's end: silenced before hush returns)
    bg.hush(std::time::Duration::from_secs(2));
    assert_eq!(sent.lock().unwrap().last().map(|r| r[6]), Some(0x80), "silenced at the session's end");
    // (a next session's values play again)
    sent.lock().unwrap().clear();
    bg.set(t);
    let deadline = std::time::Instant::now() + std::time::Duration::from_secs(2);
    while std::time::Instant::now() < deadline && !sent.lock().unwrap().iter().any(|r| r[6] != 0x80) {
        bg.set(t);
        std::thread::sleep(std::time::Duration::from_millis(5));
    }
    assert!(sent.lock().unwrap().iter().any(|r| r[6] != 0x80), "the next session's values play");
    drop(bg);
}
