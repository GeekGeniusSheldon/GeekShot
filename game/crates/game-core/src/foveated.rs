//! Automatic game-aware focal protection for content-adaptive VRS: projects Link (velocity-padded torso),
//! active Z-target (`player::target`), and Navi's attention target (`player::attention`, `kind != 0`) into up to
//! [`MAX_ELLIPSES`] normalized screen-space ellipses (slot 3 reserved).
//!
//! Uses zero `actors::watch` global scans and zero unverified Navi fairy-body offsets. Steps only when a new
//! camera matrix was recorded (returning the cached state with `cut_reset = false` on repeat submissions in the
//! same frame) so velocity padding and decay stay frame-paced and game-memory copies do not repeat per submit.
//! Emits `ellipse_count = 0` while paused (cutscene, event camera, first-person near plane, or missing state)
//! so full-screen adaptive VRS keeps running normally instead of forcing whole-screen `1x1`.

use std::sync::Mutex;

use crate::actors::ActorRef;
use crate::camera::{self, FocalCamera};
use crate::layout::actors as actor_layout;
use crate::{lock, mem, player, state, travel};

/// Maximum focal ellipses emitted to the renderer (0: Link, 1: Z-target, 2: Navi attention target, 3: reserved).
pub const MAX_ELLIPSES: usize = 4;
/// Smooth release hysteresis duration after losing a lock-on or attention target (80 ms).
pub const RELEASE_FADE_NS: i64 = 80_000_000;
/// Near clip depth (metres) for screen-space projection.
const PROJECT_NEAR: f64 = 0.05;
/// View depth (metres) below which Link is treated as first-person aiming and all focal protection pauses.
const FIRST_PERSON_DEPTH: f64 = 0.8;
/// Hard camera cut thresholds matching `gpu/vk/dlss_math.h` (~8 m eye jump or ~65 degree turn).
const CUT_JUMP_M2: f64 = 8.0 * 8.0;
const CUT_MIN_COS: f64 = 0.4226;

/// Vertical aim offset above an actor's feet (metres) so ellipses center on torso rather than ground contact.
const PLAYER_Y_OFFSET: f64 = 0.9;
const TARGET_Y_OFFSET: f64 = 1.0;

/// Outer transition-ring squared distance threshold matching `kFocalRingD2` in `gpu/vk/shaders/vrs_mask.comp`.
const FOCAL_RING_D2: f32 = 1.8;

/// Physical world half-extents (metres) projected as `half_m / (2 * depth * tan_half)` so close-up characters
/// stay covered head-to-toe while distant targets shrink naturally as `1 / depth`.
const PLAYER_HALF_W_M: f64 = 0.65;
const PLAYER_HALF_H_M: f64 = 0.95;
const TARGET_HALF_W_M: f64 = 0.85;
const TARGET_HALF_H_M: f64 = 1.05;
const ATTENTION_HALF_W_M: f64 = 0.65;
const ATTENTION_HALF_H_M: f64 = 0.80;

/// Per-axis semi-axis bounds and maximum screen area fraction (`pi * rx * ry`) per ellipse so close-up
/// actors never turn the whole screen `1x1`.
const MIN_RX: f32 = 0.02;
const MIN_RY: f32 = 0.04;
const MAX_RX: f32 = 0.30;
const MAX_RY: f32 = 0.40;
const MAX_ELLIPSE_AREA: f32 = 0.25;

/// Async-recorder latency horizon (~2.5 frames at 30 fps) and clamp for UV velocity padding on Link.
const VEL_PAD_HORIZON_S: f64 = 0.085;
const VEL_PAD_MAX_UV: f32 = 0.035;
/// Reject velocity spikes larger than this UV/s (teleports / unflagged camera snaps).
const VEL_MAX_UV_PER_S: f64 = 4.0;

/// One normalized screen-space focal ellipse (`u`, `v` unclamped finite UVs; `rx`, `ry` screen fractions).
#[derive(Debug, Clone, Copy, PartialEq, Default)]
pub struct FocalEllipse {
    /// Horizontal center in normalized UV space (may lie just outside `[0, 1]` while sliding off-screen).
    pub u: f32,
    /// Vertical center in normalized UV space (may lie just outside `[0, 1]` while sliding off-screen).
    pub v: f32,
    /// Horizontal semi-axis radius in screen-width fraction.
    pub rx: f32,
    /// Vertical semi-axis radius in screen-height fraction.
    pub ry: f32,
}

/// Neutral screen-space focal payload handed to the renderer each frame.
#[derive(Debug, Clone, Copy, PartialEq, Default)]
pub struct FocalState {
    /// Active normalized screen-space focal ellipses (up to [`MAX_ELLIPSES`]).
    pub ellipses: [FocalEllipse; MAX_ELLIPSES],
    /// Number of valid entries in [`Self::ellipses`].
    pub ellipse_count: u32,
    /// True on a hard camera cut (resets VRS history).
    pub cut_reset: bool,
}

impl FocalState {
    /// Empty focal state (`0` ellipses; lets content-adaptive VRS run normally).
    #[must_use]
    pub const fn empty(cut_reset: bool) -> Self {
        Self {
            ellipses: [FocalEllipse { u: 0.0, v: 0.0, rx: 0.0, ry: 0.0 }; MAX_ELLIPSES],
            ellipse_count: 0,
            cut_reset,
        }
    }
}

/// Raw inputs for one frame of [`FocalTracker::step`].
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct FocalSample {
    /// Host monotonic timestamp in nanoseconds.
    pub now_ns: i64,
    /// True while a cutscene, conversation, or map event plays (`travel::event_playing_copied`).
    pub event_playing: bool,
    /// True while an event camera override is active (`state::event_copied`).
    pub event_active: bool,
    /// Live gameplay camera snapshot, if available.
    pub camera: Option<FocalCamera>,
    /// Active camera override lens `(zoom, lx, ly)` in clip units, if any (`camera::lens_now`).
    pub lens: Option<[f32; 3]>,
    /// Picture width / height aspect ratio.
    pub aspect: f32,
    /// Player actor world position in metres, if present on a map.
    pub player_pos: Option<[f32; 3]>,
    /// Active lock-on target world position in metres, if readable.
    pub target_pos: Option<[f32; 3]>,
    /// Attention target kind (`0` rejected as stale).
    pub attention_kind: u32,
    /// Attention target world position in metres, if readable.
    pub attention_pos: Option<[f32; 3]>,
}

