// (thinlto_tls: the profiler's scopes and the recorder's core, cut, as every translation unit of the check sees them)
#pragma once
#include <cstdio>
#include <cstdlib>
#include "cut/tls_rec_includes.inc"
#include "longshot_env.h"
#include "vk_new.h"
namespace mkwvk {
void logf(const char*, ...);
inline std::atomic<int64_t> clock_ticks{0}, prof_ns[2]{};
inline int64_t prof_now() { return clock_ticks.fetch_add(10); }
#include "cut/tls_prof_scopes.inc"
}
#include "cut/tls_rec_core.inc"
} // namespace mkwvk::rec
using namespace mkwvk;
struct Owner { rec::Arena* arena; ProfThread* profiler; };
inline rec::Arena& arena() { return rec::t_arena(); }
Owner from_a();
Owner from_b();
void queue_a(int);
void queue_b(int);
void drain_b();
void record(int);
#define EXPECT(x) do { if (!(x)) { std::fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); std::exit(1); } } while (0)
