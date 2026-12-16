//! The UI thread: [`crate::core::Core`] on a thread of its own (`lsmod-ui`), ticked per present.
//!
//! The presenting thread calls [`UiThread::present`] each present: it hands over that present's input and the
//! target's size and wakes the thread, and takes the newest frame the thread finished (so the UI is at most one
//! present behind its input). While the UI has the input or moves, and its ticks are quick, the present waits a little
//! for the tick of its own input (at most a tick's time and a half, never over 1 ms: [`wait_for`]), so what the player
//! did shows at that present, not the next; otherwise it never waits. With nothing changed the thread finishes no
//! new frame and the present gets the last one again, marked `same`: an idle tree costs a wake-up and a compare.
//! The main thread's batches come by [`UiThread::send`]; the events go back by [`UiThread::take_events`].

use std::sync::{Arc, Condvar, Mutex, PoisonError};
use std::thread::JoinHandle;

use crate::core::{Core, Msg};
use crate::draw::Frame;
use crate::events::Event;
use crate::input::{Input, Output};

#[derive(Default)]
struct Shared {
    /// The main thread's messages ([`UiThread::send`]), applied at the next tick.
    msgs: Vec<Msg>,
    /// Pending presents, normally merged except for distinct wheel targets and ordered pause inputs.
    input: std::collections::VecDeque<Present>,
    /// The newest finished frame, not yet taken.
    done: Option<Frame>,
    events: Vec<Event>,
    out: Output,
    /// Input source of the newest present, including while the previous tick is in flight.
    pause_playback: bool,
    /// Retiring a visit or starting playback invalidates work already in flight.
    pause_visit: Option<u64>,
    pause_epoch: u64,
    stop: bool,
    dropped: u64,
    /// The thread is ticking a present it took (its frame not handed in yet).
    busy: bool,
    /// The last ticks' time, ns, smoothed: how long a present may wait for its own tick ([`wait_for`]); `act_ns` the
    /// same of the ticks of an input the player acted in.
    tick_ns: u64,
    act_ns: u64,
    /// Each tick's time since they were last taken, µs ([`UiThread::take_cost`]), the newest [`TICKS_KEPT`]: the
    /// ticks whose output has the UI in use (focus, the pointer over a window, something moving) alone.
    ticks_us: std::collections::VecDeque<u32>,
}

/// Ticks' times kept until taken.
const TICKS_KEPT: usize = 4096;

/// The most a present waits for the tick of its own input, ns.
const WAIT_MOST_NS: u64 = 1_000_000;

/// How long a present waits for the UI thread to tick its own input, so the frame it draws answers it (a scroll's step,
/// a hover, a key's move shown at the present that asked for them, not one late): while the UI is in use ([`in_use`]),
/// twice as long as such ticks take (`act_ns` when the player acted in this input, `tick_ns` otherwise: an animation's
/// step) and 0.1 ms, at most [`WAIT_MOST_NS`]; not while such ticks take longer than that (the present goes on with the
/// last frame), nor for a HUD alone.
fn wait_for(in_use: bool, tick_ns: u64) -> Option<std::time::Duration> {
    let wait = tick_ns.saturating_mul(2) + 100_000;
    (in_use && tick_ns > 0 && tick_ns <= WAIT_MOST_NS).then(|| std::time::Duration::from_nanos(wait.min(WAIT_MOST_NS)))
}

/// A tick's time folded into a smoothed one: an eighth of the way, a slow tick counted as at most twice the most a
/// present waits (one slow tick does not stop the waits after it).
fn smooth(was: u64, spent: u64) -> u64 {
    if was == 0 { spent } else { (was * 7 + spent.min(2 * WAIT_MOST_NS)) / 8 }
}

/// Whether an output has the UI in use: its focus, or the pointer over a window (a HUD's animation alone is not).
fn live(out_flags: u32) -> bool {
    use crate::input::out;
    out_flags & (out::FOCUS | out::POINTER_OVER) != 0
}

/// Whether a present has the UI in use, the last output's ([`live`]) or its own input's: the game's controls routed to
/// the hosted pause page. The presents a wait may be for, the ticks timed, and the presents the game's cost log counts
/// ([`Handed::in_use`], [`UiThread::take_cost`]). Judged by the last finished output, the pointer's first move onto a
/// window from outside it is not one: that output had it over none.
fn in_use(out_flags: u32, input: &Input) -> bool {
    live(out_flags) || input.has_pause_navigation()
}

/// The UI thread's handle.
pub struct UiThread {
    shared: Arc<(Mutex<Shared>, Condvar)>,
    join: Option<JoinHandle<()>>,
    /// The frame the presenting thread holds (the renderer's until the next present).
    held: Option<Frame>,
    /// The presents with the UI in use since [`Self::take_cost`]: [`Waits`].
    waits: Waits,
    /// The last present's pointer (whether the player acted: [`Input::acts`]).
    pointer: [f32; 2],
}

/// A present handed over ([`UiThread::hand`]), its tick not waited for yet.
pub struct Handed {
    shared: Arc<(Mutex<Shared>, Condvar)>,
    wait: Option<std::time::Duration>,
    taken: Option<u64>,
    /// Whether its tick came in time, once waited for.
    met: Option<bool>,
    /// Whether it had the UI in use ([`in_use`]).
    pub in_use: bool,
}

impl std::fmt::Debug for Handed {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.debug_struct("Handed").field("wait", &self.wait).field("met", &self.met).finish_non_exhaustive()
    }
}

impl Handed {
    /// This present's own tick waited for, when it comes soon enough ([`wait_for`]): its frame drawn now. Where a
    /// condition variable's timed wait sleeps to the system's timer (Windows: whole milliseconds, 15.6 ms unless raised),
    /// the wait yields to the deadline instead, so a tick slower than foreseen costs the present the wait alone.
    pub fn wait(&mut self) {
        let Some(most) = self.wait else { return };
        let (mx, cv) = &*self.shared;
        let until = std::time::Instant::now() + most;
        let mut g = lock(mx);
        let mut met = true;
        while !g.stop && (g.busy || !g.input.is_empty()) {
            let left = until.saturating_duration_since(std::time::Instant::now());
            if left.is_zero() {
                met = false;
                break;
            }
            if cfg!(windows) {
                drop(g);
                std::thread::yield_now();
                g = lock(mx);
            } else {
                g = cv.wait_timeout(g, left).unwrap_or_else(PoisonError::into_inner).0;
            }
        }
        // (the lock taken back only once the thread let it go: a tick done before the deadline but published after it,
        //  or a lock held past it, ran out all the same; the frame taken is still the newest)
        if std::time::Instant::now() > until {
            met = false;
        }
        self.met = Some(met);
    }
}

