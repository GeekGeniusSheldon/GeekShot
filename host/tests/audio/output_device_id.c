/* The Output device's id as the settings file keeps it (host/audio_output_devices.h): copied whole or not at all, a line
   too long or with a control character taken as none; and MkwVkHost's callbacks appended in order, none shifted. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stddef.h>
#include "host/audio_output_devices.h"
#include "gpu/vk/vk_api.h"
_Static_assert(MKWVK_API_VERSION >= 26, "performance info needs a new ABI version");
_Static_assert(MKWVK_API_VERSION >= 30, "opt-in pose sampling extends the performance ABI");
_Static_assert(offsetof(MkwVkHost, options_path) == offsetof(MkwVkHost, take_text) + sizeof(((MkwVkHost *)0)->take_text),
               "keep the version-23 settings path after text input");
_Static_assert(offsetof(MkwVkHost, perf_info) == offsetof(MkwVkHost, options_path) + sizeof(((MkwVkHost *)0)->options_path),
               "performance info follows the settings path: the devices are the game's, none on MkwVkHost");
_Static_assert(offsetof(MkwVkHost, main_thread_times) == offsetof(MkwVkHost, perf_info) + sizeof(((MkwVkHost *)0)->perf_info),
               "append the main thread's times after performance info without shifting earlier callbacks");
_Static_assert(offsetof(MkwVkHost, out_of_memory) == offsetof(MkwVkHost, main_thread_times) + sizeof(((MkwVkHost *)0)->main_thread_times),
               "append the renderer's out-of-memory stop after the main thread's times without shifting earlier callbacks");
_Static_assert(offsetof(MkwVkHost, perf_tracking) == offsetof(MkwVkHost, out_of_memory) + sizeof(((MkwVkHost *)0)->out_of_memory),
               "the performance tracking follows the out-of-memory callback");
int main(void) {
    char id[HOS_OUTPUT_ID_CAP] = "old";
    assert(audio_output_copy_id(id, sizeof id, "opaque=id") && !strcmp(id, "opaque=id"));
    assert(!audio_output_copy_id(id, sizeof id, "bad\nsetting=1") && !strcmp(id, "opaque=id"));
    char big[HOS_OUTPUT_ID_CAP+1]; memset(big, 'x', sizeof big-1); big[sizeof big-1]=0;
    assert(!audio_output_copy_id(id, sizeof id, big));
    FILE *f=tmpfile(); assert(f);
    fputs("audio_output=2\nmicrophone=1\naudio_output_device_id=opaque=id\r\n",f);
    rewind(f); audio_output_read_id(f,id,sizeof id); fclose(f); assert(!strcmp(id,"opaque=id"));
    f=tmpfile(); assert(f); fputs("audio_output_device_id=",f);
    for(int i=0;i<9000;i++) fputc('x',f);
    fputs("\nmicrophone=1\n",f); rewind(f); audio_output_read_id(f,id,sizeof id); fclose(f); assert(!*id);
    f=tmpfile(); assert(f); fputs("audio_output_device_id=bad\tvalue\n",f);
    rewind(f); audio_output_read_id(f,id,sizeof id); fclose(f); assert(!*id);
    return 0;
}
