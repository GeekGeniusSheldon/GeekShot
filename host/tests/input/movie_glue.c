/* host/input_movie.c (whole, cut) with its platform stubbed and the game a script of reads and updates driven by
   switches; input_movie.cpp runs it a process a scenario and reads what it prints and records. */

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
/* (what the glue costs: every lock it takes, and every guest read (GP), counted) */
static int lock_takes, guest_reads;
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#define AcquireSRWLockExclusive(p) (lock_takes++, AcquireSRWLockExclusive(p))
#else
#include <pthread.h>
typedef long long LONG64;
typedef pthread_mutex_t SRWLOCK;
#define SRWLOCK_INIT PTHREAD_MUTEX_INITIALIZER
#define AcquireSRWLockExclusive(p) (lock_takes++, (void)pthread_mutex_lock(p))
#define ReleaseSRWLockExclusive(p) ((void)pthread_mutex_unlock(p))
#endif
static void hos_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    printf("LOG ");
    vprintf(fmt, ap);
    printf("\n");
    va_end(ap);
}
volatile LONG64 hos_present_count = 100;
volatile uint32_t hos_frame_seconds_bits;
/* (the game's step object: its +0xd58 the game clock, one a frame; guest addresses are host addresses here) */
#define GP(a) (guest_reads++, (void *)(uintptr_t)(a))
static unsigned char fake_step[0xd60];
volatile uint64_t hos_step_probe;
static void game_clock(double v) { memcpy(fake_step + 0xd58, &v, sizeof v); }
/* (the game's settings a recording holds, by their old numbers, as game/game.h's game_movie_setting_value reads them and
   game_movie_setting sets them: the player's (FAKEOPT=<id>:<v>@<frame>: that setting is v from the game's frame on, 0
   before; the game's frame is game_fr) until a replay sets one, which the setting keeps. Set at once here; the game makes
   it at its next frame) */
static int game_fr;
static int setting_set[64], setting_has[64];
static int setting_now(int id) {
    if (id >= 0 && id < 64 && setting_has[id]) return setting_set[id];
    const char *o = getenv("FAKEOPT");
    int oid, ov, of;
    if (o && sscanf(o, "%d:%d@%d", &oid, &ov, &of) == 3 && oid == id) return game_fr >= of ? ov : 0;
    return 0;
}
int game_movie_setting_value(int id, int *value) {
    if (id != 32 && id != 33 && id != 35 && id != 36 && id != 55) return 0;
    *value = setting_now(id);
    return 1;
}
int game_movie_setting(int id, int value) {
    if (id != 32 && id != 33 && id != 35 && id != 36 && id != 55) return 0;
    setting_has[id] = 1, setting_set[id] = value;
    return 1;
}
int rx_option(int id, int otherwise) {
    (void)otherwise;
    if (id == 0) return atoi(getenv("FAKE_REALTIME") ? getenv("FAKE_REALTIME") : "0");
    return 0;
}
const char *hos_version(void) { return "test-1"; }
/* (the map Link is in: FAKEMAP at the start, unknown without it; the Debug tab's teleports: destination 0 Field (the
   adult's Field_A), 1 Market; one asked is taken at the frame after, and its load keeps Link from his updates 15 frames) */
