/* The Linux window's fullscreen state is what was asked, not what the compositor reports (#3498: under Gamescope the
   flag never comes up, and the menu "corrected" the player's Fullscreen off). */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#define CHECK(x) do {if(!(x)){fprintf(stderr,"FAIL %d %s\n",__LINE__,#x);exit(1);}}while(0)
typedef struct {char id[512];char name[128];int width,height,flags;} MkwVkMonitor;
static char logged[512];
static int target_fail;
static void hos_log(const char *s,...){va_list a;va_start(a,s);vsnprintf(logged,sizeof logged,s,a);va_end(a);}

static volatile int hos_posix_window[4];
static void *window=(void *)7;   /* (the display_sdl.c global set_fullscreen works on) */
static int fullscreen;
static MkwVkMonitor window_monitors[1];
static uint32_t window_monitor_tokens[1];
static int window_monitor_count=0;
static void refresh_monitors(void){}
static int wanted_empty=1;
static void hos_monitor_wanted(char out[512]){out[0]=wanted_empty?0:'x';out[1]=0;}
static int hos_monitor_find(const MkwVkMonitor *l,int n,const char *w){(void)l;(void)n;(void)w;return wanted_empty?-1:0;}
static int target_calls, target_on=-1;
static int hos_sdl_fullscreen_target(void *w,int on,uint32_t token){(void)w;(void)token;target_calls++;target_on=on;return target_fail?0:1;}
static int observed;   /* (the compositor's reply: never up under Gamescope) */
__attribute__((unused)) static int hos_sdl_is_fullscreen(void *w){(void)w;return observed;}
static uint32_t hos_sdl_window_display(void *w){(void)w;return UINT32_MAX;}
static const char *hos_sdl_error(void){return "stub";}
#include "cut/fsm_request.inc"

int main(void){
    /* the request stands even though the compositor never reports fullscreen */
    set_fullscreen(1);
    CHECK(target_calls==1 && target_on==1);
    CHECK(fullscreen==1 && hos_posix_window[3]==1);
    CHECK(strstr(logged,"fullscreen (F11 for a window)"));
    /* asking for nothing clears it the same way, with the observation still wrong */
    set_fullscreen(0);
    CHECK(target_calls==2 && target_on==0 && fullscreen==0 && hos_posix_window[3]==0);
    CHECK(strstr(logged,"windowed"));
    /* and a request that fails changes nothing */
    extern int target_fail; target_fail=1;
    set_fullscreen(1);
    CHECK(target_calls==3 && fullscreen==0 && hos_posix_window[3]==0);
    return 0;
}
