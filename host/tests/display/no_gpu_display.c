/* A start where the renderer fails ends the game at once (host/posix/display_sdl.c renderer_main, host/display.c's start
   of the renderer, cut): the line the crash window reads, the log flushed, a clean end, exit 1; one that starts goes on. */
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
typedef void *HANDLE;
typedef unsigned long DWORD;
typedef unsigned int UINT;
#define WINAPI
static jmp_buf ended;
static int exit_code, flushed, cleaned_after_flush, signalled, rx_ok, resized;
static char last_log[512];
static void hos_log(const char *format, ...) {
    va_list a;
    va_start(a, format);
    vsnprintf(last_log, sizeof last_log, format, a);
    va_end(a);
}
static void hos_log_flush(void) { flushed = 1; }
void hos_crash_clean_end(void) { cleaned_after_flush = flushed; }
static void ExitProcess(UINT code) { exit_code = (int)code; longjmp(ended, 1); }
static void SetEvent(HANDLE h) { (void)h; signalled++; }
static int rx_start(void *w) { (void)w; return rx_ok; }
static void rx_resize(int w, int h) { (void)w, (void)h; resized++; }
typedef struct { int unused; } Pointer;
static Pointer pointer;
static void hos_pointer_size(Pointer *p, int *w, int *h) { (void)p; *w = 1280, *h = 720; }
static int vk_window;
static HANDLE renderer_up;
static volatile int renderer;
static int cancelled;
static int rx_start_failure_claim(void) { return !cancelled; }
static void *hwnd;
__attribute__((unused)) static void *use[] = {(void *)hos_log_flush, (void *)ExitProcess, (void *)rx_resize, (void *)hos_pointer_size,
                                             &vk_window, &pointer};

#include "cut/ng_renderer_main.inc"
static void windows_start(void) {
#include "cut/ng_windows_start.inc"
}
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL:%d %s (%s %s)\n", __LINE__, #x, sys, how); return 1; } } while (0)
int main(void) {
    static const char *const cases[][2] = {{"linux", "fail"}, {"windows", "fail"}, {"linux", "ok"}, {"windows", "ok"}, {"linux", "cancelled"}};
    for (int i = 0; i < 5; i++) {
        const char *sys = cases[i][0], *how = cases[i][1];
        rx_ok = !strcmp(how, "ok"), cancelled = !strcmp(how, "cancelled");
        exit_code = -1, flushed = cleaned_after_flush = signalled = resized = 0, renderer = 0, last_log[0] = 0;
        if (!setjmp(ended)) {
            if (!strcmp(sys, "windows")) windows_start();
            else renderer_main(NULL);
        }
        if (!strcmp(how, "fail")) {   /* (ends at once: the crash window's line, the log flushed, a clean end, exit 1) */
            CHECK(exit_code == 1 && flushed && cleaned_after_flush && !signalled && !renderer);
            CHECK(!strncmp(last_log, "display: the renderer did not start", 35));
        } else if (rx_ok) {
            CHECK(exit_code == -1 && signalled == 1 && renderer == 1);
        } else {
            CHECK(exit_code == -1 && !flushed && !cleaned_after_flush && !signalled && !renderer);
        }
    }
    return 0;
}
