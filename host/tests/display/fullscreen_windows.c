/* host/fullscreen_monitor.c: the monitor placement on Windows (host/display.c set_fullscreen): to the chosen monitor and back to the windowed placement; HOS_FULLSCREEN_FRAMED's caption-only style, its mark and refused window commands. */
#include "fullscreen_base.h"
#include "cut/fsm_common.inc"
#include "fullscreen_style.h"

typedef int LONG;
typedef void *HWND;
typedef int HMONITOR;
typedef struct {int left,top,right,bottom;} RECT;
typedef struct {unsigned cbSize; RECT rcMonitor;} MONITORINFO;
typedef struct {unsigned length; RECT rect;} WINDOWPLACEMENT;
#define WS_OVERLAPPEDWINDOW 0x00CF0000   /* (the real bits: fullscreen_style.h names the caption's among them) */
#define GWL_STYLE 0
#define HWND_TOP ((void *)1)
#define SWP_NOOWNERZORDER 1
#define SWP_FRAMECHANGED 2
#define SWP_NOMOVE 4
#define SWP_NOSIZE 8
#define SWP_NOZORDER 16
#define MONITOR_DEFAULTTONEAREST 0
static int fullscreen,mouse_captured,clipped,placements,position_fail,restore_fail;
static int framed,framed_fullscreen,plain_calls,plain_on;   /* (HOS_FULLSCREEN_FRAMED's mode, and the frame's look asked of the desktop) */
static int fullscreen_framed(void){return framed;}
static void fullscreen_frame_plain(HWND w,int on){(void)w;plain_calls++;plain_on=on;}
typedef void *HANDLE;
static HANDLE prop;   /* (the window's one property: HOS_FS_FRAMED_PROP) */
static int prop_fail,frame_changes;
static int SetPropA(HWND w,const char *n,HANDLE v){(void)w;CHECK(!strcmp(n,HOS_FS_FRAMED_PROP));if(prop_fail)return 0;prop=v;return 1;}
static HANDLE RemovePropA(HWND w,const char *n){(void)w;CHECK(!strcmp(n,HOS_FS_FRAMED_PROP));HANDLE old=prop;prop=0;return old;}
static LONG style=WS_OVERLAPPEDWINDOW;
static RECT position={20,30,1300,750};
static const RECT rects[2]={{0,0,1920,1080},{-2560,0,0,1440}};
static WINDOWPLACEMENT windowed_place;
static MkwVkMonitor window_monitors[2]={{"one","One",1920,1080,0},{"two","Two",2560,1440,0}};
static HMONITOR window_monitor_handles[2]={1,2};
static int window_monitor_count=2;
static void refresh_monitors(void){}
static LONG GetWindowLongA(HWND w,int k){(void)w;(void)k;return style;}
static LONG SetWindowLongA(HWND w,int k,LONG s){(void)w;(void)k;LONG old=style;style=s;return old;}
static HMONITOR MonitorFromWindow(HWND w,int k){(void)w;(void)k;return 1;}
static int GetMonitorInfoA(HMONITOR m,MONITORINFO *mi){if(m<1||m>2)return 0;mi->rcMonitor=rects[m-1];return 1;}
static int GetWindowPlacement(HWND w,WINDOWPLACEMENT *p){(void)w;placements++;p->rect=position;return 1;}
static int SetWindowPlacement(HWND w,const WINDOWPLACEMENT *p){(void)w;if(restore_fail)return 0;position=p->rect;return 1;}
static int GetWindowRect(HWND w,RECT *r){(void)w;*r=position;return 1;}
static int EqualRect(const RECT *a,const RECT *b){return !memcmp(a,b,sizeof *a);}
static unsigned long GetLastError(void){return 5;}
static int SetWindowPos(HWND w,HWND z,int x,int y,int width,int height,int flags){
    (void)w;(void)z;if(position_fail)return 0;
    if(flags&SWP_FRAMECHANGED)frame_changes++;
    if(!(flags&SWP_NOMOVE)){position.left=x;position.top=y;}
    if(!(flags&SWP_NOSIZE)){position.right=x+width;position.bottom=y+height;}return 1;
}
static void mouse_capture(HWND w,int on){(void)w;mouse_captured=on;clipped++;}
#include "cut/fsm_windows.inc"