/// How the presents with the UI in use went ([`UiThread::take_cost`]).
#[derive(Debug, Default, Clone, Copy)]
pub struct Waits {
    /// Not waited for: the last ticks were too slow ([`wait_for`]).
    pub slow: u32,
    /// Waited for, and the tick came.
    pub met: u32,
    /// Waited for, and the wait ran out first.
    pub ran_out: u32,
}

impl std::fmt::Debug for UiThread {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.debug_struct("UiThread").finish_non_exhaustive()
    }
}

fn lock(m: &Mutex<Shared>) -> std::sync::MutexGuard<'_, Shared> {
    m.lock().unwrap_or_else(PoisonError::into_inner)
}

impl UiThread {
    /// The thread started, with an empty UI. `prepare` runs on it first (the game's: nothing, at its own priority).
    pub fn spawn(prepare: impl FnOnce() + Send + 'static) -> std::io::Result<Self> {
        let shared = Arc::new((Mutex::new(Shared::default()), Condvar::new()));
        let s2 = Arc::clone(&shared);
        let join = std::thread::Builder::new().name("lsmod-ui".into()).spawn(move || {
            prepare();
            run(&s2);
        })?;
        Ok(Self { shared, join: Some(join), held: None, waits: Waits::default(), pointer: [0.0; 2] })
    }

    /// A message of the main thread's, applied at the thread's next tick.
    pub fn send(&self, m: Msg) {
        let (mx, cv) = &*self.shared;
        lock(mx).msgs.push(m);
        cv.notify_all();
    }

    /// One present: its input handed over, and the newest frame (the last one again, `same`, when none is new;
    /// `None` before the first). The frame is the caller's until its next call.
    ///
    /// What a frame changed of the textures (fresh pages and images, dirty rects, drops) is handed over until the
    /// renderer says it took it (`input.taken`, the frame's serial): the held frame keeps it, and a newer frame that
    /// replaces it carries it forward. A new frame's serial is always above the last one's, so `taken` names one frame.
    pub fn present(&mut self, input: Input, width: u32, height: u32) -> (Option<&Frame>, Output) {
        self.present_with(Vec::new(), input, width, height)
    }

    /// [`Self::present`], with this present's own messages (the engine's screens made from its input: the menu's
    /// frame) handed over with its input at once, so the thread never applies them with an older present's input (the
    /// menu's frame gone while its page is still hosted: the page drawn alone, without its card and banner).
    pub fn present_with(&mut self, msgs: Vec<Msg>, input: Input, width: u32, height: u32) -> (Option<&Frame>, Output) {
        let mut h = self.hand(msgs, input, width, height);
        h.wait();
        self.take(h)
    }

    /// [`Self::present_with`] in three steps, so a host that keeps the thread behind a lock of its own lets go of it
    /// while the present waits for its tick ([`Handed::wait`]): its input and messages handed over.
    pub fn hand(&mut self, msgs: Vec<Msg>, input: Input, width: u32, height: u32) -> Handed {
        let taken = input.taken;
        let (mx, cv) = &*self.shared;
        let (wait, live) = {
            let mut g = lock(mx);
            let acted = input.acts(self.pointer);
            self.pointer = input.pointer;
            let live = in_use(g.out.flags, &input);
            hand_in(&mut g, msgs, input, width, height);
            if let Some(p) = g.input.back_mut() {
                p.in_use |= live;
            }
            (wait_for(live, if acted { g.act_ns } else { g.tick_ns }), live)
        };
        if live && wait.is_none() {
            self.waits.slow += 1;
        }
        cv.notify_all();
        Handed { shared: Arc::clone(&self.shared), wait, taken, met: None, in_use: live }
    }

    /// The newest frame and output, after [`Self::hand`] and [`Handed::wait`] (see [`Self::present`]).
    pub fn take(&mut self, h: Handed) -> (Option<&Frame>, Output) {
        match h.met {
            Some(true) => self.waits.met += 1,
            Some(false) => self.waits.ran_out += 1,
            None => {}
        }
        let (fresh, out) = {
            let (mx, _) = &*self.shared;
            let mut g = lock(mx);
            let mut out = g.out.clone();
            out.pause_actions = std::mem::take(&mut g.out.pause_actions);
            out.pause_navigation = g.out.pause_navigation.take();
            out.pause_cancelled = g.out.pause_cancelled.take();
            out.copy = g.out.copy.take(); // (a copy asked for once)
            out.map_cursor = g.out.map_cursor.take(); // (the map cursor fed once)
            (g.done.take(), out)
        };
        hand_over(&mut self.held, fresh, h.taken);
        (self.held.as_ref(), out)
    }

    /// Since the last call: each tick's time with the UI in use, µs (the newest few thousand), and how the presents
    /// with it in use waited for their ticks: what a host says of the UI's cost.
    pub fn take_cost(&mut self) -> (Vec<u32>, Waits) {
        let (mx, _) = &*self.shared;
        (std::mem::take(&mut lock(mx).ticks_us).into(), std::mem::take(&mut self.waits))
    }

    /// The events posted since the last call, and how many were dropped in all.
    pub fn take_events(&self) -> (Vec<Event>, u64) {
        let (mx, _) = &*self.shared;
        let mut g = lock(mx);
        (std::mem::take(&mut g.events), g.dropped)
    }
}

impl Drop for UiThread {
    fn drop(&mut self) {
        {
            let (mx, cv) = &*self.shared;
            lock(mx).stop = true;
            cv.notify_all();
        }
        if let Some(j) = self.join.take() {
            let _ = j.join();
        }
    }
}

/// One present not ticked yet: its input, the picture's size, and its own messages (the menu's frame made from it).
struct Present {
    input: Input,
    width: u32,
    height: u32,
    msgs: Vec<Msg>,
    /// Whether the present had the UI in use ([`in_use`], judged as it was handed over): its tick's time is counted
    /// then, so the cost log's presents, waits and ticks are the same presents. A tick is timed when any present it
    /// absorbed was in use (two presents the worker fell behind on are one tick), and the log counts the ticks finished
    /// and the presents apart: a tick that ends after the log took its samples is in the next one, so the two counts
    /// can differ by a few.
    in_use: bool,
}

// Keep layout notifications and independent windows' events when a visit ends or playback starts.
fn discard_pause_commands(out: &mut Output, events: &mut Vec<Event>) {
    out.pause_actions.clear();
    out.pause_navigation = None;
    out.pause_cancelled = None;
    events.retain(|event| event.pause_visit.is_none());
}

