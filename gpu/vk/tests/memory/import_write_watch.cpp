// import_pool's commit (vk_memory.cpp, cut) on Windows: with a CPU write watch switch set it walks the pages and keeps a
// watched read-only page armed; otherwise one commit, no query walk, and the walk again when that commit fails.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "self_run.h"
#include <algorithm>
#include <cstring>
static int queries, allocations, forced, faults;
static bool fail_full;
static uint8_t* base;
static SIZE_T page;
static LPVOID tracked_alloc(LPVOID p, SIZE_T n, DWORD type, DWORD protect) {
    allocations++;
    if (fail_full && p == base && n == page * 2 && type == MEM_COMMIT) {
        fail_full = false, forced++;
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return nullptr;
    }
    return VirtualAlloc(p, n, type, protect);
}
static SIZE_T tracked_query(LPCVOID p, PMEMORY_BASIC_INFORMATION info, SIZE_T n) { return queries++, VirtualQuery(p, info, n); }
#define VirtualAlloc tracked_alloc
#define VirtualQuery tracked_query
static void commit(uint8_t* ptr, uint64_t bytes) {
#include "cut/import_commit.inc"
}
#undef VirtualAlloc
#undef VirtualQuery
static LONG CALLBACK writer(EXCEPTION_POINTERS* e) {
    const auto* r = e->ExceptionRecord;
    if (r->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || r->ExceptionInformation[0] != 1) return EXCEPTION_CONTINUE_SEARCH;
    const auto a = (uintptr_t)r->ExceptionInformation[1];
    DWORD old;
    if (a < (uintptr_t)base || a >= (uintptr_t)base + page || !VirtualProtect(base, page, PAGE_READWRITE, &old))
        return EXCEPTION_CONTINUE_SEARCH;
    faults++;
    return EXCEPTION_CONTINUE_EXECUTION;
}
#define NEED(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); return 1; } } while (0)
static int run_case(const char* mode) {
    const bool watch = !std::strcmp(mode, "watch"), fallback = !std::strcmp(mode, "fallback");
    SYSTEM_INFO si{};
    GetSystemInfo(&si);
    page = si.dwPageSize;
    base = (uint8_t*)VirtualAlloc(nullptr, page * 4, MEM_RESERVE, PAGE_NOACCESS);
    NEED(base && VirtualAlloc(base, page, MEM_COMMIT, PAGE_READWRITE) == base);
    std::memset(base, 0x5a, page);
    DWORD old;
    NEED(!watch || VirtualProtect(base, page, PAGE_READONLY, &old));
    fail_full = fallback;
    commit(base, page * 2);
    MEMORY_BASIC_INFORMATION a{}, b{}, outside{};
    VirtualQuery(base, &a, sizeof a), VirtualQuery(base + page, &b, sizeof b), VirtualQuery(base + 2 * page, &outside, sizeof outside);
    NEED(a.State == MEM_COMMIT && b.State == MEM_COMMIT && outside.State == MEM_RESERVE);
    NEED(std::all_of(base, base + page, [](uint8_t v) { return v == 0x5a; }));
    if (watch) {
        NEED(a.Protect == PAGE_READONLY && queries > 0 && forced == 0);
        void* handler = AddVectoredExceptionHandler(1, writer);
        NEED(handler);
        *(volatile uint8_t*)base = 0x6b;
        RemoveVectoredExceptionHandler(handler);
        NEED(faults == 1 && base[0] == 0x6b);
    } else {
        NEED(a.Protect == PAGE_READWRITE);
        NEED(fallback ? queries > 0 && forced == 1 : queries == 0 && allocations == 1);
    }
    return 0;
}

TEST_CASE("write watches survive the commit; the default commits once; a failed commit walks") {
    const char* watches[] = {"RX_NVN_WATCH_TEX", "RX_NVN_WATCH_TEXELS_SRC", "RX_VK_WATCH_CPU", "RX_VK_VERIFY_DIM"};
    {
        ScopedEnv w0(watches[0], nullptr), w1(watches[1], nullptr), w2(watches[2], nullptr), w3(watches[3], nullptr);
        for (const char* mode : {"default", "fallback"}) {
            CAPTURE(mode);
            const SelfRun r = run_self(mode);
            CHECK_MESSAGE(r.status == 0, r.out);
        }
        for (const char* w : watches) {
            CAPTURE(w);
            ScopedEnv on(w, "64x64");
            const SelfRun r = run_self("watch");
            CHECK_MESSAGE(r.status == 0, r.out);
        }
    }
}

LS_SELF_MAIN(run_case)
