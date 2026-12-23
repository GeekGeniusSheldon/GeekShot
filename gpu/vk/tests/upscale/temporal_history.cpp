// The temporal upscalers' history decisions (vk_temporal.cpp draw_engine, vk_fsr3_inputs.cpp prepare: cut) and their
// reset sinks (DLSS, FSR 4, XeSS, FSR 3.1) with the real dlss_math.h: age, non-finite or overflowing matrices, size and
// format changes, DLAA moving place, and a camera cut (temporal_camera_cut; RX_VK_DLSS_CUT=0 keeps the history).
#include "check.h"
#include "source_text.h"
#include "gpu/vk/dlss_math.h"
#include "std_all.h"
#include <limits>
#include <tuple>
namespace dlss_math = mkwvk::dlss_math;
struct State {
  uint64_t last_frame = 99, moved = 0;
  int last_format = 122;
  bool last_rgba = false;
  float last_vp[16]{}, last_jitter[2]{};
  struct { unsigned width = 1920, height = 1080; } frame;
};
struct Camera { float current[16]{}; };
struct Decision { bool reset, motion, vrs_reset = false; };
// (the game's projection: 45 degrees high, 16:9, near 0.1, far 1000)
float game_projection[16] = {2.41421f / (16.0f / 9.0f), 0, 0, 0, 0, 2.41421f, 0, 0, 0, 0, -1000.1f / 999.9f, -200.0f / 999.9f, 0, 0, -1, 0};
bool cut_switch = true;   // (RX_VK_DLSS_CUT)
bool temporal_camera_cut(const float reproject[16], const float projection[16]) { return cut_switch && dlss_math::camera_cut(reproject, projection); }
enum Engine { DLSS, FSR4, XESS };
Decision temporal(State& s, const Camera& cam, uint64_t now, Engine engine) {
  const uint64_t last = s.last_frame, moved = s.moved;
  const float* projection = game_projection;
#include "cut/th_chain_decision.inc"
  (void)show_motion, (void)moved, (void)projection;   // (a mutant may leave them unused)
  struct { bool reset; } f{};
#include "cut/th_chain_sink.inc"
  struct { unsigned InReset; } ep{};
  struct { bool reset; } d{};
  struct { unsigned resetHistory; } p{};
#include "cut/th_dlss_sink.inc"
#include "cut/th_fsr4_sink.inc"
#include "cut/th_xess_sink.inc"
  return {engine == FSR4 ? d.reset : engine == XESS ? p.resetHistory != 0 : ep.InReset != 0, motion};
}
Decision dlss(State& s, const Camera& cam, uint64_t now = 100) { return temporal(s, cam, now, DLSS); }
Decision fsr4(State& s, const Camera& cam, uint64_t now = 100) { return temporal(s, cam, now, FSR4); }
Decision xess(State& s, const Camera& cam, uint64_t now = 100) { return temporal(s, cam, now, XESS); }
Decision fsr_format(State& s, const Camera& cam, uint64_t now = 100, int format = 122, bool rgba_scene = false) {
  struct { int format; } input{format};
  auto* in = &input;
  const unsigned rw = 1920, rh = 1080;
  const float* projection = game_projection;
#include "cut/th_fsr_decision.inc"
  (void)projection;
  struct { bool reset; } f{};
#include "cut/th_fsr_sink.inc"
  return {f.reset, motion, vrs_reset};
}
Decision fsr(State& s, const Camera& cam, uint64_t now = 100) { return fsr_format(s, cam, now); }
void identity(float* p) { for (int i = 0; i < 16; ++i) p[i] = i % 5 == 0 ? 1.0f : 0.0f; }
// The game's view-projection (row major): its projection after a view of yaw from (x, 0, z)
void game_camera(float yaw, float x, float z, float* out) {
  const float c = std::cos(yaw), s = std::sin(yaw);
  const float v[16] = {c, 0, -s, -(c * x - s * z), 0, 1, 0, 0, s, 0, c, -(s * x + c * z), 0, 0, 0, 1};
  for (int r = 0; r < 4; r++)
    for (int k = 0; k < 4; k++) {
      float sum = 0;
      for (int i = 0; i < 4; i++) sum += game_projection[r * 4 + i] * v[i * 4 + k];
      out[r * 4 + k] = sum;
    }
}
void policies(State& s, const Camera& camera, bool reset, uint64_t now = 100) {
  for (auto call : {dlss, fsr4, xess, fsr}) {
    const Decision d = call(s, camera, now);
    REQUIRE(d.reset == reset);
    REQUIRE(d.motion == !reset);
  }
}