/// Stateful acquire/release hysteresis, UV velocity-padding, and camera-cut tracker.
#[derive(Debug, Default)]
pub struct FocalTracker {
    has_cam: bool,
    prev_eye: [f64; 3],
    prev_fwd: [f64; 3],
    prev_paused: bool,
    has_cached: bool,
    cached_has_fov: bool,
    last_matrix_ns: i64,
    cached_state: FocalState,
    has_player_uv: bool,
    prev_player_uv: [f64; 2],
    prev_player_ns: i64,
    prev_pad: [f32; 2],
    had_target: bool,
    target_releasing: bool,
    target_release_start_ns: i64,
    last_target: Option<FocalEllipse>,
    had_attention: bool,
    attention_releasing: bool,
    attention_release_start_ns: i64,
    last_attention: Option<FocalEllipse>,
}

impl FocalTracker {
    /// Creates a new tracker initialized in the paused state.
    #[must_use]
    pub const fn new() -> Self {
        Self {
            has_cam: false,
            prev_eye: [0.0; 3],
            prev_fwd: [0.0, 0.0, -1.0],
            prev_paused: true,
            has_cached: false,
            cached_has_fov: false,
            last_matrix_ns: 0,
            cached_state: FocalState::empty(false),
            has_player_uv: false,
            prev_player_uv: [0.0; 2],
            prev_player_ns: 0,
            prev_pad: [0.0; 2],
            had_target: false,
            target_releasing: false,
            target_release_start_ns: 0,
            last_target: None,
            had_attention: false,
            attention_releasing: false,
            attention_release_start_ns: 0,
            last_attention: None,
        }
    }

    fn reset_secondary(&mut self) {
        self.had_target = false;
        self.target_releasing = false;
        self.target_release_start_ns = 0;
        self.last_target = None;
        self.had_attention = false;
        self.attention_releasing = false;
        self.attention_release_start_ns = 0;
        self.last_attention = None;
    }

    fn empty_with(&mut self, cam_cut: bool) -> FocalState {
        self.prev_paused = true;
        self.has_cached = false;
        self.cached_has_fov = false;
        self.last_matrix_ns = 0;
        self.has_player_uv = false;
        self.prev_pad = [0.0; 2];
        self.reset_secondary();
        FocalState::empty(cam_cut)
    }

    fn cache_empty(&mut self, cam_cut: bool, matrix_ns: i64, has_fov: bool) -> FocalState {
        let out = self.empty_with(cam_cut);
        if matrix_ns != 0 {
            self.has_cached = true;
            self.cached_has_fov = has_fov;
            self.last_matrix_ns = matrix_ns;
            self.cached_state = FocalState::empty(false);
        }
        out
    }

    /// Returns the cached state (with `cut_reset = false`) when `cam` is the exact same recorded camera matrix
    /// as the previous step (active or suspended) and no event has started, avoiding repeated guest reads and
    /// duplicate velocity decay.
    fn cached_if_same_frame(
        &self,
        cam: Option<FocalCamera>,
        event_playing: bool,
        event_active: bool,
    ) -> Option<FocalState> {
        if event_playing || event_active || !self.has_cached {
            return None;
        }
        let cam = cam?;
        if cam.matrix_ns == 0 || cam.matrix_ns != self.last_matrix_ns || cam.fov.is_some() != self.cached_has_fov {
            return None;
        }
        Some(FocalState { cut_reset: false, ..self.cached_state })
    }