// Leave pending actions in order until the presenter takes them. An in-flight
// tick belongs to the epoch in which it was taken, even if playback has ended.
fn collect_pause_output(g: &mut Shared, epoch: u64, out: &mut Output, events: &mut Vec<Event>) {
    if g.pause_epoch != epoch {
        discard_pause_commands(out, events);
    }
    g.out.pause_actions.append(&mut out.pause_actions);
    out.pause_actions = std::mem::take(&mut g.out.pause_actions);
    out.pause_cancelled = out.pause_cancelled.or(g.out.pause_cancelled.take());
    // Keep an earlier unclaimed Back ahead of any later wheel gesture on this visit.
    if let Some((visit, command)) = g.out.pause_navigation.take()
        && (out.pause_navigation.is_none()
            || (matches!(command, crate::input::PauseNavigation::ControllerBack | crate::input::PauseNavigation::Back)
                && out.pause_navigation.is_some_and(|(next, _)| next == visit)))
    {
        out.pause_navigation = Some((visit, command));
    }
}

/// A present's messages and input given to the thread, under one lock: a present the thread has not taken yet keeps
/// its presses and moves in this one, not dropped, and its messages before this one's.
fn hand_in(g: &mut Shared, msgs: Vec<Msg>, input: Input, width: u32, height: u32) {
    let starting = input.pause_playback() && !g.pause_playback;
    g.pause_playback = input.pause_playback();
    let visit = input.pause_visit();
    let retiring = g.pause_visit.is_some() && visit != g.pause_visit;
    g.pause_visit = visit;
    let mut p = Present { input, width, height, msgs, in_use: false };
    // (wheels at two points are two ticks, each with its own present's messages: each scrolls what it turned over; so
    // are presents whose controls' changes one trail cannot keep, and distinct pause commands and releases with
    // their own visit)
    if g.input.back().is_some_and(|earlier| p.input.can_absorb(&earlier.input) && !p.input.pads_apart(&earlier.input))
        && let Some(earlier) = g.input.pop_back()
    {
        p.input.absorb(earlier.input);
        p.in_use = earlier.in_use;
        let mut all = earlier.msgs;
        all.append(&mut p.msgs);
        p.msgs = all;
    }
    if starting || retiring {
        g.pause_epoch = g.pause_epoch.wrapping_add(1);
        discard_pause_commands(&mut g.out, &mut g.events);
        // More than one press may be waiting. Leave each frame's messages and
        // independent windows intact, but filter its live page input before tick.
        for earlier in &mut g.input {
            if let Some(host) = earlier.input.host.as_mut().filter(|h| h.pause_page.is_some()) {
                // Only the worker can tell which pointer events belong to windows.
                // Suspend the old page while it processes those events.
                host.pause_stalled |= retiring;
                host.pause_playback |= starting;
                host.pause_nav = Some(0);
                host.pause_cancel = false;
                host.pause_confirm = None;
                host.pause_shortcuts.clear();
            }
        }
    }
    g.input.push_back(p);
}

/// What the thread ticks next: the main thread's messages so far, then the oldest present's own and its input, taken
/// together (a present's messages never go with another present's input).
/// A present's work for a tick: its input, the target's width and height, and whether it had the UI in use.
type Work = (Input, u32, u32, bool);

fn take_work(g: &mut Shared) -> (Vec<Msg>, Option<Work>) {
    let mut msgs = std::mem::take(&mut g.msgs);
    let Some(p) = g.input.pop_front() else { return (msgs, None) };
    msgs.extend(p.msgs);
    (msgs, Some((p.input, p.width, p.height, p.in_use)))
}

fn run(shared: &Arc<(Mutex<Shared>, Condvar)>) {
    let mut core = Core::new();
    let (mx, cv) = &**shared;
    let mut pointer = [0.0; 2]; // (the last tick's: whether the player acted, Input::acts)
    loop {
        let ((msgs, input), epoch) = {
            let mut g = lock(mx);
            while !g.stop && g.msgs.is_empty() && g.input.is_empty() {
                g = cv.wait(g).unwrap_or_else(PoisonError::into_inner);
            }
            if g.stop {
                return;
            }
            let work = take_work(&mut g);
            g.busy = work.1.is_some();
            (work, g.pause_epoch)
        };
        // (all a present waits for, timed: its messages applied, the tick, and its frame published)
        let t0 = std::time::Instant::now();
        for m in msgs {
            core.apply(m);
        }
        let Some((input, w, h, in_use)) = input else { continue };
        let focus = core.pause_focus();
        let acted = input.acts(pointer);
        pointer = input.pointer;
        let frame = core.tick(&input, w, h);
        let mut events = core.take_events();
        let mut out = core.output();
        let mut g = lock(mx);
        collect_pause_output(&mut g, epoch, &mut out, &mut events);
        if let Some(f) = frame {
            // (a frame not taken yet is replaced: what it said changed of the textures is carried into the new one)
            if let Some(old) = g.done.take() {
                g.done = Some(merge(old, f, &|id| core.atlas().page_pixels(id).map(<[u8]>::to_vec)));
            } else {
                g.done = Some(f);
            }
        }
        if g.events.len() + events.len() > crate::caps::EVENTS {
            let room = crate::caps::EVENTS.saturating_sub(g.events.len());
            g.dropped += u64::try_from(events.len().saturating_sub(room)).unwrap_or(0);
            g.events.extend(events.into_iter().take(room));
        } else {
            g.events.extend(events);
        }
        g.dropped += std::mem::take(&mut core.dropped);
        if out.copy.is_none() {
            out.copy = g.out.copy.take(); // (one not taken yet by a present is kept)
        }
        // (the map cursor's feed of ticks no present took yet, this tick's after it)
        out.map_cursor = match (g.out.map_cursor.take(), out.map_cursor) {
            (Some(a), Some(b)) => Some(a.then(b)),
            (a, b) => b.or(a),
        };
        g.out = out;
        let spent = u64::try_from(t0.elapsed().as_nanos()).unwrap_or(u64::MAX);
        g.tick_ns = smooth(g.tick_ns, spent);
        if acted {
            g.act_ns = smooth(g.act_ns, spent);
        }
        if in_use {
            if g.ticks_us.len() >= TICKS_KEPT {
                g.ticks_us.pop_front();
            }
            g.ticks_us.push_back(u32::try_from(spent / 1000).unwrap_or(u32::MAX));
        }
        g.busy = false;
        let superseded = epoch != g.pause_epoch;
        drop(g);
        cv.notify_all();
        // A discarded Down may already have moved a selection on a retained
        // page. Restore it before another visit or playback can confirm it.
        if superseded && let Some(before) = focus {
            core.undo_pause_focus(before);
        }
    }
}

