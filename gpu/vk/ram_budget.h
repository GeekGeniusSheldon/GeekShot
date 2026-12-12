// What of the PC's RAM the game may spend on the three choices that buy speed with memory, in place of one fixed 20 GB line
// for each (pcache_load.h, linux_pressure.h should_drop_modules, load_default.h marker_counts): the RAM less what the game and
// the system hold in play (kBaseMb) is the room, and each choice is taken while what it costs still fits, in this order:
//   1. programs before the title (start), where longshot_load_start.txt asks for it: what this PC's own start took
//      (load_default.h start_cost_read), else kStartMb, since it differs by driver (11.7 GB with NVIDIA's on Windows, 26 GB
//      was seen on an Arc A750);
//   2. the shader modules kept after the precompile (kModulesMb; let go, a program compiled again in play reads them back);
//   3. the pipeline cache's file read at the start (its size on disk: it is held whole).
// A 16 GB PC (15.8 GB as Linux counts it) has room for none of them, as the 20 GB lines gave; 24 GB has room for the modules
// and the file, where those lines gave neither, and for start where this PC's own start fits; 32 GB and more, all three, as
// before. RAM not known: all three, as before. Nothing of Vulkan
// or of the OS here, so that gpu/vk/tests/memory/ram_budget.cpp can build and run it without the game.
#pragma once

#include <cstdint>

namespace mkwvk::ram_budget {

/// The game and the system in play, with none of the three (MB). On a 16 GB laptop (RTX 3060 6 GB, CachyOS, 15832 MB, memtour.py
/// over 8 areas) the RAM left available fell to 3.1-3.4 GB, and ray tracing all on takes ~1 GB more (the game's cgroup peak
/// 12.7 GB against 11.6-12.8); with the 1.5 GB the system keeps (linux_pressure.h kDefaultAvailReserve), 15 GB. There the
/// file read took 1.1 GB more and left 2.2 GB, and start ran out of memory before the title in both runs (13.4 GB)
constexpr uint32_t kBaseMb = 15360;
/// Programs before the title, where no start of this PC's own says what it took (MB): an RTX 5080 on Windows held 22.2-23.1 GB
/// of private memory at the title in start, 10.5-11.3 GB at create (2 runs each, Hyrule Field)
constexpr uint32_t kStartMb = 12288;
/// The shader modules kept after the precompile (MB)
constexpr uint32_t kModulesMb = 1792;

struct Plan {
    bool start = false;          // programs before the title (where the marker asks for it)
    bool keep_modules = false;   // the shader modules kept after the precompile
    bool read_pcache = false;    // the pipeline cache's file read at the start
    uint32_t room_mb = 0;        // the RAM less kBaseMb (0: none, or the RAM not known)
};

/// ram_mb: the PC's RAM (0: not known). pcache_mb: the pipeline cache file's size (0: none). marker: longshot_load_start.txt
/// asks for start. start_mb: what start costs on this PC (0: kStartMb)
constexpr Plan plan(uint32_t ram_mb, uint32_t pcache_mb, bool marker, uint32_t start_mb = 0) {
    Plan p;
    if (!ram_mb) {
        p.start = marker, p.keep_modules = true, p.read_pcache = true;
        return p;
    }
    uint32_t room = ram_mb > kBaseMb ? ram_mb - kBaseMb : 0;
    p.room_mb = room;
    const uint32_t start = start_mb ? start_mb : kStartMb;
    if (marker && start <= room) p.start = true, room -= start;
    if (kModulesMb <= room) p.keep_modules = true, room -= kModulesMb;
    if (pcache_mb <= room) p.read_pcache = true;
    return p;
}

}  // namespace mkwvk::ram_budget
