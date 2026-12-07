"""NVIDIA Reflex's sleep mode with frame generation (gpu/vk/vk_reflex.cpp decide_mode, wanted_mode and apply_mode, cut from
the source with tests/srccut.py and compiled with stand-ins):
- while the renderer's frame generation runs (its own, AMD FSR 3.1's or NGX's DLSS-G) Reflex is at least On, the row Off
  included, as NVIDIA Streamline keeps it for its DLSS-G; without frame generation the row decides; RX_VK_REFLEX over both;
- the decision reads the Reflex row as its owner published it (reflex_row), not the settings, and is published for the
  other threads' hooks (wanted_mode); the row's hint bit (fg_holds) is set only where frame generation holds the row's Off,
  not under RX_VK_REFLEX, and shows (reflex_fg_holds_on) only once the driver took On on the current swapchain;
- a mode the driver refuses is not taken as set: the next frame asks again, and a success then sets it.
Run with: python -I tests/test_reflex_fg_mode.py [--cxx clang++]"""
import argparse
import os
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (python -I leaves the check's own folder off the path)
from srccut import block  # noqa: E402

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

p = argparse.ArgumentParser(description=__doc__)
p.add_argument('--source', type=Path, default=Path(__file__).resolve().parents[1])
p.add_argument('--cxx', default='clang++')
a = p.parse_args()
path = a.source / 'gpu/vk/vk_reflex.cpp'
source = path.read_text(encoding='utf-8')
where = str(path)

PROGRAM = r'''
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
// (stand-ins: the settings, frame generation, Vulkan's sleep mode call and the log)
std::atomic<int> reflex_row{0};   // (the row as its owner published it)
static bool fg = false;
bool framegen_on() { return fg; }
typedef int VkResult;
enum { VK_SUCCESS = 0, VK_ERROR_UNKNOWN = -13 };
enum { VK_STRUCTURE_TYPE_LATENCY_SLEEP_MODE_INFO_NV = 1 };
struct VkLatencySleepModeInfoNV { int sType; const void* pNext = nullptr; int lowLatencyMode = 0, lowLatencyBoost = 0; uint32_t minimumIntervalUs = 0; };
static VkResult next_result = VK_SUCCESS;
static int calls = 0, driver_mode = -1;
VkResult set_mode_stub(int, int, const VkLatencySleepModeInfoNV* m) {
    calls++;
    if (next_result == VK_SUCCESS) driver_mode = m->lowLatencyMode ? (m->lowLatencyBoost ? 2 : 1) : 0;
    return next_result;
}
struct { int device = 1; } dev;
static std::string g_log;
void logf(const char* fmt, ...) { g_log += fmt; g_log += '\n'; }
struct Reflex { bool ready = true; int swapchain = 1; int mode = -1; int refused = -1; uint32_t interval_us = 0; VkResult (*set_mode)(int, int, const VkLatencySleepModeInfoNV*) = set_mode_stub; };
Reflex& rx() { static Reflex r; return r; }
std::atomic<int> mode_now{-1};
std::atomic<bool> fg_holds{false};
std::atomic<int> mode_taken{-1};
''' + block(source, 'int decide_mode() {', where=where) + '\n' + block(source, 'int wanted_mode() {', where=where) + '\n' + \
    block(source, 'void apply_mode(uint32_t minimum) {', where=where) + '\n' + \
    block(source, 'bool reflex_fg_holds_on() {', where=where) + r'''
int main(int argc, char**) {
    const bool env_off = argc > 1;   // (run with RX_VK_REFLEX=0 in the environment)
    int bad = 0;
    if (wanted_mode() != 0) std::puts("FAIL: a mode before the first decision"), bad = 1;
    for (int row = 0; row <= 2; row++)
        for (int f = 0; f <= 1; f++) {
            reflex_row = row, fg = f;
            const int want = env_off ? 0 : f ? std::max(1, row) : row;
            const int got = decide_mode();
            reflex_row = 2, fg = false;   // (the settings change after it: the hooks still read the decision)
            if (got != want || wanted_mode() != want) {
                std::printf("FAIL: row %d, frame generation %s%s: mode %d (published %d), wanted %d\n", row, f ? "on" : "off",
                            env_off ? ", RX_VK_REFLEX=0" : "", got, wanted_mode(), want);
                bad = 1;
            }
            const bool holds = !env_off && f && row == 0;
            if (fg_holds.load() != holds) {
                std::printf("FAIL: row %d, frame generation %s%s: the hint's bit %d, wanted %d\n", row, f ? "on" : "off",
                            env_off ? ", RX_VK_REFLEX=0" : "", (int)fg_holds.load(), (int)holds);
                bad = 1;
            }
        }
    if (!env_off) {   // (a refused mode: asked again at the next frame, set once the driver takes it)
        reflex_row = 0, fg = false;
        decide_mode();
        apply_mode(0);
        reflex_row = 0, fg = true;
        decide_mode();
        next_result = VK_ERROR_UNKNOWN;
        apply_mode(0);
        if (rx().mode != 0) std::puts("FAIL: a refused mode was taken as set"), bad = 1;
        if (reflex_fg_holds_on()) std::puts("FAIL: the hint says On while the driver refused it"), bad = 1;
        const int before = calls;
        apply_mode(0);
        if (calls != before + 1) std::puts("FAIL: a refused mode was not asked for again at the next frame"), bad = 1;
        next_result = VK_SUCCESS;
        apply_mode(0);
        if (rx().mode != 1 || driver_mode != 1) std::puts("FAIL: the retry's success did not set the mode"), bad = 1;
        if (!reflex_fg_holds_on()) std::puts("FAIL: the hint does not say On once the driver took it"), bad = 1;
        const int after = calls;
        apply_mode(0);
        if (calls != after) std::puts("FAIL: a set mode was asked for again"), bad = 1;
    }
    if (!bad) std::printf("PASS: Reflex's mode with frame generation%s\n", env_off ? " (RX_VK_REFLEX=0 over it)" : ", a refused mode asked again");
    return bad;
}
'''

with tempfile.TemporaryDirectory() as tmp:
    src = Path(tmp) / 'reflex_fg.cpp'
    exe = Path(tmp) / ('reflex_fg' + ('.exe' if os.name == 'nt' else ''))
    src.write_text(PROGRAM, encoding='utf-8')
    subprocess.run([a.cxx, '-std=c++20', '-Wall', '-Wextra', '-Werror', '-Wno-format-security', '-D_CRT_SECURE_NO_WARNINGS',
                    str(src), '-o', str(exe)], check=True)
    env = {k: v for k, v in os.environ.items() if k != 'RX_VK_REFLEX'}
    r1 = subprocess.run([str(exe)], env=env)
    r2 = subprocess.run([str(exe), 'env-off'], env={**env, 'RX_VK_REFLEX': '0'})
    raise SystemExit(r1.returncode or r2.returncode)
