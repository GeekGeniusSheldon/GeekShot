"""The performance foliage path must keep the scene's impostor fade/reset choice."""
import argparse
import os
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from sitecheck import callback, engine_fn, run, site  # noqa: E402

RUN_ALL_ARGS = ["--cc", "{cc}"]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default=os.environ.get("CC") or "cc")
    args = parser.parse_args()
    flags = site("foliage.impostorFlags", "f_80587c80", "after", 0x390)
    fn = engine_fn(flags)
    fixture = """
#include <stdint.h>
#define A64_NOESC
typedef struct { uint64_t x[31]; } Ctx;
""" + callback("int " + fn + "(") + """
int main(void) {
    const uint32_t skip_fade = 1u << 16;
    const uint32_t quality_bit = 1u << 12;
    for (unsigned bit = 0; bit < 32; ++bit) {
        for (unsigned reset = 0; reset < 2; ++reset) {
            uint32_t scene = (1u << bit) | quality_bit;
            scene = reset ? scene | skip_fade : scene & ~skip_fade;
            Ctx c = {0};
            c.x[8] = scene;
            const uint32_t alternate = (scene ^ 0xa5a5a5a5u) & ~quality_bit;
            c.x[9] = alternate | skip_fade;
            CALLBACK(&c);
            const uint32_t expected = (alternate & ~skip_fade) | (scene & skip_fade);
            if (c.x[8] != scene || c.x[9] != expected) return 1;
        }
    }
    return 0;
}
""".replace("CALLBACK", fn)
    run(args.cc, fixture)
    print("PASS: foliage retains explicit resets and blends ordinary view changes")


if __name__ == "__main__":
    main()
