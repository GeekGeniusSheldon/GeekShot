/* host/prompts.c read_layout_tail: the layouts' last bytes from the build's base, none for padding, a run over them or a
   base without them. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "cut/prompts_run_type.inc"
 GamePromptsRun;
typedef GamePromptsRun Run;
static uint8_t lay_head[32], lay_tail[64];
static size_t recorded;
static uint64_t game_prompts_base_size(const void *base) { (void)base; return 256; }
static int game_prompts_base_at(const void *base, uint64_t off, void *out, uint64_t n) {
    if (off != 192 || n > recorded) return 0;
    memcpy(out, base, (size_t)n);
    return 1;
}
#include "cut/prompts_layout_tail.inc"
int main(void) {
    uint8_t sample[64] = {0};
    recorded = sizeof sample;
    const Run overlaps = {.off = 203, .len = 4};
    assert(read_layout_tail(sample, NULL, 0, lay_tail) == 0);  /* padding */
    sample[1] = 1;
    assert(read_layout_tail(sample, NULL, 0, lay_tail) == sizeof lay_tail && lay_tail[1] == 1);
    assert(read_layout_tail(sample, &overlaps, 1, lay_tail) == 0);
    recorded = 0;  /* old base without the tail signature */
    assert(read_layout_tail(sample, NULL, 0, lay_tail) == 0);
    puts("ok");
    return 0;
}