TEST_CASE("history: age, invalid matrices, size, format, DLAA's place and camera cuts") {
  State s;
  Camera camera;
  float current[16], previous[16], out[16];
  identity(s.last_vp), identity(camera.current);
  policies(s, camera, false);
  s.last_frame = 0, policies(s, camera, true);
  s.last_frame = 98, policies(s, camera, false);
  s.last_frame = 97, policies(s, camera, true);
  s.last_frame = 99, s.frame.width = 1720;
  CHECK(fsr(s, camera).reset);
  s.frame.width = 1920, s.frame.height = 720;
  CHECK(fsr(s, camera).reset);
  s.frame.height = 1080;
  memset(camera.current, 0, sizeof camera.current);
  policies(s, camera, true);   // (a singular current)
  for (float bad : {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity()}) {
    for (int i = 0; i < 16; ++i) {
      identity(camera.current), camera.current[i] = bad;
      CHECK_FALSE(dlss_math::reprojection(camera.current, s.last_vp, out));
      policies(s, camera, true);
      identity(camera.current), identity(s.last_vp), s.last_vp[i] = bad;
      CHECK_FALSE(dlss_math::reprojection(camera.current, s.last_vp, out));
      policies(s, camera, true);
    }
    identity(s.last_vp);
  }
  identity(camera.current), camera.current[0] = std::numeric_limits<float>::quiet_NaN();   // (recovers after a valid pair)
  policies(s, camera, true);
  memcpy(s.last_vp, camera.current, sizeof s.last_vp);
  identity(camera.current), policies(s, camera, true);
  memcpy(s.last_vp, camera.current, sizeof s.last_vp), policies(s, camera, false);
  for (float sign : {-1.0f, 1.0f}) {
    identity(current), identity(previous);
    current[0] = 1e-10f, previous[0] = sign * std::numeric_limits<float>::max();
    CHECK_FALSE(dlss_math::reprojection(current, previous, out));
    memcpy(camera.current, current, sizeof current), memcpy(s.last_vp, previous, sizeof previous);
    policies(s, camera, true);
    current[0] = 1.0f;
    CHECK(dlss_math::reprojection(current, previous, out));
    CHECK((std::isfinite(out[0]) && out[0] == previous[0]));
  }
  for (float aspect : {16.0f / 9.0f, 3440.0f / 1440.0f, 32.0f / 9.0f})   // (a moving perspective camera keeps its motion)
    for (int frame = 1; frame <= 100; ++frame) {
      identity(camera.current);
      camera.current[0] = 1.3f / aspect, camera.current[5] = 1.3f, camera.current[10] = -1.01f, camera.current[11] = -0.2f;
      camera.current[14] = -1.0f, camera.current[15] = 0.0f;
      memcpy(s.last_vp, camera.current, sizeof s.last_vp);
      s.last_vp[3] = (float)frame * 0.01f;
      policies(s, camera, false);
      REQUIRE(dlss_math::reprojection(camera.current, s.last_vp, out));
      for (float v : out) REQUIRE(std::isfinite(v));
    }
  identity(s.last_vp), identity(camera.current);   // (DLAA moving place: history restarts, the motion stays unless after a gap)
  s.last_frame = 0;
  for (uint64_t moved : {99, 98, 97, 0}) {
    s.moved = moved;
    for (auto call : {dlss, fsr4, xess}) {
      const Decision d = call(s, camera, 100);
      CHECK(d.reset);
      CHECK(d.motion == (moved >= 98));
    }
  }
  s.moved = 0, s.last_frame = 99;
  identity(s.last_vp), identity(camera.current);
  CHECK(fsr_format(s, camera, 100, 97, true).reset);
  s.last_format = 97, s.last_rgba = true;
  CHECK_FALSE(fsr_format(s, camera, 100, 97, true).reset);
  CHECK(fsr_format(s, camera, 100, 97, false).reset);
  s.last_format = 122, s.last_rgba = false;
  const float turned = 0.3f + 0.5236f, back = 0.3f + 3.1416f;
  for (const auto& [yaw, x, z, cut, why] :
       {std::tuple{0.3f, 1.0f, 2.0f, false, "the same camera"}, std::tuple{turned, 1.0f, 2.0f, false, "a 30-degree turn"},
        std::tuple{0.3f, 0.94f, 1.81f, false, "a run of 0.2 forward"}, std::tuple{back, 1.0f, 2.0f, true, "the reverse shot"},
        std::tuple{-1.2f, 31.0f, -10.0f, true, "another place"}}) {
    game_camera(0.3f, 1.0f, 2.0f, s.last_vp);
    game_camera(yaw, x, z, camera.current);
    for (bool on : {true, false}) {
      INFO(why, on ? "" : " (RX_VK_DLSS_CUT=0)");
      cut_switch = on;
      policies(s, camera, cut && on);
    }
    cut_switch = true;
  }
}

TEST_CASE("fsr3 vrs_reset preserves adaptive history across resize alone and resets on camera cut or gap") {
  State s;
  Camera camera;
  game_camera(0.3f, 1.0f, 2.0f, s.last_vp);
  game_camera(0.3f, 1.0f, 2.0f, camera.current);
  s.last_frame = 99;
  s.frame.width = 1720, s.frame.height = 968;
  const Decision resize_ok = fsr(s, camera, 100);
  CHECK(resize_ok.reset);
  CHECK_FALSE(resize_ok.motion);
  CHECK_FALSE(resize_ok.vrs_reset);

  // Resize + camera cut must still reset adaptive VRS history.
  game_camera(0.3f + 3.1416f, 1.0f, 2.0f, camera.current);
  const Decision resize_cut = fsr(s, camera, 100);
  CHECK(resize_cut.reset);
  CHECK_FALSE(resize_cut.motion);
  CHECK(resize_cut.vrs_reset);

  // Non-resize camera cut resets adaptive VRS history.
  s.frame.width = 1920, s.frame.height = 1080;
  const Decision cut_only = fsr(s, camera, 100);
  CHECK(cut_only.vrs_reset);

  // Gap > 2 frames resets adaptive VRS history.
  game_camera(0.3f, 1.0f, 2.0f, camera.current);
  s.last_frame = 97;
  CHECK(fsr(s, camera, 100).vrs_reset);

  // Format change resets adaptive VRS history.
  s.last_frame = 99;
  CHECK(fsr_format(s, camera, 100, 97, true).vrs_reset);
}