    /// Evaluates one frame into a [`FocalState`].
    pub fn step(&mut self, s: &FocalSample) -> FocalState {
        if let Some(cached) = self.cached_if_same_frame(s.camera, s.event_playing, s.event_active) {
            return cached;
        }
        let was_paused = self.prev_paused;
        let Some(cam) = s.camera else {
            self.has_cam = false;
            return self.empty_with(false);
        };
        if !cam.matrix.iter().all(|v| v.is_finite()) {
            self.has_cam = false;
            return self.empty_with(false);
        }
        let rows = matrix_rows(&cam.matrix);
        let (eye, fwd) = camera_pose(&rows);
        let cam_cut = self.has_cam && is_camera_cut(self.prev_eye, self.prev_fwd, eye, fwd);

        self.has_cam = true;
        self.prev_eye = eye;
        self.prev_fwd = fwd;

        let Some(fov) = cam.fov.filter(|v| v.is_finite() && (0.01..3.1).contains(v)) else {
            return if s.event_playing || s.event_active {
                self.empty_with(cam_cut)
            } else {
                self.cache_empty(cam_cut, cam.matrix_ns, cam.fov.is_some())
            };
        };

        let paused = s.event_playing || s.event_active || s.player_pos.is_none();
        if paused {
            return self.empty_with(cam_cut);
        }

        let aspect =
            if s.aspect.is_finite() && s.aspect > 0.1 && s.aspect < 10.0 { f64::from(s.aspect) } else { 16.0 / 9.0 };
        let tan_half = (f64::from(fov) * 0.5).tan() * f64::from(camera::lens::taller(aspect as f32));
        if !(tan_half.is_finite() && tan_half > 0.01) {
            return self.cache_empty(cam_cut, cam.matrix_ns, true);
        }
        let lens = match s.lens {
            None => [1.0f64, 0.0, 0.0],
            Some([z, lx, ly]) if z.is_finite() && lx.is_finite() && ly.is_finite() && z > 1e-4 => {
                [f64::from(z), f64::from(lx), f64::from(ly)]
            }
            Some(_) => return self.cache_empty(cam_cut, cam.matrix_ns, true),
        };

        let Some(p_pos) = s.player_pos else {
            return self.empty_with(cam_cut);
        };
        if !p_pos.iter().all(|v| v.is_finite() && v.abs() <= 1e6) {
            return self.cache_empty(cam_cut, cam.matrix_ns, true);
        }
        let p_world = [f64::from(p_pos[0]), f64::from(p_pos[1]) + PLAYER_Y_OFFSET, f64::from(p_pos[2])];
        let p_depth = view_depth(&rows, p_world);
        // First-person aiming / near-plane guard: suspend all focal protection whenever Link is within or behind FIRST_PERSON_DEPTH.
        if !p_depth.is_finite() || p_depth < FIRST_PERSON_DEPTH {
            return self.cache_empty(cam_cut, cam.matrix_ns, true);
        }
        let p_proj = project_point(&rows, tan_half, aspect, lens, p_world);

        // Only real camera cuts wipe whole-screen VRS EMA history; pause/unpause resets tracker state only.
        let cut_reset = cam_cut;
        self.prev_paused = false;
        if cam_cut || was_paused {
            self.reset_secondary();
            self.has_player_uv = false;
            self.prev_pad = [0.0; 2];
        }

        let lens_zoom = lens[0];
        let mut out = FocalState { cut_reset, ..Default::default() };
        let mut count = 0usize;

        if let Some([pu, pv, p_depth]) = p_proj {
            // Pad Link's radii in screen UV space for 2-3 frame async-recorder lag without extra guest reads.
            let mut pad_x = 0.0f32;
            let mut pad_y = 0.0f32;
            if self.has_player_uv {
                let dt_ns = s.now_ns.saturating_sub(self.prev_player_ns);
                if (1_000_000..=250_000_000).contains(&dt_ns) {
                    let dt_s = (dt_ns as f64) * 1e-9;
                    let vx = (pu - self.prev_player_uv[0]).abs() / dt_s;
                    let vy = (pv - self.prev_player_uv[1]).abs() / dt_s;
                    if vx.is_finite() && vy.is_finite() && vx <= VEL_MAX_UV_PER_S && vy <= VEL_MAX_UV_PER_S {
                        pad_x = ((vx * VEL_PAD_HORIZON_S) as f32).clamp(0.0, VEL_PAD_MAX_UV);
                        pad_y = ((vy * VEL_PAD_HORIZON_S) as f32).clamp(0.0, VEL_PAD_MAX_UV);
                    }
                }
            }
            pad_x = pad_x.max(self.prev_pad[0] * 0.8);
            pad_y = pad_y.max(self.prev_pad[1] * 0.8);
            self.prev_pad = [pad_x, pad_y];
            self.has_player_uv = true;
            self.prev_player_uv = [pu, pv];
            self.prev_player_ns = s.now_ns;

            let (base_rx, base_ry) =
                project_radii(PLAYER_HALF_W_M, PLAYER_HALF_H_M, p_depth, tan_half, aspect, lens_zoom);
            let (p_rx, p_ry) = cap_ellipse_area(
                (base_rx + pad_x).min(MAX_RX + VEL_PAD_MAX_UV),
                (base_ry + pad_y).min(MAX_RY + VEL_PAD_MAX_UV),
            );
            let (pu_f, pv_f) = (pu as f32, pv as f32);
            if ellipse_intersects_screen(pu_f, pv_f, p_rx, p_ry) {
                out.ellipses[count] = FocalEllipse { u: pu_f, v: pv_f, rx: p_rx, ry: p_ry };
                count += 1;
            }
        } else {
            self.has_player_uv = false;
            self.prev_pad = [0.0; 2];
        }

        let mut active_target: Option<FocalEllipse> = None;
        if let Some(t_pos) = s.target_pos
            && t_pos.iter().all(|v| v.is_finite() && v.abs() <= 1e6)
        {
            let t_world = [f64::from(t_pos[0]), f64::from(t_pos[1]) + TARGET_Y_OFFSET, f64::from(t_pos[2])];
            if let Some([tu, tv, t_depth]) = project_point(&rows, tan_half, aspect, lens, t_world) {
                let (rx, ry) = project_radii(TARGET_HALF_W_M, TARGET_HALF_H_M, t_depth, tan_half, aspect, lens_zoom);
                let te = FocalEllipse { u: tu as f32, v: tv as f32, rx, ry };
                if ellipse_intersects_screen(te.u, te.v, te.rx, te.ry) {
                    out.ellipses[count] = te;
                    count += 1;
                    active_target = Some(te);
                }
            }
        }

        let mut active_attention: Option<FocalEllipse> = None;
        if s.attention_kind != 0
            && let Some(a_pos) = s.attention_pos
            && a_pos.iter().all(|v| v.is_finite() && v.abs() <= 1e6)
            && count < MAX_ELLIPSES
        {
            let a_world = [f64::from(a_pos[0]), f64::from(a_pos[1]) + TARGET_Y_OFFSET, f64::from(a_pos[2])];
            if let Some([au, av, a_depth]) = project_point(&rows, tan_half, aspect, lens, a_world) {
                let (rx, ry) =
                    project_radii(ATTENTION_HALF_W_M, ATTENTION_HALF_H_M, a_depth, tan_half, aspect, lens_zoom);
                let ae = FocalEllipse { u: au as f32, v: av as f32, rx, ry };
                if ellipse_intersects_screen(ae.u, ae.v, ae.rx, ae.ry) {
                    out.ellipses[count] = ae;
                    count += 1;
                    active_attention = Some(ae);
                }
            }
        }

        if active_target.is_some() {
            self.had_target = true;
            self.target_releasing = false;
            self.target_release_start_ns = 0;
            self.last_target = active_target;
        } else if self.had_target {
            if !self.target_releasing {
                self.target_releasing = true;
                self.target_release_start_ns = s.now_ns;
            }
            let elapsed = s.now_ns.saturating_sub(self.target_release_start_ns);
            if elapsed >= RELEASE_FADE_NS {
                self.had_target = false;
                self.target_releasing = false;
                self.target_release_start_ns = 0;
                self.last_target = None;
            } else {
                let fade = (1.0 - (elapsed.max(0) as f32) / (RELEASE_FADE_NS as f32)).clamp(0.0, 1.0);
                if fade > 0.0
                    && let Some(t) = self.last_target
                    && count < MAX_ELLIPSES
                    && ellipse_intersects_screen(t.u, t.v, t.rx * fade, t.ry * fade)
                {
                    out.ellipses[count] = FocalEllipse { u: t.u, v: t.v, rx: t.rx * fade, ry: t.ry * fade };
                    count += 1;
                }
            }
        }

        if active_attention.is_some() {
            self.had_attention = true;
            self.attention_releasing = false;
            self.attention_release_start_ns = 0;
            self.last_attention = active_attention;
        } else if self.had_attention {
            if !self.attention_releasing {
                self.attention_releasing = true;
                self.attention_release_start_ns = s.now_ns;
            }
            let elapsed = s.now_ns.saturating_sub(self.attention_release_start_ns);
            if elapsed >= RELEASE_FADE_NS {
                self.had_attention = false;
                self.attention_releasing = false;
                self.attention_release_start_ns = 0;
                self.last_attention = None;
            } else {
                let fade = (1.0 - (elapsed.max(0) as f32) / (RELEASE_FADE_NS as f32)).clamp(0.0, 1.0);
                if fade > 0.0
                    && let Some(a) = self.last_attention
                    && count < MAX_ELLIPSES
                    && ellipse_intersects_screen(a.u, a.v, a.rx * fade, a.ry * fade)
                {
                    out.ellipses[count] = FocalEllipse { u: a.u, v: a.v, rx: a.rx * fade, ry: a.ry * fade };
                    count += 1;
                }
            }
        }

        out.ellipse_count = count as u32;
        if cam.matrix_ns != 0 {
            self.has_cached = true;
            self.cached_has_fov = true;
            self.last_matrix_ns = cam.matrix_ns;
            self.cached_state = out;
        }
        out
    }
}

