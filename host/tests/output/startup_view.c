/* rx_backend.c's rx_start and rx_startup_view (#2434): the renderer's start asks for the start-up view while it prepares
   its shaders, so the host must know the renderer before the start returns; a start that failed is not started. */
#include <stddef.h>
#include <stdio.h>
#include "c_check.h"
typedef void *PVOID;
typedef void *HMODULE;
static void *InterlockedExchangePointer(void **at, void *v) { void *const was = *at; *at = v; return was; }
static void *InterlockedCompareExchangePointer(void **at, void *v, void *when) {
    void *const was = *at;
    if (was == when) *at = v;
    return was;
}
typedef struct { int on; } LsStartupView;
typedef struct { unsigned version; int (*start)(void *hwnd); int (*startup_view)(LsStartupView *out); } MkwVkRenderer;
static void hos_log(const char *fmt, ...) { (void)fmt; }
static int wgr_start(void *hwnd) { (void)hwnd; return 0; }
static void flush_early(void) {}
static const MkwVkRenderer *load_vulkan(const char *dll);
int rx_startup_view(LsStartupView *out);
#include "cut/startup_view.inc"

static int starts, during, during_on;
static int view(LsStartupView *out) { out->on = 1; return 1; }
static int start(void *hwnd) {
    (void)hwnd;
    LsStartupView v = {0};
    during = rx_startup_view(&v), during_on = v.on;
    return starts;
}
static MkwVkRenderer fake = {79, start, view};
static const MkwVkRenderer *load_vulkan(const char *dll) { (void)dll; return &fake; }
int main(void) {
    LsStartupView v = {0};
    starts = 1;
    CHECK(rx_start(NULL) == 1);
    CHECK(during == 1 && during_on == 1);   /* (asked during the start: the start-up screen is drawn) */
    CHECK(rx_startup_view(&v) == 1 && v.on == 1);
    starts = 0;
    CHECK(rx_start(NULL) == 0);
    return LS_DONE();
}
