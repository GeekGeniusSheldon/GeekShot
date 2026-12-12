// A fixed frame generation multiplier's frames (vk_framegen.cpp fixed_dues, fixed_clock, pace_*, fifo_*): on the game's
// timeline, at their own times, under FIFO a refresh apart at least, waiting only as the GPU asks; and their wiring through
// framegen_record, display_main, create_swapchain and the present's job (the game's time and wait), read from the sources.
// (EXPECT ends the run at the first failure, as the old check did.)
#include "check.h"
#include "source_text.h"
#include <regex>
#include "std_all.h"
#include <initializer_list>
#define EXPECT(x) do { if (!(x)) { std::fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); std::exit(1); } } while (0)
#include "cut/fg_pace_slots_max.inc"
;
#include "cut/fg_hdr_fixed_clock.inc"
;
#include "cut/fg_pace_clock_place.inc"
;
#include "cut/fg_pace.inc"
#include "cut/fg_pace_slots_for.inc"
/* The display loop as display_main runs it for sets on the timeline, presented ahead and taken early: set i's game frame
   comes at now; its copy k goes to the GPU once the swapchain has an image for it beside those the set before still holds
   (its frames not yet presented: o.spare images in all), at once where it has, and is done gpu ns after it went (behind
   the game's work submitted meanwhile). o.whole: a set's copies only once all of them fit, as before. The display thread
   shows the sets in order, each frame at its time or once its copy is done, and feeds a set's need back once its first
   copy is done, unless it followed a long game frame or its first copy did not go as it came (o.feed_all: every set's, as
   before). r.extra: the GPU's delay at the end; r.shown and r.due: every present's time and its due time (the first set
   left out) */
struct Opt { int spare = 64; bool whole = false, feed_all = false; };
struct Run { int64_t extra; int n; int64_t shown[4096]; int64_t due[4096]; };
static void run(const int64_t* gaps, int sets, int64_t gpu, int made, Run& r, int64_t start_extra = 0, Opt o = {}) {
    int64_t last = 0, game_ns = 0, extra = start_extra, display = 0;
    int64_t before[8] = {};   /* when the set before's frames were shown */
    int before_n = 0;
    r.n = 0;
    for (int i = 0; i < sets; i++) {
        const int64_t now = last + gaps[i];
        if (last && gaps[i] <= 100000000) game_ns = game_ns ? (game_ns * 7 + gaps[i]) / 8 : gaps[i];   /* framegen_record */
        int64_t due[8];
        const int64_t set_extra = extra;
        fixed_dues(last, now, made, pace_lead(game_ns, made) + set_extra, due);
        int64_t went[8];
        for (int k = 0; k <= made; k++) {
            const int images = o.whole ? made + 1 : k + 1;           /* this set's, with copy k */
            const int presented = before_n + images - o.spare;        /* of the set before's, first */
            went[k] = presented > 0 ? std::max(now, before[presented - 1]) : now;
        }
        const int64_t copied = went[0] + gpu;                         /* its first copy done */
        const bool as_came = went[0] - now <= 3000000;
        if (i > 0 && gaps[i] * 2 <= game_ns * 3 && (as_came || o.feed_all))
            extra = pace_delay(extra, set_extra + (copied - due[0]) + 1000000, game_ns);
        int64_t t = display;                                          /* shown once the set before was */
        for (int k = 0; k <= made; k++) {
            t = std::max({t, due[k], went[k] + gpu});
            before[k] = t;
            if (i > 0 && r.n < 4096) r.due[r.n] = due[k], r.shown[r.n++] = t;
        }
        before_n = made + 1;
        display = t;
        last = now;
    }
    r.extra = extra;
}
/* frames shown more than 1 ms late, and closer than `close` to the one before, in the second half */
static void count(const Run& r, int64_t close, int& late, int& together) {
    late = together = 0;
    for (int i = r.n / 2; i < r.n; i++) {
        late += r.shown[i] > r.due[i] + 1000000;
        together += r.shown[i] - r.shown[i - 1] < close;
    }
}
/* Under FIFO, on a VRR display: the display loop above, the copies taken early (two sets' images), each frame given its
   time no sooner than fifo_slot allows (refresh: the display's refresh as Windows gives it) and presented wake ns after
   it; the screen showing each present at its present or a refresh of its own (screen) after the one shown before,
   whichever is later. The game's frame i comes gaps[i] after the one before, but not before set i - 3 was shown (three
   sets); while two presents wait to be shown the display thread waits for the screen (FIFO's images). gpu[i]: set i's
   frames done that long after its game frame; a set whose first copy was done before the thread came to it (the
   display held the thread) feeds back its copy's end (ready_at, seen while the set before was shown). A present late
   past its slot by over
   1 ms (the thread held) is the next one's slot. r.present, r.flip, r.content: each frame's present, when the screen
   showed it, where its picture is on the game's timeline; r.game: the game's frames; r.waiting: the most presents waiting
   to be shown at a present; r.extra_max: the GPU's delay at its most over the second half. FIFO's catch-up as take has it
   (fifo_catch_up, the set taken as it comes): a set whose game frame would be shown over a refresh late leaves made
   frames out, spread over it (fifo_pick); r.caught: the frames so left out, r.due: each shown frame's own time,
   r.is_game: whether it is a set's game frame; a set whose game frame's time came before its hand-over is held to where
   the hand-over puts it (hand_due, as framegen_record gives it), r.behind such sets and r.caught_behind the frames left
   out of them. lag[i]: the render thread hands game frame i over (framegen_record's
   now) that long after the game's thread presented it (the set's copies then; none: at once); the set is put on the
   game's timeline at fixed_clock's place (clock_off: RX_VK_FG_GAME_CLOCK=0; set `unknown`'s present not known), its
   pictures where the game's presents put them, and it feeds the delay back as pace_feeds lets it. Over the second half:
   r.capped, the sets that left the delay at its most (a game frame); r.on_clock and r.fallback, the sets placed on
   their presents and at their hand-over; r.untimed, the sets after the first without times (none shown here); r.moves,
   the sets placed otherwise than the one before (on their presents, at their hand-over). The game's thread does not
   wait in its present there (at its cap), unless loop closes it (below the cap): the game's thread held in its present
   by the replay. Game frame i's work then takes cpu[i] on the game's thread after its present before returned; its
   present waits until the render thread has handed the one before over (the CPU's signal, the room for it), and the
   render thread hands it over render[i] after the one before (the replay GPU-bound), 1 ms after its present at least.
   The game's world moves by the mean of its last five returns' intervals (nn_vi.c's realtime_step), so its pictures
   are there, not at its presents */
