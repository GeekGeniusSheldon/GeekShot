/* Linux lists playback devices through SDL's (the empty list was the bug): count, names and ids, capacity, resolve. */
#include "linux_output.h"

int hos_sdl_output_count(void) { return 2; }
int hos_sdl_output_info(int i, char *id, int cap, char *name, int ncap) {
    if (i < 0 || i > 1) return 0;
    snprintf(id,cap,"sdl:pipewire:%s",i ? "Headphones" : "Speakers");
    snprintf(name,ncap,"%s",i ? "Headphones" : "Speakers");
    return 1;
}
int hos_sdl_output_resolve(const char *id) { return !strcmp(id,"sdl:pipewire:Headphones") ? 7 : -1; }
int main(void) {
    int count=hos_audio_output_count();
    assert(count==2);
    char id[2048], name[1024], small[2];
    assert(hos_audio_output_info(1,id,sizeof id,name,sizeof name));
    assert(!strcmp(name,"Headphones") && !strcmp(id,"sdl:pipewire:Headphones"));
    assert(!hos_audio_output_info(2,id,sizeof id,name,sizeof name));
    assert(!hos_audio_output_info(1,small,sizeof small,name,sizeof name));
    assert(hos_audio_output_resolve("sdl:pipewire:Headphones")==7);
    assert(hos_audio_output_resolve("missing")==-1);
    return 0;
}