static char cur_map[64];
static int tp_pending = -1, tp_until = -1, child_now = 1;
int game_current_map(char *out, size_t cap) {
    if (!cur_map[0]) return 0;
    snprintf(out, cap, "%s", cur_map);
    return 1;
}
int game_state(int *event, int *loading, int *child) {
    if (!cur_map[0]) return 0;
    *event = 0, *loading = tp_until > game_fr, *child = child_now;
    return 1;
}
int game_destination(int index, const char **child, const char **adult) {
    static const char *const c[] = {"Field", "Market"}, *const a[] = {"Field_A", "Market_A"};
    if (index < 0 || index > 1) return 0;
    *child = c[index], *adult = a[index];
    return 1;
}
int game_teleport_ask(int index) { tp_pending = index; return 1; }
int game_age_ask(int adult) { child_now = !adult; return 1; }
void game_teleport_cancel(int ticket) { (void)ticket; }
int64_t hos_now_ns(void) { return (int64_t)game_fr * 16666667; }
const char *hos_user_dir = ".";
#ifndef _WIN32
#include <sys/stat.h>
#include <dirent.h>
#include <fnmatch.h>
static int CreateDirectoryA(const char *path, void *attr) { (void)attr; return mkdir(path, 0700) == 0; }
/* (the folder's listing as host/posix's windows.h gives it: a pattern, the folder and then a name with a star) */
typedef struct { char cFileName[260]; } WIN32_FIND_DATAA;
typedef struct { DIR *d; char pat[64]; } FakeFind;
typedef FakeFind *HANDLE;
#define INVALID_HANDLE_VALUE NULL
static int fake_next(FakeFind *f, WIN32_FIND_DATAA *fd) {
    struct dirent *e;
    while ((e = readdir(f->d)))
        if (!fnmatch(f->pat, e->d_name, 0)) return snprintf(fd->cFileName, sizeof fd->cFileName, "%s", e->d_name), 1;
    return 0;
}
static HANDLE FindFirstFileA(const char *pattern, WIN32_FIND_DATAA *fd) {
    static FakeFind f;
    char dir[900];
    const char *slash = strrchr(pattern, '/');
    snprintf(dir, sizeof dir, "%.*s", (int)(slash - pattern), pattern);
    snprintf(f.pat, sizeof f.pat, "%s", slash + 1);
    if (!(f.d = opendir(dir))) return NULL;
    if (!fake_next(&f, fd)) return closedir(f.d), NULL;
    return &f;
}
static int FindNextFileA(HANDLE h, WIN32_FIND_DATAA *fd) { return fake_next(h, fd); }
static void FindClose(HANDLE h) { closedir(h->d); }
#endif
#include "cut/input_movie_glue.inc"

/* the game's settings snapshot (game.h game_settings, #2434): Game speed as the rows' stand-in above has it (FAKE_REALTIME) */
const LsSettings *game_settings(void) {
    static LsSettings now;
    now.game_speed = rx_option(0, 1);
    return &now;
}
/* the game: 20 frames before Link's first update (the title), then a read and an update a frame. The player's input is what
   the frame number makes it (SCRAMBLE=1: something else entirely, as a player who does not play along): A on frames 30-39,
   the stick up on 40-99, B and a tilt after, the flight cheat's input on 110-119. Each frame also has a motion read
   (readings on 50-59), a camera update (the mouse camera on from 30, unfree when fr % 40 >= 35, held at 45, turned on
   60-69) and menu choices (80: a focus, 81: an item key, on screen 0xabc). A played read must come back with the recorded
   value whatever the player gives. Link walks 0.25 m a frame from frame 40 (DRIFT=<frame>: bumped half a metre then, and
   so on from there unless HOS_INPUT_SNAP puts him back) */
/* TWOREADS=1: the game reads the controller twice a frame, Link's first update (frame 20) after both reads (LINKMID unset)
   or between them (LINKMID=1); EXTRA=<frame>: that frame has a third read. Each read's word is 0x100 * frame + its read in
   the frame (SCRAMBLE: 0x8000 + that), so a replay's read says which recorded one it was given */
static int two_reads(int frames) {
    const int mid = getenv("LINKMID") != NULL, extra = getenv("EXTRA") ? atoi(getenv("EXTRA")) : -1;
    const int scramble = getenv("SCRAMBLE") != NULL;
    for (int fr = 0; fr < frames; fr++) {
        game_clock((double)fr);
        const int reads = fr == extra ? 3 : 2;
        for (int j = 0; j < reads; j++) {
            MoviePad given;
            const int read = hos_input_movie_begin(&given);
            const int played = read != MOVIE_MERGE;
            if (played && (read == MOVIE_REPEAT_PAD) != (j > 0)) return 1;
            MoviePad p;
            memset(&p, 0, sizeof p);
            p.bits = (uint64_t)((scramble ? 0x8000 : 0) + 0x100 * fr + j);
            if (played) p = given;   /* (as npad_states: none of the merge) */
            else hos_input_movie_end(&p);
            printf("READ2 %d %d %d %llx\n", fr, j, played, (unsigned long long)p.bits);
            if (fr >= 20 && ((mid && j == 0) || (!mid && j == reads - 1))) {
                const float pos[3] = {(float)fr, 0, 0};
                float to[3], to_face, to_vel[3];
                int exact;
                hos_input_movie_link(pos, NAN, NULL, to, &to_face, to_vel, &exact);
            }
        }
        hos_present_count++;
    }
    return 0;
}

