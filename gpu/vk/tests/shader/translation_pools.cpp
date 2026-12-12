// A stage's translation (vk_shader.cpp Pools, spare_pools, Translation: cut, over Eden's real ObjectPool) reuses its
// thread's emptied pools and commits no 68 MB of IR::Blocks; a pool whose squash is refused at the translation's end
// (an allocation refused in translate_into's NewNothrow scope, #2604, #2602) is freed, the outcome kept. A process a case.

#include "self_run.h"
#include "std_all.h"
#include <new>
#include <stdexcept>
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

#include "cut/translation_pools.inc"
};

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
    return failed ? 1 : 0;
}

static int whole() {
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
    return failed ? 1 : 0;
}

static int run_case(const char* name) {
  const std::string c = name;
  if (c == "whole") return whole();
  const size_t sp = c.find(' ');
  return refused(c.substr(0, sp).c_str(), sp != std::string::npos);
}
TEST_CASE("translation pools: reused, bounded, and freed when their squash is refused") {
  for (const char* c : {"whole", "flow", "blocks", "insts", "flow unwinding", "blocks unwinding", "insts unwinding"}) {
    const SelfRun r = run_self(c);
    CHECK_MESSAGE(r.status == 0, c, ": ", r.out);
  }
}
LS_SELF_MAIN(run_case)
