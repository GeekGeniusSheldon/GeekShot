/* (longshot, issue 1113) Input recordings for repeatable test runs and benchmarks: the glue of host/input_movie.h (what a
   recording is, and the format) to the switches, the menu and bridge controls, the file and the log. The places that call
   here are the ones where input reaches the game: host/nn_hid.c (each read of controller No.1, and of the motion sensors),
   host/mouse_native.c (the native mouse camera, in the player camera's update), game-core's menus.rs (the mouse in the game's
   menus), host/hos_main.c (Link's update: the marks, the anchors and the Debug tools' actions) and the game side
   (game_movie_setting: the Debug tools' rows a replay answers).

   A recording starts from the switches at the game's start (HOS_INPUT_RECORD, HOS_INPUT_PLAY), or at run time from the
   Insert menu's Debug tab or the control bridge (hos_input_record_start, hos_input_play_start); it ends at its stop, the
   end of the file it plays, or the game's close.

   HOS_INPUT_RECORD=<file>: writes what the game was given. HOS_INPUT_FROM=play (the default) starts at the first read of
   the game frame after Link's first update, so a load that takes more or fewer frames on another run or PC does not move
   the inputs against the game; =boot starts at the first read of the game (the title, its menus and the load are in the
   recording). The unit is the game frame, by the game clock (hos_step_probe's +0xd58: +1 a frame at the Per frame step):
   the game reads controller No.1 from its job graphs, twice in most frames, once or three times in some, while Link's
   update runs on another worker. An input that changed between a frame's two reads reached Link or not as the race went,
   so replays given the same reads left the recording at the first stick change (2026-11-18: the same update, 1348, in
   every pair of runs). So a frame has one pad: recording, its first read takes the input and its later reads are given
   the same; a replay gives every read of frame n the recording's pad of frame n. The reads each frame had are written
   down (frames lines) for a look, not used.
   Loads after the start (a teleport, a door, the age switch) are anchors: Link's first update after MOVIE_ANCHOR_GAP
   frames without one. A replay re-bases its frames at each of its own anchors to the recording's, and when its load takes
   longer it waits at the anchor's frame (the pad given again) until its own: the input after a load is where it was
   against the game, however long the load took.
   The Debug tools' actions (teleports, the age, items, Mark and Return, the hour) are recorded where the game takes them,
   and the Debug tools' rows that change what the game does (heart protection, flight, the free camera, Link's speed,
   damage taken) at the start and at each change: a replay takes no live action (the menu's, HOS_INPUT_LIVE's or the
   bridge's), gives the recorded ones at their frame, and answers the game side's settings for those rows with the recording's values,
   so the player's own menu does not change the replay, nor the replay the player's menu.
   HOS_INPUT_PLAY=<file>: gives the game the recording from the same point (the header's "from"), and nothing of the player's
   devices, the script or the bridge until it ends; then the game's input is the player's again. Each of Link's updates is
   held to the recording's marks: the first that differs is logged with the frame and how far apart, and the end says how
   many did. Both set: the replay is recorded too (to HOS_INPUT_RECORD): its own marks, views and frames beside the
   recording's, for analysis/ or a test to set side by side (the same pads, written again), and a result line at its end.
   Not to the file it plays (the same name, a link or another spelling of it): its start would open that for writing and
   wipe it, so it is refused and the playback goes on unrecorded.
   Neither set (a player's game): every hook returns after one atomic load (movie_mode_now), and its callers read and copy
   nothing for it (hos_input_movie_active).
   Two modes. Follow, a playback started in a running game (the menu, the bridge): at the run's own speed and step,
   Link pinned at every update to where the recording has him by the game clock's time, by the actor's own direct set
   with the recording's velocity (movie_follow), and the camera's angles the same way. Verify, a playback from the
   switches (or HOS_INPUT_VERIFY=1): the game's own physics, corrected as below, for tests.
   Verify's HOS_INPUT_SYNC=<updates> (1 by default, 0 off): where the replay leaves a fingerprint it is put back,
   at every <updates>-th update: the camera's state block (the view line's 14 words) at the start of its update, its
   inputs first, and Link at the mark's position through the game's own move of his character controller
   (host/hos_main.c). Only while it is close: Link further than HOS_INPUT_SYNC_MAX metres (1 by default) from the mark is
   a replay that went another way (a hit taken, a door missed), not float noise: it is said once ("diverged") and nothing
   is put back after it, so a test fails on it rather than being steered back. Link is turned to the mark's facing too,
   where it has one; the camera's block put back is the mouse camera's new start (MovieCam.put), or the angles it holds
   would be written over it in the same update. The input stays the recording's; what else
   the game has (velocities, other actors, timers) is not put back, so a corrected replay follows the recording without
   proving that it would have: HOS_INPUT_SYNC=0 is the exact test. Every correction is counted, and the end says how
   many, the largest and the mean.
   A playback started at run time first puts Link at the recording's first mark and facing and the camera at its first
   view, and starts once he stands still (movie_pose_step); one from the switches starts in place, as from the save.
   A recording made for assets/routes/ (HOS_INPUT_ROUTE=1, or the bridge's record route): no guest words and no addresses,
   so it can be committed: views with the yaw and pitch alone, only stock tab names for menu choices, and the
   save it starts from in its header (HOS_INPUT_SAVE).

   Verify is exact only where the game is: the 60 cap with the Per frame game speed (system/gameplay:game_speed=0), the
   same clock (HOS_FIXED_TIME), the same save and the same settings; its log says at the start when the step is the wall
   clock's (a cap above 60 or Real time, the frames then the game clock's sixtieths, several of the game's to one). A run that records
   or plays from its start also takes the host's own time-based choices by the game clock (hos_input_movie_time), and has
   no movie pacing (host/nn_vi.c). */
#include "hos.h"
#include "input_movie.h"
#include "../game/game.h"   /* (the game's hooks this file calls) */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <windows.h>   /* (SRWLOCK, LONG64; on Linux host/posix's) */
#ifndef _WIN32
#include <sys/stat.h>   /* (movie_same_file) */
#endif
#include "game_settings.h"   /* the game's settings snapshot */

extern volatile LONG64 hos_present_count;          /* (host/nvn_native.c: the game's presents) */
extern volatile uint32_t hos_frame_seconds_bits;   /* (host/nn_vi.c: 0 while the step is the game's own) */
extern volatile uint64_t hos_step_probe;           /* (host/nn_vi.c: the game's step object, its +0xd58 the game clock) */
const char *hos_version(void);                     /* (host/hos_main.c) */
extern const char *hos_user_dir;                   /* (host/nn_fs.c: the player's folder) */

enum { MOVIE_OFF, MOVIE_RECORD, MOVIE_PLAY };
#define MOVIE_SETTLE 30   /* (Link's updates a run-time playback holds him to the recording from its start: half a second) */

static SRWLOCK movie_lock = SRWLOCK_INIT;
/* (-1 until the first hook decides from the switches; then OFF, RECORD or PLAY, changed only under movie_lock (a start, a
   stop, an end) and read without it, so a player's game, with nothing recorded or played, returns from every hook before
   any lock, guest read or copy: movie_mode_now) */
static int movie_mode = -1;

/* (one recording or playback: started at a start, cleared at its end (movie_reset); under movie_lock) */
typedef struct {
    int from_play, started, over;
    int rec;                     /* (a recording is written: alone, or a replay's) */
    int route;                   /* (a route's: no guest words, no addresses) */
    int runtime;                 /* (started from the menu or the bridge: Link put at the recording's start first) */
    uint32_t reads;              /* (controller reads since the start) */
    uint32_t updates;            /* (Link's updates seen, all of them; k0 the count at the start) */
    uint32_t k0;
    uint32_t cams, gyros;        /* (the camera's updates and the motion reads since the start) */
    uint32_t cams_before;        /* (the camera's updates before the start: what a start shares with another) */
    FILE *file;
    MovieRun run;
    MovieAt cam_at, gyro_at, link_at;   /* (each hook's calls within the frame: the points' i) */
    MovieCamRec cam_rec;
    MovieGyroRec gyro_rec;
    float last_pos[3];
    int have_pos;
    MovieTape tape;
    uint32_t drifts, checked, menu_missed, menu_given;
    double last_clock, link_clock;      /* (the game clock at the last read, at Link's first update) */
    double last_update_clock;           /* (at Link's last update: a gap past MOVIE_ANCHOR_GAP makes the next an anchor) */
    double clock0;                      /* (frame 0's clock; a replay moves it at each anchor) */
    int by_clock;                       /* (frames are the clock's: the Per frame step) */
    uint32_t frame, frame_first, resyncs;   /* (the frame since the start, the read it began at) */
    MoviePad frame_pad;                 /* (the frame's pad: taken at its first read, or the recording's) */
    int64_t pad_frame;                  /* (the frame frame_pad is for) */
    MovieFramesRec frames_rec;
    MovieView last_view;
    int have_view;
    uint32_t view_drifts, view_checked, input_drifts;
    int sync;                           /* (HOS_INPUT_SYNC: put back at every sync-th update; 0 never) */
    float sync_max;                     /* (HOS_INPUT_SYNC_MAX: metres past which Link is not put back: diverged) */
    float sync_min;                     /* (HOS_INPUT_SYNC_MIN: metres under which Link is left where he is) */
    int follow;                         /* (Follow: pinned to the recording by game time; 0 Verify: the game's physics, corrected) */
    int want;                           /* (the mode asked for: MOVIE_WANT_*) */
    float last_vel[3];                  /* (recording: Link's velocity in the last mark) */
    int64_t wall0;                      /* (hos_now_ns at frame 0) */
    uint32_t syncs_input, syncs_view, syncs_link;
    float sync_largest;                 /* (metres, Link's largest correction) */
    double sync_total;
    int diverged;
    uint32_t anchors;                   /* (anchors seen since the start: the next one's n) */
    uint32_t anchors_met;
    int held;                           /* (a replay waiting at an anchor's frame for its own load to end) */
    uint32_t held_frames;
    double held_clock;                  /* (the game clock when the wait began) */
    int32_t opt_rec[MOVIE_OPTIONS];     /* (recording: the options last written) */
    uint32_t opt_rec_have;
    uint32_t actions_given, actions_dropped;
    /* (a playback started at run time, before its start: Link taken to the recording's age and map first, through the
       Debug tab's age switch and teleport (movie_prep_step); prep 1 while that goes on) */
    int prep, want_child, want_dest, prep_tries, prep_step, prep_ticket;   /* (prep_step: 1 the age switch, 2 the teleport) */
    int64_t prep_at;
    /* (then, there: Link put at the recording's first mark and facing and the camera at its first view, until he stands
       still (movie_pose_step); pose 1 while that goes on) */
    int pose;
    MoviePose pose_st;
    float last_face;                    /* (recording: the facing last written in a mark) */
    char path[1024], rec_path[1024], map[64];
} MovieState;
static MovieState S;
enum { MOVIE_WANT_DEFAULT, MOVIE_WANT_FOLLOW };   /* (S.want) */
#define MOVIE_VIEW_MIN 0.05f    /* (degrees: Follow's camera left where it is under it) */
#define MOVIE_FOLLOW_LAG 2.0    /* (updates: the actor's direct set shows that many on) */
#define MOVIE_FOLLOW_APART 0.01f   /* (metres: Follow's Link counted as apart past it) */
#define MOVIE_FOLLOW_FRAMES 4.0    /* (the engine's real-time cap: the most game frames one update's step ever covers) */
#define MOVIE_FOLLOW_SLACK 0.02    /* (a capped step measures a hair past four: clock rounding, not a stall) */