/// The frame held for the renderer after a present: `fresh` (the thread's newest, if any) carrying what `held` changed
/// of the textures unless the renderer `taken` it, or `held` again, its changes told no more once taken.
fn hand_over(held: &mut Option<Frame>, fresh: Option<Frame>, taken: Option<u64>) {
    let took = |h: &Frame| taken == Some(h.serial);
    match fresh {
        Some(mut f) => {
            if let Some(h) = held.as_ref() {
                f.serial = f.serial.max(h.serial.saturating_add(1));
            }
            *held = Some(match held.take() {
                Some(old) if !took(&old) => carry(old, f),
                _ => f,
            });
        }
        None => {
            if let Some(h) = held
                && took(h)
            {
                h.same = true;
                // (what changed of the textures was taken: told no more)
                for p in &mut h.pages {
                    p.dirty = [0; 4];
                    p.pixels = Vec::new();
                    p.fresh = false;
                    p.whole = None;
                }
                for i in &mut h.images {
                    i.fresh = None;
                }
                h.dropped_pages.clear();
                h.dropped_images.clear();
            }
        }
    }
}

/// `new` over `old`, a frame the renderer was handed but never took: [`merge`], the whole pages from `new`'s own copies.
fn carry(old: Frame, new: Frame) -> Frame {
    let wholes: Vec<(u32, std::sync::Arc<[u8]>)> =
        new.pages.iter().filter_map(|p| Some((p.id, p.whole.clone()?))).collect();
    merge(old, new, &|id| wholes.iter().find(|(i, _)| *i == id).map(|(_, w)| w.to_vec()))
}

/// `new` over `old`, a frame the renderer never took: `old`'s texture changes kept (a page's dirty rects merged, its
/// whole kept when `new` left it alone, its pixels taken whole from `new` when both changed it; images still fresh;
/// drops of both).
fn merge(old: Frame, mut new: Frame, whole: &dyn Fn(u32) -> Option<Vec<u8>>) -> Frame {
    for p in &mut new.pages {
        let Some(o) = old.pages.iter().find(|o| o.id == p.id) else { continue };
        if o.dirty[2] == 0 {
            continue;
        }
        p.fresh |= o.fresh;
        if p.dirty[2] == 0 {
            p.dirty = o.dirty;
            p.pixels.clone_from(&o.pixels);
            p.whole.clone_from(&o.whole);
        } else {
            // (both changed it)
            let x0 = o.dirty[0].min(p.dirty[0]);
            let y0 = o.dirty[1].min(p.dirty[1]);
            let x1 = (o.dirty[0] + o.dirty[2]).max(p.dirty[0] + p.dirty[2]);
            let y1 = (o.dirty[1] + o.dirty[3]).max(p.dirty[1] + p.dirty[3]);
            if [x0, y0, x1 - x0, y1 - y0] != p.dirty
                && let Some(px) = whole(p.id)
            {
                // (the union's texels are not at hand: the page sent whole, as new, which every renderer takes)
                p.fresh = true;
                p.dirty = [0, 0, p.width, p.height];
                p.pixels = px;
            }
        }
    }
    for i in &mut new.images {
        if i.fresh.is_none()
            && let Some(o) = old.images.iter().find(|o| o.id == i.id)
        {
            i.fresh.clone_from(&o.fresh);
        }
    }
    let mut dp = old.dropped_pages;
    dp.extend(new.dropped_pages);
    new.dropped_pages = dp;
    let mut di = old.dropped_images;
    di.extend(new.dropped_images);
    new.dropped_images = di;
    new
}

#[cfg(test)]
mod tests {
    use std::sync::Arc;

    /// A present waits for its own tick only while the UI has the input or is pointed at, and only when such ticks are
    /// quick; at most 1 ms.
    #[test]
    fn a_present_waits_for_its_tick_only_while_the_ui_is_used_and_ticks_are_quick() {
        use crate::input::out;
        assert_eq!(super::wait_for(false, 100_000), None, "a HUD alone: never");
        assert_eq!(super::wait_for(true, 0), None, "no tick timed yet");
        let w = super::wait_for(true, 200_000).expect("a quick tick: waited for");
        assert!(w.as_nanos() >= 300_000 && w.as_nanos() <= 1_000_000, "{w:?}");
        let idle = crate::input::Input::default();
        assert!(!super::in_use(out::ANIMATING, &idle), "a HUD moving alone: not waited for");
        assert!(super::in_use(out::POINTER_OVER, &idle) && super::in_use(out::FOCUS, &idle));
        let host = crate::core::Host { pause_nav: Some(crate::input::nav::DOWN), ..Default::default() };
        let routed = crate::input::Input { host: Some(host), ..Default::default() };
        assert!(super::in_use(out::PASS_INPUT, &routed), "the game's Down routed to its hosted pause page: in use");
        assert!(!super::in_use(out::PASS_INPUT, &idle), "a window passing input on, nothing routed: not");
        assert_eq!(super::wait_for(true, 900_000), Some(std::time::Duration::from_millis(1)), "at most 1 ms");
        assert_eq!(super::wait_for(true, 1_200_000), None, "ticks slower than that: not waited for");
        assert_eq!(super::smooth(0, 300_000), 300_000, "the first tick as it is");
        assert!(super::smooth(100_000, 50_000_000) < 700_000, "one slow tick does not stop the waits after it");
    }

    use super::{Shared, carry, hand_in, hand_over, merge, take_work};
    use crate::draw::{Frame, ImageInfo, PageInfo};

