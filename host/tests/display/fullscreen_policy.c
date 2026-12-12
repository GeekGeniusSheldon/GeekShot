/* host/fullscreen_monitor.c: the monitor policy: a saved monitor by its id, not an index; the window's own wins once made; a gone one falls back. */
#include "fullscreen_base.h"
#include "cut/fsm_common.inc"

int main(void) {
    monitor_loaded=1;
    MkwVkMonitor list[3]={{"key:A","Panel",1920,1080,HOS_MONITOR_PRIMARY|HOS_MONITOR_CURRENT},
                         {"key:B","Panel",2560,1440,0},{"key:C","Third",3840,2160,0}};
    char checked[512];
    CHECK(hos_monitor_copy_id(checked,sizeof checked,"key:B"));
    CHECK(!hos_monitor_copy_id(checked,sizeof checked,"bad\nkey"));
    CHECK(!hos_monitor_copy_id(checked,3,"long"));
    hos_monitor_publish(list,3,0); hos_monitor_select("key:B"); monitor_start=1;
    int w,h; CHECK(hos_monitor_screen_size(&w,&h) && w==2560 && h==1440);
    monitor_start=0; CHECK(hos_monitor_screen_size(&w,&h) && w==1920);
    monitor_start=1; hos_monitor_publish(list,3,1);
    CHECK(hos_monitor_screen_size(&w,&h) && w==1920); /* actual window wins after creation */
    MkwVkMonitor temp=list[0];list[0]=list[1];list[1]=temp;
    CHECK(hos_monitor_find(list,3,"key:B")==0); /* persistence isn't an index */
    strcpy(list[2].id,"key:B"); CHECK(hos_monitor_find(list,3,"key:B")==-1);
    hos_monitor_publish(list+1,1,0); /* selected display disappeared */
    CHECK(hos_monitor_screen_size(&w,&h) && w==1920);
    char want[512];hos_monitor_wanted(want);CHECK(!strcmp(want,"key:B"));
    CHECK(hos_monitor_count()==1 && !hos_monitor_info(1,&temp));
    CHECK(hos_monitor_info(0,&temp) && temp.width==1920);
    hos_monitor_select("");hos_monitor_wanted(want);CHECK(!*want);
    puts("fullscreen monitor policy passed");return 0;
}