/* (a replay's settings so far, under movie_lock: movie_options_play) */
static int32_t movie_opt_v[MOVIE_OPTIONS];
static uint32_t movie_opt_have;
static char movie_last_path[1024];   /* (the last recording written: the menu's Last recording) */
static char movie_why[128];   /* (why the last run-time playback was given up before its start, or did not end cleanly: the
                                 menu's line; under movie_lock) */
/* (the last playback's end, kept from its end until the next play starts, under movie_lock: what a poll after the end
   reads, the playback's own state being reset then) */
static struct { int over, clean, diverged; uint32_t frame, end, syncs; } movie_last;

static void movie_reset(void) {   /* (under movie_lock: nothing recorded or played) */
    movie_tape_free(&S.tape);
    memset(&S, 0, sizeof S);
    S.from_play = 1, S.pad_frame = -1, S.sync = 1, S.sync_max = 1.0f;
    S.last_clock = S.link_clock = S.last_update_clock = -1.0;
}

/* the game clock (1/60 s, +1 a frame at the 60 cap's Per frame step), or -1 in a build without the step's hook */
static double movie_clock(void) {
    const uint64_t step = __atomic_load_n(&hos_step_probe, __ATOMIC_RELAXED);
    if (!step) return -1.0;
    double v;
    memcpy(&v, GP(step + 0xd58), sizeof v);
    return v;
}

static int movie_on(void) {   /* (started and not over: under movie_lock) */
    return movie_mode > MOVIE_OFF && S.started && !S.over;
}

/* (under movie_lock, started) The frame a hook runs in, by the game clock as the pads' frames are (else the pads' frame):
   from the camera's, the motion's and Link's own threads, so not the frame the last controller read began. A replay waiting
   at an anchor stays at its frame */
static uint32_t movie_hook_frame(void) {
    if (!S.by_clock || S.held) return S.frame;
    const double d = movie_clock() - S.clock0;
    return d > 0 ? (uint32_t)(d + 0.5) : 0;
}

static void movie_write(const char *line, int n) {
    if (!S.file || n <= 0) return;
    if (fwrite(line, 1, (size_t)n, S.file) != (size_t)n || fflush(S.file)) {
        hos_log("input: writing the recording %s failed: it stops here", S.rec_path);
        fclose(S.file);
        S.file = NULL;
    }
}

static void movie_summary(const char *how) {
    hos_log("input: playback %s at frame %u of %u: %u of %u updates of Link's apart from the recording; %u menu choices given, "
            "%u not met; %u of %u camera updates apart from it (its inputs at %u); %u frames had another count of reads", how,
            S.frame, S.tape.end, S.drifts, S.checked, S.menu_given, S.menu_missed, S.view_drifts, S.view_checked,
            S.input_drifts, S.resyncs);
    hos_log("input: played in %.1f s of wall time and %.1f s of the game's; the recording %.1f s",
            S.wall0 ? (double)(hos_now_ns() - S.wall0) / 1e9 : 0.0, S.by_clock && movie_clock() >= 0 ? (movie_clock() - S.clock0) / 60.0 : S.frame / 60.0, S.tape.end / 60.0);
    if (S.follow)
        hos_log("input: Follow: Link pinned at %u updates, before each the largest %.4f m and the mean %.4f m from the "
                "recording; the camera put back at %u%s", S.syncs_link, (double)S.sync_largest,
                S.syncs_link ? S.sync_total / S.syncs_link : 0.0, S.syncs_view, S.diverged ? "; diverged" : "");
    else if (S.sync)
        hos_log("input: HOS_INPUT_SYNC: put back the camera's inputs at %u updates, the camera at %u and Link at %u (the "
                "largest %.4f m, the mean %.4f m)%s", S.syncs_input, S.syncs_view, S.syncs_link, (double)S.sync_largest,
                S.syncs_link ? S.sync_total / S.syncs_link : 0.0, S.diverged ? "; diverged" : "");
    size_t untaken = 0;
    for (size_t i = 0; i < S.tape.naction; i++) untaken += !S.tape.action[i].used;
    if (S.tape.nanchor || S.tape.naction || S.actions_dropped)
        hos_log("input: %u of %zu anchors met; %u of %zu actions given (%zu not); %u live actions not taken", S.anchors_met,
                S.tape.nanchor, S.actions_given, S.tape.naction, untaken, S.actions_dropped);
}

/* (under movie_lock) The replay went another way: said once, and nothing put back from here */
static void movie_diverge(uint32_t fr, const char *why) {
    if (S.diverged) return;
    S.diverged = 1;
    hos_log("input: the replay diverged at frame %u: %s; nothing is put back from here", fr, why);
}

/* (under movie_lock) The end of a recording or a playback, by its stop, its file's end or the game's close: the last
   lines written, the file closed, the playback's count said; then nothing recorded or played */
static void movie_list_changed(void);   /* (below: the recordings folder listed again) */

static void movie_finish(const char *how) {
    const int mode = movie_mode;
    if (S.rec && S.file) {
        char line[512];
        MovieFrames done;
        if (S.started && S.reads > S.frame_first && !S.held &&   /* (the last frame, if it had reads: a replay ends at one that had none) */
            movie_frames_step(&S.frames_rec, S.frame, S.frame_first, S.reads - S.frame_first, &done))
            movie_write(line, movie_frames_line(line, sizeof line, &done));
        if (S.frames_rec.open) movie_write(line, movie_frames_line(line, sizeof line, &S.frames_rec.run));
        S.frames_rec.open = 0;
        if (S.run.open) movie_write(line, movie_pad_line(line, sizeof line, S.run.f, S.run.frames, &S.run.pad));
        S.run.open = 0;
        if (mode == MOVIE_PLAY && S.started) {   /* (a replay's own recording: how it went, for a test or dev.py ab) */
            const int n = snprintf(line, sizeof line, "{\"f\":%u,\"cmd\":\"result\",\"link_apart\":%u,\"link_checked\":%u,"
                                   "\"camera_apart\":%u,\"camera_checked\":%u,\"syncs\":%u,\"largest\":%.4f,\"diverged\":%d,"
                                   "\"anchors\":%u,\"anchors_wanted\":%zu,\"ended\":\"%s\"}\n", S.frame, S.drifts, S.checked,
                                   S.view_drifts, S.view_checked, S.syncs_link, (double)S.sync_largest, S.diverged,
                                   S.anchors_met, S.tape.nanchor, how);
            movie_write(line, n > 0 && (size_t)n < sizeof line ? n : 0);
        }
        if (S.file) fclose(S.file);
        S.file = NULL;
        hos_log("input: recorded %u frames (%u reads), %u camera updates and %u motion reads to %s", S.frame + 1, S.reads,
                S.cams, S.gyros, S.rec_path);
        if (mode == MOVIE_RECORD) snprintf(movie_last_path, sizeof movie_last_path, "%s", S.rec_path);
        movie_list_changed();   /* (a new file in the folder, maybe: listed at once) */
    }
    if (mode == MOVIE_PLAY && S.started && !S.over) {
        S.over = 1;
        movie_summary(how);
    }
    if (mode == MOVIE_PLAY) {   /* (kept for a poll after the end: hos_input_movie_status's last_*) */
        movie_last.over = 1, movie_last.diverged = S.diverged;
        movie_last.clean = S.started && !S.diverged && !strcmp(how, "over");
        movie_last.frame = S.frame, movie_last.end = S.tape.end, movie_last.syncs = S.syncs_link;
        if (!movie_last.clean)
            snprintf(movie_why, sizeof movie_why, "The playback %s at frame %u of %u%s.", !strcmp(how, "over") ? "ended" : how,
                     S.frame, S.tape.end, S.diverged ? " after it diverged" : "");
    }
    __atomic_store_n(&movie_mode, MOVIE_OFF, __ATOMIC_RELEASE);
    movie_reset();
}

/* (the game's close work, host/hos_close.c hos_close_finish, and atexit for any other way out: ExitProcess runs no atexit
   handler of the exe's. Once: the last run written, the file closed, the playback's count said) */
void hos_input_movie_close(void) {
    AcquireSRWLockExclusive(&movie_lock);
    static int closed;
    if (!closed) {
        closed = 1;
        if (movie_mode > MOVIE_OFF) movie_finish("stopped");
    }
    ReleaseSRWLockExclusive(&movie_lock);
}
static void movie_at_exit(void) { hos_input_movie_close(); }

static int movie_load(const char *path) {   /* (into S.tape) */
    FILE *f = fopen(path, "rb");
    if (!f) {
        hos_log("input: playback: cannot open %s: no playback", path);
        return 0;
    }
    static char line[8192];
    unsigned n = 0;
    int ok = 1;
    while (fgets(line, sizeof line, f)) {
        n++;
        if (movie_parse_line(&S.tape, line) < 0) {
            hos_log("input: playback: line %u of %s is not %s: no playback", n, path, MOVIE_FORMAT);
            ok = 0;
            break;
        }
    }
    fclose(f);
    if (ok && !S.tape.header) {
        hos_log("input: playback: %s has no %s header: no playback", path, MOVIE_FORMAT);
        ok = 0;
    }
    if (!ok) {
        movie_tape_free(&S.tape);
        return 0;
    }
    S.from_play = !strcmp(S.tape.from, "play");
    hos_log("input: playing %s: %u frames in %zu runs, %zu camera lines, %zu motion reads, %zu menu choices, %zu marks, "
            "%zu actions, %zu anchors, from %s%s", path, S.tape.end, S.tape.ne, S.tape.ncam, S.tape.ngyro, S.tape.nmenu,
            S.tape.nm, S.tape.naction, S.tape.nanchor, S.from_play ? "Link's first update" : "the game's first read",
            S.tape.skipped ? " (other commands passed over)" : "");
    return 1;
}