    fn page(id: u32, fresh: bool, dirty: [u32; 4], fill: u8) -> PageInfo {
        let whole: Arc<[u8]> = vec![fill; 16].into();
        let n = (dirty[2] * dirty[3]) as usize;
        PageInfo {
            id,
            format: 0,
            width: 4,
            height: 4,
            dirty,
            pixels: if fresh { whole.to_vec() } else { vec![fill; n] },
            fresh,
            whole: (!fresh && n > 0).then_some(whole),
        }
    }
    fn image(id: u32, fresh: bool) -> ImageInfo {
        ImageInfo { id, width: 1, height: 1, fresh: fresh.then(|| Arc::from(&[1u8, 2, 3, 4][..])) }
    }
    fn frame(serial: u64, pages: Vec<PageInfo>, images: Vec<ImageInfo>) -> Frame {
        Frame { serial, pages, images, ..Frame::default() }
    }
    #[test]
    fn a_held_pause_frame_only_draws_for_its_visible_visit() {
        use crate::core::{Core, Host};
        use crate::input::Input;

        let mut core = Core::new();
        let input = |display| Input {
            host: Some(Host {
                rect: [100.0, 100.0, 640.0, 400.0],
                pause_display: display,
                ..Host::pause("mod".into(), "test", None)
            }),
            ..Input::default()
        };
        let mut held = core.tick(&input(11), 800, 600);
        let outgoing = held.as_ref().unwrap();
        assert_eq!(outgoing.view_for_pause(11).c.pause_display, 11);
        let serial = outgoing.serial;
        hand_over(&mut held, None, Some(serial));
        let delayed = held.as_ref().unwrap();
        assert!(delayed.same);
        assert_eq!(delayed.view_for_pause(12).c.pause_display, 0);
        assert_eq!(delayed.view_for_pause(0).c.pause_display, 0);
        // Even reopening the same page at the same size must refresh the frame.
        hand_over(&mut held, core.tick(&input(12), 800, 600), Some(serial));
        assert_eq!(held.unwrap().view_for_pause(12).c.pause_display, 12);
    }
    fn fresh_ids(f: &Frame) -> (Vec<u32>, Vec<u32>) {
        (
            f.pages.iter().filter(|p| p.fresh).map(|p| p.id).collect(),
            f.images.iter().filter(|i| i.fresh.is_some()).map(|i| i.id).collect(),
        )
    }

    /// Several presents with no draw between them: every page and image made since is handed over until taken, then
    /// never again.
    #[test]
    fn texture_changes_are_kept_until_taken() {
        let mut held = None;
        hand_over(&mut held, Some(frame(1, vec![page(1, true, [0, 0, 4, 4], 7)], vec![image(10, true)])), None);
        // (presents with nothing new and nothing taken: the changes stay)
        hand_over(&mut held, None, None);
        hand_over(&mut held, None, None);
        let f = held.as_ref().expect("a frame");
        assert_eq!(fresh_ids(f), (vec![1], vec![10]));
        assert!(!f.same);
        // (a newer frame, still untaken: page 1 and image 10 carried into it with its own page 2 and image 11)
        let mut p1 = page(1, false, [0, 0, 0, 0], 7);
        p1.pixels.clear();
        hand_over(
            &mut held,
            Some(frame(1, vec![p1, page(2, true, [0, 0, 4, 4], 8)], vec![image(10, false), image(11, true)])),
            None,
        );
        let f = held.as_ref().expect("a frame");
        assert_eq!(f.serial, 2, "a new frame's serial is above the last one's");
        assert_eq!(fresh_ids(f), (vec![1, 2], vec![10, 11]));
        assert_eq!(f.pages[0].pixels, vec![7; 16], "page 1 whole, as it was made");
        // (the renderer takes serial 2: its changes are told no more)
        hand_over(&mut held, None, Some(2));
        let f = held.as_ref().expect("a frame");
        assert!(f.same);
        assert_eq!(fresh_ids(f), (vec![], vec![]));
        assert!(f.pages.iter().all(|p| p.dirty[2] == 0 && p.pixels.is_empty()));
        // (a newer frame after the take: only its own change, none twice)
        hand_over(&mut held, Some(frame(3, vec![page(3, true, [0, 0, 4, 4], 9)], vec![image(10, false)])), Some(2));
        assert_eq!(fresh_ids(held.as_ref().expect("a frame")), (vec![3], vec![]));
    }

    /// A page dirtied in two untaken frames, the rects apart: sent whole from the newer frame's texels.
    #[test]
    fn two_untaken_dirty_rects_send_the_page_whole() {
        let mut held = None;
        hand_over(&mut held, Some(frame(1, vec![page(1, false, [0, 0, 1, 1], 5)], vec![])), None);
        hand_over(&mut held, Some(frame(2, vec![page(1, false, [3, 3, 1, 1], 6)], vec![])), None);
        let p = &held.as_ref().expect("a frame").pages[0];
        assert!(p.fresh);
        assert_eq!(p.dirty, [0, 0, 4, 4]);
        assert_eq!(p.pixels, vec![6; 16]);
        assert_eq!(
            p.whole.as_deref(),
            Some(&[6u8; 16][..]),
            "the newer frame's whole, not the older held frame's snapshot"
        );
    }

    /// A page the newer frame left alone and the earlier one changed: the merged frame takes the earlier take's whole
    /// too, so a frame the renderer never took that dirtied the page elsewhere is still sent whole (both rects), not
    /// just the earlier frame's rect.
    #[test]
    fn a_page_merged_from_an_earlier_frame_still_sends_whole() {
        // (#3296: the merged frame took the earlier take's rect and texels, but not its `whole`: the next carry had
        //  no texels for the union, kept that rect and lost the held frame's, leaving glyphs blank.)
        let mut changed = page(1, false, [0, 0, 1, 1], 5);
        changed.whole = Some(Arc::from([5, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 7]));
        let merged =
            merge(frame(2, vec![changed], vec![]), frame(3, vec![page(1, false, [0; 4], 6)], vec![]), &|_| None);
        let f = carry(frame(1, vec![page(1, false, [3, 3, 1, 1], 7)], vec![]), merged);
        let p = &f.pages[0];
        assert!(p.fresh, "the page sent whole, not the merged frame's rect alone: {p:?}");
        assert_eq!(p.dirty, [0, 0, 4, 4], "the whole page, the union of both rects");
        assert_eq!(p.pixels, [5, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 7], "both dirty texels survive");
    }

    /// A present the UI's thread did not take yet keeps its presses in the next (l8: a headless run's scripted Tab, one
    /// present's nav, was overwritten by the next present's empty one while the thread was behind).
    #[test]
    fn a_present_not_taken_keeps_its_presses_in_the_next() {
        use crate::input::{Input, nav as navb};
        let mut later =
            Input { nav: 0, pointer: [5.0, 6.0], keys: vec![2], text: "b".into(), dt: 0.5, ..Input::default() };
        let earlier = Input {
            nav: navb::TAB_NEXT,
            pressed: 1,
            keys: vec![1],
            text: "a".into(),
            wheel: [0.0, 1.0],
            dt: 0.25,
            pointer: [1.0, 1.0],
            ..Input::default()
        };
        later.absorb(earlier);
        assert_eq!(later.nav, navb::TAB_NEXT);
        assert_eq!(later.pressed, 1);
        assert_eq!((later.keys.as_slice(), later.text.as_str()), (&[1u16, 2][..], "ab"), "in their order");
        assert_eq!((later.wheel, later.dt, later.pointer), ([0.0, 1.0], 0.75, [5.0, 6.0]), "the pointer the newest");
    }

