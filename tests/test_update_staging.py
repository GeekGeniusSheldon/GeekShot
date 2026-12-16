"""Buffer updates on MoltenVK (reports/2026-11-14-copy-race.md). No game or GPU required.

MoltenVK (1.4.2, its newest release) stages vkCmdUpdateBuffer's bytes in a temporary MTLBuffer of the command pool when it encodes,
and every direct draw whose pipeline reads the draw index zeroes the first word of the temporary MTLBuffer its own draw-index word
lies in, not that word (MVKCmdDraw.mm:212 and :495; fixed upstream after the release in bc0d5bf733). CR-01 measured it: every
update so placed lost its first word, as 0, before the GPU copied it; copies from memory the renderer owns never did. So the
renderer records its buffer updates through cmd_update_buffer (vk_draw.cpp): on MoltenVK a copy from the recording's stream,
elsewhere vkCmdUpdateBuffer as before.

Runs tests/update_staging_test.cpp, which cuts cmd_update_buffer out of vk_draw.cpp (its gate, dev.policy.update_via_stream,
modelled as MoltenVK's driver id): on MoltenVK every update is one copy from the stream, 16-aligned, in order, in the recording's
command buffer, the bytes as they were at the call; elsewhere vkCmdUpdateBuffer with the caller's bytes; without room, outside the
recording's command buffer or with no recording, vkCmdUpdateBuffer, logged and counted.

python -I -B tests/test_update_staging.py --headers <Vulkan-Headers/include> [--cxx c++]
"""
import argparse
import subprocess
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cxx", "{cxx}", "--headers", "{vulkan_headers}"]

ROOT = Path(__file__).resolve().parents[1]
VK = ROOT / "gpu" / "vk"


def function(source, start, what):
    """A function from start to its closing brace at the start of a line"""
    at = source.find(start)
    if at < 0:
        raise SystemExit("%s is missing" % what)
    body = source[at:]
    return body[:body.index("\n}\n") + 3]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="c++")
    parser.add_argument("--headers", type=Path, required=True)
    args = parser.parse_args()

    draw = (VK / "vk_draw.cpp").read_text(encoding="utf-8")
    cut = function(draw, "std::atomic<int64_t> st_update_unstaged{0};", "cmd_update_buffer (vk_draw.cpp)")

    fixture = (ROOT / "tests" / "update_staging_test.cpp").read_text(encoding="utf-8")
    if "/* CUT_CMD_UPDATE_BUFFER */" not in fixture:
        raise SystemExit("update_staging_test.cpp: no CUT_CMD_UPDATE_BUFFER")
    with tempfile.TemporaryDirectory(prefix="update-staging-") as temp:
        cpp = Path(temp) / "update_staging_test.cpp"
        exe = Path(temp) / "update_staging_test"
        cpp.write_text(fixture.replace("/* CUT_CMD_UPDATE_BUFFER */", cut), encoding="utf-8")
        subprocess.run([args.cxx, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", "-I" + str(args.headers), str(cpp), "-o", str(exe)],
                       check=True)
        r = subprocess.run([str(exe)], text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=60)
        print(r.stdout, end="")
        if r.returncode or "ALL PASS" not in r.stdout:
            raise SystemExit("update_staging_test failed (exit %d)" % r.returncode)


if __name__ == "__main__":
    main()
