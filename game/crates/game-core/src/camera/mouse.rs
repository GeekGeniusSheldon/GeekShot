//! The native mouse look (the Insert menu's "Mouse camera"): the captured mouse turns the player camera's own yaw and
//! pitch, in degrees, with no dead zone, no response curve, no smoothing and no top speed.
//!
//! The player camera's update (f_80644c80, the site `camera.update`) calls [`update`] first, on the game's thread,
//! once a frame while that camera runs, unless a mod's camera rig drives the player's facing ([`super::facing_hook`]).
//! The camera holds its pitch limits at +0x178, its pitch at +0x18c, its yaw at +0x1a4 and its state at +0x204
//! ([`crate::layout::camera`]). Yaw falls as the view turns right and pitch rises as it tilts down.
//!
//! In its state 3 the camera follows Link by itself: it eases the pitch back toward its rest and turns the yaw back
//! behind him as he walks. So the angles the mouse chose are kept here (the target) and put back into the camera every
//! frame: the camera's easing, follow and collision still run inside a frame, but never add up over frames. The game's
//! own right stick (the camera's keys, a pad) is let through: while it turns the camera, its angles become the
//! mouse's new start.
//!
//! The camera is the mouse's only while the game gives it free control: its state is 3 or 4, it ran within the last
//! 150 ms, and the game holds none of the buttons that take the right stick (ZR, L, R). Otherwise the motion is the
//! right stick's, as before. The host keeps that handshake with the controller's reads, the switches and menu rows,
//! and the mouse's motion (host/mouse_native.c, through [`host_sys::mouse::camera`]); this module does the turn.
//!
//! An input recording (issue 1113) takes each update's decisions down (whether the mouse camera was on, whether the
//! game left the camera free, whether a stick turned it, and the degrees the mouse turned it by), and a replay gives
//! them back at the same update in place of the mouse, the menu's row and the window's clock
//! ([`host_sys::movie::cam_begin`]).
//!
//! This is host/mouse_native.c's `hos_mouse_camera`, ported with its exact maths (f32 angles, an f64 scale, the IEEE
//! remainder for the wrap).

use std::sync::{Mutex, PoisonError};

use host_sys::movie::Cam;

use crate::layout::camera as layout;
use crate::locations::Location;

/// Degrees a mouse count turns the camera by at sensitivity 1.
const DEG_PER_COUNT: f64 = 0.1;
/// The camera states logged as leaving the mouse to the stick, at most.
const STATES_SAID: usize = 8;
/// The cameras logged as turning with the mouse, at most.
const CAMERAS_SAID: u32 = 8;

/// What the mouse look asks of the host (and of a recording); [`Live`] in the game, a stand-in in the tests.
pub(crate) trait Host {
    /// Whether a recording is recorded or played now.
    fn movie_active(&mut self) -> bool;
    /// The recording's begin for the camera at `cam` (-1 none, 0 recording, 1 playing).
    fn cam_begin(&mut self, c: &mut Cam, cam: u64) -> i32;
    /// The recording's end of the update.
    fn cam_end(&mut self, c: &Cam);
    /// Whether the native mouse camera is on.
    fn on(&mut self) -> bool;
    /// The camera is not the view now.
    fn away(&mut self);
    /// The camera ran now in `state`: whether it had not for 150 ms.
    fn ran(&mut self, state: u32) -> bool;
    /// Whether the game gives the camera free control now.
    fn free(&mut self) -> bool;
    /// Whether the player's own stick turns the camera.
    fn held(&mut self) -> bool;
    /// The mouse's motion, when captured (and not a mod's).
    fn take(&mut self) -> Option<(i32, i32)>;
    /// The menu's Mouse sensitivity.
    fn sensitivity(&mut self) -> f64;
    /// Whether the horizontal (`vertical` false) or vertical motion is inverted.
    fn inverted(&mut self, vertical: bool) -> bool;
    /// A line in the log.
    fn log(&mut self, line: &str);
}

/// The host as the game has it.
struct Live;

impl Host for Live {
    fn movie_active(&mut self) -> bool {
        host_sys::movie::active()
    }
    fn cam_begin(&mut self, c: &mut Cam, cam: u64) -> i32 {
        // (the object the camera's update reads what it eases to from, when this build names its slot)
        let slot = Location::camera_viewInputs.addr();
        let inputs = (slot != 0)
            .then(|| crate::mem::read_ptr(slot, 0))
            .flatten()
            .filter(|&source| source >= 0x8000_0000)
            .and_then(|source| source.checked_add(layout::VIEW_INPUTS_AT));
        let Some(block) = cam.checked_add(layout::PLAYER_CAMERA_BLOCK) else { return -1 };
        host_sys::movie::cam_begin(c, block, inputs)
    }
    fn cam_end(&mut self, c: &Cam) {
        host_sys::movie::cam_end(c);
    }
    fn on(&mut self) -> bool {
        host_sys::mouse::camera::on()
    }
    fn away(&mut self) {
        host_sys::mouse::camera::away();
    }
    fn ran(&mut self, state: u32) -> bool {
        host_sys::mouse::camera::ran(state)
    }
    fn free(&mut self) -> bool {
        host_sys::mouse::camera::free()
    }
    fn held(&mut self) -> bool {
        host_sys::mouse::camera::stick_held()
    }
    fn take(&mut self) -> Option<(i32, i32)> {
        host_sys::mouse::camera::take()
    }
    fn sensitivity(&mut self) -> f64 {
        host_sys::mouse::camera::sensitivity()
    }
    fn inverted(&mut self, vertical: bool) -> bool {
        host_sys::mouse::camera::inverted(vertical)
    }
    fn log(&mut self, line: &str) {
        host_sys::log::info(line);
    }
}

