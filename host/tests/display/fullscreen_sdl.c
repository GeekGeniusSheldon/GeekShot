/* SDL2 and SDL3 call order for a fullscreen target (host/hos_sdl.c hos_sdl_fullscreen_target): positioned first,
   the windowed place kept across retargets and failures. */
#include "fullscreen_base.h"
#include "fullscreen_monitor.h"

static int version=3,positioned,entered,synced,mode_fail,last_x,last_y,actual_fullscreen;
static struct {void *GetWindowPosition,*SetWindowPosition,*SetWindowFullscreen,*SyncWindow;} f;
#define CALL(type,fn) ((type)f.fn)
static _Bool position3(void *w,int x,int y){(void)w;positioned++;last_x=x;last_y=y;return 0;} /* Wayland windowed Unsupported */
static int pending_display=-1,active_display=-1,enter_fail;
static void position2(void *w,int x,int y){
    (void)position3(w,x,y);
    if ((x&0xffff0000)==0x2fff0000) pending_display=x&0xffff;
    /* SDL2 only changes saved windowed placement while fullscreen. */
}
static _Bool full3(void *w,_Bool on){(void)w;entered++;CHECK(positioned);if(!mode_fail)actual_fullscreen=on;return !mode_fail;}
static int full2(void *w,uint32_t flags){
    (void)w;entered++;
    if(mode_fail || (flags && enter_fail))return -1;
    if(actual_fullscreen==(flags!=0))return 0; /* SDL2's unchanged-flags early return. */
    actual_fullscreen=flags!=0;
    if(flags)active_display=pending_display;
    return 0;
}
static _Bool get3(void *w,int *x,int *y){(void)w;*x=20;*y=30;return 1;}
static void get2(void *w,int *x,int *y){
    (void)w; *x=actual_fullscreen?1000*(active_display+1):last_x;
    *y=actual_fullscreen?200:last_y;
} /* Recapturing a later fullscreen or failed-entry position must not pass restoration. */
static _Bool sync3(void *w){(void)w;synced++;return 1;}
static int hos_sdl_is_fullscreen(void *w){(void)w;return actual_fullscreen;}
#include "cut/fsm_sdl.inc"

int main(void){
    f.GetWindowPosition=(void *)get3;f.SetWindowPosition=(void *)position3;
    f.SetWindowFullscreen=(void *)full3;f.SyncWindow=(void *)sync3;
    CHECK(hos_sdl_fullscreen_target((void *)1,1,7));
    CHECK(last_x==(0x2fff0000|7) && entered==1 && synced==1);
    CHECK(hos_sdl_fullscreen_target((void *)1,1,8)); /* retarget doesn't replace saved windowed location */
    CHECK(hos_sdl_fullscreen_target((void *)1,0,UINT32_MAX) && last_x==20 && last_y==30);
    CHECK(!hos_sdl_fullscreen_target((void *)1,1,0x10000));
    mode_fail=1;CHECK(!hos_sdl_fullscreen_target((void *)1,1,3));mode_fail=0;
    CHECK(hos_sdl_fullscreen_target((void *)1,0,UINT32_MAX) && last_x==20 && last_y==30);
    version=2;f.GetWindowPosition=(void *)get2;f.SetWindowPosition=(void *)position2;
    f.SetWindowFullscreen=(void *)full2;
    CHECK(hos_sdl_fullscreen_target((void *)1,1,0)); /* SDL2 display index zero is a real target */
    CHECK(last_x==0x2fff0000 && active_display==0);
    CHECK(hos_sdl_fullscreen_target((void *)1,1,1) && active_display==1 && actual_fullscreen);
    int before_position=positioned;
    mode_fail=1;
    CHECK(!hos_sdl_fullscreen_target((void *)1,1,2));
    CHECK(actual_fullscreen && active_display==1 && positioned==before_position);
    mode_fail=0;enter_fail=1;
    CHECK(!hos_sdl_fullscreen_target((void *)1,1,2) && !actual_fullscreen);
    enter_fail=0;
    CHECK(hos_sdl_fullscreen_target((void *)1,1,2) && active_display==2);
    CHECK(hos_sdl_fullscreen_target((void *)1,0,UINT32_MAX) && last_x==20 && last_y==30);
    puts("fullscreen monitor SDL call order passed");return 0;
}
