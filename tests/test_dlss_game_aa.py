"""While NVIDIA DLSS draws, the game's own anti-aliasing is left out (vk_draw.cpp game_aa_left_out): its weights dispatch,
the weights image cleared instead so the blend after it passes the picture through. The edge dispatch always runs. Nothing
is left out when DLSS did not draw, for any other program, with RX_VK_DLSS_GAME_AA=1, or when the weights' image is not
the one expected. The Anti-aliasing row's Off (game/mods/graphics, game_aa) leaves it out whatever draws the upscale,
and over RX_VK_DLSS_GAME_AA=1. And what "DLSS draws" means (vk_temporal.cpp dlss_drew_upscale, temporal_dlss_drawing): it drew the
game's upscale in this frame or the one or two before; DLAA before the bloom does not count.

    python -I -B tests/test_dlss_game_aa.py --cxx g++
"""
import argparse
import os
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
from srccut import block   # noqa: E402

RUN_ALL_ARGS = ["--cxx", "{cxx}"]
ROOT = Path(__file__).resolve().parents[1]

FIXTURE = r'''
#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include "gpu/vk/compat/longshot_env.h"
using VkCommandBuffer = int;
using VkImage = int;
using VkImageViewType = int;
constexpr int VK_IMAGE_VIEW_TYPE_2D = 1, VK_FORMAT_UNDEFINED = 0, VK_FORMAT_R8G8B8A8_UNORM = 37,
              VK_IMAGE_ASPECT_COLOR_BIT = 1, VK_IMAGE_LAYOUT_GENERAL = 1;
struct VkClearColorValue { float float32[4]; };
struct VkImageSubresourceRange { int aspectMask; uint32_t baseMipLevel, levelCount, baseArrayLayer, layerCount; };
struct NvnState {};
struct ImageDescriptor { int format = 0; };
struct Stage { struct { std::vector<ImageDescriptor> image_descriptors{ImageDescriptor{}}; } info; };
struct Program { uint64_t key = 0; std::vector<Stage> stages{Stage{}}; };
struct Texture { VkImage image = 7; int aspect = 1, format = VK_FORMAT_R8G8B8A8_UNORM; } weights;
enum class ViewUse { Sample, Storage };
bool drawing = true, have_texture = true;
std::vector<std::string> events;
bool temporal_dlss_drawing() { return drawing; }
struct LsSettings { int32_t game_aa = 0; } snapshot;   // (the Anti-aliasing row: 0 the game's own, 1 Off)
const LsSettings& settings_now() { return snapshot; }
uint32_t handle_of(const NvnState&, const Stage&, const ImageDescriptor&, int) { return 3; }
int image_format(int f) { return f; }
void texture_view_of(uint32_t, int, ViewUse use, int, Texture** out, uint32_t* level) {
    assert(use == ViewUse::Storage);
    if (have_texture) *out = &weights, *level = 0;
}
void end_pass(VkCommandBuffer) { events.push_back("end"); }
void full_barrier(VkCommandBuffer) { events.push_back("barrier"); }
void vkCmdClearColorImage(VkCommandBuffer, VkImage i, int layout, const VkClearColorValue* c, uint32_t n,
                          const VkImageSubresourceRange* r) {
    assert(i == 7 && layout == VK_IMAGE_LAYOUT_GENERAL && n == 1 && r->baseMipLevel == 0 && r->levelCount == 1);
    for (float v : c->float32) assert(v == 0.0f);
    events.push_back("clear");
}
void texture_written(Texture* t) { assert(t == &weights); events.push_back("written"); }
void logf(const char*, ...) {}
/* PRODUCTION */
int main(int argc, char** argv) {
    assert(argc == 2);
    const std::string mode = argv[1];
    Program edges, blend_weights, blend, other;
    edges.key = 0x26fe0c70ab9fc547ull, blend_weights.key = 0x685adb41edc19de7ull;
    blend.key = 0x6637ac1d052d22d4ull, other.key = 0x9dc98871eb7fc101ull;
    NvnState s;
    auto left = [&](const Program& p) { return game_aa_left_out(1, s, p); };
    assert(!left(blend) && !left(other) && events.empty());
    if (mode == "kept") {
        assert(!left(edges) && !left(blend_weights) && events.empty());
        snapshot.game_aa = 1;   // (the row's Off over the switch)
        assert(!left(edges) && left(blend_weights) && !events.empty());
    } else if (mode == "on") {
        drawing = false, snapshot.game_aa = 1;   // (the row's Off: whatever draws the upscale)
        assert(!left(edges) && events.empty() && left(blend_weights));
        const std::vector<std::string> off = {"end", "barrier", "clear", "barrier", "written"};
        assert(events == off);
        events.clear();
        assert(!left(blend) && !left(other) && events.empty());
        snapshot.game_aa = 0;   // (back at once)
        drawing = false;
        assert(!left(edges) && !left(blend_weights) && events.empty());   // (DLSS not drawing: the game's pass runs)
        drawing = true;
        assert(!left(edges) && events.empty());   // (the edges always: a weights dispatch not replaced reads them)
        assert(left(blend_weights));
        const std::vector<std::string> want = {"end", "barrier", "clear", "barrier", "written"};
        assert(events == want);
        events.clear();
        weights.format = 99;
        assert(!left(blend_weights) && events.empty());   // (another image: the pass runs)
        weights.format = VK_FORMAT_R8G8B8A8_UNORM, have_texture = false;
        assert(!left(blend_weights) && events.empty());
    }
    printf("PASS: %s\n", mode.c_str());
}
'''