static TRACKER: Mutex<FocalTracker> = Mutex::new(FocalTracker::new());

fn matrix_rows(m: &[f32; 12]) -> [[f64; 4]; 3] {
    core::array::from_fn(|r| core::array::from_fn(|c| f64::from(m[r * 4 + c])))
}

/// Recovers camera world eye and forward unit vector from a row-major orthonormal 3x4 view matrix.
fn camera_pose(rows: &[[f64; 4]; 3]) -> ([f64; 3], [f64; 3]) {
    let eye = core::array::from_fn(|c| -(rows[0][c] * rows[0][3] + rows[1][c] * rows[1][3] + rows[2][c] * rows[2][3]));
    let fwd = [-rows[2][0], -rows[2][1], -rows[2][2]];
    (eye, fwd)
}

/// True when the camera jumped > ~8 m or turned > ~65 degrees between frames.
#[must_use]
pub fn is_camera_cut(prev_eye: [f64; 3], prev_fwd: [f64; 3], eye: [f64; 3], fwd: [f64; 3]) -> bool {
    let dx = eye[0] - prev_eye[0];
    let dy = eye[1] - prev_eye[1];
    let dz = eye[2] - prev_eye[2];
    if dx * dx + dy * dy + dz * dz > CUT_JUMP_M2 {
        return true;
    }
    let dot = prev_fwd[0] * fwd[0] + prev_fwd[1] * fwd[1] + prev_fwd[2] * fwd[2];
    dot < CUT_MIN_COS
}

/// Signed view-space depth (metres) along the camera forward axis (`-rows[2]`).
fn view_depth(rows: &[[f64; 4]; 3], world: [f64; 3]) -> f64 {
    -(rows[2][0] * world[0] + rows[2][1] * world[1] + rows[2][2] * world[2] + rows[2][3])
}

/// Projects a world point into normalized screen UV and positive view depth (metres), applying `lens` (`[zoom, lx, ly]`).
fn project_point(
    rows: &[[f64; 4]; 3],
    tan_half: f64,
    aspect: f64,
    lens: [f64; 3],
    world: [f64; 3],
) -> Option<[f64; 3]> {
    let dot = |r: &[f64; 4]| r[0] * world[0] + r[1] * world[1] + r[2] * world[2] + r[3];
    let vx = dot(&rows[0]);
    let vy = dot(&rows[1]);
    let depth = -dot(&rows[2]);
    if !depth.is_finite() || depth <= PROJECT_NEAR {
        return None;
    }
    let [zoom, lx, ly] = lens;
    let nx = zoom * (vx / (depth * tan_half * aspect) - lx);
    let ny = zoom * (vy / (depth * tan_half) - ly);
    let u = nx * 0.5 + 0.5;
    // Matches vrs_mask.comp top-down UV ((tile + 0.5) / grid_size, row 0 = top).
    let v = 0.5 - ny * 0.5;
    (u.is_finite() && v.is_finite()).then_some([u, v, depth])
}

/// True when the ellipse including its outer transition ring (`d2 <= FOCAL_RING_D2`) intersects `[0, 1]^2`.
fn ellipse_intersects_screen(u: f32, v: f32, rx: f32, ry: f32) -> bool {
    if !u.is_finite() || !v.is_finite() || !rx.is_finite() || !ry.is_finite() || rx <= 1e-4 || ry <= 1e-4 {
        return false;
    }
    let dx = (u.clamp(0.0, 1.0) - u) / rx;
    let dy = (v.clamp(0.0, 1.0) - v) / ry;
    dx * dx + dy * dy <= FOCAL_RING_D2
}

/// Scales `(rx, ry)` down uniformly when `pi * rx * ry` exceeds [`MAX_ELLIPSE_AREA`], preserving [`MIN_RX`]/[`MIN_RY`].
fn cap_ellipse_area(mut rx: f32, mut ry: f32) -> (f32, f32) {
    let area = core::f32::consts::PI * rx * ry;
    if area > MAX_ELLIPSE_AREA {
        let s = (MAX_ELLIPSE_AREA / area).sqrt();
        rx = (rx * s).max(MIN_RX);
        ry = (ry * s).max(MIN_RY);
    }
    (rx, ry)
}