/// The mouse look's own state across updates.
#[derive(Debug)]
pub(crate) struct MouseLook {
    /// The last camera seen turning with the mouse (for the log).
    last_camera: u64,
    /// The camera the target belongs to.
    own_camera: u64,
    /// The mouse's yaw and pitch: the game's own follow is undone every frame.
    target_yaw: f32,
    target_pitch: f32,
    /// Whether the target holds (else it starts again from the camera's angles).
    target_ok: bool,
    /// Moves applied (for the log).
    applied: u64,
    /// Cameras seen (for the log).
    cameras_seen: u32,
    /// The states logged as leaving the mouse to the stick.
    said: [u32; STATES_SAID],
    nsaid: usize,
}

impl MouseLook {
    pub(crate) const fn new() -> Self {
        Self {
            last_camera: 0,
            own_camera: 0,
            target_yaw: 0.0,
            target_pitch: 0.0,
            target_ok: false,
            applied: 0,
            cameras_seen: 0,
            said: [0; STATES_SAID],
            nsaid: 0,
        }
    }

    /// One update of the player camera at `cam`, before it reads its input.
    pub(crate) fn update(&mut self, h: &mut impl Host, cam: u64) {
        if cam == 0 {
            return;
        }
        // (no recording written or played: the mouse camera's row first, and nothing of the guest's read while it is
        // off. With one, every update goes through it, the native camera on or not)
        let recorded = h.movie_active();
        let native = if recorded { None } else { Some(h.on()) };
        if native == Some(false) || !looks_like_camera(cam) {
            return;
        }
        let mut mc = Cam::default();
        let movie = if recorded { h.cam_begin(&mut mc, cam) } else { -1 };
        let native = native.unwrap_or_else(|| if movie == 1 { mc.native != 0 } else { h.on() });
        if movie == 0 {
            mc.native = u8::from(native);
        }
        if !native {
            end(h, movie, &mc);
            return;
        }
        // Only while it is the view: following Link (3) or turned by the player (4). Aiming the slingshot in first
        // person leaves this camera updating in state 0 while another one draws; in any other state the mouse is the
        // right stick, which those views turn by.
        let Some(state) = layout::PLAYER_CAMERA_STATE.read(cam) else {
            end(h, movie, &mc);
            return;
        };
        if !layout::PLAYER_CAMERA_FREE.contains(&state) {
            h.away();
            self.target_ok = false; // (the game's angles may change while another camera owns the view)
            if !self.said[..self.nsaid].contains(&state) && self.nsaid < STATES_SAID {
                self.said[self.nsaid] = state;
                self.nsaid += 1;
                h.log(&format!("mouse native: camera state {state}: the mouse is the right stick"));
            }
            end(h, movie, &mc);
            return;
        }
        // (an update missed for a while: a mod's rig drove the yaw meanwhile; start again from the camera's angles)
        if h.ran(state) {
            self.target_ok = false;
        }
        let free = if movie == 1 { mc.free != 0 } else { h.free() };
        let held = if movie == 1 { mc.held != 0 } else { h.held() };
        if movie == 0 {
            mc.free = u8::from(free);
            mc.held = u8::from(held);
        }
        if !free {
            // (a menu, an item wheel, a lock-on, the bow: the game's camera, and the motion is the right stick's)
            self.target_ok = false;
            end(h, movie, &mc);
            return;
        }
        if self.last_camera != cam {
            self.last_camera = cam;
            if self.cameras_seen < CAMERAS_SAID {
                h.log(&format!("mouse native: the player camera at {cam:#x} turns with the mouse"));
            }
            self.cameras_seen = self.cameras_seen.saturating_add(1);
        }
        // (a new camera, or one the game's own stick turned: its angles now are where the mouse starts from)
        if !self.target_ok || self.own_camera != cam || held {
            let (Some(yaw), Some(pitch)) = (layout::PLAYER_CAMERA_YAW.read(cam), layout::PLAYER_CAMERA_PITCH.read(cam))
            else {
                end(h, movie, &mc);
                return;
            };
            self.own_camera = cam;
            self.target_yaw = yaw;
            self.target_pitch = pitch;
            self.target_ok = true;
        }
        let (mut dyaw, mut dpitch, mut moved) = (0.0f32, 0.0f32, false);
        if movie == 1 {
            (moved, dyaw, dpitch) = (mc.moved != 0, mc.dyaw, mc.dpitch);
        } else if let Some((dx, dy)) = h.take()
            && (dx != 0 || dy != 0)
        {
            let (sens, invert_x, invert_y) = (h.sensitivity(), h.inverted(false), h.inverted(true));
            (dyaw, dpitch) = turn(dx, dy, sens, invert_x, invert_y);
            moved = true;
        }
        if moved {
            let lo = crate::mem::read::<f32>(cam, layout::PLAYER_CAMERA_LIMITS).unwrap_or(f32::NAN);
            let hi = crate::mem::read::<f32>(cam, layout::PLAYER_CAMERA_LIMITS + 4).unwrap_or(f32::NAN);
            (self.target_yaw, self.target_pitch) = apply(self.target_yaw, self.target_pitch, dyaw, dpitch, lo, hi);
            self.applied = self.applied.wrapping_add(1);
            if self.applied & 4095 == 1 {
                h.log(&format!(
                    "mouse native: {} moves applied; pitch {:.2} yaw {:.2}",
                    self.applied,
                    f64::from(self.target_pitch),
                    f64::from(self.target_yaw)
                ));
            }
        }
        if movie == 0 {
            mc.moved = u8::from(moved);
            mc.dyaw = dyaw;
            mc.dpitch = dpitch;
        }
        end(h, movie, &mc);
        // (put back every frame. Never a NaN or an infinity: the angles start again from the game's next update)
        if !self.target_yaw.is_finite() || !self.target_pitch.is_finite() {
            self.target_ok = false;
            return;
        }
        let _ = layout::PLAYER_CAMERA_YAW.write(cam, self.target_yaw);
        let _ = layout::PLAYER_CAMERA_PITCH.write(cam, self.target_pitch);
    }
}