DREW = r'''
#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstdio>
namespace ur { bool is_dlss(int mode) { return mode == 1 || mode == 2; } }
struct State { std::atomic<uint64_t> dlss_frame{0}; } state;
State& st() { return state; }
int mode_now = 2;
uint64_t frame_now = 0;
int temporal_mode() { return mode_now; }
uint64_t texture_frame_no() { return frame_now; }
/* PRODUCTION */
int main() {
    assert(!temporal_dlss_drawing());   // (never drawn, at frame 0)
    dlss_drew_upscale(state.dlss_frame, 3, false, 10);   // (FSR 3.1 drew)
    dlss_drew_upscale(state.dlss_frame, 2, true, 10);    // (DLAA before the bloom drew)
    frame_now = 10;
    assert(!temporal_dlss_drawing());
    dlss_drew_upscale(state.dlss_frame, 2, false, 10);
    for (uint64_t at = 10; at <= 12; at++) { frame_now = at; assert(temporal_dlss_drawing()); }
    frame_now = 13;
    assert(!temporal_dlss_drawing());   // (it stopped drawing: the game's pass is back)
    frame_now = 10, mode_now = 3;
    assert(!temporal_dlss_drawing());   // (the Upscaler changed)
    mode_now = 1;
    assert(temporal_dlss_drawing());
    printf("PASS: what DLSS drawing means\n");
}
'''


def the_row():
    """The Anti-aliasing row: its values as the renderer reads them, shown whatever the Upscaler, kept by a preset."""
    sys.path.insert(0, str(ROOT / "scripts"))
    from devtools import mod_manifest
    rows = {row["id"]: row for row in mod_manifest.read(ROOT / "game" / "mods" / "graphics")["settings"]}
    row = rows.get("game_aa")
    if row is None:
        raise SystemExit("RED: the menu has no Anti-aliasing row (game_aa)")
    assert row["label"] == "Anti-aliasing" and row["options"] == ["Game's own", "Off"], row
    assert row.get("default", 0) == 0 and row["presetExempt"] and "shownIf" not in row and not row.get("restart"), row
    import json
    # (a DLSS saved that cannot run here leaves the game's pass running: its line must not say both choices look the same)
    assert all("status.dlssWhy == 0" in rule["when"] for rule in row["hintWhen"]), row["hintWhen"]
    for path in sorted((ROOT / "game" / "mods" / "menu" / "strings").glob("*.json")):
        words = json.loads(path.read_text(encoding="utf-8"))
        # (the help sends the player to the Upscaler row: by the name the row has in that language)
        assert words["Upscaler"] in words.get(row["help"], ""), (path.stem, words.get(row["help"]))


def main():
    the_row()
    parser = argparse.ArgumentParser()
    parser.add_argument("--cxx", default="g++")
    args = parser.parse_args()
    draw = (ROOT / "gpu" / "vk" / "vk_draw.cpp").read_text(encoding="utf-8")
    if "static bool game_aa_left_out(" not in draw:
        raise SystemExit("RED: vk_draw.cpp runs the game's anti-aliasing under DLSS (no game_aa_left_out)")
    if "if (game_aa_left_out(cmd, s, *cp)) return;" not in draw:
        raise SystemExit("RED: the compute dispatch does not ask game_aa_left_out")
    with tempfile.TemporaryDirectory(prefix="dlss-game-aa-") as folder:
        cpp, exe = Path(folder) / "test.cpp", Path(folder) / "test.exe"
        cpp.write_text(FIXTURE.replace("/* PRODUCTION */", block(draw, "static bool game_aa_left_out(")), encoding="utf-8")
        subprocess.run([args.cxx, "-std=c++20", "-UNDEBUG", "-I" + str(ROOT), str(cpp), "-o", str(exe)], check=True)
        for mode, value in (("on", None), ("on", "0"), ("kept", "1")):
            env = {k: v for k, v in os.environ.items() if k != "RX_VK_DLSS_GAME_AA"}
            if value is not None:
                env["RX_VK_DLSS_GAME_AA"] = value
            subprocess.run([str(exe), mode], env=env, check=True)
    temporal = (ROOT / "gpu" / "vk" / "vk_temporal.cpp").read_text(encoding="utf-8")
    if "dlss_drew_upscale(s.dlss_frame, mode, pre, now);" not in temporal:
        raise SystemExit("RED: draw_engine does not note DLSS's draws")
    with tempfile.TemporaryDirectory(prefix="dlss-drew-") as folder:
        cpp, exe = Path(folder) / "test.cpp", Path(folder) / "test.exe"
        cut = block(temporal, "void dlss_drew_upscale(") + "\n" + block(temporal, "bool temporal_dlss_drawing()")
        cpp.write_text(DREW.replace("/* PRODUCTION */", cut), encoding="utf-8")
        subprocess.run([args.cxx, "-std=c++20", "-UNDEBUG", str(cpp), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
    print("PASS: the game's anti-aliasing is left out under DLSS, and only then")


if __name__ == "__main__":
    main()
