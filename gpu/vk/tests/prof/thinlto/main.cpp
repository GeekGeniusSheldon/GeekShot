// The profiler's and the recorder's thread_locals (cut from vk_internal.h, vk_recorder.h) across three translation units,
// natively and with ThinLTO (thinlto_tls_thin, Clang + LLD): one arena and profiler a thread, the same from either unit,
// another on another thread, and the real Arena's destructor running a thread's queued Enc packets at its exit.
#include "state.h"
#include <thread>
namespace mkwvk {
void logf(const char*, ...) {}
}
std::atomic<int> calls{0};
void record(int value) { calls.store(calls.load() * 10 + value); }
int main() {
    prof_full.store(1);
    rec::set_mode(rec::DEFER);
    EXPECT(prof_t.rng == 0 && prof_t.open == 0 && prof_t.k == 0 && prof_t.exact == 0);
    const Owner owner = from_a(), other = from_b();
    EXPECT(owner.arena == other.arena && owner.profiler == other.profiler);
    EXPECT(owner.profiler == &prof_t && prof_t.exact == 20 && prof_t.open == 0);
    EXPECT(owner.arena->tail == &owner.arena->head);
    queue_a(1), queue_b(2);
    EXPECT(calls.load() == 0 && owner.arena->packets == 2);
    drain_b();
    EXPECT(calls.load() == 12 && owner.arena->head == nullptr);
    EXPECT(owner.arena->tail == &owner.arena->head && owner.arena->used == 0);
    std::thread worker([owner] {
        EXPECT(prof_t.rng == 0 && prof_t.open == 0 && prof_t.k == 0 && prof_t.exact == 0);
        const Owner mine = from_a(), again = from_b();
        EXPECT(mine.arena == again.arena && mine.profiler == again.profiler);
        EXPECT(mine.arena != owner.arena && mine.profiler != owner.profiler);
        EXPECT(prof_t.exact == 20 && prof_t.open == 0 && mine.arena->tail == &mine.arena->head);
        queue_a(3), queue_b(4);
        EXPECT(calls.load() == 12 && mine.arena->head && mine.arena->packets == 2);   // (no drain: the Arena's destructor runs them)
    });
    worker.join();
    EXPECT(calls.load() == 1234);
    EXPECT(prof_t.exact == 20 && prof_t.open == 0 && owner.arena->head == nullptr);
    EXPECT(owner.arena->tail == &owner.arena->head && owner.arena->packets == 2);
    return 0;
}