int main(void){
    monitor_loaded=1;
    RECT initial=position;
    hos_monitor_select("two");mouse_captured=1;
    set_fullscreen((void *)1,1);CHECK(fullscreen && position.left==-2560 && placements==1 && clipped==2);
    hos_monitor_select("one");set_fullscreen((void *)1,1);
    CHECK(fullscreen && position.left==0 && placements==1); /* don't overwrite windowed placement */
    restore_fail=1;set_fullscreen((void *)1,0);CHECK(fullscreen && style==0);
    restore_fail=0;set_fullscreen((void *)1,0);CHECK(!fullscreen && EqualRect(&position,&initial));
    position_fail=1;set_fullscreen((void *)1,1);CHECK(!fullscreen && style==WS_OVERLAPPEDWINDOW);
    position_fail=0;CHECK(plain_calls==0);   /* (the plain window never asks the desktop for anything) */
    /* HOS_FULLSCREEN_FRAMED=1: the caption's bits stay, the sizing frame and the maximize box go, never maximized; the
       window is the monitor's rectangle all the same, and leaving gives the whole frame and the placement back */
    framed=1;style=WS_OVERLAPPEDWINDOW|HOS_FS_MAXIMIZE_BIT;
    set_fullscreen((void *)1,1);
    CHECK(fullscreen && style==HOS_FS_CAPTION_BITS && position.left==0 && position.right==1920 && position.bottom==1080);
    CHECK(plain_calls==1 && plain_on==1 && framed_fullscreen==1 && hos_fullscreen_no_frame_area(fullscreen,framed_fullscreen,0));
    CHECK(!hos_fullscreen_no_frame_area(fullscreen,framed_fullscreen,1));   /* (minimized: Windows' own, a client area of nothing) */
    /* the Insert menu's row tells fullscreen by the style: the caption is there, the mark says fullscreen */
    CHECK(prop && hos_fullscreen_shown(style,0x00C00000,prop!=0) && !hos_fullscreen_shown(style,0x00C00000,0));
    hos_monitor_select("two");set_fullscreen((void *)1,1);   /* (a move while fullscreen keeps the style) */
    CHECK(fullscreen && style==HOS_FS_CAPTION_BITS && position.left==-2560);
    set_fullscreen((void *)1,0);
    CHECK(!fullscreen && (style&WS_OVERLAPPEDWINDOW)==WS_OVERLAPPEDWINDOW && plain_on==0);
    CHECK(!prop && !hos_fullscreen_shown(style,0x00C00000,prop!=0));   /* (a window again: the mark is gone) */
    framed=1;set_fullscreen((void *)1,1);restore_fail=1;set_fullscreen((void *)1,0);
    CHECK(fullscreen && prop && framed_fullscreen && style==HOS_FS_CAPTION_BITS);restore_fail=0;   /* (leaving failed: still fullscreen, still marked) */
    set_fullscreen((void *)1,0);CHECK(!fullscreen && !prop);
    CHECK(hos_fullscreen_shown(0,0x00C00000,0));   /* (the plain fullscreen window: no caption) */
    CHECK(!framed_fullscreen && !hos_fullscreen_no_frame_area(fullscreen,framed_fullscreen,0));   /* (a window again: its frame has its area) */
    position_fail=1;style=WS_OVERLAPPEDWINDOW;set_fullscreen((void *)1,1);
    CHECK(!fullscreen && style==WS_OVERLAPPEDWINDOW && !prop && !framed_fullscreen);position_fail=0;   /* (a window still: never marked) */
    /* the mark refused: the plain fullscreen window, which the row reads by its style, and its frame worked out again */
    prop_fail=1;frame_changes=0;set_fullscreen((void *)1,1);
    CHECK(fullscreen && !prop && style==0 && frame_changes==2 && hos_fullscreen_shown(style,0x00C00000,0));
    CHECK(!framed_fullscreen);   /* (the plain window: the window procedure gives it no framed answers) */
    prop_fail=0;set_fullscreen((void *)1,0);CHECK(!fullscreen && !prop);
    CHECK(!hos_fullscreen_no_frame_area(1,0,0) && !hos_fullscreen_no_frame_area(0,1,0));
    /* the window menu's Move, Size and Maximize, and Restore unless minimized: refused only while framed and fullscreen */
    CHECK(hos_fullscreen_refuses_command(1,1,0,0xF012) && hos_fullscreen_refuses_command(1,1,0,0xF001) &&
          hos_fullscreen_refuses_command(1,1,0,0xF030) && hos_fullscreen_refuses_command(1,1,0,0xF120));
    CHECK(!hos_fullscreen_refuses_command(1,1,1,0xF120) && !hos_fullscreen_refuses_command(1,1,0,0xF020) &&
          !hos_fullscreen_refuses_command(1,1,0,0xF060) && !hos_fullscreen_refuses_command(1,1,0,0xF140));
    CHECK(!hos_fullscreen_refuses_command(0,1,0,0xF010) && !hos_fullscreen_refuses_command(1,0,0,0xF030));
    puts("fullscreen monitor Windows placement passed");return 0;
}
