/* nvnBufferMap (host/nvn_native.c scratch_map, map_null, the entry; cut): a pool-less buffer gets zeroed writable scratch
   (ca58d6c, not address 0) large enough, kept over repeated maps and growth; a pooled map its pointer; a pool with no
   storage and no buffer answer 0, each logged as a warning naming it, at most 4 times. "zero-size": a fresh process. */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { uint64_t x[32]; } Ctx;
typedef struct {
    uint32_t magic, flags;
    uint64_t mem;
    uint64_t size, gpu;
    uint64_t reserved;
} nvn_pool;
typedef struct { uint32_t magic; nvn_pool *pool; int64_t off; uint64_t size; } nvn_buffer;
#define GP(a) ((void *)(uintptr_t)(a))
#define P(i) ((void *)(c->x[i] ? GP(c->x[i]) : NULL))
#define RET(v) (c->x[0] = (uint64_t)(v))
#define RETP(p) RET((uint64_t)(uintptr_t)(p))
#define POOL(p) ((const nvn_pool *)(p))
#define NV(name) static void n_##name(Ctx *c, void *u_)

/* Single-threaded fixture: the host lock and allocator are stand-ins, not tested implementations. */
typedef int SRWLOCK;
#define SRWLOCK_INIT 0
static void AcquireSRWLockExclusive(SRWLOCK *lock) { (void)lock; }
static void ReleaseSRWLockExclusive(SRWLOCK *lock) { (void)lock; }
static void hos_log(const char *format, ...) { (void)format; }
/* map_null's log: each line's level, its reason (the first argument) and the whole line as written, counted */
typedef long LONG;
static LONG InterlockedIncrement(volatile LONG *v) { return ++*v; }
enum { HOS_LOG_ERROR, HOS_LOG_WARN, HOS_LOG_INFO };
static int warn_lines, last_level = -1;
static char last_why[64], last_line[512];
static void hos_log_at(int level, const char *format, ...) {
    va_list a;
    va_start(a, format);
    snprintf(last_why, sizeof last_why, "%s", va_arg(a, const char *));
    va_end(a);
    va_start(a, format);
    vsnprintf(last_line, sizeof last_line, format, a);
    va_end(a);
    last_level = level;
    warn_lines++;
}
static uint64_t h2g(const void *p) { return (uint64_t)(uintptr_t)p; }
static void *allocations[4];
static unsigned allocation_count;
static uint64_t allocation_size;
static uint64_t hos_sys_xalloc(uint64_t size, uint64_t alignment) {
    (void)alignment;
    if (!size || size > 1024 * 1024 || allocation_count == 4) exit(2);
    void *p = calloc(1, (size_t)size);
    if (!p) exit(2);
    allocations[allocation_count++] = p;
    allocation_size = size;
    return (uint64_t)(uintptr_t)p;
}
#include "cut/nvn_buffer_map.inc"

static void require(int ok, const char *message) {
    if (!ok) { fprintf(stderr, "FAIL: %s\n", message); exit(1); }
}
static uint8_t *map(nvn_buffer *buffer) {
    Ctx c = {0};
    c.x[0] = (uint64_t)(uintptr_t)buffer;
    c.x[30] = 0x1234;
    n_nvnBufferMap(&c, NULL);
    return (uint8_t *)(uintptr_t)c.x[0];
}
static uint8_t *fresh_scratch(nvn_buffer *buffer, uint64_t required) {
    uint8_t *p = map(buffer);
    require(p != NULL, "pool-less buffer map returned zero");
    require(allocation_count && p == allocations[allocation_count - 1] && allocation_size >= required,
            "pool-less buffer map did not provide the required storage");
    for (uint64_t i = 0; i < required; i++) require(p[i] == 0, "new scratch was not zeroed");
    p[0] = 0x2a;
    p[required - 1] = 0x7d;
    require(p[0] == 0x2a && p[required - 1] == 0x7d, "scratch endpoints were not writable");
    return p;
}
int main(int argc, char **argv) {
    (void)argv;
    nvn_buffer buffer = {0};
    if (argc > 1) {
        fresh_scratch(&buffer, 0x1000);  /* Fresh process: size zero must bootstrap a usable map. */
    } else {
        buffer.size = 0x3d0;
        uint8_t *first = fresh_scratch(&buffer, buffer.size);
        require(map(&buffer) == first && first[0] == 0x2a && first[buffer.size - 1] == 0x7d,
                "mapping the same buffer discarded its pointer or contents");
        buffer.size = 0x20001;
        fresh_scratch(&buffer, buffer.size);
        require(first[0] == 0x2a && first[0x3cf] == 0x7d, "growing scratch invalidated the earlier map");
        unsigned before = allocation_count;
        uint8_t memory[32] = {0};
        nvn_pool pool = {0};
        pool.mem = (uint64_t)(uintptr_t)memory;
        buffer.pool = &pool;
        buffer.off = 7;
        buffer.size = 8;
        require(map(&buffer) == memory + 7, "a pooled map changed its pointer or offset");
        require(warn_lines == 0, "a map that answered memory was logged as a 0");
        pool.mem = 0;
        buffer.magic = 0x42554600u;   /* (what the line must carry: the caller, the buffer, the pool and its state) */
        pool.magic = 0x4c4f4f50u;
        pool.flags = 0x9u;
        pool.size = 0x20000;
        require(map(&buffer) == NULL, "a pool without CPU memory must remain unmapped");
        require(warn_lines == 1 && last_level == HOS_LOG_WARN && !strcmp(last_why, "a pool with no storage"),
                "a pool without CPU memory's 0 was not logged as a warning naming it");
        char want[512];
        snprintf(want, sizeof want, "nvn: nvnBufferMap of a pool with no storage (lr 0x1234, buffer %#llx magic 0x42554600, "
                 "pool %#llx magic 0x4c4f4f50 flags 0x9 size 0x20000): 0", (unsigned long long)(uintptr_t)&buffer,
                 (unsigned long long)(uintptr_t)&pool);
        if (strcmp(last_line, want)) fprintf(stderr, "got:  %s\nwant: %s\n", last_line, want);
        require(!strcmp(last_line, want), "a pool without CPU memory's line misreports the caller, buffer or pool");
        require(map(NULL) == NULL, "a null buffer object must remain unmapped");
        require(warn_lines == 2 && last_level == HOS_LOG_WARN && !strcmp(last_why, "no buffer"),
                "a null buffer's 0 was not logged as a warning naming it");
        const char *want_null = "nvn: nvnBufferMap of no buffer (lr 0x1234, buffer 0 magic 0, pool 0 magic 0 flags 0 size 0): 0";
        if (strcmp(last_line, want_null)) fprintf(stderr, "got:  %s\nwant: %s\n", last_line, want_null);
        require(!strcmp(last_line, want_null), "a null buffer's line misreports the caller or names an object");
        for (int i = 0; i < 8; i++) require(map(NULL) == NULL, "a null buffer object must remain unmapped");
        require(warn_lines == 4, "the 0 answers were logged more than 4 times");
        require(allocation_count == before, "pooled or null inputs allocated scratch");
    }
    for (unsigned i = 0; i < allocation_count; i++) free(allocations[i]);
    return 0;
}
