"""A stage's translation reuses its thread's emptied pools and commits no 68 MB of IR::Blocks (gpu/vk/vk_shader.cpp; no game/GPU).

Pools, spare_pools, kSparePoolBytes and Translation are cut out of vk_shader.cpp and compiled with Eden's real ObjectPool and stand-ins
for the IR types (an IR::Block of its real ~8 KB). The default chunk of 8192 Blocks was 68 MB committed for every stage,
and fresh pages for each one cost 20-30% of the translation's time.

refused (#2604, #2602): a translation ends inside translate_into's NewNothrow scope (vk_shader.cpp), where the renderer's
new_handler throws std::bad_alloc at once when an allocation is refused (vk_main.cpp new_refused). Its pools are emptied for
the thread's next translation in ~Translation, and a pool that outgrew its first chunk is squashed into one chunk of its whole
size there (Eden's ObjectPool::ReleaseContents): an allocation. Refused in that destructor (noexcept), the std::bad_alloc
ended the game with "libc++abi: terminating due to uncaught exception of type std::bad_alloc" and no crash record, during the
shader preparation. Now a refused squash frees those pools instead of keeping them: the translation ends, the program's own
outcome (translated, or "not translated" for an exception already on its way) stands. For each of the three pools (the
Flow::Blocks, the IR::Blocks, the Insts) a fresh stage outgrows that pool's first chunk alone, then every allocation of 4 KB
or more is refused while it ends: a normal end, and one while another exception is on its way out. Each in a process of its
own (a terminate is that process's end), each checking that its squash was refused.

python -I -B tests/test_translation_pools.py [--cxx clang++]
"""
import argparse
import subprocess
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]
VK = ROOT / "gpu/vk"


def cut(text, start, end):
    """from the line that starts with `start` to the end of the first `end` after it"""
    i = text.index("\n" + start) + 1
    return text[i:text.index(end, i) + len(end)]