    #[test]
    fn pending_pause_pointer_edges_keep_their_own_position_and_footer_snapshot() {
        use crate::core::Host;
        use crate::input::{Input, button};

        let frame = |pointer, pressed, released| Input {
            host: Some(Host::pause("test".into(), "one", Some(7))),
            pointer,
            pressed,
            released,
            ..Input::default()
        };
        let body = [100.0, 100.0];
        let footer = [450.0, 680.0];
        for start in [body, footer] {
            let mut shared = Shared::default();
            let mut down = frame(start, button::LEFT, 0);
            down.serial = 10;
            hand_in(&mut shared, vec![], down, 640, 720);
            hand_in(&mut shared, vec![], frame(footer, 0, button::LEFT), 640, 720);
            hand_in(&mut shared, vec![], frame(body, 0, 0), 640, 720);
            let (down, ..) = take_work(&mut shared).1.unwrap();
            assert_eq!((down.serial, down.pointer, down.pressed, down.released), (10, start, button::LEFT, 0));
            let (up, ..) = take_work(&mut shared).1.unwrap();
            assert_eq!((up.pointer, up.pressed, up.released), (footer, 0, button::LEFT));
        }
    }

    #[test]
    fn playback_boundaries_drop_queued_live_commands_and_drain_the_last_tape_press() {
        use crate::core::Host;
        use crate::input::{Input, nav};

        let mut g = Shared::default();
        let send = |g: &mut Shared, playing, buttons| {
            let host = Host {
                pause_nav: Some(buttons),
                pause_playback: playing,
                ..Host::pause("test".into(), "one", Some(7))
            };
            hand_in(g, vec![], Input { host: Some(host), ..Input::default() }, 640, 480);
        };
        send(&mut g, false, nav::DOWN);
        send(&mut g, false, nav::DOWN);
        send(&mut g, true, nav::CONFIRM);
        g.out.pause_actions.push((7, 42));
        send(&mut g, false, nav::UP);
        assert_eq!(g.out.pause_actions, [(7, 42)], "the first live present can collect a completed action");
        let mut commands = Vec::new();
        while let Some((input, ..)) = take_work(&mut g).1 {
            let host = input.host.unwrap();
            if let Some(nav) = host.pause_nav.filter(|&n| n != 0) {
                commands.push((host.pause_playback, nav));
            }
        }
        assert_eq!(commands, [(true, nav::CONFIRM), (false, nav::UP)]);
    }

    #[test]
    fn pending_back_survives_a_later_wheel_on_the_same_visit() {
        use crate::input::{Output, PauseNavigation};

        for back in [PauseNavigation::Back, PauseNavigation::ControllerBack] {
            let mut g = Shared::default();
            g.out.pause_navigation = Some((7, back));
            let mut out = Output { pause_navigation: Some((7, PauseNavigation::Turn(true))), ..Output::default() };
            super::collect_pause_output(&mut g, 0, &mut out, &mut Vec::new());
            assert_eq!(out.pause_navigation, Some((7, back)));
            g.out = out;
            let next = Some((8, PauseNavigation::Turn(false)));
            let mut out = Output { pause_navigation: next, ..Output::default() };
            super::collect_pause_output(&mut g, 0, &mut out, &mut Vec::new());
            assert_eq!(out.pause_navigation, next);
        }
    }

    #[test]
    fn a_tick_in_flight_can_finish_after_playback_ends_but_not_across_a_new_start() {
        use crate::core::Host;
        use crate::events::{Event, Kind, Payload};
        use crate::input::{Input, Output, PauseNavigation};

        let mut g = Shared::default();
        let frame = |playing| Input {
            host: Some(Host { pause_playback: playing, ..Host::pause("test".into(), "one", Some(7)) }),
            ..Input::default()
        };
        for (playing, accepted) in [(true, false), (false, true)] {
            let epoch = g.pause_epoch;
            let mut out = Output {
                pause_actions: vec![(7, 42), (7, 42)],
                pause_navigation: Some((7, PauseNavigation::ControllerBack)),
                pause_cancelled: Some(7),
                ..Output::default()
            };
            let mut events =
                vec![Event { mod_serial: 1, node: 2, pause_visit: Some(7), kind: Kind::Press, payload: Payload::None }];
            hand_in(&mut g, vec![], frame(playing), 640, 480);
            super::collect_pause_output(&mut g, epoch, &mut out, &mut events);
            assert_eq!(out.pause_actions.len(), if accepted { 2 } else { 0 });
            assert_eq!(out.pause_navigation.is_some(), accepted);
            assert_eq!(out.pause_cancelled.is_some(), accepted);
            assert_eq!(!events.is_empty(), accepted);
        }
    }

    #[test]
    fn covering_a_visit_cancels_both_queued_and_in_flight_navigation() {
        use crate::core::Host;
        use crate::input::{Input, Output, button, nav};

        let mut g = Shared::default();
        let down = Input {
            host: Some(Host { pause_nav: Some(nav::DOWN), ..Host::pause("test".into(), "one", Some(7)) }),
            ..Input::default()
        };
        hand_in(&mut g, vec![], down.clone(), 640, 480);
        let epoch = g.pause_epoch;
        let _ = take_work(&mut g);
        hand_in(&mut g, vec![], down.clone(), 640, 480);
        hand_in(&mut g, vec![], Input { pressed: button::LEFT, ..down }, 640, 480);
        hand_in(&mut g, vec![], Input::default(), 640, 480);
        assert_ne!(g.pause_epoch, epoch, "undo the in-flight selection before the page returns");
        let mut out = Output { pause_actions: vec![(7, 42)], ..Output::default() };
        super::collect_pause_output(&mut g, epoch, &mut out, &mut vec![]);
        assert!(out.pause_actions.is_empty());
        for pressed in [0, button::LEFT] {
            let (pending, ..) = take_work(&mut g).1.unwrap();
            assert_eq!(pending.pressed, pressed, "the window can still receive its own click");
            assert!(pending.pause_pointer_isolated());
            assert_eq!(pending.host.unwrap().pause_nav, Some(0));
        }
    }

