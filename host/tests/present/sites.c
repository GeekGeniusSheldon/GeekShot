/* host/nvn_native.c's present sites: the poll's answer (HOS_PRESENT_NOWAIT, else the renderer's render thread), answered
   at once or the call made; the queue wait's mark for the presentation thread's next wait, taken once. argv: all|polled
   (polled: run with HOS_PRESENT_NOWAIT=0, the poll made as the game does, the renderer not asked). */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "c_check.h"
#include "longshot_env.h"
#ifdef _WIN32
#define unsetenv(name) _putenv(name "=")
#endif
#define A64_NOESC
#define RET(v) (c->x[0] = (uint64_t)(v))
typedef struct { uint8_t render_thread; } LsRendererStatus;
typedef struct { uint64_t x[32]; } Ctx;
typedef struct HosThread HosThread;
static int option = -1, asked, called;
static uint64_t called_at;
static LsRendererStatus status_now;
const LsRendererStatus *rx_status(void) {   /* (option: its render_thread; -1 no renderer yet) */
    asked++;
    status_now.render_thread = (uint8_t)(option > 0 ? option : 0);
    return option >= 0 ? &status_now : NULL;
}
void hos_game_icall(Ctx *c, uint64_t target) { called++, called_at = target; c->x[0] = 7; }
static const char *name = "Presentation Thread";
static HosThread *hos_self(void) { return (HosThread *)&name; }
static const char *hos_thread_name(HosThread *t) { return *(const char **)t; }
static int detached_idle_enabled;
#include "cut/present_nowait.inc"
#include "cut/present_queue_mark.inc"
static Ctx at_poll(void) {
    Ctx c;
    memset(&c, 0, sizeof c);
    c.x[0] = 0x1000, c.x[8] = 0x2000;
    return c;
}

int main(int argc, char **argv) {
    Ctx c = at_poll();
    if (argc > 1 && !strcmp(argv[1], "polled")) {
        option = 1;
        hos_site_present_event_poll(&c);
        CHECK(called == 1 && c.x[0] == 7 && asked == 0);
        return LS_DONE();
    }
    CHECK(nvn_present_nowait("1", 0) == 1 && nvn_present_nowait("0", 1) == 0 && nvn_present_nowait("off", 1) == 0);
    CHECK(nvn_present_nowait(NULL, -1) == -1 && nvn_present_nowait(NULL, 0) == 0 && nvn_present_nowait(NULL, 1) == 1);
    unsetenv("HOS_PRESENT_NOWAIT");   /* no renderer yet: the call made; then its render thread: 1 at once, kept */
    CHECK(hos_site_present_event_poll(&c) == 0 && called == 1 && called_at == 0x2000 && c.x[0] == 7);
    c = at_poll();
    option = 1;
    CHECK(hos_site_present_event_poll(&c) == 0 && called == 1 && c.x[0] == 1 && asked == 2);
    option = 0;
    c = at_poll();
    CHECK(hos_site_present_event_poll(&c) == 0 && called == 1 && c.x[0] == 1 && asked == 2);
    Ctx q;
    memset(&q, 0, sizeof q);
    hos_site_present_queue_wait(&q);   /* marked only on the presentation thread while the preview watches */
    CHECK(!nvn_detached_take_present_wait());
    detached_idle_enabled = 1;
    hos_site_present_queue_wait(&q);
    CHECK(nvn_detached_take_present_wait() && !nvn_detached_take_present_wait());
    name = "Main Thread";
    hos_site_present_queue_wait(&q);
    CHECK(!nvn_detached_take_present_wait());
    return LS_DONE();
}