struct Loop { const int64_t* cpu; const int64_t* render; };
struct Fifo {
    int n, waiting, games, caught, capped, on_clock, fallback, untimed, moves, behind, caught_behind;
    int64_t extra_max, wait_mean;
    int64_t present[8192], flip[8192], content[8192], due[8192], game[2048];
    bool is_game[8192];
};
static void run_fifo(const int64_t* gaps, int sets, const int64_t* gpu, int made, int64_t refresh, int64_t screen,
                     int64_t wake, Fifo& r, bool feed = true, const int64_t* lag = nullptr, bool clock_off = false,
                     int unknown = -1, const Loop* loop = nullptr) {
    FixedClock c{};
    int64_t hand_last = 0, hand_ns = 0, extra = 0, slot = 0, t = 0, done[3] = {0, 0, 0}, presented_before = 0;
    int64_t returned[6] = {}, world = 0, world_before = 0, waits = 0;   /* (loop: the returns, the world's time) */
    int placed = -1;
    r.n = 0, r.waiting = 0, r.games = 0, r.caught = 0, r.capped = 0, r.on_clock = 0, r.fallback = 0, r.untimed = 0;
    r.behind = 0, r.caught_behind = 0;
    r.moves = 0, r.extra_max = 0, r.wait_mean = 0;
    const auto waiting_at = [&](int64_t at) {
        int w = 0;
        for (int q = r.n - 1; q >= 0 && r.flip[q] > at; q--) w++;
        return w;
    };
    for (int i = 0; i < sets; i++) {
        /* the game's thread presents (game_at) its frame time after the present before, or (loop) its work after that
           present returned; FIFO's images hold it until set i - 3 was shown */
        const int64_t presented = std::max(loop ? returned[0] + loop->cpu[i] : presented_before + gaps[i], done[i % 3]);
        const int64_t wait = loop ? std::max<int64_t>(hand_last - presented, 0) : 0;       /* in its present */
        const int64_t now = loop ? std::max(presented + 1000000, hand_last + loop->render[i])
                                 : presented + (lag ? lag[i] : 0);                        /* handed over: framegen_record */
        if (loop) {   /* the world's time for this frame: its last five returns' intervals' mean (none yet: its frame time) */
            int known = 0;
            while (known < 5 && returned[known + 1]) known++;
            world_before = world;
            world = !i ? presented : world + (known ? (returned[0] - returned[known]) / known : presented - presented_before);
            for (int k = 5; k > 0; k--) returned[k] = returned[k - 1];
            returned[0] = presented + wait;
        }
        const bool hitch = hand_last && now - hand_last > 100000000;                 /* framegen_record's gap */
        const int64_t hand_span = now - hand_last;
        if (hand_last && !hitch) hand_ns = hand_ns ? (hand_ns * 7 + hand_span) / 8 : hand_span;   /* its game_ns */
        hand_last = now;
        const ClockPlace p = fixed_clock(c, i == unknown ? 0 : presented, i == unknown ? 0 : wait, now, hitch, clock_off);
        const bool timed = p.timed && c.frame > 0, half = i >= sets / 2;
        if (half) (p.lag >= 0 ? r.on_clock : r.fallback)++, r.moves += placed >= 0 && placed != (p.lag >= 0), waits += wait;
        placed = p.lag >= 0;
        if (i > 0 && !timed) r.untimed++;
        if (r.games < 2048) r.game[r.games++] = presented;
        int64_t due[8] = {};
        const int64_t set_extra = extra;
        if (timed) fixed_dues(p.before, p.at, made, pace_lead(c.frame, made) + set_extra, due);
        const int64_t hand_due = timed ? fixed_hand_due(due[made], p.at, now) : 0;         /* framegen_record's */
        const int first = timed ? fifo_catch_up(made, due, slot, 0, refresh, now, hand_due) : 0;
        r.caught += first;
        if (hand_due) r.behind++, r.caught_behind += first;
        const bool held = t >= now + gpu[i];                               /* its copy done before the thread came */
        t = std::max(t, now + gpu[i]);                                     /* its first copy waited for */
        const int64_t at = held ? now + gpu[i] : t;
        if (feed && timed && pace_feeds(p.at - p.before, c.frame, hand_span, hand_ns)) {
            extra = pace_delay(extra, set_extra + (at - due[0]) + 1000000, c.frame);
            if (half) r.capped += extra >= c.frame;
        }
        if (half) r.extra_max = std::max(r.extra_max, extra);
        const int shown = made + 1 - first;
        for (int q = 0; q < shown && timed; q++) {
            const int k = first ? fifo_pick(made + 1, shown, q) : q;      /* the set's frame, as display_main takes it */
            int64_t d = std::max(fifo_slot(due[k], slot, refresh, t), t);
            slot = d;
            t = d + wake;
            for (int w = waiting_at(t); w >= 2; w = waiting_at(t)) t = r.flip[r.n - w];   /* FIFO's images */
            if (t > slot + 1000000) slot = t;
            r.waiting = std::max(r.waiting, waiting_at(t));
            const int64_t flip = r.n ? std::max(t, r.flip[r.n - 1] + screen) : t;
            if (r.n < 8192)
                r.is_game[r.n] = k == made, r.present[r.n] = t, r.flip[r.n] = flip, r.due[r.n] = due[k],
                r.content[r.n++] = loop ? world_before + (world - world_before) * (k + 1) / (made + 1)
                                        : presented_before + (presented - presented_before) * (k + 1) / (made + 1);
        }
        done[i % 3] = t;
        presented_before = presented;
    }
    r.wait_mean = waits / (sets - sets / 2);
}
/* the second half's numbers of a FIFO run: the game's rate, the frames shown a second, the least time between two flips,
   the most a present waited to be shown, the game frames' time on the screen past their own (most and mean), and each
   frame's flip after its picture's place on the game's timeline (mean and sd: the same for every frame, the screen
   moves as the game does), and how far that moves from one frame to the next (its root mean square and most: a step in
   the lag is one such jump, the frames moving with the hand-over many small ones) */
struct Report { double fps, shown_fps, after_mean, after_sd, jump_sd; int64_t min_gap, max_wait, lag_max, lag_mean, jump_max;
                int caught_per_100; };
