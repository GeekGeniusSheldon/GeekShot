// (longshot) The present pacer without frame generation (vk_replay.cpp presenter_loop): at a frame rate cap, each game
// frame's present waits for its slot on an even line, the cap's period apart. The game's thread is held to the cap at its
// window acquire (host/nn_vi.c), but the frame's replay and GPU work after it take a varying time, and the presents went
// out as unevenly as that work: the camera's pans looked choppy (#2645, #315) while the measured frame rate was the
// cap's. The game's step follows the same line (host/nn_vi.c hos_vi_native_presented), so what moves between two
// pictures is exactly what their interval shows.
//
// The rules (the idea of HeyListen's slot line, by Sacrappy; written again here):
//  - the line is the game's own clock, not the presents': each frame's place is the place before plus one period, or the
//    time the game's thread presented it when that is later (the display queue host/nn_vi.c keeps, on the renderer's
//    clock). Taken from the presents instead, the line followed itself: a held present holds the render thread's next
//    hand-over, which then comes a held present later, and the line settled a whole period late;
//  - a frame's slot is its place plus an offset, the frame's work after the game's present; a frame ready before its slot
//    waits for it;
//  - a late frame goes out at once and the offset grows to it: one interval longer, the next ones even again. A period
//    or more late is a hitch of that frame alone (a shader built, a page read): the offset stays, the next frames on
//    their slots (grown to it, the frames after waited it out and the game's thread then waited in its present: 8 a
//    minute in play, each a stutter and the line let go for a while);
//  - a slot over a period after its frame was ready is a hitch's offset (a load's frame handed over long after the
//    game's present), not the frames' work: the frame goes out at once and the offset is taken again from it, never a
//    whole period of wait (shrinking 0.25 ms a frame, a load's 200 ms took the game to 5 fps for a minute);
//  - the offset shrinks by kEarlierNs a frame at most while the smallest wait of the last kBlock frames stays over
//    kSpareNs: the slots follow the game's frames with that much to spare, not a period of added delay;
//  - only while the game's thread is held by its own cap (at its window acquire), not by the renderer: when it waits in
//    its present instead (for the main thread's signal or for room in the render thread's queue: below its cap, or a
//    movie that comes faster than the menu's cap), the presents are what holds it, and a held present would
//    hold the game, at the cap's rate (a movie's pictures skipped again, #73). That wait, each taken to 2 ms at most,
//    is smoothed over 16 frames: over 1 ms the frames go out as they come, until it is under 0.5 ms (vk_framegen.cpp
//    fixed_clock's rule for frame generation's timeline). So do they while the game's presents come under 0.9 period
//    apart (smoothed over 8): a movie's 60 a second under a lower cap, which the line would hold (host/nn_vi.c
//    present_period). Without Threaded rendering the game's own thread makes the present and waits at its drain of the
//    presenter for the present before (its pacing, under FIFO its showing, included): own_thread_wait below;
//  - where the frames' work after the game's present grows past the period the line costs frames (a frame faster than
//    the period waits, a slower one moves the line): once kLateMost of the last 32 frames came late it stops, the frames
//    going out as they come, and it paces again once kCalm frames in a row came at the cap's rate on average.
// Nothing of Vulkan and no clock here: tests/present_pace_test.cpp checks it on made-up frames.
#pragma once

#include <algorithm>
#include <bit>
#include <cstdint>

