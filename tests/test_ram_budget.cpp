// gpu/vk/ram_budget.h's plan, built and run by tests/test_ram_budget.py: no game, GPU or Vulkan
#include "../gpu/vk/ram_budget.h"

#include <cstdio>
#include <initializer_list>

using namespace mkwvk::ram_budget;

static int fails = 0;
#define NEED(c)                                                       \
    do {                                                              \
        if (!(c)) std::printf("FAIL line %d: %s\n", __LINE__, #c), ++fails; \
    } while (0)

int main() {
    // RAM not known: all three, as the 20 GB lines gave
    {
        const Plan p = plan(0, 1400, true);
        NEED(p.start && p.keep_modules && p.read_pcache);
    }
    // 16 GB as Linux counts it (15832 MB), and a Steam Deck's 14766: none (the laptop's game peaked at 12.7 GB of 15.8)
    for (const uint32_t ram : {15832u, 16384u, 14766u, 12288u}) {
        const Plan p = plan(ram, 1400, true);
        NEED(!p.start && !p.keep_modules && !p.read_pcache);
    }
    // ... but a start this PC measured small enough still fits (load_default.h: the marker carries it)
    NEED(plan(16384, 1400, true, 900).start);
    NEED(!plan(24576, 1400, true, 11700).start && plan(32768, 1400, true, 11700).start);   // (the RTX 5080's, Windows)
    NEED(!plan(16384, 1400, true, 26000).start);   // (an Arc A750's 26 GB never fits)
    // 24 GB: the modules and the file; start only where this PC's own start fits
    {
        const Plan p = plan(24576, 1400, true);
        NEED(!p.start && p.keep_modules && p.read_pcache);
        NEED(p.room_mb == 24576 - kBaseMb);
        NEED(plan(24576, 1400, true, 4608).start);
    }
    // a start that fits comes first, then what is left
    {
        const Plan p = plan(24576, 1400, true, 6000);
        NEED(p.start);
        NEED(p.keep_modules == (24576 - kBaseMb - 6000 >= kModulesMb));
    }
    // no marker: start is never taken, its room goes to the others
    {
        const Plan p = plan(20480, 1400, false);
        NEED(!p.start && p.keep_modules && p.read_pcache);
    }
    // 32 GB and 64 GB: all three, as before
    for (const uint32_t ram : {32768u, 31900u, 65536u}) {
        const Plan p = plan(ram, 1500, true);
        NEED(p.start && p.keep_modules && p.read_pcache);
    }
    // ... where a small file (a new install's) is read all the same
    NEED(plan(15832, 200, true).read_pcache);
    // more RAM never takes start away, nor, with no marker, the modules (every 256 MB from 8 to 64 GB; with the
    // marker, start comes first: where it just fits, the modules may give their room to it)
    Plan last = plan(8192, 1400, true), last_nm = plan(8192, 1400, false);
    for (uint32_t ram = 8448; ram <= 65536; ram += 256) {
        const Plan p = plan(ram, 1400, true), q = plan(ram, 1400, false);
        NEED(p.start >= last.start);
        NEED(q.keep_modules >= last_nm.keep_modules);   // (the file may give its room to the modules where they just fit)
        last = p, last_nm = q;
    }
    if (!fails) std::printf("ok\n");
    return fails ? 1 : 0;
}