/* Whether two paths name one file: the same name, or (a link, another spelling, a hard link) the same file on the same
   volume. A path that does not name a file yet is no other file. (Paths here are UTF-8 strings: the exe's manifest makes
   the process's code page UTF-8, so getenv, fopen and the A functions take them as they are: builder/crates/build-compile/src/generated/res.rs) */
#ifdef _WIN32
static int movie_file_id(const char *path, BY_HANDLE_FILE_INFORMATION *id) {
    HANDLE h = CreateFileA(path, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                           OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    const int ok = GetFileInformationByHandle(h, id) != 0;
    CloseHandle(h);
    return ok;
}
static int movie_same_file(const char *a, const char *b) {
    if (!_stricmp(a, b)) return 1;
    BY_HANDLE_FILE_INFORMATION x, y;
    return movie_file_id(a, &x) && movie_file_id(b, &y) && x.dwVolumeSerialNumber == y.dwVolumeSerialNumber &&
           x.nFileIndexHigh == y.nFileIndexHigh && x.nFileIndexLow == y.nFileIndexLow;
}
#else
static int movie_same_file(const char *a, const char *b) {
    if (!strcmp(a, b)) return 1;
    struct stat x, y;
    return !stat(a, &x) && !stat(b, &y) && x.st_dev == y.st_dev && x.st_ino == y.st_ino;
}
#endif

/* (HOS_INPUT_SYNC and HOS_INPUT_SYNC_MAX, as a playback started from the switches takes them) */
static void movie_sync_switches(int *sync, float *sync_max) {
    const char *s = getenv("HOS_INPUT_SYNC"), *m = getenv("HOS_INPUT_SYNC_MAX");
    *sync = 1, *sync_max = 1.0f;
    if (s && *s) {
        char *end;
        const long v = strtol(s, &end, 10);
        if (*end || v < 0 || v > 1000000) hos_log("input: HOS_INPUT_SYNC=%s is not a count of updates: 1 (every update)", s);
        else *sync = (int)v;
    }
    if (m && *m) {
        const float v = strtof(m, NULL);
        if (isfinite(v) && v > 0) *sync_max = v;
        else hos_log("input: HOS_INPUT_SYNC_MAX=%s is not a distance in metres: 1", m);
    }
}

/* (under movie_lock, S reset: a playback of path set up, mode PLAY; 0 when the file does not load) */
static int movie_play_setup(const char *path, int sync, float sync_max) {
    snprintf(S.path, sizeof S.path, "%s", path);
    if (!movie_load(path)) return 0;
    S.sync = sync, S.sync_max = sync_max;
    /* (a put is not free: the move of his controller lands late and runs its collision, and putting him back every
       update for a millimetre made a drift of its own, 0.12 m an update, where the uncorrected replay stayed within 5 mm) */
    const char *min = getenv("HOS_INPUT_SYNC_MIN");
    S.sync_min = min && *min ? strtof(min, NULL) : 0.05f;
    if (!(S.sync_min >= 0)) S.sync_min = 0.05f;
    if (S.sync && !S.runtime)
        hos_log("input: HOS_INPUT_SYNC=%d: Link and the camera are put back where the replay leaves the recording, at every "
                "%d-th update, while Link is within %.2f m (HOS_INPUT_SYNC_MAX)", S.sync, S.sync, (double)S.sync_max);
    return 1;
}

/* (once, at the first hook: what this run does, from the switches; under movie_lock) */
static void movie_decide(void) {
    movie_reset();
    const char *rec = getenv("HOS_INPUT_RECORD"), *play = getenv("HOS_INPUT_PLAY");
    int mode = MOVIE_OFF;
    if (rec && *rec) S.rec = 1, snprintf(S.rec_path, sizeof S.rec_path, "%s", rec);
    if (play && *play) {
        int sync;
        float sync_max;
        movie_sync_switches(&sync, &sync_max);
        if (movie_play_setup(play, sync, sync_max)) mode = MOVIE_PLAY;
        /* (the replay recorded to the file it plays: its start would open that with "wb" and wipe the recording. Refused,
           the playback kept: "record a replay too" names another file) */
        if (S.rec && mode == MOVIE_PLAY && movie_same_file(rec, play)) {
            hos_log("input: HOS_INPUT_RECORD names the recording HOS_INPUT_PLAY plays (%s): the replay is not recorded, so the "
                    "recording is kept; name another file to record the replay", rec);
            S.rec = 0;
        }
        if (S.rec && mode == MOVIE_PLAY) hos_log("input: the replay is recorded too, to %s", rec);
        if (mode != MOVIE_PLAY) movie_reset();   /* (a playback that cannot play records nothing: it is no replay) */
    } else if (rec && *rec) {
        const char *from = getenv("HOS_INPUT_FROM");
        S.from_play = !(from && !strcmp(from, "boot"));
        if (from && *from && strcmp(from, "boot") && strcmp(from, "play"))
            hos_log("input: HOS_INPUT_FROM=%s is neither boot nor play: from play", from);
        const char *route = getenv("HOS_INPUT_ROUTE");
        S.route = route && *route && strcmp(route, "0");
        mode = MOVIE_RECORD;
        hos_log("input: recording to %s from %s%s", rec, S.from_play ? "Link's first update" : "the game's first read",
                S.route ? " (a route: no guest words)" : "");
    }
    static int at_exit;
    if (!at_exit) at_exit = 1, atexit(movie_at_exit);
    __atomic_store_n(&movie_mode, mode, __ATOMIC_RELEASE);   /* (last: a hook that sees it sees the rest decided) */
}

/* The run's mode, decided at the first call: after that one atomic load, so every hook of a player's game (nothing
   recorded or played) returns at once */
static int movie_mode_now(void) {
    int mode = __atomic_load_n(&movie_mode, __ATOMIC_ACQUIRE);
    if (mode >= 0) return mode;
    AcquireSRWLockExclusive(&movie_lock);
    if (movie_mode < 0) movie_decide();
    mode = movie_mode;
    ReleaseSRWLockExclusive(&movie_lock);
    return mode;
}

/* (the hooks' callers: whether to read and copy what a recording takes at all; 0 with nothing recorded or played) */
int hos_input_movie_active(void) {
    return movie_mode_now() > MOVIE_OFF;
}

/* (under movie_lock, recording: the game's settings it holds (by their old numbers, MOVIE_OPTION_IDS) that changed since
   the last frame, or all of them at the start; game/game.h game_movie_setting_value) */
static void movie_options_record(uint32_t fr, int all) {
    static const int ids[MOVIE_OPTIONS] = MOVIE_OPTION_IDS;
    for (int i = 0; i < MOVIE_OPTIONS; i++) {
        int v;
        if (!game_movie_setting_value(ids[i], &v)) continue;   /* (no such setting: its mod is not in this build) */
        if (!all && (S.opt_rec_have >> i & 1) && S.opt_rec[i] == v) continue;
        S.opt_rec[i] = v, S.opt_rec_have |= 1u << i;
        char line[96];
        movie_write(line, movie_option_line(line, sizeof line, fr, ids[i], v));
    }
}

/* (under movie_lock, playing: the recording's settings at frame fr, set as the menu sets them (game/game.h
   game_movie_setting, made at the game's next frame) wherever the game's differs: the player's menu changes nothing in a
   replay, as a change is put back at the next frame) */
static void movie_options_play(uint32_t fr) {
    static const int ids[MOVIE_OPTIONS] = MOVIE_OPTION_IDS;
    int32_t v[MOVIE_OPTIONS];
    uint32_t have = movie_opt_have;
    for (int i = 0; i < MOVIE_OPTIONS; i++) v[i] = movie_opt_v[i];
    movie_tape_options(&S.tape, fr, v, &have);
    for (int i = 0; i < MOVIE_OPTIONS; i++) {
        movie_opt_v[i] = v[i];
        int now;
        if ((have >> i & 1) && game_movie_setting_value(ids[i], &now) && now != v[i]) game_movie_setting(ids[i], v[i]);
    }
    movie_opt_have = have;
}

/* (the start: the header, and what makes a replay differ from the run said once) */
static void movie_start(double clock) {
    S.started = 1, S.reads = 0, S.k0 = S.updates, S.cams = S.gyros = 0;
    const double clock_from = clock - S.link_clock;
    const int realtime = HOS_SETTING(game_speed, 1) != 0, timed = __atomic_load_n(&hos_frame_seconds_bits, __ATOMIC_RELAXED) != 0;
    /* (frames are the game clock's sixtieths of a second, whatever the step: at the 60 cap's Per frame step one a frame; at
       a cap above 60 or Real time several of the game's frames share one, so a route recorded at 60 plays at its own speed
       in a run measured uncapped (dev.py ab --route), Link and the camera put back at each update. No clock: each change
       of it a frame) */
    S.clock0 = clock, S.by_clock = clock >= 0;
    S.wall0 = hos_now_ns();
    /* (the mode: Follow when asked for (the benchmark's play), else by default for a running game's play with its drift
       correction on (sync above 0) and HOS_INPUT_VERIFY unset; Verify otherwise: from the switches, sync 0 (the menu's
       Drift correction Off, the bridge's sync=0, dev.py ab --sync 0), or HOS_INPUT_VERIFY=1) */
    const char *verify = getenv("HOS_INPUT_VERIFY");
    const int verify_on = verify && *verify && strcmp(verify, "0");
    S.follow = movie_mode == MOVIE_PLAY && (S.want == MOVIE_WANT_FOLLOW || (S.want == MOVIE_WANT_DEFAULT && S.runtime &&
                                                                            S.sync > 0 && !verify_on));
    if (S.follow && !S.by_clock) {   /* (Follow is by the game clock: a build without the step's hook has none) */
        S.follow = 0;
        if (S.want == MOVIE_WANT_FOLLOW) {   /* (asked for (the benchmark): ended, not clean, saying why) */
            movie_diverge(0, "Follow was asked for and needs the game clock, which this build does not read (the step's hook)");
            S.over = 1;
            return;
        }
        hos_log("input: playback: no game clock in this build (the step's hook): Verify, the game's physics corrected");
    }
    if (S.follow)
        hos_log("input: Follow: Link and the camera are held to the recording by the game clock's time, at the run's own "
                "speed (HOS_INPUT_VERIFY=1: the game's physics, corrected)");
    else if (realtime || timed)
        hos_log("input: the game's step follows the wall clock here (%s): a %s follows the recording by the game clock's time, "
                "not frame for frame; the 60 cap and the Per frame game speed make it the game's own", timed ? "a cap above 60" :
                "Game speed Real time", movie_mode == MOVIE_RECORD ? "replay of this recording" : "replay");
    const long long present = (long long)__atomic_load_n(&hos_present_count, __ATOMIC_RELAXED);
    if (!game_current_map(S.map, sizeof S.map)) S.map[0] = 0;
    int event, loading, child;
    const char *age = game_state(&event, &loading, &child) ? (child ? "child" : "adult") : "";
    if (S.rec) {
        S.file = fopen(S.rec_path, "wb");
        if (!S.file) hos_log("input: recording: cannot write %s: no recording", S.rec_path);
    }
    if (S.file) {
        const char *fixed = getenv("HOS_FIXED_TIME"), *save = getenv("HOS_INPUT_SAVE");
        char line[768], map[64], saved[64];
        movie_clean(S.map, map, sizeof map);
        movie_clean(save ? save : "", saved, sizeof saved);
        const int n = snprintf(line, sizeof line, "{\"format\":\"%s\",\"fps\":60,\"start\":%lld,\"source\":\"longshot\","
                               "\"from\":\"%s\",\"build\":\"%s\",\"fixed_time\":\"%s\",\"step\":\"%s\",\"camera_before\":%u,"
                               "\"link_before\":%u,\"clock\":%.1f,\"map\":\"%s\",\"age\":\"%s\",\"profile\":\"%s\","
                               "\"save\":\"%s\"}\n", MOVIE_FORMAT, present, S.from_play ? "play" : "boot", hos_version(),
                               fixed ? fixed : "", realtime || timed ? "wall clock" : "per frame", S.cams_before, S.updates,
                               clock, map, age, S.route ? "route" : "full", saved);
        movie_write(line, n > 0 && (size_t)n < sizeof line ? n : 0);
    }
    if (movie_mode == MOVIE_PLAY) movie_options_play(0);   /* (first: the recording's settings asked for at once) */
    if (S.file) movie_options_record(0, 1);
    hos_log("input: %s from frame 0 at present %lld, game clock %.1f (%.1f after Link's first update), after %u camera updates and "
            "%u of Link's", movie_mode == MOVIE_RECORD ? "recording" : "playback", present, clock, clock_from, S.cams_before,
            S.updates);
}

/* (under movie_lock, playing: the next frame's number, held at the recording's next anchor when the replay passed it
   without its own (a longer load), and given up when the wait passes MOVIE_ANCHOR_WAIT) */
static uint32_t movie_play_next(uint32_t next, double clock) {
    uint32_t at;
    if (S.held) {   /* (the wait by the game clock's time, as the frames are: 15 s at any frame rate) */
        S.held_frames++;
        if (clock - S.held_clock > MOVIE_ANCHOR_WAIT || (clock < 0 && S.held_frames > MOVIE_ANCHOR_WAIT)) {
            char why[96];
            snprintf(why, sizeof why, "its load did not end within %d frames of the recording's (anchor %u)", MOVIE_ANCHOR_WAIT,
                     S.anchors);
            movie_diverge(S.frame, why);
            S.over = 1;
            movie_summary("over");
            hos_log("input: the player's input from here");
        }
        return S.frame;
    }
    if (movie_anchor_hold(S.tape.anchor, S.tape.nanchor, S.anchors, next, &at)) {
        S.held = 1, S.held_frames = 0, S.held_clock = clock;
        hos_log("input: playback waits at frame %u for its load to end (the recording's anchor %u)", at, S.anchors);
        return at;
    }
    /* A hitch across the end must still deliver a final capture cancellation. */
    if (next >= S.tape.end && S.tape.end && movie_missed_cancel(&S.tape, S.pad_frame, next))
        return S.tape.end - 1;
    return next;
}

/* ---- the controller (nn_hid.c npad_states) ---- */

/* MOVIE_MERGE runs the normal merge, offered to hos_input_movie_end. Otherwise *given is
   the raw pad for a fresh playback frame or a repeat of this frame in either mode. */
int hos_input_movie_begin(MoviePad *given) {
    if (movie_mode_now() == MOVIE_OFF) return MOVIE_MERGE;   /* (a player's game: no lock, no guest read) */
    AcquireSRWLockExclusive(&movie_lock);
    const double clock = movie_clock();
    const int clocked = clock >= 0, new_frame = !clocked || clock != S.last_clock;   /* (no clock: each read a frame) */
    S.last_clock = clock;
    if (movie_mode != MOVIE_OFF && !S.started) {
        /* (a frame's first read: from play, the first frame after the one Link was first updated in) */
        if (new_frame && (!S.from_play || (S.updates > 0 && (!clocked || clock > S.link_clock)))) {
            movie_start(clock);
            S.frame = S.frame_first = 0;
        }
    } else if (movie_on() && new_frame) {
        /* (the game's frame that begins is in which of the recording's: above 60 fps several of the game's share one, and
           the frame before ends only when the recording's changes) */
        const int was_held = S.held;
        const double d = clock - S.clock0;
        uint32_t next = S.by_clock ? (d > 0 ? (uint32_t)(d + 0.5) : 0) : S.frame + 1;   /* (a frame with no read is still counted) */
        if (movie_mode == MOVIE_PLAY) next = movie_play_next(next, clock);
        if (next != S.frame || was_held) {
            if (S.rec && !was_held) {   /* (the frame before ended: its reads) */
                MovieFrames done;
                char line[128];
                if (movie_frames_step(&S.frames_rec, S.frame, S.frame_first, S.reads - S.frame_first, &done))
                    movie_write(line, movie_frames_line(line, sizeof line, &done));
            }
            uint32_t had;
            if (movie_mode == MOVIE_PLAY && !was_held && movie_tape_frame_reads(&S.tape, S.frame, &had) &&
                had != S.reads - S.frame_first) {
                if (!S.resyncs)
                    hos_log("input: frame %u had %u reads in the recording, %u here (each given the frame's pad)", S.frame, had,
                            S.reads - S.frame_first);
                S.resyncs++;
            }
            S.frame = next;
            S.frame_first = S.reads;
            if (!S.over) {
                if (movie_mode == MOVIE_PLAY) movie_options_play(S.frame);
                if (S.rec) movie_options_record(S.frame, 0);   /* (a replay's: the recording's settings, as the game took them) */
            }
        }
    }
    int r = MOVIE_MERGE;
    if (movie_on()) {
        if (movie_mode == MOVIE_PLAY && S.frame >= S.tape.end) {
            S.over = 1;   /* (this read is the player's again: the recording ended with the frame before) */
            movie_summary("over");
            hos_log("input: the player's input from here");
        } else if (movie_mode == MOVIE_PLAY) {
            r = S.pad_frame == S.frame ? MOVIE_REPEAT_PAD : MOVIE_PLAY_PAD;
            if (r == MOVIE_PLAY_PAD) {
                const int missed = movie_missed_cancel(&S.tape, S.pad_frame, S.frame);
                movie_tape_pad(&S.tape, S.frame, &S.frame_pad);
                S.pad_frame = S.frame;
                MovieRun ended;
                char line[512];
                /* Re-record the cancellation after the last pad actually delivered.
                   Only the live handoff needs to distinguish before from after. */
                if (S.rec && missed && movie_rec_cancel(&S.run, &ended))
                    movie_write(line, movie_pad_line(line, sizeof line, ended.f, ended.frames, &ended.pad));
                if (S.rec && movie_rec_step(&S.run, S.frame, &S.frame_pad, &ended))
                    movie_write(line, movie_pad_line(line, sizeof line, ended.f, ended.frames, &ended.pad));
                if (missed) S.frame_pad.pause_cancel |= MOVIE_CANCEL_BEFORE;
            }
            *given = S.frame_pad;
        } else if (S.pad_frame == S.frame) {
            *given = S.frame_pad, r = MOVIE_REPEAT_PAD;
        }
        if (!S.over) S.reads++;
    }
    if (movie_mode == MOVIE_PLAY && S.started && S.over) movie_finish("over");   /* (the end: the replay's file closed) */
    ReleaseSRWLockExclusive(&movie_lock);
    return r;
}

/* recording: the pad a frame's first read made (after the merge), the frame's pad: recorded, and given to its later reads */
void hos_input_movie_end(const MoviePad *p) {
    if (__atomic_load_n(&movie_mode, __ATOMIC_ACQUIRE) != MOVIE_RECORD) return;   /* (decided by the read's begin) */
    AcquireSRWLockExclusive(&movie_lock);
    if (movie_on() && movie_mode == MOVIE_RECORD && S.pad_frame != S.frame) {
        S.frame_pad = *p, S.pad_frame = S.frame;
        MovieRun ended;
        char line[512];
        if (movie_rec_step(&S.run, S.frame, p, &ended))
            movie_write(line, movie_pad_line(line, sizeof line, ended.f, ended.frames, &ended.pad));
    }
    ReleaseSRWLockExclusive(&movie_lock);
}

/* Only the logical cancel reaches a recording. No text, binding or synthetic game Back. */
void hos_input_movie_pause_cancel(void) {
    if (__atomic_load_n(&movie_mode, __ATOMIC_ACQUIRE) != MOVIE_RECORD) return;
    AcquireSRWLockExclusive(&movie_lock);
    MovieRun prefix;
    if (movie_mode == MOVIE_RECORD && movie_on() && movie_rec_cancel(&S.run, &prefix)) {
        char line[512];
        movie_write(line, movie_pad_line(line, sizeof line, prefix.f, prefix.frames, &prefix.pad));
    }
    ReleaseSRWLockExclusive(&movie_lock);
}

/* (whether the recording has the game's input now: the motion sensors and the menu mouse then the recording's alone) */
int hos_input_movie_playing(void) {
    return __atomic_load_n(&movie_mode, __ATOMIC_RELAXED) == MOVIE_PLAY && __atomic_load_n(&S.started, __ATOMIC_RELAXED) &&
           !__atomic_load_n(&S.over, __ATOMIC_RELAXED);
}

/* ---- the motion sensors (nn_hid.c GetSixAxisSensorStates) ---- */

/* each motion read: recording, h holds the live readings (newest first) and their count is returned; playing, h is
   filled with the recording's and their count returned */
int hos_input_movie_gyro(MovieMotion *h, int max, int live) {
    if (movie_mode_now() == MOVIE_OFF) return live;
    AcquireSRWLockExclusive(&movie_lock);
    if (!movie_on()) {
        ReleaseSRWLockExclusive(&movie_lock);
        return live;
    }
    if (S.held) {   /* (waiting for a load: the pad at rest, nothing recorded) */
        ReleaseSRWLockExclusive(&movie_lock);
        return 0;
    }
    const uint32_t c = S.gyros++, fr = movie_hook_frame(), at = movie_at_step(&S.gyro_at, fr);
    if (movie_mode == MOVIE_PLAY) live = movie_tape_gyro(&S.tape, fr, at, h, max);
    if (S.rec && live > 0) {
        int from;
        const int k = movie_gyro_new(&S.gyro_rec, h, live, &from);
        char line[640];
        for (int i = from; i > from - k; i--) {   /* (the new ones, oldest first) */
            movie_write(line, movie_motion_line(line, sizeof line, fr, &h[i]));
            S.gyro_rec.written++;
        }
        MovieGyro g = {c, fr, (uint32_t)live, S.gyro_rec.written, h[0].n, at};
        movie_write(line, movie_gyro_line(line, sizeof line, &g));
    }
    ReleaseSRWLockExclusive(&movie_lock);
    return live;
}

/* ---- the native mouse camera (game/crates/game-core's camera::mouse) ---- */

/* At each of the camera's updates, before it decides, with its state block then (block: MOVIE_VIEW_WORDS words from
   +0x178) and its inputs (MOVIE_VIEW_IN_WORDS words, NULL when their object is not there): the view, recorded, or held to
   the recording's, and with HOS_INPUT_SYNC put back where it differs, the inputs first. -1 nothing recorded or played; 0
   recording (c->n set: fill the rest and give it to hos_input_movie_cam_end); 1 playing (c is the recording's: on or not,
   free, held and the turn) */
int hos_input_movie_cam_begin(MovieCam *c, uint32_t *block, uint32_t *inputs) {
    if (movie_mode_now() == MOVIE_OFF) return -1;
    AcquireSRWLockExclusive(&movie_lock);
    if (!movie_on()) {
        if (!S.started) S.cams_before++;
        /* (a run-time playback putting Link at its start: the camera at the recording's first view, and the mouse camera
           takes its angles (put): not counted) */
        if (movie_mode == MOVIE_PLAY && S.pose && !S.started && S.tape.nview) {
            const MovieView *w = movie_tape_view(&S.tape, 0, 0);
            if (!w) w = &S.tape.view[0];
            if (inputs && w->has_in) memcpy(inputs, w->in, sizeof w->in);
            if (w->has_w) memcpy(block, w->w, sizeof w->w);
            else memcpy(&block[MOVIE_VIEW_YAW], &w->yaw, 4), memcpy(&block[MOVIE_VIEW_PITCH], &w->pitch, 4);
            movie_tape_cam(&S.tape, 0, 0, c);
            c->moved = 0, c->dyaw = c->dpitch = 0, c->put = 1;
            ReleaseSRWLockExclusive(&movie_lock);
            return 1;
        }
        ReleaseSRWLockExclusive(&movie_lock);
        return -1;
    }
    if (S.held) {   /* (waiting for a load: the recording's camera then, no turn, nothing checked or recorded) */
        movie_tape_cam(&S.tape, S.frame, MOVIE_CALLS_MAX, c);
        c->moved = 0;
        ReleaseSRWLockExclusive(&movie_lock);
        return 1;
    }
    const uint32_t m = S.cams++, fr = movie_hook_frame(), at = movie_at_step(&S.cam_at, fr);
    int r = 0;
    MovieView v = movie_view_of(m, fr, block, inputs);
    v.i = at;
    if (movie_mode == MOVIE_PLAY) {
        movie_tape_cam(&S.tape, fr, at, c);
        r = 1;
        c->n = m;
        const MovieView *w = movie_tape_view(&S.tape, fr, at);
        /* (HOS_INPUT_SYNC: this update put back; a run-time playback's camera held to the recording from its start, as Link
           is (MOVIE_SETTLE), with or without it: not counted as corrections) */
        const int settle = S.runtime && !S.diverged && m < MOVIE_SETTLE;
        const int put = S.sync && !S.diverged && m % (uint32_t)S.sync == 0;
        if (w) {
            S.view_checked++;
            if (settle) {   /* (held to the recording from the start, as Link: not counted) */
                if (!movie_view_inputs_same(w, inputs) && inputs) memcpy(inputs, w->in, sizeof w->in);
                if (!movie_view_same(w, block)) {
                    if (w->has_w) memcpy(block, w->w, sizeof w->w);
                    else memcpy(&block[MOVIE_VIEW_YAW], &w->yaw, 4), memcpy(&block[MOVIE_VIEW_PITCH], &w->pitch, 4);
                }
                c->put = 1;
            } else if (!movie_view_inputs_same(w, inputs)) {   /* (what the camera eases to is made from: apart before the camera is) */
                if (!S.input_drifts)
                    hos_log("input: playback's camera inputs left the recording at its update %u (frame %u)", m, fr);
                S.input_drifts++;
                if (put && inputs) memcpy(inputs, w->in, sizeof w->in), S.syncs_input++;
            }
            float wy, wp;
            const double ft = S.follow && !settle ? movie_clock() - S.clock0 : -1.0;
            if (ft >= 0 && movie_tape_view_at(&S.tape, ft, &wy, &wp)) {
                /* (Follow: the angles the recording has at the game clock's time, put back past MOVIE_VIEW_MIN degrees;
                   the rest of the block is the camera's own) */
                const float yaw = movie_word_float(block[MOVIE_VIEW_YAW]), pitch = movie_word_float(block[MOVIE_VIEW_PITCH]);
                const float dy = movie_deg_apart(wy, yaw), dp = wp - pitch;
                if (fabsf(dy) > MOVIE_VIEW_MIN || fabsf(dp) > MOVIE_VIEW_MIN) {
                    if (!S.view_drifts)
                        hos_log("input: playback's camera left the recording at its update %u (frame %u, time %.2f): yaw %.4f "
                                "pitch %.4f, the recording's %.4f %.4f", m, fr, ft, (double)yaw, (double)pitch, (double)wy,
                                (double)wp);
                    S.view_drifts++;
                    if (put) {
                        memcpy(&block[MOVIE_VIEW_YAW], &wy, 4), memcpy(&block[MOVIE_VIEW_PITCH], &wp, 4);
                        S.syncs_view++;
                        c->put = 1;
                    }
                }
            } else if (!movie_view_same(w, block)) {
                if (!S.view_drifts)
                    hos_log("input: playback's camera left the recording at its update %u (frame %u): yaw %.9g pitch %.9g, the "
                            "recording's %.9g %.9g", m, fr, (double)v.yaw, (double)v.pitch, (double)w->yaw,
                            (double)w->pitch);
                S.view_drifts++;
                if (put) {   /* (put back: the block, or the yaw and pitch of a route or an older recording) */
                    if (w->has_w) memcpy(block, w->w, sizeof w->w);
                    else memcpy(&block[MOVIE_VIEW_YAW], &w->yaw, 4), memcpy(&block[MOVIE_VIEW_PITCH], &w->pitch, 4);
                    S.syncs_view++;
                    c->put = 1;
                }
            }
        }
    } else {
        memset(c, 0, sizeof *c);
        c->n = m;
    }
    if (S.route) v.has_w = 0, v.has_in = 0;   /* (a route: the angles alone, no guest words) */
    if (S.rec && (!S.have_view || (S.route ? S.last_view.yaw != v.yaw || S.last_view.pitch != v.pitch :
                                   memcmp(S.last_view.w, v.w, sizeof v.w) || S.last_view.has_in != v.has_in ||
                                   memcmp(S.last_view.in, v.in, sizeof v.in)))) {
        char line[448];   /* (the block's 112 hex digits and the inputs' 104 besides) */
        movie_write(line, movie_view_line(line, sizeof line, &v));
        S.last_view = v, S.have_view = 1;
    }
    c->f = fr, c->i = at;
    ReleaseSRWLockExclusive(&movie_lock);
    return r;
}

void hos_input_movie_cam_end(const MovieCam *c) {
    if (!__atomic_load_n(&S.rec, __ATOMIC_RELAXED)) return;   /* (only a recording takes it) */
    AcquireSRWLockExclusive(&movie_lock);
    if (S.rec && movie_on() && !S.held) {
        char line[200];
        int n;
        if (movie_cam_rec(&S.cam_rec, c, line, sizeof line, &n)) movie_write(line, n);
    }
    ReleaseSRWLockExclusive(&movie_lock);
}

/* ---- the menu mouse (game-core's menus.rs) ---- */

/* Recording: a focus change (kind 1, the button) or an Items choice or pause tab (kind 2, the key). */
void hos_input_movie_menu(int kind, uint64_t screen, uint64_t button, const char *key) {
    if (!__atomic_load_n(&S.rec, __ATOMIC_RELAXED)) return;
    AcquireSRWLockExclusive(&movie_lock);
    /* A stock tab is a fixed name. No guest addresses, arbitrary keys or mod identities in a route. */
    const int stock = kind == 2 && key && (!strcmp(key, "tab:collection") || !strcmp(key, "tab:equipment") ||
                                          !strcmp(key, "tab:items") || !strcmp(key, "tab:system"));
    if (movie_on() && (!S.route || stock)) {
        MovieMenu m;
        memset(&m, 0, sizeof m);
        m.f = movie_hook_frame(), m.kind = (uint8_t)kind, m.screen = screen, m.button = button;
        if (key) snprintf(m.key, sizeof m.key, "%s", key);
        char line[256];
        movie_write(line, movie_menu_line(line, sizeof line, &m));
    }
    ReleaseSRWLockExclusive(&movie_lock);
}

/* playing: the next of the recording's menu choices for this screen at this frame (1, *out filled), else 0. The caller
   says with hos_input_movie_menu_done whether the game took it: the file's button is checked against the screen first */
int hos_input_movie_menu_take(uint64_t screen, int pause, MovieMenu *out) {
    if (!hos_input_movie_playing()) return 0;
    AcquireSRWLockExclusive(&movie_lock);
    const MovieMenu *m = movie_on() && !S.held ?
        movie_tape_menu(&S.tape, movie_hook_frame(), screen, pause, &S.menu_missed) : NULL;
    if (m) *out = *m;
    ReleaseSRWLockExclusive(&movie_lock);
    return m != NULL;
}

/* (a menu choice taken: given (met), or not met: its button not one of the screen's, its item not the page's, or the
   game's setter refused it) */
void hos_input_movie_menu_done(int met) {
    AcquireSRWLockExclusive(&movie_lock);
    if (met) S.menu_given++;
    else S.menu_missed++;
    ReleaseSRWLockExclusive(&movie_lock);
}

/* ---- Link's update (hos_main.c): the Debug tools' actions, the anchors and the marks ---- */

/* Before the Debug tools act at Link's update, with the action the game would take (live: the menu's, HOS_INPUT_LIVE's or
   the bridge's; 0 none): the action to take. Recording or nothing played: live. Playing: the recording's for this frame,
   and the live one not taken (*dropped 1: the caller answers the bridge) */
int hos_input_movie_action(int live, int *dropped) {
    *dropped = 0;
    if (movie_mode_now() != MOVIE_PLAY) return live;
    AcquireSRWLockExclusive(&movie_lock);
    int r = live;
    if (movie_on()) {
        r = 0;
        if (live) {
            if (!S.actions_dropped)
                hos_log("input: playback takes no Debug tools action of the player's (%d not taken): the recording's alone", live);
            S.actions_dropped++, *dropped = 1;
        }
        const MovieAction *a = S.held ? NULL : movie_tape_action(&S.tape, movie_hook_frame());
        if (a) r = a->a, S.actions_given++;
    }
    ReleaseSRWLockExclusive(&movie_lock);
    return r;
}

/* (after the Debug tools acted: the action the game took, recorded; 0 none) */
void hos_input_movie_action_taken(int a) {
    if (!a || !__atomic_load_n(&S.rec, __ATOMIC_RELAXED)) return;
    AcquireSRWLockExclusive(&movie_lock);
    if (S.rec && movie_on() && !S.held) {
        char line[96];
        movie_write(line, movie_action_line(line, sizeof line, movie_hook_frame(), a));
    }
    ReleaseSRWLockExclusive(&movie_lock);
}

/* (under movie_lock, started: Link's first update after a load, gap frames without one) */
static void movie_anchor(int gap) {
    const uint32_t n = S.anchors++;
    uint32_t fr = movie_hook_frame();
    if (movie_mode == MOVIE_PLAY) {
        uint32_t to;
        if (movie_anchor_rebase(S.tape.anchor, S.tape.nanchor, n, fr, &to)) {
            if (to != fr) hos_log("input: playback's anchor %u (a load, %d frames) at frame %u: frame %u as in the recording", n,
                                  gap, fr, to);
            S.clock0 = movie_clock() - (double)to;   /* (the frames from here are the recording's) */
            S.frame = to, S.held = 0, S.anchors_met++;
            S.frame_first = S.reads;
            fr = to;
        } else {
            /* (a load the recording does not have here (a pause it had not, a stall): said, and the recording's anchor kept
               for the replay's next, so one more load does not misnumber every one after it) */
            char why[96];
            snprintf(why, sizeof why, "a load (at frame %u) the recording does not have there", fr);
            movie_diverge(fr, why);
            S.anchors--;
            return;
        }
    }
    if (S.rec) {
        const MovieAnchor a = {fr, n, (uint32_t)gap};
        char line[96];
        movie_write(line, movie_anchor_line(line, sizeof line, &a));
    }
}

/* (under movie_lock, at Link's update: a playback started at run time takes Link to the recording's age and map before it
   starts, the Debug tab's age switch and then its teleport, each asked again after 12 s and given up after the third; once
   he is there and nothing loads or plays, the start is the frame after his next update, as from a save's load) */
static void movie_prep_step(void) {
    int event = 0, loading = 0, child = 0;
    char map[64] = "";
    if (!game_state(&event, &loading, &child) || event || loading) return;   /* (a load or an event: wait for its end) */
    const int have_map = game_current_map(map, sizeof map);
    const int64_t now = hos_now_ns();
    const int step = S.want_child >= 0 && child != S.want_child ? 1 : have_map && strcmp(map, S.tape.map) ? 2 : 0;
    if (step != S.prep_step) S.prep_step = step, S.prep_tries = 0;   /* (each step its own tries, asked at once) */
    const int asking = S.prep_tries && now - S.prep_at < 12000000000LL;
    if (!step) {
        S.prep_ticket = 0;
        if (S.tape.nm) {   /* (there: put at the recording's first mark and view, then the start once he stands still) */
            const MovieMark *m0 = &S.tape.m[0];
            S.pose = 1;
            memset(&S.pose_st, 0, sizeof S.pose_st);
            hos_log("input: playback: Link is in %s, the recording's start: put at its first mark (%.3f %.3f %.3f%s) and the "
                    "camera at its first view, from his next update once he stands still", map, (double)m0->pos[0],
                    (double)m0->pos[1], (double)m0->pos[2], m0->has_face ? ", its facing" : "");
            return;
        }
        S.prep = 0, S.updates = 0;   /* (there: the start after his next update) */
        hos_log("input: playback: Link is in %s, the recording's start: from his next update", map);
        return;
    }
    if (asking) return;
    if (S.prep_tries++ < 3 && (step == 1 || S.want_dest >= 0)) {
        if (step == 1) {
            hos_log("input: playback: Link is the %s and the recording starts with the %s: the age switch first",
                    child ? "child" : "adult", S.want_child ? "child" : "adult");
            S.prep_ticket = game_age_ask(!S.want_child);
        } else {
            hos_log("input: playback: Link is in %s and the recording starts in %s: the teleport there first", map, S.tape.map);
            S.prep_ticket = game_teleport_ask(S.want_dest);
        }
        S.prep_at = now;
        return;
    }
    if (S.prep_ticket) game_teleport_cancel(S.prep_ticket);
    snprintf(movie_why, sizeof movie_why, "Link could not be taken to %s (%s): not played.", S.tape.map,
             step == 1 ? "the age switch did not take" : "the teleport did not take");
    hos_log("input: playback: %s", movie_why);
    movie_last.over = 1, movie_last.clean = 0, movie_last.end = S.tape.end;
    __atomic_store_n(&movie_mode, MOVIE_OFF, __ATOMIC_RELEASE);
    movie_reset();
}

/* (under movie_lock) Follow: Link pinned at every update to where the recording has him by the game clock's time. The
   actor's own direct set (no sweep) shows two updates on, after his own move of the update between, so he is set where the
   recording has him MOVIE_FOLLOW_LAG updates of game time on, less one update of its velocity then, and his velocity is set
   to that (a velocity left to his controller ran away: in the air he fell faster at every update while set back). The
   distance before each pin is what the end reports; the HOS_INPUT_SYNC_MAX limit on it is a distance at a one-game-frame
   step, scaled by the game frames between the updates, never below one frame's and never past four's: a slow PC's own
   move of those frames between pins is not a divergence, and a faster game keeps the plain limit (issue 3821: the
   benchmark's route, given up on a Deck at ~25 fps) */
static int movie_follow(const float pos[3], double now, double prev_update, uint32_t k, uint32_t fr, float to[3],
                        float *to_face, float to_vel[3]) {
    float want[3];
    const double t = now - S.clock0;
    if (now < 0 || S.diverged || !movie_tape_pos_at(&S.tape, t, want)) return 0;
    const float d = movie_dist(pos, want);
    /* (pinned at every S.sync-th update, as Verify corrects: the bridge's and the menu's interval; past the settle) */
    const int pin = S.checked < MOVIE_SETTLE || S.sync <= 1 || k % (uint32_t)S.sync == 0;
    /* (the diverge limit scales with the update's game frames: Link's own move between pins covers as many metres as
       the frames between updates, so a Deck at 22 fps is ~1 m past a mark where at 60 it is 0.35 - the same route, a
       slower PC, and the one that most needs the measurement (issue 3821). It never tightens below the one-frame
       limit: at a faster game's step his own move is smaller, but the pin's lag correction costs as much as it ever
       did. The scaling runs from one frame to the engine's four-frame step cap, slack for clock rounding included;
       a gap outside that range is no ordinary update - a pause, a resume, a stall between Link's updates - and the
       plain one-frame limit stands there: a wide tolerance is for the machine playing the route, not for a clock
       leaping over it) */
    const double gap = prev_update >= 0 && now > prev_update ? now - prev_update : 1.0;
    const double cap_step = gap < 1.0 ? 1.0 : (gap <= MOVIE_FOLLOW_FRAMES + MOVIE_FOLLOW_SLACK ?
                          (gap > MOVIE_FOLLOW_FRAMES ? MOVIE_FOLLOW_FRAMES : gap) : 1.0);
    const float apart_max = S.sync_max * (float)cap_step;
    if (++S.checked > MOVIE_SETTLE) {
        if (d > MOVIE_FOLLOW_APART) {
            if (!S.drifts)
                hos_log("input: playback left the recording at Link's update %u (frame %u, time %.2f): %.4f m apart",
                        S.checked - 1, fr, t, (double)d);
            S.drifts++;
        }
        if (pin) {
            S.syncs_link++, S.sync_total += d;
            if (d > S.sync_largest) S.sync_largest = d;
        }
        if (d > apart_max) {
            char why[128];
            snprintf(why, sizeof why, "Link %.3f m from the recording, past %.2f m (HOS_INPUT_SYNC_MAX %.2f m x step %.2f)",
                     (double)d, (double)apart_max, (double)S.sync_max, cap_step);
            movie_diverge(fr, why);
            return 0;
        }
    }
    if (!pin) return 0;
    const double step = prev_update >= 0 && now > prev_update && now - prev_update < 4.0 ? now - prev_update : 1.0;
    const double t2 = t + MOVIE_FOLLOW_LAG * step;
    float at2[3], before[3];
    if (!movie_tape_pos_at(&S.tape, t2, at2)) return 0;
    const MovieMark *m = movie_tape_mark(&S.tape, t2 > 0 ? (uint32_t)t2 : 0, UINT32_MAX);
    if (m && m->has_vel) memcpy(to_vel, m->vel, sizeof m->vel);
    else if (movie_tape_pos_at(&S.tape, t2 - step, before))
        for (int c = 0; c < 3; c++) to_vel[c] = (at2[c] - before[c]) * (float)(60.0 / step);
    else memset(to_vel, 0, sizeof(float) * 3);
    for (int c = 0; c < 3; c++) to[c] = at2[c] - to_vel[c] * (float)(step / 60.0);
    float f_want;
    if (movie_tape_face_at(&S.tape, t, &f_want)) *to_face = f_want;
    return 1;
}

/* Link's update, his position (and velocity: NULL none) after it: recorded as a mark, or held to the recording's. 1 when he
   is to be put: at *to, turned to *to_face (NaN: not turned); *exact 1 (Follow) by the actor's own direct set with his
   velocity set to *to_vel, 0 (Verify) by his controller's move */
int hos_input_movie_link(const float pos[3], float face, const float *vel, float to[3], float *to_face, float to_vel[3],
                         int *exact) {
    *to_face = NAN, *exact = 0;
    if (movie_mode_now() == MOVIE_OFF) return 0;
    int put = 0;
    AcquireSRWLockExclusive(&movie_lock);
    if (S.prep && movie_mode == MOVIE_PLAY && !S.started) {   /* (to the recording's start first: no update counted yet) */
        if (!S.pose) {
            movie_prep_step();
        } else {   /* (there: Link put at the first mark until he stands still in it) */
            int event = 0, loading = 0, child = 0;
            const int busy = !game_state(&event, &loading, &child) || event || loading;
            const MovieMark *m0 = &S.tape.m[0];
            const int r = movie_pose_step(&S.pose_st, m0, pos, busy, to, to_face);
            if (r == MOVIE_POSE_PUT) put = 1;
            else if (r == MOVIE_POSE_READY || r == MOVIE_POSE_GIVEN_UP) {
                char faced[64] = "";
                if (m0->has_face && isfinite(face))
                    snprintf(faced, sizeof faced, ", facing %.4f rad from its", (double)movie_face_apart(face, m0->face));
                hos_log("input: playback: Link %s after %u updates, %.4f m from the recording's first mark%s: from his next "
                        "update", r == MOVIE_POSE_READY ? "stands still" : "did not stand still", S.pose_st.updates,
                        (double)movie_dist(pos, m0->pos), faced);
                S.pose = 0, S.prep = 0, S.updates = 0;
            }
        }
        ReleaseSRWLockExclusive(&movie_lock);
        return put;
    }
    const double now = movie_clock();
    if (!S.updates) S.link_clock = now;   /* (the frame he was first updated in: the start is the next) */
    const int gap = S.last_update_clock >= 0 && now >= 0 ? (int)(now - S.last_update_clock + 0.5) : 0;
    const double prev_update = S.last_update_clock;
    S.last_update_clock = now;
    const uint32_t k = S.updates++ - S.k0;
    if (!movie_on()) {
        ReleaseSRWLockExclusive(&movie_lock);
        return 0;
    }
    if (gap >= MOVIE_ANCHOR_GAP) movie_anchor(gap);
    if (S.held) {   /* (an update while waiting for a load that is not one: nothing to hold him to) */
        ReleaseSRWLockExclusive(&movie_lock);
        return 0;
    }
    const uint32_t fr = movie_hook_frame(), at = movie_at_step(&S.link_at, fr);
    if (S.rec && (!S.have_pos || memcmp(pos, S.last_pos, sizeof S.last_pos) || (isfinite(face) && face != S.last_face) ||
                  (vel && memcmp(vel, S.last_vel, sizeof S.last_vel)))) {
        char line[256];
        movie_write(line, movie_mark_line(line, sizeof line, fr, at, k, pos, face, vel));
        memcpy(S.last_pos, pos, sizeof S.last_pos);
        S.last_face = face;
        if (vel) memcpy(S.last_vel, vel, sizeof S.last_vel);
        S.have_pos = 1;
    }
    if (movie_mode == MOVIE_PLAY && S.follow) {
        put = movie_follow(pos, now, prev_update, k, fr, to, to_face, to_vel);
        *exact = put;
    } else if (movie_mode == MOVIE_PLAY) {
        const MovieMark *m = movie_tape_mark(&S.tape, fr, at);
        if (m) {
            S.checked++;
            /* (a playback started at run time puts Link at the recording's start first, wherever he stands on its map,
               with or without drift correction, and holds him to the recording for its first MOVIE_SETTLE updates: the
               game's move of his controller lands an update late, so the update after the start still finds him where he
               stood. Those are not counted: not apart, not corrections, not a divergence) */
            const int first = S.runtime && S.checked <= MOVIE_SETTLE;
            /* (his facing, where the mark has it: put back with his position, or alone when only it is apart) */
            const int face_apart = m->has_face && isfinite(face) && fabsf(movie_face_apart(face, m->face)) > 0.05f;
            if (first && (movie_dist(pos, m->pos) > S.sync_min || face_apart) && !S.diverged) {
                memcpy(to, m->pos, sizeof m->pos);
                put = 1;
            } else if (memcmp(pos, m->pos, sizeof m->pos)) {
                const float dx = pos[0] - m->pos[0], dy = pos[1] - m->pos[1], dz = pos[2] - m->pos[2];
                const float d = sqrtf(dx * dx + dy * dy + dz * dz);
                if (!S.drifts) {
                    hos_log("input: playback left the recording at Link's update %u (frame %u): at %.9g %.9g %.9g, the recording "
                            "%.9g %.9g %.9g (%.4f m apart)", k, fr, (double)pos[0], (double)pos[1], (double)pos[2],
                            (double)m->pos[0], (double)m->pos[1], (double)m->pos[2], (double)d);
                }
                S.drifts++;
                /* (past HOS_INPUT_SYNC_MAX the replay has diverged, said with or without the correction, so an exact test
                   (HOS_INPUT_SYNC=0) fails on it too) */
                if (!S.diverged) {
                    if (d > S.sync_max) {
                        char why[96];
                        snprintf(why, sizeof why, "Link %.3f m from the recording, past HOS_INPUT_SYNC_MAX (%.2f m)", (double)d,
                                 (double)S.sync_max);
                        movie_diverge(fr, why);
                    } else if (S.sync && k % (uint32_t)S.sync == 0 && d > S.sync_min) {
                        memcpy(to, m->pos, sizeof m->pos);
                        put = 1, S.syncs_link++, S.sync_total += d;
                        if (d > S.sync_largest) S.sync_largest = d;
                    }
                }
            }
            /* (his facing on its own, whether or not his position drifted: a position within HOS_INPUT_SYNC_MIN is not
               put back, but a facing apart still is, in place where he stands: not a distance) */
            int turned = 0;
            if (!put && face_apart && S.sync && !S.diverged && k % (uint32_t)S.sync == 0) {
                memcpy(to, pos, sizeof to[0] * 3);
                put = turned = 1;
            }
            /* (the game's move of his controller lands an update late: he is put where the recording has him that
               many updates on (the mark of that update, when he moved then), so the update between is not lost) */
            if (put && !turned) {
                const size_t ahead = (size_t)(m - S.tape.m) + 1;
                if (ahead < S.tape.nm && S.tape.m[ahead].f <= fr + 1) memcpy(to, S.tape.m[ahead].pos, sizeof to[0] * 3);
            }
            if (put && m->has_face) *to_face = m->face;
        }
    }
    ReleaseSRWLockExclusive(&movie_lock);
    return put;
}

/* ---- started and stopped at run time: the Insert menu's Debug tab (host/rx_backend.c) and the control bridge
   (host/control.c) ---- */

/* (a recording's file when none is named: <user>/recordings/<date>-<time>-<map>.jsonl) */
static void movie_default_path(char *out, size_t cap) {
    char dir[900], map[64] = "", clean[64];
    snprintf(dir, sizeof dir, "%s/recordings", hos_user_dir ? hos_user_dir : "user");
    CreateDirectoryA(dir, NULL);
    if (!game_current_map(map, sizeof map)) snprintf(map, sizeof map, "game");
    size_t j = 0;
    for (size_t i = 0; map[i] && j + 1 < sizeof clean; i++) {
        const char ch = map[i];
        clean[j++] = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '-' ? ch : '_';
    }
    clean[j] = 0;
    const time_t t = time(NULL);
    struct tm tm;
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    snprintf(out, cap, "%s/%04d%02d%02d-%02d%02d%02d-%s.jsonl", dir, tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour,
             tm.tm_min, tm.tm_sec, clean);
}

/* (the player's recordings folder, newest first (the names begin with the date and time, so the greatest is the newest): scanned at most once a second (or after a recording ends), so the menu's
   drawing and the bridge's status read it without a scan each; MOVIE_LISTED newest kept however many the folder holds) */
#define MOVIE_LISTED 64
static SRWLOCK movie_list_lock = SRWLOCK_INIT;
static struct {
    char dir[900], names[MOVIE_LISTED][260];
    int n, dirty;
    int64_t at;
} movie_list;
static void movie_list_scan(void) {   /* (under movie_list_lock, exclusive) */
    const int64_t now = hos_now_ns();
    if (movie_list.at && !movie_list.dirty && now - movie_list.at < 1000000000LL) return;
    movie_list.at = now, movie_list.dirty = 0, movie_list.n = 0;
    snprintf(movie_list.dir, sizeof movie_list.dir, "%s/recordings", hos_user_dir ? hos_user_dir : "user");
    char pattern[920];
    snprintf(pattern, sizeof pattern, "%s/*.jsonl", movie_list.dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {   /* (kept newest first: each name put in its place, the oldest falling off past MOVIE_LISTED) */
        const size_t len = strlen(fd.cFileName);
        if (len <= 6 || len >= sizeof movie_list.names[0] || strcmp(fd.cFileName + len - 6, ".jsonl")) continue;
        int at = movie_list.n;
        while (at > 0 && strcmp(fd.cFileName, movie_list.names[at - 1]) > 0) at--;
        if (at >= MOVIE_LISTED) continue;
        const int last = movie_list.n < MOVIE_LISTED ? movie_list.n : MOVIE_LISTED - 1;
        memmove(movie_list.names[at + 1], movie_list.names[at], (size_t)(last - at) * sizeof movie_list.names[0]);
        snprintf(movie_list.names[at], sizeof movie_list.names[0], "%s", fd.cFileName);
        if (movie_list.n < MOVIE_LISTED) movie_list.n++;
    } while (FindNextFileA(h, &fd));
    FindClose(h);
}
static void movie_list_changed(void) {
    AcquireSRWLockExclusive(&movie_list_lock);
    movie_list.dirty = 1;
    ReleaseSRWLockExclusive(&movie_list_lock);
}

/* The i-th newest recording of the player's recordings folder (its path, 1), 0 past the last: the Insert menu's Play
   recording page lists them */
int hos_input_recording_at(int i, char *out, size_t cap) {
    AcquireSRWLockExclusive(&movie_list_lock);
    movie_list_scan();
    const int have = i >= 0 && i < movie_list.n;
    if (have) snprintf(out, cap, "%s/%s", movie_list.dir, movie_list.names[i]);
    ReleaseSRWLockExclusive(&movie_list_lock);
    return have;
}

/* (the folder's newest, for Last recording after a restart; 0 none) */
static int movie_newest_recording(char *out, size_t cap) { return hos_input_recording_at(0, out, cap); }

/* A recording from the next frame (after Link's next update), to path (NULL: movie_default_path); route: no guest words.
   0 when something is recorded or played already */
int hos_input_record_start(const char *path, int route) {
    movie_mode_now();
    AcquireSRWLockExclusive(&movie_lock);
    if (movie_mode != MOVIE_OFF) {
        ReleaseSRWLockExclusive(&movie_lock);
        return 0;
    }
    movie_reset();
    /* (a route session, dev.py route record --here: HOS_INPUT_ROUTE set and nothing recorded from the load. A recording
       started in it is a route, to HOS_INPUT_HERE when no path is named: Link's pose and the camera where it starts are
       its first mark and view, its map where he is, its save HOS_INPUT_SAVE's) */
    const char *here = getenv("HOS_INPUT_HERE"), *route_env = getenv("HOS_INPUT_ROUTE");
    const int session = route_env && *route_env && strcmp(route_env, "0");
    if (path && *path) snprintf(S.rec_path, sizeof S.rec_path, "%s", path);
    else if (session && here && *here) snprintf(S.rec_path, sizeof S.rec_path, "%s", here);
    else movie_default_path(S.rec_path, sizeof S.rec_path);
    S.rec = 1, S.route = route != 0 || session, S.runtime = 1;
    hos_log("input: recording to %s from Link's next update%s", S.rec_path, S.route ? " (a route: no guest words)" : "");
    __atomic_store_n(&movie_mode, MOVIE_RECORD, __ATOMIC_RELEASE);
    ReleaseSRWLockExclusive(&movie_lock);
    return 1;
}

void hos_input_record_stop(void) {
    AcquireSRWLockExclusive(&movie_lock);
    if (movie_mode == MOVIE_RECORD) movie_finish("stopped");
    ReleaseSRWLockExclusive(&movie_lock);
}

/* A playback of path (NULL: the last recording made) from Link's next update, put back at every sync-th update while
   within sync_max metres (sync 0: never). 1 started; 0 something recorded or played already; -1 no such file, or not a
   recording; -2 the recording starts on a map no teleport goes to */
static int movie_play_start(const char *path, int sync, float sync_max, int want);

int hos_input_play_start(const char *path, int sync, float sync_max) {
    return movie_play_start(path, sync, sync_max, MOVIE_WANT_DEFAULT);
}

/* A playback of path in Follow, whatever HOS_INPUT_VERIFY says (the benchmark's route: followed the same way on every PC);
   as hos_input_play_start otherwise. It stops at its start, said in the log, when Follow cannot be had (no game clock) */
int hos_input_play_follow(const char *path) {
    return movie_play_start(path, 1, 1.0f, MOVIE_WANT_FOLLOW);
}

static int movie_play_start(const char *path, int sync, float sync_max, int want) {
    if (path && strlen(path) >= sizeof S.path) {   /* (a path the playback cannot hold whole: refused, never cut) */
        hos_log("input: playback: a path of %zu bytes is past the %zu it can hold: not played", strlen(path), sizeof S.path - 1);
        return -1;
    }
    movie_mode_now();
    AcquireSRWLockExclusive(&movie_lock);
    movie_why[0] = 0;
    memset(&movie_last, 0, sizeof movie_last);   /* (a new play: the last one's end forgotten) */
    if (movie_mode != MOVIE_OFF) {
        ReleaseSRWLockExclusive(&movie_lock);
        return 0;
    }
    movie_reset();
    char file[1024];
    snprintf(file, sizeof file, "%s", path && *path ? path : movie_last_path);
    if (!file[0] && !movie_newest_recording(file, sizeof file)) file[0] = 0;   /* (after a restart: the folder's newest) */
    int r = 1;
    if (!file[0] || !movie_play_setup(file, sync < 0 ? 0 : sync, isfinite(sync_max) && sync_max > 0 ? sync_max : 1.0f)) {
        if (!file[0]) hos_log("input: playback: no recording made yet to play");
        r = -1;
    } else if (strcmp(S.tape.from, "play")) {
        hos_log("input: playback: %s starts at the game's first read (HOS_INPUT_FROM=boot): only from the switches", file);
        r = -1;
    } else {
        /* (Link taken to the recording's age and map first, when they are not his: the map's destination of the Debug tab's
           teleports, for the recording's age (either when not known)) */
        S.want_child = !strcmp(S.tape.age, "child") ? 1 : !strcmp(S.tape.age, "adult") ? 0 : -1;
        S.want_dest = -1;
        const char *child, *adult;
        for (int i = 0; S.tape.map[0] && game_destination(i, &child, &adult); i++)
            if ((S.want_child != 0 && child && !strcmp(child, S.tape.map)) || (S.want_child != 1 && adult && !strcmp(adult, S.tape.map))) {
                S.want_dest = i;
                if (S.want_child < 0) {   /* (a recording with no age (an older one): the age whose map it is, if only one's) */
                    const int as_child = child && !strcmp(child, S.tape.map), as_adult = adult && !strcmp(adult, S.tape.map);
                    if (as_child != as_adult) S.want_child = as_child;
                }
                break;
            }
        char here[64];
        int event, loading, now_child;
        const int other_map = S.tape.map[0] && game_current_map(here, sizeof here) && strcmp(here, S.tape.map);
        const int other_age = S.want_child >= 0 && game_state(&event, &loading, &now_child) && now_child != S.want_child;
        if (other_map && S.want_dest < 0) {
            hos_log("input: playback: %s starts in %s, which no teleport goes to, and Link is in %s: not played", file,
                    S.tape.map, here);
            r = -2;
        } else if (other_map || other_age || S.tape.nm) {
            S.prep = 1;   /* (taken there first, then put at the first mark: movie_prep_step) */
        }
    }
    if (r == 1) {
        S.runtime = 1, S.want = want;
        hos_log("input: playback of %s from Link's next update", file);
        __atomic_store_n(&movie_mode, MOVIE_PLAY, __ATOMIC_RELEASE);
    } else {
        movie_reset();
    }
    ReleaseSRWLockExclusive(&movie_lock);
    return r;
}

void hos_input_play_stop(void) {
    AcquireSRWLockExclusive(&movie_lock);
    if (movie_mode == MOVIE_PLAY) {
        if (S.started) movie_finish("stopped");
        else {   /* (stopped while Link is taken there: the age switch or teleport asked and not taken yet, not taken later) */
            if (S.prep_ticket) game_teleport_cancel(S.prep_ticket);
            movie_last.over = 1, movie_last.clean = 0, movie_last.end = S.tape.end;
            snprintf(movie_why, sizeof movie_why, "The playback was stopped before its start.");
            __atomic_store_n(&movie_mode, MOVIE_OFF, __ATOMIC_RELEASE), movie_reset();
        }
    }
    ReleaseSRWLockExclusive(&movie_lock);
}

/* The host's clock for its own decisions by time (game-core's fixes/ocb_hold.rs and fixes/tex_compact.rs): wall_ns with nothing
   recorded or played; while a recording is recorded or played (or one is wanted from the start), the game clock's time, so
   the decision falls on the same game frame in a replay as in the recording. t is the caller's, under its lock */
int64_t hos_input_movie_time(HosMovieTime *t, int64_t wall_ns) {
    const double c = movie_mode_now() > MOVIE_OFF ? movie_clock() : -1.0;
    return c >= 0 ? movie_time_step(t, 1, (int64_t)(c * (1e9 / 60.0))) : movie_time_step(t, 0, wall_ns);
}

/* (the game side's movie::clock, which keeps its own HosMovieTime) the game clock in 60ths while a recording is recorded or
   played, else -1 */
double hos_input_movie_clock(void) {
    return movie_mode_now() > MOVIE_OFF ? movie_clock() : -1.0;
}

/* what is recorded or played now, for the menu's rows and the bridge's status */
void hos_input_movie_status(HosInputMovieStatus *out) {
    memset(out, 0, sizeof *out);
    movie_mode_now();   /* (decided first; read again under the lock with the fields) */
    AcquireSRWLockExclusive(&movie_lock);
    const int mode = movie_mode;
    out->last_over = movie_last.over, out->last_clean = movie_last.clean, out->last_diverged = movie_last.diverged;
    out->last_frame = movie_last.frame, out->last_end = movie_last.end, out->last_syncs = movie_last.syncs;
    out->mode = mode == MOVIE_RECORD ? 1 : mode == MOVIE_PLAY ? 2 : 0;
    out->started = S.started, out->held = S.held, out->diverged = S.diverged;
    out->frame = S.frame, out->end = S.tape.end;
    out->link_apart = S.drifts, out->link_checked = S.checked, out->syncs = S.syncs_link;
    out->largest = S.sync_largest;
    out->anchors = S.anchors_met, out->anchors_wanted = (uint32_t)S.tape.nanchor;
    snprintf(out->path, sizeof out->path, "%s", mode == MOVIE_PLAY ? S.path : mode == MOVIE_RECORD ? S.rec_path : movie_last_path);
    snprintf(out->why, sizeof out->why, "%s", movie_why);
    ReleaseSRWLockExclusive(&movie_lock);
    if (mode == MOVIE_OFF && !out->path[0]) {   /* (none made this run: the folder's newest, as Last recording plays; the
                                                   listing's, scanned at most once a second) */
        char newest[1024];
        if (movie_newest_recording(newest, sizeof newest)) snprintf(out->path, sizeof out->path, "%s", newest);
    }
}