    #[test]
    fn playback_discards_pending_live_page_input_but_keeps_window_events() {
        use crate::core::Host;
        use crate::events::{Event, Kind, Payload};
        use crate::input::{Input, PauseNavigation, nav};

        let host = Host::pause("test".into(), "one", Some(7));
        let mut shared = Shared::default();
        let live = Host { pause_nav: Some(nav::CONFIRM), ..host.clone() };
        hand_in(&mut shared, vec![], Input { host: Some(live), pressed: 1, ..Input::default() }, 640, 480);
        shared.out.pause_actions.push((7, 42));
        shared.out.pause_navigation = Some((7, PauseNavigation::Back));
        for pause_visit in [Some(7), None] {
            shared.events.push(Event {
                mod_serial: 1,
                node: 2,
                pause_visit,
                kind: Kind::Press,
                payload: Payload::None,
            });
        }
        let tape = Host { pause_playback: true, pause_nav: Some(nav::DOWN), ..host };
        hand_in(&mut shared, vec![], Input { host: Some(tape), ..Input::default() }, 640, 480);
        // The worker alone knows whether the pointer pressed an independent window.
        let (pending, ..) = take_work(&mut shared).1.unwrap();
        assert_eq!(pending.pressed, 1);
        assert!(pending.pause_playback());
        assert_eq!(pending.host.unwrap().pause_nav, Some(0));
        let (input, ..) = take_work(&mut shared).1.unwrap();
        assert_eq!(input.pressed, 0);
        assert_eq!(input.host.unwrap().pause_nav, Some(nav::DOWN));
        assert!(shared.out.pause_actions.is_empty());
        assert!(shared.out.pause_navigation.is_none());
        assert_eq!(shared.events.len(), 1);
        assert_eq!(shared.events[0].pause_visit, None);
    }

    #[test]
    fn a_merged_present_keeps_pause_controls_only_for_the_same_page() {
        use crate::core::Host;
        use crate::input::{Input, nav};

        let frame = |key, buttons| Input {
            host: Some(Host {
                pause_page: Some(17),
                pause_input_page: Some(key),
                pause_nav: Some(buttons),
                ..Host::default()
            }),
            ..Input::default()
        };
        let mut later = frame(3, 0);
        later.absorb(Input { pressed: 1, wheel: [0.0, -1.0], ..frame(3, nav::CONFIRM) });
        assert_eq!(later.host.as_ref().unwrap().pause_nav, Some(nav::CONFIRM));
        assert_eq!((later.pressed, later.wheel), (1, [0.0, -1.0]));
        let mut next = frame(4, 0);
        later.nav = nav::CONFIRM;
        later.text = "old".into();
        next.pressed = 2;
        next.absorb(later);
        assert_eq!((next.pressed, next.wheel), (2, [0.0; 2]), "only the new page's click remains");
        assert_eq!(next.early.nav, 0);
        assert!(next.early.text.is_empty());
        assert_eq!(next.host.unwrap().pause_nav, Some(0), "a new registration owns its own controls");
        let mut window = Input { pointer_in: 42, ..frame(4, 0) };
        window.absorb(Input { pointer_in: 42, pressed: 1, ..frame(3, 0) });
        assert_eq!(window.pressed, 1, "an independent window keeps its click");
    }

    #[test]
    fn retiring_a_pause_visit_preserves_queued_typing_in_a_focused_window() {
        use crate::core::{Core, Host, Msg};
        use crate::events::{Kind, Payload};
        use crate::input::{Input, flag, nav};
        use crate::shadow::{Grants, Shadow};

        let batch = serde_json::json!([
            ["style", 1, {"size": {"width": 140, "height": 40}}],
            ["create", 1, "Window", {"title": "Notes", "width": 240, "height": 160}],
            ["create", 2, "TextInput", {"style": 1, "autoFocus": true, "onChange": true}],
            ["insert", 1, 2, 0], ["mount", 1, "window", {"focus": true}]
        ]);
        let grants = Grants { window: true, ..Grants::default() };
        let changes = Shadow::default().commit(&batch, grants, &|_| Ok(())).unwrap();
        let mut core = Core::new();
        core.apply(Msg::Batch { mod_serial: 1, id: Arc::from("notes"), name: Arc::from("Notes"), changes });
        let frame = Input {
            flags: flag::HOSTED,
            host: Some(Host {
                rect: [100.0, 100.0, 900.0, 670.0],
                pause_nav: Some(0),
                ..Host::pause("test".into(), "one", Some(7))
            }),
            ..Input::default()
        };
        let _ = core.tick(&frame, 1920, 1080);
        let _ = core.tick(&Input { nav: nav::CONFIRM, ..frame.clone() }, 1920, 1080);
        let mut shared = Shared::default();
        hand_in(&mut shared, vec![], Input { text: "a".into(), ..frame }, 1920, 1080);
        hand_in(&mut shared, vec![], Input { text: "b".into(), ..Input::default() }, 1920, 1080);
        while let Some((input, w, h, _)) = take_work(&mut shared).1 {
            let _ = core.tick(&input, w, h);
        }
        let events = core.take_events();
        let last = events.iter().rev().find(|e| e.kind == Kind::Change).unwrap();
        assert_eq!(last.pause_visit, None);
        assert_eq!(last.payload, Payload::Text("ab".into()));
    }

    #[test]
    fn queued_pause_presses_move_twice_before_confirming() {
        use crate::core::{Core, Host, Msg};
        use crate::events::Kind;
        use crate::input::{Input, flag, nav};
        use crate::shadow::{Grants, Shadow};

        let batch = serde_json::json!([
            ["style", 1, {"flexDirection": "column"}], ["style", 2, {"size": {"width": 200, "height": 50}}],
            ["create", 1, "Box", {"style": 1}],
            ["create", 2, "Pressable", {"style": 2, "onPress": true, "autoFocus": true}],
            ["create", 3, "Pressable", {"style": 2, "onPress": true}],
            ["create", 4, "Pressable", {"style": 2, "onPress": true}],
            ["insert", 1, 2, 0], ["insert", 1, 3, 0], ["insert", 1, 4, 0], ["mount", 1, "pause", {"id": "test"}]
        ]);
        let grants = Grants { pause: true, ..Grants::default() };
        let changes = Shadow::default().commit(&batch, grants, &|_| Ok(())).unwrap();
        let mut core = Core::new();
        core.apply(Msg::Batch { mod_serial: 1, id: Arc::from("test"), name: Arc::from("Test"), changes });
        let frame = |buttons| Input {
            flags: flag::HOSTED,
            host: Some(Host {
                rect: [100.0, 100.0, 900.0, 670.0],
                pause_nav: Some(buttons),
                pause_playback: true,
                ..Host::pause("test".into(), "test", Some(7))
            }),
            ..Input::default()
        };
        let _ = core.tick(&frame(0), 1920, 1080);
        let mut shared = Shared::default();
        for buttons in [nav::DOWN, 0, nav::DOWN, nav::CONFIRM] {
            hand_in(&mut shared, vec![], frame(buttons), 1920, 1080);
        }
        while let Some((input, w, h, _)) = take_work(&mut shared).1 {
            let _ = core.tick(&input, w, h);
        }
        let pressed: Vec<_> =
            core.take_events().into_iter().filter(|e| e.kind == Kind::Press).map(|e| e.node).collect();
        assert_eq!(pressed, [4]);
    }