/// Projects physical world half-extents (`half_w_m`, `half_h_m`) at `depth` into screen-fraction radii,
/// clamping each axis and capping total ellipse area (`pi * rx * ry <= MAX_ELLIPSE_AREA`).
fn project_radii(half_w_m: f64, half_h_m: f64, depth: f64, tan_half: f64, aspect: f64, lens_zoom: f64) -> (f32, f32) {
    let denom_y = 2.0 * depth.max(PROJECT_NEAR) * tan_half;
    let rx = (((half_w_m * lens_zoom) / (denom_y * aspect)) as f32).clamp(MIN_RX, MAX_RX);
    let ry = (((half_h_m * lens_zoom) / denom_y) as f32).clamp(MIN_RY, MAX_RY);
    cap_ellipse_area(rx, ry)
}

fn actor_alive_copied(r: ActorRef) -> bool {
    let Some(serial) = mem::copy::<u32>(r.address, actor_layout::SERIAL.offset()) else {
        return false;
    };
    if serial != r.serial {
        return false;
    }
    let Some(st) = mem::copy::<u32>(r.address, actor_layout::STATE.offset()) else {
        return false;
    };
    !(actor_layout::STATE_TEARDOWN_FIRST..=actor_layout::STATE_TEARDOWN_LAST).contains(&st)
}

/// Non-faulting copy of an actor's position, checking its serial and teardown state before and after the copy.
fn actor_pos_copied(r: ActorRef) -> Option<[f32; 3]> {
    if r.address == 0 || r.address & 7 != 0 || !actor_alive_copied(r) {
        return None;
    }
    let mut pos = [0f32; 3];
    for (i, slot) in pos.iter_mut().enumerate() {
        let v = mem::copy::<f32>(r.address, actor_layout::POS.offset() + 4 * i as u64)?;
        if !v.is_finite() || v.abs() > 1e6 {
            return None;
        }
        *slot = v;
    }
    core::sync::atomic::fence(core::sync::atomic::Ordering::Acquire);
    actor_alive_copied(r).then_some(pos)
}

/// Polls the live game state and returns the current normalized [`FocalState`].
/// Refreshes the camera lease on every submission, but skips actor memory copies and tracker stepping
/// when no new camera matrix was recorded since the last active step.
#[must_use]
pub fn state() -> FocalState {
    camera::touch_focal();
    let event_playing = travel::event_playing_copied();
    let event_active = state::event_copied() == Some(true);
    let cam = camera::focal_camera();
    {
        let tracker = lock(&TRACKER);
        if let Some(cached) = tracker.cached_if_same_frame(cam, event_playing, event_active) {
            return cached;
        }
    }
    let lens = if camera::lens_on() { camera::lens_now() } else { None };
    let player_pos = travel::turf_actor_position();
    let target_ref = if event_playing || event_active { None } else { player::target() };
    let target_pos = target_ref.and_then(actor_pos_copied);
    let (attention_kind, attention_pos) = if event_playing || event_active {
        (0, None)
    } else if let Some(att) = player::attention().filter(|a| a.kind != 0 && target_ref != Some(a.target)) {
        (att.kind, actor_pos_copied(att.target))
    } else {
        (0, None)
    };
    let sample = FocalSample {
        now_ns: host_sys::time::now_ns(),
        event_playing,
        event_active,
        camera: cam,
        lens,
        aspect: camera::lens::picture(),
        player_pos,
        target_pos,
        attention_kind,
        attention_pos,
    };
    lock(&TRACKER).step(&sample)
}

#[cfg(test)]
mod tests {
    use super::*;

    const TAN_HALF_REF: f64 = 0.41421356237309503; // tan(pi / 8)

    fn identity_cam(eye_z: f32, matrix_ns: i64) -> FocalCamera {
        FocalCamera {
            matrix: [1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, -1.0, 0.0, 0.0, 1.0, -eye_z],
            matrix_ns,
            fov: Some(core::f64::consts::FRAC_PI_4 as f32),
        }
    }

    fn base_sample(now_ns: i64) -> FocalSample {
        FocalSample {
            now_ns,
            event_playing: false,
            event_active: false,
            camera: Some(identity_cam(6.0, now_ns)),
            lens: None,
            aspect: 16.0 / 9.0,
            player_pos: Some([0.0, 0.1, 0.0]),
            target_pos: None,
            attention_kind: 0,
            attention_pos: None,
        }
    }

    #[test]
    fn projects_player_target_and_guards_stale_attention() {
        let mut t = FocalTracker::new();
        let mut s = base_sample(1_000_000_000);
        s.target_pos = Some([0.5, 0.0, -2.0]);
        s.attention_kind = 0; // stale -> rejected
        s.attention_pos = Some([-1.0, 0.0, -1.0]);
        let r = t.step(&s);
        assert_eq!(r.ellipse_count, 2);
        assert!(!r.cut_reset);
        assert!((r.ellipses[0].u - 0.5).abs() < 1e-4);
        assert!((r.ellipses[0].v - 0.5).abs() < 1e-4);
        assert!(r.ellipses[1].u > 0.5);

        let mut s2 = base_sample(1_016_000_000);
        s2.target_pos = s.target_pos;
        s2.attention_kind = 3; // valid enemy
        s2.attention_pos = s.attention_pos;
        let r2 = t.step(&s2);
        assert_eq!(r2.ellipse_count, 3);
        assert!(!r2.cut_reset);
    }