static Report report(const Fifo& f) {
    Report o{};
    o.fps = (f.games / 2 - 1) * 1e9 / (double)(f.game[f.games - 1] - f.game[f.games / 2]);
    o.shown_fps = (f.n - f.n / 2 - 1) * 1e9 / (double)(f.flip[f.n - 1] - f.flip[f.n / 2]);
    o.min_gap = INT64_MAX;
    int64_t sum = 0;
    int games = 0;
    double after = 0, spread = 0;
    for (int i = f.n / 2; i < f.n; i++) {
        o.min_gap = std::min(o.min_gap, f.flip[i] - f.flip[i - 1]);
        o.max_wait = std::max(o.max_wait, f.flip[i] - f.present[i]);
        if (f.is_game[i]) o.lag_max = std::max(o.lag_max, f.flip[i] - f.due[i]), sum += f.flip[i] - f.due[i], games++;
        after += (double)(f.flip[i] - f.content[i]);
    }
    o.after_mean = after / (f.n - f.n / 2);
    for (int i = f.n / 2; i < f.n; i++) spread += std::pow((double)(f.flip[i] - f.content[i]) - o.after_mean, 2);
    o.after_sd = std::sqrt(spread / (f.n - f.n / 2));
    double jumps = 0;
    for (int i = f.n / 2 + 1; i < f.n; i++) {
        const int64_t d = (f.flip[i] - f.content[i]) - (f.flip[i - 1] - f.content[i - 1]);
        jumps += (double)d * (double)d, o.jump_max = std::max(o.jump_max, d < 0 ? -d : d);
    }
    o.jump_sd = std::sqrt(jumps / (f.n - f.n / 2 - 1));
    o.lag_mean = games ? sum / games : 0;
    o.caught_per_100 = f.games ? f.caught * 100 / f.games : 0;
    if (std::getenv("FIFO_REPORT"))
        std::fprintf(stderr, "fifo: game %.1f fps, shown %.1f a second, flips >= %.2f ms apart, a present waited <= %.2f ms, "
                     "game frames late <= %.2f ms (mean %.2f), %d frames left out per 100 sets, waiting %d, delay <= %.2f ms, "
                     "shown %.2f ms after their pictures (sd %.2f; from frame to frame %.2f, at most %.2f), at the most "
                     "%d, on the presents %d, at the hand-over %d (moved %d), the game's thread waited %.2f ms\n", o.fps,
                     o.shown_fps, o.min_gap / 1e6, o.max_wait / 1e6, o.lag_max / 1e6, o.lag_mean / 1e6, o.caught_per_100,
                     f.waiting, f.extra_max / 1e6, o.after_mean / 1e6, o.after_sd / 1e6, o.jump_sd / 1e6, o.jump_max / 1e6,
                     f.capped, f.on_clock, f.fallback, f.moves, f.wait_mean / 1e6);
    return o;
}
/* lo to hi (not included), evenly drawn (a linear congruential generator from seed) */
static void lag_fill(int64_t* out, int n, int64_t lo, int64_t hi, uint32_t seed) {
    for (int i = 0; i < n; i++) seed = seed * 1664525u + 1013904223u, out[i] = lo + (int64_t)((seed >> 8) % (uint32_t)(hi - lo));
}