    /// Two presents not taken yet that both turned the wheel at two points are two ticks, each scrolling what it turned
    /// over; one that turned it with a later one that only moved is one, the wheel at its own point.
    #[test]
    fn wheels_at_two_points_are_never_taken_as_one() {
        use crate::input::Input;
        let mut g = Shared::default();
        let wheel = |at: [f32; 2], serial: u64| Input {
            wheel: [0.0, 1.0],
            wheel_at: Some(at),
            pointer: at,
            serial,
            ..Input::default()
        };
        hand_in(&mut g, Vec::new(), wheel([10.0, 10.0], 1), 1920, 1080);
        hand_in(&mut g, Vec::new(), wheel([500.0, 10.0], 2), 1920, 1080);
        assert_eq!(g.input.len(), 2, "two points: two ticks");
        let (_, first) = take_work(&mut g);
        assert_eq!(first.map(|(i, ..)| (i.wheel_point(), i.serial)), Some(([10.0, 10.0], 1)));
        let (_, second) = take_work(&mut g);
        assert_eq!(second.map(|(i, ..)| (i.wheel_point(), i.serial)), Some(([500.0, 10.0], 2)));
        // (a wheel, then a move elsewhere: one tick, the wheel where it turned, the pointer the newest)
        hand_in(&mut g, Vec::new(), wheel([10.0, 10.0], 3), 1920, 1080);
        hand_in(&mut g, Vec::new(), Input { pointer: [800.0, 600.0], serial: 4, ..Input::default() }, 1920, 1080);
        let (_, one) = take_work(&mut g);
        let one = one.expect("one").0;
        assert_eq!(
            (one.wheel, one.wheel_point(), one.pointer, one.serial),
            ([0.0, 1.0], [10.0, 10.0], [800.0, 600.0], 4)
        );
        assert!(take_work(&mut g).1.is_none());
    }

    /// More changes of the controls than one present's trail keeps, all before the thread takes them: L held while R is
    /// tapped ten times, both let go, then Up. Every change reaches the thread in its order (the let-go of both, which
    /// ends a pad Keybind's l+r, is never written over by Up).
    #[test]
    fn every_change_of_the_controls_reaches_the_thread_in_order() {
        use crate::input::Input;
        const L: u32 = 1 << 4;
        const R: u32 = 1 << 5;
        const UP: u32 = 1 << 13;
        let mut g = Shared::default();
        let mut sent = vec![L];
        for _ in 0..10 {
            sent.extend([L | R, L]);
        }
        sent.extend([0, UP]);
        for &pad in &sent {
            hand_in(&mut g, Vec::new(), Input { pad, ..Input::default() }, 1920, 1080);
        }
        let mut seen = Vec::new();
        while let (_, Some((i, ..))) = take_work(&mut g) {
            seen.extend(i.pad_trail.iter().chain([i.pad]));
        }
        seen.dedup();
        assert_eq!(seen, sent);
    }

    /// The mouse moved in one present and still in the next, both before the thread takes them: moved, so the focus ring
    /// goes. Still in both: still.
    #[test]
    fn a_mouse_that_moved_in_an_earlier_present_is_not_still() {
        use crate::input::{Input, flag};
        let at = |x: f32, flags: u32| Input { pointer: [x, 10.0], flags: flag::POINTER_IN | flags, ..Input::default() };
        let mut g = Shared::default();
        hand_in(&mut g, Vec::new(), at(500.0, 0), 1920, 1080);
        hand_in(&mut g, Vec::new(), at(500.0, flag::POINTER_STILL), 1920, 1080);
        let (one, ..) = take_work(&mut g).1.expect("one tick");
        assert!(!one.has(flag::POINTER_STILL), "it moved");
        assert!(one.has(flag::POINTER_IN));
        hand_in(&mut g, Vec::new(), at(500.0, flag::POINTER_STILL), 1920, 1080);
        hand_in(&mut g, Vec::new(), at(800.0, flag::POINTER_STILL), 1920, 1080);
        let (one, ..) = take_work(&mut g).1.expect("one tick");
        assert!(one.has(flag::POINTER_STILL), "the window moved, the mouse did not");
    }

    /// The menu closed while the thread is behind: the frame's Gone, sent with the present that closes it, is applied
    /// with that present's input (no page hosted), never with the earlier one that still hosts the page (which drew the
    /// page alone, without its card, banner and help).
    #[test]
    fn a_presents_messages_go_with_its_own_input() {
        use crate::core::{Host, Msg};
        use crate::input::Input;
        let hosting = Input {
            host: Some(Host { surface: 1, mod_id: "system/menu".into(), ..Host::default() }),
            ..Input::default()
        };
        let mut g = Shared::default();
        // (a present still hosting, not taken yet by the thread)
        hand_in(&mut g, Vec::new(), hosting, 1920, 1080);
        // (the next closes the menu: its frame gone with it)
        hand_in(&mut g, vec![Msg::Gone(7)], Input::default(), 1920, 1080);
        let (msgs, input) = take_work(&mut g);
        assert!(matches!(msgs[..], [Msg::Gone(7)]));
        assert!(input.is_some_and(|i| i.0.host.is_none()), "the Gone with the input that hosts no page");
        assert!(take_work(&mut g).1.is_none() && g.msgs.is_empty(), "taken together, once");
        // (the same with each present's wheel at its own point, so the two stay queued apart: the Gone goes with the
        //  closing present's input, never with the hosting one's before it)
        let wheel = |at: [f32; 2], input: Input| Input { wheel: [0.0, 1.0], wheel_at: Some(at), ..input };
        let hosting = Input {
            host: Some(Host { surface: 1, mod_id: "system/menu".into(), ..Host::default() }),
            ..Input::default()
        };
        hand_in(&mut g, Vec::new(), wheel([10.0, 10.0], hosting), 1920, 1080);
        hand_in(&mut g, vec![Msg::Gone(7)], wheel([500.0, 10.0], Input::default()), 1920, 1080);
        let (msgs, input) = take_work(&mut g);
        assert!(msgs.is_empty() && input.is_some_and(|i| i.0.host.is_some()), "the hosting present alone, no Gone");
        let (msgs, input) = take_work(&mut g);
        assert!(
            matches!(msgs[..], [Msg::Gone(7)]) && input.is_some_and(|i| i.0.host.is_none()),
            "then the Gone with its own"
        );
        assert!(take_work(&mut g).1.is_none());
    }
}