    #[test]
    fn same_frame_repeat_submissions_reuse_cached_state_without_redoing_velocity_or_cut() {
        let mut t = FocalTracker::new();
        let s0 = base_sample(1_000_000_000);
        let r0 = t.step(&s0);
        assert_eq!(r0.ellipse_count, 1);

        // Next frame (new matrix_ns): Link moves laterally, adding velocity padding.
        let mut s1 = base_sample(1_033_000_000);
        s1.player_pos = Some([0.35, 0.1, 0.0]);
        let r1 = t.step(&s1);
        assert!(r1.ellipses[0].rx > r0.ellipses[0].rx);

        // 4 more submissions inside the SAME frame (identical matrix_ns, advancing wall clock by 2 ms each):
        // padding must NOT decay or spike, and cut_reset stays false.
        for k in 1..=4 {
            let mut rep = s1;
            rep.now_ns += k * 2_000_000;
            let rk = t.step(&rep);
            assert_eq!(rk.ellipse_count, r1.ellipse_count);
            assert!(!rk.cut_reset);
            assert_eq!(rk.ellipses[0], r1.ellipses[0], "repeat submit {k} must not alter cached padding");
        }

        // Camera cut on a new frame emits cut_reset once, then repeat submit in that frame clears cut_reset.
        let mut cut = base_sample(1_066_000_000);
        cut.camera = Some(identity_cam(20.0, 1_066_000_000));
        let r_cut = t.step(&cut);
        assert!(r_cut.cut_reset);
        let mut cut_rep = cut;
        cut_rep.now_ns += 2_000_000;
        let r_cut_rep = t.step(&cut_rep);
        assert!(!r_cut_rep.cut_reset, "repeat submit on cut frame must not re-emit cut_reset");
        assert_eq!(r_cut_rep.ellipses[0], r_cut.ellipses[0]);

        // Event starting mid-frame still bypasses cache and returns empty immediately.
        let mut ev = cut_rep;
        ev.event_playing = true;
        assert_eq!(t.step(&ev).ellipse_count, 0);
    }

    #[test]
    fn cutscene_stale_fov_still_detects_camera_cut_back_to_gameplay() {
        let mut t = FocalTracker::new();
        let s0 = base_sample(1_000_000_000);
        assert_eq!(t.step(&s0).ellipse_count, 1);

        // Cutscene runs >250 ms later: gameplay FOV is stale (None), matrix still updates.
        let mut cs1 = base_sample(1_300_000_000);
        cs1.event_playing = true;
        cs1.camera =
            Some(FocalCamera { matrix: identity_cam(6.0, 1_300_000_000).matrix, matrix_ns: 1_300_000_000, fov: None });
        let r1 = t.step(&cs1);
        assert_eq!(r1.ellipse_count, 0);
        assert!(!r1.cut_reset);

        // Camera cuts inside the cutscene (>8 m jump) with fov still None -> emits cut_reset.
        let mut cs2 = cs1;
        cs2.now_ns = 1_333_000_000;
        cs2.camera =
            Some(FocalCamera { matrix: identity_cam(22.0, 1_333_000_000).matrix, matrix_ns: 1_333_000_000, fov: None });
        let r2 = t.step(&cs2);
        assert_eq!(r2.ellipse_count, 0);
        assert!(r2.cut_reset, "cutscene camera jump must emit cut_reset even when gameplay FOV is None");

        // Returning to gameplay at eye_z = 6.0 m (>8 m jump back) also emits cut_reset.
        let back = base_sample(1_400_000_000);
        let r3 = t.step(&back);
        assert_eq!(r3.ellipse_count, 1);
        assert!(r3.cut_reset, "cut back from cutscene to gameplay must emit cut_reset");
    }

    #[test]
    fn off_centre_player_projects_top_down_v_greater_than_half() {
        let mut t = FocalTracker::new();
        let mut s = base_sample(1_000_000_000);
        s.player_pos = Some([0.0, -0.9, 0.0]);
        let r = t.step(&s);
        assert_eq!(r.ellipse_count, 1);
        assert!(!r.cut_reset);
        assert!(r.ellipses[0].v > 0.55 && r.ellipses[0].v < 0.9, "v={}", r.ellipses[0].v);
    }

    #[test]
    fn pause_cutscene_and_first_person_emit_zero_ellipses() {
        let mut t = FocalTracker::new();
        let s = base_sample(1_000_000_000);
        assert_eq!(t.step(&s).ellipse_count, 1);

        let mut ev = base_sample(1_016_000_000);
        ev.event_playing = true;
        let r = t.step(&ev);
        assert_eq!(r.ellipse_count, 0);
        assert!(!r.cut_reset, "pause/event must not wipe whole-screen VRS EMA history");

        let mut fp = base_sample(1_032_000_000);
        fp.camera = Some(identity_cam(0.4, 1_032_000_000));
        let rfp = t.step(&fp);
        assert_eq!(rfp.ellipse_count, 0);
        assert!(!rfp.cut_reset);

        let mut act = base_sample(1_048_000_000);
        act.event_active = true;
        assert_eq!(t.step(&act).ellipse_count, 0);

        let back = base_sample(1_064_000_000);
        let rback = t.step(&back);
        assert_eq!(rback.ellipse_count, 1);
        assert!(!rback.cut_reset);
    }

    #[test]
    fn velocity_padding_expands_player_radius_and_clamps() {
        let mut t = FocalTracker::new();
        let s0 = base_sample(1_000_000_000);
        let r0 = t.step(&s0);
        assert_eq!(r0.ellipse_count, 1);

        let mut s1 = base_sample(1_033_000_000);
        s1.player_pos = Some([0.35, 0.1, 0.0]);
        let r1 = t.step(&s1);
        assert!(r1.ellipses[0].rx > r0.ellipses[0].rx, "lateral movement pads rx");
        assert!(r1.ellipses[0].rx <= r0.ellipses[0].rx + VEL_PAD_MAX_UV + 1e-4);

        // Next frame (new matrix_ns) with zero delta decays padding smoothly.
        let mut s2 = base_sample(1_066_000_000);
        s2.player_pos = s1.player_pos;
        let r2 = t.step(&s2);
        assert!(r2.ellipses[0].rx > r0.ellipses[0].rx, "smooth 0.8x decay prevents edge breathing");
        assert!(r2.ellipses[0].rx < r1.ellipses[0].rx);
    }