int movie_glue_main(int argc, char **argv) {
    hos_step_probe = getenv("NOCLOCK") ? 0 : (uint64_t)(uintptr_t)fake_step;   /* (NOCLOCK: a build without the step's hook) */
    if (getenv("TWOREADS")) return two_reads(argc > 1 ? atoi(argv[1]) : 60);
    const int frames = argc > 1 ? atoi(argv[1]) : 150, drift = getenv("DRIFT") ? atoi(getenv("DRIFT")) : -1;
    const int scramble = getenv("SCRAMBLE") != NULL;
    const uint64_t menu_screen = getenv("MENUSCREEN") ? strtoull(getenv("MENUSCREEN"), NULL, 16) : 0xabc;
    const int vdrift = getenv("VIEWDRIFT") ? atoi(getenv("VIEWDRIFT")) : -1;
    const int indrift = getenv("INDRIFT") ? atoi(getenv("INDRIFT")) : -1;
    /* (the jobs' race: one more camera update, motion read and Link update in frame EXTRAHOOKS, none in SKIPHOOKS; only
       a frame's first is printed) */
    const int extra_hooks = getenv("EXTRAHOOKS") ? atoi(getenv("EXTRAHOOKS")) : -1;
    const int skip_hooks = getenv("SKIPHOOKS") ? atoi(getenv("SKIPHOOKS")) : -1;
    /* (a load: LOAD=<frame>:<frames>, Link not updated for that long from that frame, as a teleport's or a door's;
       ACTIONAT=<frame>: a Debug tools action (1005, a teleport) taken at Link's update then, by the player: 3 frames
       later in a SCRAMBLE run; RUNREC=<file> and RUNPLAY=<file>: a recording or a playback started at frame 25 from the
       menu or the bridge, a recording stopped at frame 100) */
    int load_at = -1, load_len = 0;
    if (getenv("LOAD")) sscanf(getenv("LOAD"), "%d:%d", &load_at, &load_len);
    const int action_at = getenv("ACTIONAT") ? atoi(getenv("ACTIONAT")) : -1;
    /* (BUMP=<frame>:<metres>: a scripted overshoot, that frame's update that many metres past where he stands: as the
       Deck run's Link 1.012 m from its route for one update (issue 3821). RUNRECSTOP=<frame>: stop the recording there
       instead of frame 100, for a route long enough to still be playing at a slow update rate) */
    int bump_at = -1;
    float bump_m = 0.f;
    if (getenv("BUMP")) sscanf(getenv("BUMP"), "%d:%f", &bump_at, &bump_m);
    const int rec_stop = getenv("RUNRECSTOP") ? atoi(getenv("RUNRECSTOP")) : 100;
    const int stick_to = getenv("STICKTO") ? atoi(getenv("STICKTO")) : 100;   /* (stick up to that frame: a walk that
        fills a long recording, since marks only go in when his pose changes) */
    float x = 0, land_x = 0;
    int landing = 0;
    /* (CLOCKSTEP=<x>: the game clock goes on by x a frame, as above 60 fps: 0.5 at 120) */
    const double clock_step = getenv("CLOCKSTEP") ? atof(getenv("CLOCKSTEP")) : 1.0;
    if (getenv("FAKEMAP")) snprintf(cur_map, sizeof cur_map, "%s", getenv("FAKEMAP"));
    for (int fr = 0; fr < frames; fr++) {
        game_fr = fr;
        game_clock((double)fr * clock_step);
        if (tp_pending >= 0) {   /* (a teleport asked at the update before: its map, and its load) */
            const char *child, *adult;
            game_destination(tp_pending, &child, &adult);
            snprintf(cur_map, sizeof cur_map, "%s", child_now ? child : adult);
            tp_until = fr + 15, tp_pending = -1;
            printf("TELEPORT %d %s\n", fr, cur_map);
        }
        if (fr == 25 && getenv("RUNREC"))   /* (RUNREC=here: no path named, as the Debug tab's Record input) */
            printf("RECSTART %d %d\n", fr, hos_input_record_start(strcmp(getenv("RUNREC"), "here") ? getenv("RUNREC") : NULL,
                                                                 getenv("RUNROUTE") != NULL));
        if (fr == 25 && getenv("RUNPLAY"))
            printf("PLAYSTART %d %d\n", fr, getenv("RUNFOLLOW") ? hos_input_play_follow(getenv("RUNPLAY")) :
                   hos_input_play_start(getenv("RUNPLAY"), getenv("RUNSYNC") ? atoi(getenv("RUNSYNC")) : 1, 1.0f));
        if (fr == rec_stop && getenv("RUNREC")) hos_input_record_stop();
        MoviePad given;
        const int played = hos_input_movie_begin(&given) != MOVIE_MERGE;
        MoviePad p;
        memset(&p, 0, sizeof p);
        p.bits = scramble ? 0x8000 : fr >= 30 && fr < 40 ? 1 : fr >= 100 ? 2 : 0;
        p.stick[1] = scramble ? -32767 : fr >= 40 && fr < stick_to ? 32767 : fr >= 100 ? 1234 : 0;
        if (!scramble && fr >= 110 && fr < 120) p.flight = 0x10002, p.height = 1;
        if (scramble) p.axes = 0x5555;
        if (played) p = given;   /* (as npad_states: none of the merge) */
        else hos_input_movie_end(&p);
        printf("READ %d %d %llx %d %d %llx %llx %d\n", fr, played, (unsigned long long)p.bits, (int)p.stick[0], (int)p.stick[1],
               (unsigned long long)p.flight, (unsigned long long)p.axes, (int)p.height);
        printf("OPT %d %d\n", fr, setting_now(33));   /* (the flight setting, as the game has it after the frame's first read) */
        /* motion */
        MovieMotion h[16];
        memset(h, 0, sizeof h);
        int live = 0;
        if (scramble && fr >= 40 && fr < 70) {
            live = 2;
            for (int i = 0; i < 2; i++) { memset(&h[i], 0, sizeof h[i]); h[i].n = 9000 - i; h[i].v[0] = -1; }
        } else if (!scramble && fr >= 50 && fr < 60) {
            const int top = 100 + 3 * (fr - 49);
            live = 3 * (fr - 49) < 8 ? 3 * (fr - 49) : 8;
            for (int i = 0; i < live; i++) {
                h[i].n = top - i, h[i].dt = 5000000;
                for (int k = 0; k < MOVIE_MOTION_FLOATS; k++) h[i].v[k] = (float)h[i].n * 0.5f + (float)k;
            }
        }
        const int calls = fr == extra_hooks ? 2 : fr == skip_hooks ? 0 : 1;
        for (int call = 0; call < calls; call++) {
            MovieMotion hh[16];
            memcpy(hh, h, sizeof hh);
            const int got = hos_input_movie_gyro(hh, 16, live);
            if (!call) printf("GYRO %d %d %lld %g\n", fr, got, got ? (long long)hh[0].n : 0LL, got ? (double)hh[0].v[0] : 0.0);
        }
        /* the camera */
        for (int call = 0; call < calls; call++) {
        MovieCam mc;
        /* (the camera's angles: 0.25 degrees a frame, VIEWDRIFT=<frame> a degree more from then) */
        const float yaw = 0.25f * (float)fr + (vdrift >= 0 && fr >= vdrift ? 1.0f : 0.0f), pitch = fr >= 100 ? 5.0f : 0.0f;
        uint32_t block[MOVIE_VIEW_WORDS] = {0xc2aa0000u, 0x42b20000u};   /* (the camera's state block: the limits, -85 and 89) */
        memcpy(&block[MOVIE_VIEW_YAW], &yaw, 4), memcpy(&block[MOVIE_VIEW_PITCH], &pitch, 4);
        /* (the camera's inputs: one word a frame's, INDRIFT=<frame> one more from then) */
        uint32_t inputs[MOVIE_VIEW_IN_WORDS] = {0};
        inputs[5] = 0x40000000u + (uint32_t)fr + (indrift >= 0 && fr >= indrift ? 1u : 0u);
        const int cam = hos_input_movie_cam_begin(&mc, block, inputs);
        if (cam == 1 && !call)   /* (after a snap: the recording's) */
            printf("VIEW %d %g %x\n", fr, (double)movie_word_float(block[MOVIE_VIEW_YAW]), (unsigned)inputs[5]);
        if (cam == 0) {
            mc.native = scramble ? 0 : fr >= 30;
            mc.free = scramble ? 1 : fr % 40 < 35;
            mc.held = !scramble && fr == 45;
            if (!scramble && fr >= 60 && fr < 70) mc.moved = 1, mc.dyaw = 0.5f * (float)(fr - 59), mc.dpitch = -0.25f;
            hos_input_movie_cam_end(&mc);
        } else if (cam == 1) {
            if (!call)
                printf("CAM %d %d %d %d %d %g %g\n", fr, mc.native, mc.free, mc.held, mc.moved, (double)mc.dyaw, (double)mc.dpitch);
            hos_input_movie_cam_end(&mc);   /* (as game_core::camera::mouse: recorded too when the replay is) */
        }
        }
        /* the menu */
        if (!played && !hos_input_movie_playing()) {
            if (fr == 80) hos_input_movie_menu(1, 0xabc, 0xdef, NULL);
            if (fr == 81) hos_input_movie_menu(2, 0xabc, 0, "Item_Bow");
            if (fr == 82 && getenv("HOS_INPUT_ROUTE")) {
                hos_input_movie_menu(2, 0xabc, 0, "tab:system");
                hos_input_movie_menu(2, 0xabc, 0, "tab:mod:123:456");
            }
        } else {
            MovieMenu m;
            while (hos_input_movie_menu_take(menu_screen, 1, &m)) {
                printf("MENU %d %d %llx %s\n", fr, m.kind, (unsigned long long)m.button, m.key);
                if (getenv("MENUREFUSE")) {   /* (as hos_game_menu_tick: no such button on the screen, or the setter refused) */
                    hos_input_movie_menu_done(0);
                    continue;
                }
                hos_input_movie_menu(m.kind, menu_screen, m.button, m.key);   /* (as set_focus and set_item_key do) */
                hos_input_movie_menu_done(1);
            }
        }
        hos_present_count++;
        if (fr >= 20 && !(fr >= load_at && fr < load_at + load_len) && fr >= tp_until) {
            if (landing) x = land_x, landing = 0;   /* (a put lands at his next update, in place of its move: as the game's) */
            else if (p.stick[1] == 32767) x += 0.25f;   /* (he walks while the frame's pad pushes the stick up) */
            if (fr == drift) x += 0.5f;   /* (a bump: he stays half a metre off unless put back) */
            if (fr == bump_at) x += bump_m;   /* (a scripted overshoot of its metres, for that update) */
            /* (FACE: his facing given, 0; FACEDRIFT=<frame>: from it 0.3 rad off and 1 cm aside, under HOS_INPUT_SYNC_MIN) */
            const int face_drift = getenv("FACEDRIFT") && fr >= atoi(getenv("FACEDRIFT"));
            const float pos[3] = {x + (face_drift ? 0.01f : 0.0f), 2.0f, -3.0f};
            const float face = getenv("FACE") ? (face_drift ? 0.3f : 0.0f) : NAN;
            float to[3], to_face, to_vel[3];
            int exact, dropped = 0;   /* (the Debug tools, before the marks: as game_update_player_cheats before the link hook) */
            const int live = fr == action_at + (scramble ? 3 : 0) ? 1005 : 0;
            const int act = hos_input_movie_action(live, &dropped);
            if (act || dropped) printf("ACTION %d %d %d\n", fr, act, dropped);
            hos_input_movie_action_taken(act);
            for (int call = 0; call < calls; call++)
                if (hos_input_movie_link(pos, face, NULL, to, &to_face, to_vel, &exact)) {
                    printf("SNAP %d %g\n", fr, (double)to[0]);
                    if (exact) printf("PIN %d\n", fr);
                    if (isfinite(to_face)) printf("TURN %d %g %g\n", fr, (double)to[0], (double)to_face);
                    land_x = to[0], landing = 1;   /* (put back, as the game's move of his controller does) */
                }
        }
    }
    if (getenv("RUNPLAY")) {   /* (how the last playback ended: over, clean, diverged) */
        HosInputMovieStatus st;
        hos_input_movie_status(&st);
        printf("LAST %d %d %d\n", (int)st.last_over, (int)st.last_clean, (int)st.last_diverged);
    }
    printf("COUNTS 0 %d %d\n", lock_takes, guest_reads);
    return 0;
}