/// The update's decisions to the recording, when one is recorded or played (`movie` 0 or 1).
fn end(h: &mut impl Host, movie: i32, mc: &Cam) {
    if movie >= 0 {
        h.cam_end(mc);
    }
}

/// A camera's angles as the game keeps them: its limits in order within ±90, its angles finite, its yaw within ±360.
fn looks_like_camera(cam: u64) -> bool {
    let read = |off| crate::mem::read::<f32>(cam, off);
    let (Some(lo), Some(hi), Some(p), Some(y)) = (
        read(layout::PLAYER_CAMERA_LIMITS),
        read(layout::PLAYER_CAMERA_LIMITS + 4),
        read(layout::PLAYER_CAMERA_PITCH.offset()),
        read(layout::PLAYER_CAMERA_YAW.offset()),
    ) else {
        return false;
    };
    lo.is_finite()
        && hi.is_finite()
        && lo < hi
        && lo >= -90.0
        && hi <= 90.0
        && p.is_finite()
        && y.is_finite()
        && y.abs() <= 360.0
}

/// The degrees a motion of `dx`, `dy` counts turns the camera by: (taken off the yaw, added to the pitch), each
/// direction turned around when inverted. The C's `(float)((invert ? -d : d) * k)`, `k` an f64.
#[allow(clippy::cast_possible_truncation, reason = "the camera's angles are f32: the C's cast")]
pub(crate) fn turn(dx: i32, dy: i32, sensitivity: f64, invert_x: bool, invert_y: bool) -> (f32, f32) {
    let k = DEG_PER_COUNT * sensitivity;
    let x = if invert_x { dx.wrapping_neg() } else { dx };
    let y = if invert_y { dy.wrapping_neg() } else { dy };
    ((f64::from(x) * k) as f32, (f64::from(y) * k) as f32)
}

/// The target turned by (`dyaw`, `dpitch`): the yaw wrapped to -180..180 in one step, the pitch kept within `lo` and
/// `hi` (a NaN limit keeps none).
pub(crate) fn apply(yaw: f32, pitch: f32, dyaw: f32, dpitch: f32, lo: f32, hi: f32) -> (f32, f32) {
    let yaw = remainder360(yaw - dyaw);
    let mut pitch = pitch + dpitch;
    if pitch < lo {
        pitch = lo;
    }
    if pitch > hi {
        pitch = hi;
    }
    (yaw, pitch)
}

/// C's `remainderf(x, 360.0f)`: `x` less the nearest multiple of 360 (ties to the even multiple), exact.
#[allow(clippy::cast_possible_truncation, reason = "the remainder of an f32 by 360 is an f32, exactly")]
pub(crate) fn remainder360(x: f32) -> f32 {
    let x = f64::from(x);
    // (fmod is exact: r has x's sign and |r| < 360; x % 720 tells whether the truncated quotient is odd)
    let r = x % 360.0;
    let odd = (x % 720.0).abs() >= 360.0;
    let r = if r.abs() > 180.0 || (r.abs() == 180.0 && odd) { r - 360.0f64.copysign(r) } else { r };
    r as f32
}

/// The mouse look's state, on the game's thread (the camera's update).
static LOOK: Mutex<MouseLook> = Mutex::new(MouseLook::new());

/// `camera.update`'s call: the player camera at `cam`, before its update reads anything, turned by the mouse.
pub fn update(cam: u64) {
    LOOK.lock().unwrap_or_else(PoisonError::into_inner).update(&mut Live, cam);
}

#[cfg(test)]
mod tests;