    #[test]
    fn release_fades_over_80ms_and_camera_cut_resets() {
        let mut t = FocalTracker::new();
        let mut s = base_sample(1_000_000_000);
        s.target_pos = Some([0.6, 0.0, -1.0]);
        let r0 = t.step(&s);
        assert_eq!(r0.ellipse_count, 2);
        let initial_target_rx = r0.ellipses[1].rx;

        let mut s1 = base_sample(1_016_000_000);
        s1.target_pos = None;
        assert_eq!(t.step(&s1).ellipse_count, 2); // fading starts
        let mut s2 = base_sample(1_056_000_000);
        s2.target_pos = None;
        let mid = t.step(&s2);
        assert_eq!(mid.ellipse_count, 2);
        assert!(mid.ellipses[1].rx < initial_target_rx);
        let mut s3 = base_sample(1_106_000_000);
        s3.target_pos = None;
        assert_eq!(t.step(&s3).ellipse_count, 1); // expired after 80 ms

        let mut s4 = base_sample(1_122_000_000);
        s4.target_pos = Some([0.6, 0.0, -1.0]);
        assert_eq!(t.step(&s4).ellipse_count, 2);
        let mut s5 = base_sample(1_138_000_000);
        s5.target_pos = None;
        s5.camera = Some(identity_cam(20.0, 1_138_000_000));
        let cut = t.step(&s5);
        assert!(cut.cut_reset);
        assert_eq!(cut.ellipse_count, 1);
    }

    #[test]
    fn nan_and_inf_inputs_emit_zero_safely() {
        let mut t = FocalTracker::new();
        let mut s = base_sample(1_000_000_000);
        s.player_pos = Some([f32::NAN, 0.0, 0.0]);
        assert_eq!(t.step(&s).ellipse_count, 0);

        let mut s2 = base_sample(1_016_000_000);
        s2.camera = Some(FocalCamera { matrix: [f32::INFINITY; 12], matrix_ns: 1_016_000_000, fov: Some(1.0) });
        assert_eq!(t.step(&s2).ellipse_count, 0);

        let mut s3 = base_sample(1_032_000_000);
        s3.target_pos = Some([f32::NAN, 0.0, 0.0]);
        assert_eq!(t.step(&s3).ellipse_count, 1);
    }

    #[test]
    fn metre_over_depth_radii_scale_inversely_and_cap_area() {
        let mut t = FocalTracker::new();
        let mut s = base_sample(1_000_000_000);
        s.target_pos = Some([0.5, 0.0, 0.0]);
        s.attention_kind = 3;
        s.attention_pos = Some([-0.5, 0.0, 0.0]);
        let mid = t.step(&s);
        assert_eq!(mid.ellipse_count, 3);
        // At 6 m, 45 deg vFOV: Link ry ~= 0.95 / (2 * 6 * 0.4142) ~= 0.191 (covers full ~1.9 m body height).
        assert!(mid.ellipses[0].ry > 0.18 && mid.ellipses[0].ry < 0.21, "player ry={}", mid.ellipses[0].ry);

        // 2x distance (12 m) halves radii cleanly (1/depth scaling).
        let mut far = base_sample(1_016_000_000);
        far.camera = Some(identity_cam(12.0, 1_016_000_000));
        far.target_pos = s.target_pos;
        let r_far = t.step(&far);
        assert!((r_far.ellipses[0].ry / mid.ellipses[0].ry - 0.5).abs() < 0.03);

        // Very close (1.2 m) caps ellipse area <= MAX_ELLIPSE_AREA.
        let mut close = base_sample(1_032_000_000);
        close.camera = Some(identity_cam(1.2, 1_032_000_000));
        let r_close = t.step(&close);
        let area = core::f32::consts::PI * r_close.ellipses[0].rx * r_close.ellipses[0].ry;
        assert!(area <= MAX_ELLIPSE_AREA + 1e-3, "close-up area={area} exceeded cap");
    }

    #[test]
    fn off_screen_center_is_not_clamped_to_edge() {
        let mut t = FocalTracker::new();
        let mut s = base_sample(1_000_000_000);
        s.target_pos = Some([-4.8601, 0.0, 0.0]);
        let r = t.step(&s);
        assert_eq!(r.ellipse_count, 2);
        assert!(r.ellipses[1].u < -0.04 && r.ellipses[1].u > -0.06, "u={}", r.ellipses[1].u);
    }

    #[test]
    fn ring_intersection_emits_beyond_125_and_evaluates_secondary_independently() {
        let mut t = FocalTracker::new();
        let mut s = base_sample(1_000_000_000);
        s.camera = Some(FocalCamera {
            matrix: identity_cam(6.0, 1_000_000_000).matrix,
            matrix_ns: 1_000_000_000,
            fov: Some((2.0 * (0.35 * TAN_HALF_REF).atan()) as f32),
        });
        let tan_half = 0.35 * TAN_HALF_REF;
        s.player_pos = Some([20.0, 0.1, 0.0]);
        let ny_126 = (0.5 - 1.26) * 2.0;
        let target_y = 1.0 + ny_126 * 6.0 * tan_half - TARGET_Y_OFFSET;
        s.target_pos = Some([0.0, target_y as f32, 0.0]);
        s.attention_kind = 3;
        s.attention_pos = Some([0.0, 0.0, 0.0]);
        let r = t.step(&s);
        assert_eq!(r.ellipse_count, 2, "secondary ellipses must still emit when Link is off-screen");
        assert!((r.ellipses[0].v - 1.26).abs() < 1e-3, "target v={}", r.ellipses[0].v);
        assert!(r.ellipses[0].ry * FOCAL_RING_D2.sqrt() >= 0.30);
        assert!((r.ellipses[1].u - 0.5).abs() < 1e-3);
        assert!((r.ellipses[1].v - 0.5).abs() < 1e-3);
    }

