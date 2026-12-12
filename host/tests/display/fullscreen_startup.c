/* host/fullscreen_monitor.c: the monitor sizes at the start: the main monitor's shape known before the game's settings are first read (an older Aspect ratio migrates to it). */
#include "fullscreen_base.h"
#include "cut/fsm_common.inc"

int main(void) {
    MkwVkMonitor list[2]={{"key:A","Panel",1920,1200,HOS_MONITOR_PRIMARY},{"key:B","Wide",3440,1440,0}};
    hos_monitor_publish(list,2,0);
    int w=0,h=0;
    CHECK(hos_monitor_main_size(&w,&h) && w==1920 && h==1200);
    CHECK(!monitor_loaded && settings_reads==0);
    CHECK(hos_monitor_screen_size(&w,&h) && monitor_loaded && settings_reads>0);
    puts("fullscreen monitor startup order passed");return 0;
}