FIXTURE = r'''
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <new>
#include <thread>
#include <vector>
#include "shader_recompiler/object_pool.h"

static size_t largest_new = 0, big_news = 0;
static bool refusing = false;   // (as new_refused in a NewNothrow scope: an allocation malloc refuses throws at once)
static int refusals = 0;
void* operator new(size_t n) {
    if (refusing && n >= 4096) {
        refusals++;
        throw std::bad_alloc();
    }
    largest_new = n > largest_new ? n : largest_new;
    big_news += n >= 65536;
    if (void* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void* operator new[](size_t n) { return operator new(n); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, size_t) noexcept { std::free(p); }
void operator delete[](void* p, size_t) noexcept { std::free(p); }

static int live = 0;
namespace Shader {
namespace IR {
struct Inst { char bytes[120]; Inst() { live++; } ~Inst() { live--; } };
struct Block {
    char bytes[8288];
    std::vector<Inst*> insts;
    Block() { live++; }
    ~Block() { live--; }
    std::vector<Inst*>& Instructions() { return insts; }
    const std::vector<Inst*>& Instructions() const { return insts; }
};
struct Program { std::vector<Block*> blocks; };
}
namespace Maxwell::Flow {
struct Block { char bytes[112]; Block() { live++; } ~Block() { live--; } };
}
}

#include POOLS

static int failed = 0;
static void check(bool ok, const char* what) {
    if (!ok) failed++, std::fprintf(stderr, "FAIL: %s\n", what);
}
static void fill(Translation& t, int n) {
    for (int i = 0; i < n; i++) {
        auto* block = t.pools->blocks.Create();
        block->insts.push_back(t.pools->insts.Create());
        t.program.blocks.push_back(block);
        (void)t.pools->flow_blocks.Create();
    }
}

#include <cstring>
#include <stdexcept>

// (a stage whose one pool outgrew its first chunk ends with allocations refused: what translate_into's catch sees)
static int refused(const char* pool, bool unwinding) {
    bool outcome_kept = !unwinding;   // (compared in the catch: e.what() dies with the exception)
    try {
        Translation t;
        if (!std::strcmp(pool, "flow"))
            for (int i = 0; i < 40; i++) (void)t.pools->flow_blocks.Create();   // (its first chunk: 32)
        else if (!std::strcmp(pool, "blocks"))
            for (int i = 0; i < 40; i++) t.program.blocks.push_back(t.pools->blocks.Create());   // (32)
        else
            for (int i = 0; i < 8200; i++) (void)t.pools->insts.Create();   // (8192)
        refusing = true;
        if (unwinding) throw std::runtime_error("not implemented");   // (Eden's NotImplementedException is a std::exception)
    } catch (const std::exception& e) {
        outcome_kept = unwinding && !std::strcmp(e.what(), "not implemented");
    }
    refusing = false;
    check(refusals > 0, "no allocation was refused at the translation's end: the case tests nothing");
    check(outcome_kept, "the translation's own outcome is lost");
    check(live == 0, "a translation ended with allocations refused leaves its IR alive");
    check(spare_pools().empty(), "the pools of a refused squash are kept for the next translation");
    Translation next;
    fill(next, 40);
    if (failed) return 1;
    std::printf("translation pools, %s refused at its end%s: ok\n", pool, unwinding ? " while unwinding" : "");
    return 0;
}

int main(int argc, char** argv) {
    if (argc > 2 && !std::strcmp(argv[1], "refused")) return refused(argv[2], argc > 3);
    Pools* first = nullptr;
    {
        largest_new = 0;
        Translation t;
        first = t.pools.get();
        fill(t, 100);
        check(largest_new <= (size_t)4 << 20, "a stage's pools commit more than 4 MB at once");
    }
    check(live == 0, "a finished translation's IR outlives it");
    {
        big_news = 0;
        Translation vs;
        fill(vs, 100);
        check(vs.pools.get() == first, "the next translation on the thread takes fresh pools");
        check(big_news == 0, "a reused pool allocates again for what it held before");
        Translation fs;
        check(fs.pools.get() != vs.pools.get(), "two translations alive at once share pools");
        fill(fs, 10);
    }
    check(live == 0, "a finished translation's IR outlives it");
    check(spare_pools().size() == 2, "the thread does not keep the pools of both finished translations");
    std::thread([&] {
        Translation t;
        check(t.pools.get() != first, "another thread takes this thread's pools");
        fill(t, 10);
    }).join();
    check(live == 0, "a finished translation's IR outlives it");
    {
        Translation big;
        check(big.pools.get() == first, "the thread's spare pools are not reused");
        fill(big, 1100);
    }
    check(live == 0, "a finished translation's IR outlives it");
    check(spare_pools().size() == 1, "a translation over the size limit keeps its pools");
    check(spare_pools().capacity() >= 3, "the spare list can grow in a destructor");
    if (failed) return 1;
    std::puts("translation pools: ok");
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="clang++")
    args = parser.parse_args()
    shader = (VK / "vk_shader.cpp").read_text(encoding="utf-8")
    pools = cut(shader, "struct Pools {", "\n};\n") + cut(shader, "std::vector<std::unique_ptr<Pools>>& spare_pools() {", "\n}\n") + \
        cut(shader, "constexpr size_t kSparePoolBytes", ";\n") + cut(shader, "struct Translation {", "\n};\n")
    with tempfile.TemporaryDirectory(prefix="translation-pools-") as tmp:
        tmp = Path(tmp)
        (tmp / "pools.inc").write_text(pools, encoding="utf-8")
        (tmp / "fixture.cpp").write_text(FIXTURE, encoding="utf-8")
        exe = tmp / "translation-pools.exe"
        subprocess.run([args.cxx, "-std=c++20", "-O1", "-pthread", "-I", str(VK / "eden"), '-DPOOLS="pools.inc"', "-I", str(tmp),
                        str(tmp / "fixture.cpp"), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True, timeout=60)
        for pool in ("flow", "blocks", "insts"):
            for end in ([], ["unwinding"]):
                done = subprocess.run([str(exe), "refused", pool] + end, capture_output=True, text=True, timeout=60)
                print(done.stdout, end="")
                if done.returncode:
                    raise SystemExit("FAIL: a translation whose %s pool can't be squashed at its end%s (an allocation refused "
                                     "inside translate_into's NewNothrow scope) ends the process (exit %d): %s"
                                     % (pool, " while unwinding" if end else "", done.returncode,
                                        done.stderr.strip() or "no message"))


if __name__ == "__main__":
    main()