TEST_CASE("a fixed multiplier's frames go out at their own times, under FIFO a refresh apart at least") {
    const int64_t ms = 1000000;
    /* the game's frames 15.5 to 22 ms apart, 3x: two made frames and the game's a set */
    const int64_t gaps[] = {16 * ms, 22 * ms, 15500000, 19 * ms, 21 * ms, 17 * ms, 22 * ms, 16 * ms};
    int64_t last = 1000 * ms, prev_due = 0, prev_content = 0;
    const int64_t delay = 13 * ms;
    for (int64_t g : gaps) {
        const int64_t now = last + g;
        int64_t due[8];
        fixed_dues(last, now, 2, delay, due);
        EXPECT(due[2] == now + delay);                                  /* the game's frame one delay after it came */
        for (int k = 0; k < 3; k++) {
            const int64_t content = last + g * (k + 1) / 3;            /* where frame k's picture is between the two */
            EXPECT(due[k] - content == delay);                          /* shown a fixed time after its picture */
            if (prev_due) {
                const int64_t shown = due[k] - prev_due, moved = content - prev_content;
                EXPECT(shown == moved);                                 /* each shown frame moves as far as its time */
                EXPECT(shown >= 5 * ms && shown <= 8 * ms);             /* a third of 15.5 to 22 ms: never together */
            }
            prev_due = due[k], prev_content = content;
        }
        last = now;
    }
    int64_t due[8];
    fixed_dues(0, 30 * ms, 1, 0, due);                                 /* 2x: the midpoint, then the game's frame */
    EXPECT(due[0] == 15 * ms && due[1] == 30 * ms);
    fixed_dues(0, 40 * ms, 3, 5 * ms, due);                            /* 4x: quarters */
    EXPECT(due[0] == 15 * ms && due[1] == 25 * ms && due[2] == 35 * ms && due[3] == 45 * ms);
    /* the lead: at the game's own frame time the set's first frame is due when its game frame came, no earlier */
    EXPECT(pace_lead(18 * ms, 2) == 12 * ms && pace_lead(18 * ms, 1) == 9 * ms && pace_lead(20 * ms, 3) == 15 * ms);
    EXPECT(pace_lead(18 * ms, 0) == 0);
    for (int made = 1; made <= 3; made++) {
        const int64_t frame = 18 * ms, now = 500 * ms;
        fixed_dues(now - frame, now, made, pace_lead(frame, made), due);
        EXPECT(due[0] == now);
        int64_t next[8];                                                /* the next set, a game frame later */
        fixed_dues(now, now + frame, made, pace_lead(frame, made), next);
        EXPECT(next[0] - due[made] == frame / (made + 1));               /* its first frame one step after this game frame */
    }
    /* the display loop: 600 sets at 15.5 to 22 ms (~55 fps), 3x, frames done 12 ms after their game frame */
    static int64_t g600[600];
    for (int i = 0; i < 600; i++) g600[i] = gaps[i % 8];
    static Run r;
    run(g600, 600, 12 * ms, 2, r);
    EXPECT(r.extra >= 13 * ms && r.extra <= 16 * ms);   /* settled: the GPU's 12 ms, 1 to spare, the frames' unevenness */
    int late = 0, together = 0, apart = 0;
    for (int i = 300; i < r.n; i++) {                                    /* the second half, settled */
        late += r.shown[i] > r.due[i] + 1000000;
        const int64_t d = r.shown[i] - r.shown[i - 1];
        together += d < 4 * ms;
        apart += d > 9 * ms;
    }
    EXPECT(late == 0);                                                    /* every frame on time */
    EXPECT(together == 0 && apart == 0);                                  /* 4 to 9 ms apart: never two together */
    const int64_t settled = r.extra;
    run(g600, 600, 30 * ms, 2, r);                                       /* a GPU slower than a game frame */
    EXPECT(r.extra <= 22 * ms);                                           /* held to a game frame (the smoothed ~18.5 ms) */
    /* a long game frame (60 ms) among them: the sets after it do not raise the delay */
    static int64_t hitch[600];
    for (int i = 0; i < 600; i++) hitch[i] = i == 400 ? 60 * ms : g600[i];
    run(hitch, 600, 12 * ms, 2, r);
    EXPECT(r.extra <= settled + ms);
    /* the GPU with room again: the delay comes back down */
    run(g600, 600, 2 * ms, 2, r, settled);
    EXPECT(r.extra <= 5 * ms);                                            /* 2 ms, 1 to spare, the unevenness */
    /* 4x on an NVIDIA surface: 6 spare images, two sets need 8. As before (a set's copies once all fit, every set fed back)
       the next set waited for the images of the one before once the delay passed 3/4 of a game frame, its copies went later,
       the delay rose with them: up to a whole game frame. Now its first copies go at once and a set that waited is left out */
    run(g600, 600, 12 * ms, 3, r);                                       /* 4x with images to spare */
    const int64_t free4 = r.extra;
    EXPECT(free4 >= 13 * ms && free4 <= 16 * ms);
    run(g600, 600, 12 * ms, 3, r, 0, Opt{6, true, true});                /* as before */
    EXPECT(r.extra >= 17 * ms);                                           /* nearly a game frame: it fed itself */
    const Opt nvidia{6, false, false};
    for (int64_t gpu : {12 * ms, 14 * ms}) {
        run(g600, 600, gpu, 3, r, 0, nvidia);
        int late4 = 0, together4 = 0;
        count(r, 3 * ms, late4, together4);                              /* a quarter of 15.5 to 22 ms: 3.9 to 5.5 */
        EXPECT(late4 == 0 && together4 == 0);
        if (gpu == 12 * ms) EXPECT(r.extra <= free4 + ms);                /* as if the images were there */
        EXPECT(r.extra <= gpu + 3 * ms);                                  /* the GPU's, 1 to spare, the unevenness */
    }
    /* present_image's frame slots for a swapchain's sets: 3; where it is made for two sets of a fixed multiplier, a slot per
       frame of both (no copy waits in the slot of its own set's first copy or of the shown set's copy), at most
       kPresentSlotsMax; one set (FIFO, RX_VK_FG_TIMELINE=0): 3, as before */
    EXPECT(present_slots_for(0, true) == 3 && present_slots_for(1, true) == 3);    /* none; Auto */
    EXPECT(present_slots_for(2, true) == 4 && present_slots_for(3, true) == 6 && present_slots_for(4, true) == 8);
    EXPECT(present_slots_for(2, false) == 3 && present_slots_for(3, false) == 3 && present_slots_for(4, false) == 3);
    EXPECT(present_slots_for(99, true) == kPresentSlotsMax);
    for (int m = 2; m <= 4; m++) EXPECT(present_slots_for(m, true) >= 2 * m);    /* both sets' frames, up to 4x (8 images) */
    /* the delay's limits: never past a game frame, a hitch (a need past four frames) leaves it, no frame time yet leaves it */
    const int64_t frame = 18 * ms;
    int64_t big = 0;
    for (int i = 0; i < 40; i++) big = pace_delay(big, 3 * frame, frame);
    EXPECT(big == frame);
    EXPECT(pace_delay(5 * ms, 100 * ms, frame) == 5 * ms);
    EXPECT(pace_delay(5 * ms, 9 * ms, 0) == 5 * ms);
    EXPECT(pace_delay(0, -10 * ms, frame) == 0);                          /* early with none: none */
    EXPECT(pace_delay(8 * ms, 12 * ms, frame) == 10 * ms);                /* up by half of what is missing */
    EXPECT(pace_delay(8 * ms, 0, frame) == 7500000);                      /* down by a sixteenth of what is over */
    /* where a set is shown at its times: with them, whatever the swapchain, unless RX_VK_FG_TIMELINE=0 */
    EXPECT(fixed_on_timeline(true, false));
    EXPECT(!fixed_on_timeline(true, true));                               /* RX_VK_FG_TIMELINE=0 */
    EXPECT(!fixed_on_timeline(false, false));                             /* no times: the first set, a hitch, no made frame */
    /* the slots under FIFO: none before the first frame or without the refresh, a due time past the next slot kept, a
       sooner one held to a refresh after the slot before, a slot left far behind started again at now */
    const int64_t hz240 = 4166666, hz165 = 6060606;                      /* as display_refresh_mhz gives them */
    EXPECT(fifo_slot(5 * ms, 0, hz240, 0) == 5 * ms);
    EXPECT(fifo_slot(5 * ms, 4 * ms, 0, 0) == 5 * ms);
    EXPECT(fifo_slot(20 * ms, 10 * ms, hz240, 10 * ms) == 20 * ms);
    EXPECT(fifo_slot(10 * ms, 10 * ms, hz240, 10 * ms) == 10 * ms + hz240);
    EXPECT(fifo_slot(10 * ms, 10 * ms, hz240, 12 * ms) == 10 * ms + hz240);       /* woken late: from the slot, not now */
    EXPECT(fifo_slot(10 * ms, 10 * ms, hz240, 30 * ms) == 30 * ms);               /* held up: again from now */
    EXPECT(fifo_slot(40 * ms, 10 * ms, hz240, 30 * ms) == 40 * ms);
    /* FIFO on a 240 Hz VRR display, 3x at ~60 fps (180 shown a second), frames done 5 ms after their game frame, the
       thread 0.3 ms late: each frame shown when it is presented (none waits) and as far after the one before as its
       picture, 4.2 ms at least */
    static int64_t g60[600], gpu5[600];
    const int64_t jit[] = {16 * ms, 17300000, 16500000, 16900000, 16200000, 17100000};
    for (int i = 0; i < 600; i++) g60[i] = jit[i % 6], gpu5[i] = 5 * ms;
    static Fifo f;
    run_fifo(g60, 600, gpu5, 2, hz240, hz240, 300000, f);
    report(f);
    EXPECT(f.waiting == 0);
    for (int i = f.n / 2; i < f.n; i++) {
        EXPECT(f.flip[i] == f.present[i]);
        const int64_t shown = f.flip[i] - f.flip[i - 1], moved = f.content[i] - f.content[i - 1];
        EXPECT(shown >= hz240 && shown <= 6 * ms);
        EXPECT(shown - moved <= 100000 && moved - shown <= 100000);       /* within 0.1 ms of its picture's time */
    }
    /* one set's frames done 35 ms after its game frame (a long GPU frame): the frames due together go out a refresh apart,
       none waiting to be shown, and the sets after it on time again */
    static int64_t gpu_late[600];
    for (int i = 0; i < 600; i++) gpu_late[i] = i == 300 ? 35 * ms : 5 * ms;
    run_fifo(g60, 600, gpu_late, 2, hz240, hz240, 300000, f);
    report(f);
    EXPECT(f.waiting == 0);
    for (int i = 1; i < f.n; i++) EXPECT(f.present[i] - f.present[i - 1] >= hz240);
    for (int i = f.n - 300; i < f.n; i++) EXPECT(f.flip[i] == f.present[i]);
    /* 3x on a 165 Hz VRR display, the game's frames 10 and 20 ms apart in turn (66.7 a second, 200 frames asked of a 165
       Hz display; three in 3.3 ms in the short ones): the slots hold them a refresh apart, so each is shown when it is
       presented and none waits; FIFO's catch-up leaves out the made frames the refresh has no room for, so the game keeps
       its own rate (without it the three sets held it at the display's 55) and each game frame is shown within two
       refreshes of its own time (8.5 ms at most fed back, 9.8 not) */
    static int64_t g1020[600];
    for (int i = 0; i < 600; i++) g1020[i] = i % 2 ? 20 * ms : 10 * ms;
    /* each run twice: every set fed back, and none (display_main leaves a set out when its first copy waited, as_came:
       at the refresh limit under FIFO it waits for FIFO's images, so every set is left out and the delay keeps its
       value; the slots, later than any due time there, show the frames the same) */
    for (const bool feed : {true, false}) {
        run_fifo(g1020, 600, gpu5, 2, hz165, hz165, 300000, f, feed);
        const Report o = report(f);
        EXPECT(f.waiting == 0);
        for (int i = f.n / 2; i < f.n; i++) EXPECT(f.flip[i] == f.present[i] && f.flip[i] - f.flip[i - 1] >= hz165);
        EXPECT(o.fps > 66.0 && o.fps < 67.5);
        EXPECT(o.shown_fps > (feed ? 160.0 : 145.0) && o.shown_fps <= 165.1);
        EXPECT(o.lag_max <= 2 * hz165);
        /* and fed back, the GPU's delay stays under 10 ms: the copies' own 5 ms and 1 to spare, and up to 2.75 ms more
           for the long game frames' sets, as at V-Sync Off: with the game no longer held to 55 a second the 10 and 20 ms
           gaps reach the pacing (8.75 ms at most; it rose to a whole game frame, 18.3 ms, when the time the thread came to
           a set was fed back) */
        EXPECT(f.extra_max <= 10 * ms);
    }
    /* 4x at 60 fps on a 239.5 Hz display taken as 240: the slots come a little faster than the screen, FIFO's images
       hold the thread back, and the screen shows them evenly at its own rate */
    static int64_t g16[600];
    for (int i = 0; i < 600; i++) g16[i] = 16666667;
    const int64_t hz2395 = (int64_t)(1e9 / 239.5);
    run_fifo(g16, 600, gpu5, 3, hz240, hz2395, 300000, f);
    report(f);
    EXPECT(f.waiting <= 2);
    for (int i = f.n / 2; i < f.n; i++) EXPECT(f.flip[i] - f.flip[i - 1] == hz2395);
    /* FIFO's catch-up on a 165 Hz VRR display, the game's frames 16.7 to 30 ms apart (0.4 ms either way), at 3x, 4x and
       6x: where the frames asked pass the refresh, the made frames it has no room for are left out, spread over each set
       (fifo_pick), so the screen shows 160 to 165 frames a second and each game frame within a refresh (and the thread's
       0.3 ms) of its own time, none waiting, the game at its own rate; under the refresh none is left out. 6x at 43 a
       second: 163 shown a second, 2.2 of 5 made frames a set left out (without the catch-up the game was held to 27.5 a
       second and its frames shown 138 ms late; left out at the sets' front, 129 shown a second, moving unevenly) */
    static int64_t gx[600];
    for (const int64_t gap : {16666667LL, 18000000LL, 23255814LL, 30000000LL})
        for (const int m : {2, 3, 5}) {
            for (int i = 0; i < 600; i++) gx[i] = gap + (i % 3 - 1) * 400000;
            run_fifo(gx, 600, gpu5, m, hz165, hz165, 300000, f);
            const Report o = report(f);
            const double asked = 1e9 / gap * (m + 1);
            EXPECT(f.waiting == 0 && o.min_gap >= hz165);
            EXPECT(o.fps > 1e9 / gap - 0.5);                                   /* the game at its own rate */
            EXPECT(o.shown_fps >= std::min(asked, 165.0) - 5.0 && o.shown_fps <= 165.1);
            EXPECT(o.lag_max <= hz165 + 500000);
            EXPECT((asked < 165.0) == (f.caught == 0));                        /* frames left out only past the refresh */
        }
    /* 2x at ~60 fps on a 240 Hz VRR display, FIFO, each game frame handed over 2.6 to 6.4 ms after the game's thread
       presented it (sd 1.1 ms; measured on an RTX 4090: 4.5 ms at the median, sd 1.05 to 1.15, the presents themselves
       0.27 ms apart at most of the time): on the game's own timeline every frame is shown as long after its picture
       as the others (sd under 0.5 ms; 0.39 here), where on the hand-over's (RX_VK_FG_GAME_CLOCK=0, as before) the
       screen moved with the hand-over (sd over 0.8 ms; 1.04 here); the GPU's delay takes up how much the
       hand-over's lag varies, so the frames are shown no more than a millisecond later than before (0.34 ms here),
       none waiting, the delay never at its most, every set on its present */
    static int64_t lag[600];
    lag_fill(lag, 600, 2600000, 6400000, 1);
    /* (each case at the hand-over, RX_VK_FG_GAME_CLOCK=0: off, then on the game's timeline: on, where the frames are
       shown as long after their pictures as the others, sd at most sd_most and no more than off, from frame to frame
       too, none waiting, the delay never at its most, a game frame, and every set on its present but the one not known) */
    const auto both = [&](const int64_t* g, const int64_t* gpu, const int64_t* l, int unknown, double sd_most,
                          Report& on, Report& off) {
        run_fifo(g, 600, gpu, 1, hz240, hz240, 300000, f, true, l, true, unknown);
        off = report(f);
        EXPECT(f.waiting == 0 && f.untimed == 0);
        run_fifo(g, 600, gpu, 1, hz240, hz240, 300000, f, true, l, false, unknown);
        on = report(f);
        EXPECT(f.waiting == 0 && f.untimed == 0 && on.min_gap >= hz240);
        EXPECT(on.after_sd <= sd_most && on.after_sd <= off.after_sd && on.jump_sd <= off.jump_sd);
        EXPECT(f.capped == 0);
        EXPECT(f.fallback == (unknown >= 300));
    };
    Report on, off;
    both(g60, gpu5, lag, -1, 500000, on, off);
    EXPECT(off.after_sd >= 800000);
    EXPECT(on.after_mean - off.after_mean <= 1000000);
    const int64_t base_extra = f.extra_max;
    /* handed over 12.1 to 15.9 ms after the presents (as spread as above, near a game frame: a GPU-bound replay): placed
       on the presents themselves, the delay needed the lag, the GPU's 5 ms and 1 to spare, over a game frame, so it
       stayed at its most (every set) and the frames went out as they came, with the hand-over (sd 1.31 ms, the
       hand-over's own 1.03); the lag smoothed, it takes up only how much the lag varies (0.38 here) */
    static int64_t lag_long[600];
    lag_fill(lag_long, 600, 12100000, 15900000, 2);
    both(g60, gpu5, lag_long, -1, 500000, on, off);
    /* 90 to 110 fps, the GPU's frames 3.5 ms, handed over 2.6 to 6.4 ms after: the lag, the GPU's time and 1 to spare
       passed the game frame there too (placed on the presents themselves, the delay at its most in 52 sets of 300) */
    static int64_t g100[600], gpu35[600];
    lag_fill(g100, 600, 9100000, 11100000, 3);
    for (int i = 0; i < 600; i++) gpu35[i] = 3500000;
    both(g100, gpu35, lag, -1, 500000, on, off);
    /* once a second a frame handed over 18 ms after its present: that set comes late on the screen, but it does not feed
       the delay back (handed over 1.5 game frames after the one before, pace_feeds), so the delay stays where it was
       (fed back as on the game's timeline alone it went to 13.2 ms, placed on the presents themselves to 16.6) */
    static int64_t lag_spike[600];
    for (int i = 0; i < 600; i++) lag_spike[i] = i % 60 == 30 ? 18 * ms : lag[i];
    both(g60, gpu5, lag_spike, -1, 1e9, on, off);
    EXPECT(f.extra_max <= base_extra + 1000000);
    /* handed over 17 to 19 ms after the presents (over a game frame), set 350's present not known: put at its hand-over,
       the lag kept, so the next set is on its present again (taken against the place before, the hand-over later than
       the next present, the sets after it stayed at the hand-over until a game frame came longer than the lag: 23 of
       300 here, sd 3.35 ms against 0.24) */
    static int64_t lag_over[600];
    lag_fill(lag_over, 600, 17 * ms, 19 * ms, 4);
    both(g60, gpu5, lag_over, 350, 500000, on, off);
    /* 30 fps (31 to 35.6 ms apart), handed over 25 to 40 ms after the presents (a game frame and more, as spread): every
       set within fixed_clock's 100 ms, on its present; the delay takes up how much the lag varies (sd 1.80 ms against
       4.42 at the hand-over), 1.3 ms later here */
    static int64_t g30[600], lag_30[600];
    lag_fill(g30, 600, 31 * ms, 35600000, 5);
    lag_fill(lag_30, 600, 25 * ms, 40 * ms, 6);
    both(g30, gpu5, lag_30, -1, 2500000, on, off);
    EXPECT(on.after_mean - off.after_mean <= 2000000);
    /* the lag's steps: handed over 2.6 to 6.4 ms after the presents, from set 350 12.1 to 15.9 (the replay GPU-bound), from
       set 470 2.6 to 6.4 again. Each step is one jump on the screen on either timeline (7.4 ms at the hand-over, 8.0 on
       the presents: a frame is not shown before it is made), then on the presents the frames glide to the new lag as the
       smoothed lag follows (up: two sets uneven, then the delay rises; down: about 15 sets, each frame up to a
       millisecond sooner than the one before) where at the hand-over they moved with it: from frame to frame 0.50 ms
       against 0.88. None waiting, none left out, the delay never at its most, at most a millisecond later */
    static int64_t lag_step[600];
    for (int i = 0; i < 600; i++) lag_step[i] = i >= 350 && i < 470 ? lag_long[i] : lag[i];
    run_fifo(g60, 600, gpu5, 1, hz240, hz240, 300000, f, true, lag_step, true);
    off = report(f);
    run_fifo(g60, 600, gpu5, 1, hz240, hz240, 300000, f, true, lag_step, false);
    on = report(f);
    EXPECT(f.waiting == 0 && f.untimed == 0 && f.caught == 0 && f.capped == 0 && f.fallback == 0 && on.min_gap >= hz240);
    EXPECT(on.jump_sd <= off.jump_sd && on.jump_max <= off.jump_max + 1000000);
    EXPECT(on.after_mean - off.after_mean <= 1000000);
    /* a hitch: the game's thread held 150 ms at set 400 (a load), the frames handed over 2.6 to 6.4 ms after their presents
       before it and 12.1 to 15.9 after (the replay GPU-bound after the load): the set after the hitch has no times
       (nothing to place it between) and takes the lag again, so the sets after it are on their presents at once, the
       game frames shown at their times (at most 0.3 ms late) and from frame to frame 0.45 ms against 0.83 at the
       hand-over; the new lag's one jump falls in the 150 ms the game held. None waiting, none left out, the delay never
       at its most. (The lag taken again, not smoothed through the hitch, is fixed_clock's own check below: on this
       model both look alike) */
    static int64_t g_hitch[600], lag_hitch[600];
    for (int i = 0; i < 600; i++) g_hitch[i] = i == 400 ? 150 * ms : g60[i], lag_hitch[i] = i < 400 ? lag[i] : lag_long[i];
    run_fifo(g_hitch, 600, gpu5, 1, hz240, hz240, 300000, f, true, lag_hitch, true);
    off = report(f);
    EXPECT(f.waiting == 0 && f.untimed == 1);
    run_fifo(g_hitch, 600, gpu5, 1, hz240, hz240, 300000, f, true, lag_hitch, false);
    on = report(f);
    EXPECT(f.waiting == 0 && f.untimed == 1 && f.caught == 0 && f.capped == 0 && f.fallback == 0 && on.min_gap >= hz240);
    EXPECT(on.jump_sd <= off.jump_sd && on.lag_max <= 1000000);
    /* 3x and 4x (from two made frames FIFO's catch-up may leave some out), handed over as above with the lag's step;
       once a second a present held in the replay for the main thread's signal until the game's next present let it go
       (handed over a game frame later: vk_replay.cpp replay_thread_main), and once the game's thread stalled while a
       present was held, until hold_ms let it go (50 ms). That set's game frame was due on the presents about 28 ms
       before its hand-over: measured from there, the catch-up left all its made frames out but one (no frames a refresh
       apart from the hand-over end within a refresh of a time already past) and the game frame went late anyway. Held
       to where its hand-over puts it (hand_due: RX_VK_FG_GAME_CLOCK=0's time) the set keeps them, as at the hand-over.
       The other sets are as they were (neither the step nor the presents held a game frame put a game frame's time
       before its hand-over): none waiting, a refresh apart, no more frames left out than at the hand-over */
    static int64_t g_held[600], lag_held[600];
    for (int i = 0; i < 600; i++) g_held[i] = g60[i], lag_held[i] = lag_step[i];
    for (int i = 30; i < 599; i += 60) lag_held[i] += g60[i + 1];
    lag_held[500] = 50 * ms + lag[500], g_held[501] = lag_held[500] + 2 * ms;
    for (const int m : {2, 3}) {
        run_fifo(g_held, 600, gpu5, m, hz240, hz240, 300000, f, true, lag_held, true);
        const int off_caught = f.caught;
        EXPECT(f.behind == 0);                                            /* at the hand-over never */
        run_fifo(g_held, 600, gpu5, m, hz240, hz240, 300000, f, true, lag_held, false);
        on = report(f);
        EXPECT(f.waiting == 0 && f.untimed == 0 && f.fallback == 0 && on.min_gap >= hz240);
        EXPECT(f.behind == 1 && f.caught_behind == 0);
        EXPECT(f.caught <= off_caught);
    }
    /* the catch-up itself: a 3x and a 4x set whose game frame was due 28 ms before now, the frame before shown 10 ms
       ago, on 240 Hz. From that time all its made frames but one are left out, as at the hand-over for a set taken that
       late (hand_due 0); held to its hand-over's time (17 ms on) none. A set on time keeps them whatever hand_due: the
       game frame is never held to a time before its own */
    {
        const int64_t now = 1000 * ms;
        const int64_t late3[] = {now - 36 * ms, now - 32 * ms, now - 28 * ms};
        const int64_t late4[] = {now - 40 * ms, now - 36 * ms, now - 32 * ms, now - 28 * ms};
        const int64_t ontime[] = {now, now + 4 * ms, now + 8500000};
        EXPECT(fifo_catch_up(2, late3, now - 10 * ms, 0, hz240, now, 0) == 1);
        EXPECT(fifo_catch_up(3, late4, now - 10 * ms, 0, hz240, now, 0) == 2);
        EXPECT(fifo_catch_up(2, late3, now - 10 * ms, 0, hz240, now, now + 17 * ms) == 0);
        EXPECT(fifo_catch_up(3, late4, now - 10 * ms, 0, hz240, now, now + 17 * ms) == 0);
        EXPECT(fifo_catch_up(2, ontime, now - 10 * ms, 0, hz240, now, 0) == 0);
        EXPECT(fifo_catch_up(2, ontime, now - 10 * ms, 0, hz240, now, now - 40 * ms) == 0);
    }
    /* past the refresh (3x and 4x at about 55 fps on 165 Hz), handed over as measured: no game frame due before its
       hand-over, so the catch-up holds each to its own time as before, within a refresh (held to the hand-over's time
       whenever that is later, 3x showed them up to 6.84 ms after it, the lag's excess over the smoothed one) */
    for (const int m : {2, 3}) {
        for (int i = 0; i < 600; i++) gx[i] = 18000000 + (i % 3 - 1) * 400000;
        run_fifo(gx, 600, gpu5, m, hz165, hz165, 300000, f, true, lag);
        const Report o = report(f);
        EXPECT(f.behind == 0 && f.waiting == 0 && o.min_gap >= hz165 && o.lag_max <= hz165 + 500000);
    }
    /* below the game's cap: its thread held in its present until the render thread handed the frame before over (its
       work 6 to 14 ms, the replay's 17 to 23: 50 fps, each present held 10 ms), 2x on 240 Hz. Placed on the presents, the
       sets took in how the game's work and the replay's vary both (a present comes a work after the hand-over before it,
       its own hand-over a replay after that one): the GPU's delay ran to 11.4 ms against 7.2 at the hand-over, from frame
       to frame 2.16 ms against 0.96, a made frame and the game frame after it a refresh apart (in the game, RTX 4090 under
       a GPU load at about 50 fps, the delay reached a game frame 10.6 times a log window, against 0.5 at the hand-over,
       that run first). While its thread is held there the sets are at their hand-over, as with RX_VK_FG_GAME_CLOCK=0,
       so the screen is as there */
    static int64_t cpu[600], cpu_free[600], cpu_mixed[600], render[600];
    lag_fill(cpu, 600, 6 * ms, 14 * ms, 7);
    lag_fill(render, 600, 17 * ms, 23 * ms, 8);
    const Loop held{cpu, render};
    run_fifo(g60, 600, gpu5, 1, hz240, hz240, 300000, f, true, nullptr, true, -1, &held);
    off = report(f);
    int64_t off_extra = f.extra_max;
    EXPECT(f.wait_mean >= 5 * ms && f.waiting == 0 && f.untimed == 0);
    run_fifo(g60, 600, gpu5, 1, hz240, hz240, 300000, f, true, nullptr, false, -1, &held);
    on = report(f);
    EXPECT(on.jump_sd <= off.jump_sd + 100000 && on.min_gap >= off.min_gap - 500000 && f.extra_max <= off_extra + 500000);
    EXPECT(f.waiting == 0 && f.untimed == 0 && f.capped == 0 && f.on_clock == 0 && f.moves == 0);
    /* its thread free from set 400 (its work 22 to 26 ms, longer than the replay's: none held): the sets on its presents
       again once the smoothed wait is under 0.5 ms (21 sets later), and once only; the screen as at the hand-over */
    lag_fill(cpu_free, 600, 22 * ms, 26 * ms, 9);
    for (int i = 0; i < 600; i++) cpu_mixed[i] = i < 400 ? cpu[i] : cpu_free[i];
    const Loop freed{cpu_mixed, render};
    run_fifo(g60, 600, gpu5, 1, hz240, hz240, 300000, f, true, nullptr, true, -1, &freed);
    off = report(f);
    off_extra = f.extra_max;
    run_fifo(g60, 600, gpu5, 1, hz240, hz240, 300000, f, true, nullptr, false, -1, &freed);
    on = report(f);
    EXPECT(on.jump_sd <= off.jump_sd + 100000 && on.min_gap >= off.min_gap - 500000 && f.extra_max <= off_extra + 500000);
    EXPECT(f.waiting == 0 && f.untimed == 0 && f.capped == 0 && f.moves == 1 && f.on_clock >= 170 && f.on_clock <= 190);
    /* the set's place on the game's timeline (fixed_clock): the game's thread's present, the render thread's lag after
       the presents later, smoothed over 16 sets (the first takes its own); its times between the place before and its
       own (timed), the frame time smoothed between them */
    FixedClock c{};
    ClockPlace p = fixed_clock(c, 495 * ms, 0, 500 * ms, false, false);
    EXPECT(!p.timed && p.before == 0 && p.at == 500 * ms && p.lag == 5 * ms && c.lag == 5 * ms && c.game == 495 * ms);
    EXPECT(c.frame == 0);
    p = fixed_clock(c, 512 * ms, 0, 521 * ms, false, false);                     /* 9 ms after: a sixteenth of the way */
    const int64_t lag1 = (5 * ms * 15 + 9 * ms) / 16;
    EXPECT(p.timed && p.before == 500 * ms && p.at == 512 * ms + lag1 && p.lag == 9 * ms && c.lag == lag1);
    EXPECT(c.frame == p.at - 500 * ms && c.at == p.at);
    int64_t frame_was = c.frame;
    const int64_t at1 = p.at;
    p = fixed_clock(c, 0, 0, 538 * ms, false, false);                            /* not known: at the hand-over, the lag kept */
    EXPECT(p.timed && p.before == at1 && p.at == 538 * ms && p.lag == -1 && c.lag == lag1 && c.game == 512 * ms);
    EXPECT(c.frame == (frame_was * 7 + (538 * ms - at1)) / 8);
    /* a present it cannot take: not after the last one taken, after now, more than 100 ms before now, or
       RX_VK_FG_GAME_CLOCK=0: at the hand-over, the lag kept */
    const int64_t refused[][2] = {{512 * ms, 550 * ms}, {505 * ms, 550 * ms}, {551 * ms, 550 * ms}, {549 * ms, 650 * ms}};
    for (const auto& q : refused) {
        FixedClock k = c;
        p = fixed_clock(k, q[0], 0, q[1], false, false);
        EXPECT(p.at == q[1] && p.lag == -1 && k.lag == lag1 && k.game == 512 * ms);
    }
    {
        FixedClock k = c;
        p = fixed_clock(k, 545 * ms, 0, 551 * ms, false, true);                  /* RX_VK_FG_GAME_CLOCK=0 */
        EXPECT(p.timed && p.at == 551 * ms && p.lag == -1 && k.lag == lag1 && k.game == 512 * ms);
    }
    p = fixed_clock(c, 545 * ms, 0, 551 * ms, false, false);                     /* on the presents again */
    const int64_t lag2 = (lag1 * 15 + 6 * ms) / 16;
    EXPECT(p.timed && p.before == 538 * ms && p.at == 545 * ms + lag2 && c.lag == lag2 && c.game == 545 * ms);
    /* a place not after the one before (a hand-over later than the lag, then a present not known): no times, the frame
       time kept */
    p = fixed_clock(c, 0, 0, 575 * ms, false, false);
    frame_was = c.frame;
    p = fixed_clock(c, 565 * ms, 0, 570 * ms, false, false);
    EXPECT(!p.timed && p.at < p.before && c.frame == frame_was && c.at == p.at);
    /* a hitch (the hand-over over 100 ms after the one before): the lag taken again, no times */
    p = fixed_clock(c, 700 * ms, 0, 712 * ms, true, false);
    EXPECT(!p.timed && p.at == 712 * ms && p.lag == 12 * ms && c.lag == 12 * ms && c.frame == frame_was);
    /* a place over 100 ms after the one before: no times */
    p = fixed_clock(c, 815 * ms, 0, 820 * ms, false, false);
    EXPECT(!p.timed && p.at - p.before > 100 * ms && c.frame == frame_was);
    /* a hitch with the place within 100 ms of the one before (the hand-over over 100 ms after the one before, the present
       before it known): the lag taken again, no times either (the frame time not smoothed through the hitch) */
    {
        const int64_t before_at = c.at;
        p = fixed_clock(c, 830 * ms, 0, 840 * ms, true, false);
        EXPECT(p.at - before_at > 0 && p.at - before_at <= 100 * ms && p.at == 840 * ms && p.lag == 10 * ms);
        EXPECT(!p.timed && c.lag == 10 * ms && c.frame == frame_was);
        p = fixed_clock(c, 850 * ms, 0, 860 * ms, false, false);                  /* the set after it: timed again */
        EXPECT(p.timed && p.before == 840 * ms && c.frame != frame_was);
    }
    /* where a set's hand-over puts its game frame (fixed_hand_due): its own time and how far the place is behind the
       hand-over when it is due before it; none at or after it */
    EXPECT(fixed_hand_due(100 * ms, 90 * ms, 130 * ms) == 140 * ms);
    EXPECT(fixed_hand_due(100 * ms, 130 * ms, 130 * ms) == 100 * ms);
    EXPECT(fixed_hand_due(130 * ms, 90 * ms, 130 * ms) == 0);
    EXPECT(fixed_hand_due(131 * ms, 90 * ms, 130 * ms) == 0);
    /* how long the game's thread was held in its present (wait), each taken to 2 ms at most and smoothed over 16 presents:
       over 1 ms (the game below its cap, held by the replay) its sets are at their hand-over, until it is under 0.5 ms
       again; the first set on the presents then is at its hand-over too (the lag taken again). Held 8 ms each from
       none: the 11th set at its hand-over */
    {
        FixedClock k{};
        int64_t t = 1000 * ms;
        int i = 1;
        for (; i <= 11; i++, t += 20 * ms) {
            p = fixed_clock(k, t, 8 * ms, t + 25 * ms, false, false);
            if (i < 11) EXPECT(p.lag == 25 * ms && p.at == t + 25 * ms);
        }
        EXPECT(p.lag == -1 && p.at == t - 20 * ms + 25 * ms && k.game == t - 20 * ms);
        /* a present not known meanwhile: at its hand-over, its wait not taken (taken, the sets would be on the presents
           again a set sooner below) */
        p = fixed_clock(k, 0, 0, t + 25 * ms, false, false);
        EXPECT(p.lag == -1 && p.at == t + 25 * ms);
        t += 20 * ms;
        /* none held after it: at the hand-over still 10 sets (the wait 2 ms at most, so as from 2 ms: 21), then on the
           presents where the hand-over is, the lag taken again, then smoothed */
        int on_again = 0;
        for (i = 1; i <= 30 && !on_again; i++, t += 20 * ms) {
            p = fixed_clock(k, t, 0, t + 9 * ms, false, false);
            if (p.lag >= 0) on_again = i;
        }
        EXPECT(on_again == 11 && p.lag == 9 * ms && p.at == t - 20 * ms + 9 * ms && k.lag == 9 * ms);
        p = fixed_clock(k, t, 0, t + 25 * ms, false, false);
        EXPECT(p.lag == 25 * ms && p.at == t + (9 * ms * 15 + 25 * ms) / 16);
        /* at the game's cap, a present held 30 ms once a second (a load, a pipeline made): on the presents throughout */
        FixedClock cap{};
        bool all_on = true;
        for (i = 0, t = 1000 * ms; i < 600; i++, t += 16 * ms) all_on &= fixed_clock(cap, t, i % 60 == 30 ? 30 * ms : 0,
                                                                                    t + 5 * ms, false, false).lag >= 0;
        EXPECT(all_on);
        /* RX_VK_FG_GAME_CLOCK=0: at the hand-over, the waits not taken either (the first set on the presents once it is
           on again is) */
        FixedClock off_k{};
        bool all_off = true;
        for (i = 0, t = 1000 * ms; i < 20; i++, t += 20 * ms)
            all_off &= fixed_clock(off_k, t, 8 * ms, t + 25 * ms, false, true).lag == -1;
        p = fixed_clock(off_k, t, 0, t + 25 * ms, false, false);
        EXPECT(all_off && p.lag == 25 * ms && p.at == t + 25 * ms);
    }
    /* which sets feed the GPU's delay back (pace_feeds): not after a game frame over 1.5 smoothed ones, on the game's
       timeline or in the hand-overs */
    EXPECT(pace_feeds(17 * ms, 17 * ms, 17 * ms, 17 * ms));
    EXPECT(pace_feeds(24 * ms, 16 * ms, 24 * ms, 16 * ms));
    EXPECT(!pace_feeds(25 * ms, 16 * ms, 17 * ms, 17 * ms));
    EXPECT(!pace_feeds(17 * ms, 17 * ms, 25 * ms, 16 * ms));
}