namespace mkwvk::present_pace {

constexpr int kLateMost = 8;               // (of the last 32 frames: a quarter late, the line stops)
constexpr int kCalm = 64;                  // (frames at the cap's rate on average before it paces again)
constexpr int kBlock = 16;                 // (the frames whose smallest wait tells how far the offset may shrink)
constexpr int64_t kSpareNs = 500000;       // (the wait the line keeps at the least, 0.5 ms)
constexpr int64_t kEarlierNs = 250000;     // (the most the offset shrinks in a frame, 0.25 ms)
constexpr int64_t kHeldNs = 1000000;       // (the smoothed wait in the game's present over which it is the renderer's, 1 ms)

struct Line {
    int64_t period = 0;       // (the cap's, ns; 0 not pacing)
    int64_t place = 0;        // (the last frame's place on the game's line, 0 none yet)
    int64_t offset = 0;       // (a slot's time after its place)
    uint32_t late = 0;        // (the last 32 frames, bit 0 the newest: 1 came late)
    bool off = false;         // (stopped: the frames go out as they come)
    int64_t game_wait = 0;    // (the smoothed wait in the game's present)
    int64_t game_last = 0, game_gap = 0;   // (the game's last present, and the smoothed time between its presents)
    bool held = false;        // (the game's thread is held by the renderer, not its cap: the frames go out as they come)
    int calm = 0;             // (while off: frames counted since calm_from)
    int64_t calm_from = 0;
    int64_t least = INT64_MAX, least_was = 0;   // (the smallest wait in this block, and in the block before)
    int block = 0;
    // (counts for the log, the presenter's to read and clear)
    int paced = 0, waited = 0, came_late = 0, restarts = 0, stops = 0;   // (restarts: a period or more late)
    int let_go = 0;           // (frames out as they came: the game's thread held in its present)
    int64_t wait_ns = 0;
};

/// Without Threaded rendering, the game's wait in its present as `due` takes it: its own thread's `wait` at the drain of
/// the presenter, only when its present at `game_at` came over 5 % later than the period after the one before at
/// `game_last` (the game missed its cap. The wait is made after that present, in its present_image, and holds the next one:
/// the interval before it stands for the one it lengthens, the same while the game stays below its cap; `due`'s smoothing
/// over 16 frames takes a change). A game that holds its cap had that time to spare, and would
/// have waited it at its window acquire all the same: the line keeps pacing it (counted, the line's own wait, and FIFO's
/// wait for the showing above the cap's refresh, could let go a game that holds its cap)
inline int64_t own_thread_wait(int64_t wait, int64_t game_at, int64_t game_last, int64_t period) {
    return period > 0 && game_last && game_at - game_last > period + period / 20 ? wait : 0;
}

/// When the frame ready at `now` goes out (now or later), at a cap of `period` ns (0: uncapped or not paced, at once).
/// `game_at`: when the game's thread presented it, on the same clock (0 not known: `now`); `game_wait`: how long that
/// thread then waited in its present
inline int64_t due(Line& l, int64_t now, int64_t game_at, int64_t game_wait, int64_t period) {
    if (period != l.period) {   // (a new cap, or pacing turned on or off: the line starts again)
        Line fresh;
        fresh.paced = l.paced, fresh.waited = l.waited, fresh.came_late = l.came_late, fresh.restarts = l.restarts;
        fresh.stops = l.stops, fresh.wait_ns = l.wait_ns, fresh.let_go = l.let_go, fresh.period = period;
        l = fresh;
    }
    if (period <= 0) return now;
    if (!game_at || game_at > now) game_at = now;
    l.game_wait += (std::clamp<int64_t>(game_wait, 0, 2 * kHeldNs) - l.game_wait) / 16;
    if (l.game_last && game_at > l.game_last && game_at - l.game_last < 100000000)
        l.game_gap = l.game_gap ? l.game_gap + (game_at - l.game_last - l.game_gap) / 8 : game_at - l.game_last;
    l.game_last = game_at;
    const bool fast = l.game_gap && l.game_gap * 10 < period * 9;   // (a movie's 60 under a lower cap)
    if (l.game_wait > kHeldNs || fast) l.held = true;
    else if (l.game_wait < kHeldNs / 2) l.held = false;
    if (l.held) {   // (the line starts again once the game's cap holds it)
        l.let_go++, l.place = 0;
        return now;
    }
    if (l.off) {
        if (!l.calm) l.calm_from = now;
        if (++l.calm > kCalm) {   // (kCalm intervals since calm_from)
            if (now - l.calm_from <= period * kCalm + period / 50) l.off = false, l.late = 0, l.place = 0;
            l.calm = 0;
        }
        if (l.off) return now;
    }
    l.paced++;
    const bool first = !l.place;
    l.place = first ? game_at : std::max(l.place + period, game_at);
    if (first) l.offset = now - l.place;
    const int64_t slot = l.place + l.offset;
    int64_t at;
    bool late = false;
    if (now > slot) {   // (late: at once, the offset grown to it, unless a period or more late: a hitch, the next frames on time)
        late = true;
        if (now - slot >= period) l.restarts++;
        else l.offset = now - l.place;
        at = now;
    } else if (slot - now > period) {   // (a wait over a period: the offset is a hitch's (a load), not the frames' work)
        l.restarts++, l.offset = now - l.place;
        at = now;
    } else {
        int64_t wait = slot - now;
        // (the offset shrinks while the last block's smallest wait, less what it shrank since, has room)
        const int64_t room = std::min(l.least_was, wait) - kSpareNs;
        if (room > 0) {
            const int64_t earlier = std::min(room, kEarlierNs);
            wait -= earlier, l.least_was -= earlier, l.offset -= earlier;
        }
        at = now + wait;
        l.least = std::min(l.least, wait);
        if (wait) l.waited++, l.wait_ns += wait;
    }
    if (late) l.least = 0, l.came_late++;
    if (++l.block == kBlock) l.least_was = l.least, l.least = INT64_MAX, l.block = 0;
    l.late = l.late << 1 | (late ? 1u : 0u);
    if (std::popcount(l.late) >= kLateMost) l.off = true, l.calm = 0, l.stops++;
    return at;
}

}  // namespace mkwvk::present_pace