    #[test]
    fn camera_override_lens_shifts_center_scales_radii_and_rejects_degenerate() {
        let mut t = FocalTracker::new();
        let s = base_sample(1_000_000_000);
        let base = t.step(&s);
        let mut s_zoom = base_sample(1_016_000_000);
        s_zoom.lens = Some([1.5, 0.5, -0.25]);
        let r = t.step(&s_zoom);
        assert_eq!(r.ellipse_count, 1);
        assert!((r.ellipses[0].u - 0.125).abs() < 1e-4, "lensed u={}", r.ellipses[0].u);
        assert!((r.ellipses[0].v - 0.3125).abs() < 1e-4, "lensed v={}", r.ellipses[0].v);
        assert!((r.ellipses[0].rx - 1.5 * base.ellipses[0].rx).abs() < 1e-3);
        assert!((r.ellipses[0].ry - 1.5 * base.ellipses[0].ry).abs() < 1e-3);

        for (i, bad) in
            [[f32::NAN, 0.0, 0.0], [f32::INFINITY, 0.0, 0.0], [0.0, 0.0, 0.0], [-2.0, 0.0, 0.0]].into_iter().enumerate()
        {
            let mut sb = base_sample(1_032_000_000 + (i as i64) * 16_000_000);
            sb.lens = Some(bad);
            assert_eq!(t.step(&sb).ellipse_count, 0, "bad lens {bad:?}");
        }
    }

    #[test]
    fn first_person_below_project_near_suspends_secondary_ellipses() {
        let mut t = FocalTracker::new();
        for (i, eye_z) in [0.03f32, 0.0, -0.5].into_iter().enumerate() {
            let ts = 1_000_000_000 + (i as i64) * 16_000_000;
            let mut s = base_sample(ts);
            s.camera = Some(identity_cam(eye_z, ts));
            s.target_pos = Some([0.0, 0.0, -4.0]);
            s.attention_kind = 3;
            s.attention_pos = Some([0.2, 0.0, -4.0]);
            let r = t.step(&s);
            assert_eq!(r.ellipse_count, 0, "eye_z={eye_z} must suspend all focal ellipses");
        }
    }

    #[test]
    fn radii_scale_with_fov_and_aspect_ratio() {
        let mut t_base = FocalTracker::new();
        let base = t_base.step(&base_sample(1_000_000_000));

        // Narrow FOV (0.7 * tan_ref) scales both rx and ry by 1/0.7 (below area cap).
        let mut t_narrow = FocalTracker::new();
        let mut narrow = base_sample(1_000_000_000);
        narrow.camera = Some(FocalCamera {
            matrix: identity_cam(6.0, 1_000_000_000).matrix,
            matrix_ns: 1_000_000_000,
            fov: Some((2.0 * (0.7 * TAN_HALF_REF).atan()) as f32),
        });
        let r_narrow = t_narrow.step(&narrow);
        assert!((r_narrow.ellipses[0].rx / base.ellipses[0].rx - (1.0 / 0.7)).abs() < 1e-2);
        assert!((r_narrow.ellipses[0].ry / base.ellipses[0].ry - (1.0 / 0.7)).abs() < 1e-2);

        // Ultrawide 32:9 halves rx relative to 16:9 while leaving ry unchanged.
        let mut t_wide = FocalTracker::new();
        let mut wide = base_sample(1_000_000_000);
        wide.aspect = 32.0 / 9.0;
        let r_wide = t_wide.step(&wide);
        assert!((r_wide.ellipses[0].rx - 0.5 * base.ellipses[0].rx).abs() < 1e-3);
        assert!((r_wide.ellipses[0].ry - base.ellipses[0].ry).abs() < 1e-4);
    }

    #[test]
    fn velocity_padding_respects_ellipse_area_cap() {
        let mut t = FocalTracker::new();
        let mut s0 = base_sample(1_000_000_000);
        s0.camera = Some(identity_cam(1.2, 1_000_000_000));
        let r0 = t.step(&s0);
        assert_eq!(r0.ellipse_count, 1);
        let a0 = core::f32::consts::PI * r0.ellipses[0].rx * r0.ellipses[0].ry;
        assert!(a0 <= MAX_ELLIPSE_AREA + 1e-4, "initial close-up area={a0}");

        // Move fast while already area-capped at close range: padded ellipse must stay <= MAX_ELLIPSE_AREA.
        let mut s1 = base_sample(1_016_000_000);
        s1.camera = Some(identity_cam(1.2, 1_016_000_000));
        s1.player_pos = Some([0.05, 0.1, 0.0]);
        let r1 = t.step(&s1);
        assert_eq!(r1.ellipse_count, 1);
        let a1 = core::f32::consts::PI * r1.ellipses[0].rx * r1.ellipses[0].ry;
        assert!(a1 <= MAX_ELLIPSE_AREA + 1e-4, "padded close-up area={a1} exceeded cap");
    }

    #[test]
    fn first_person_suspended_state_caches_same_matrix_and_clears_on_event_or_stale_cam() {
        let mut t = FocalTracker::new();
        let cam = Some(identity_cam(0.03, 1_000_000_000));
        let mut s = base_sample(1_000_000_000);
        s.camera = cam;
        s.target_pos = Some([0.0, 0.0, -4.0]);
        let r0 = t.step(&s);
        assert_eq!(r0.ellipse_count, 0);

        // Same fresh camera matrix during first-person aiming reuses cached empty snapshot.
        let cached = t.cached_if_same_frame(cam, false, false);
        assert_eq!(cached, Some(FocalState::empty(false)));

        // Event start and stale camera bypass the cache immediately.
        assert_eq!(t.cached_if_same_frame(cam, true, false), None);
        assert_eq!(t.cached_if_same_frame(cam, false, true), None);
        assert_eq!(t.cached_if_same_frame(None, false, false), None);

        // Stale camera clears cache and pose state.
        let mut stale = s;
        stale.camera = None;
        assert_eq!(t.step(&stale).ellipse_count, 0);
        assert_eq!(t.cached_if_same_frame(cam, false, false), None);
    }
}
