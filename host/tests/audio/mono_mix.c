/* The host's mono mix (host/nn_audio.c audio_mono and its call in the renderer loop, cut), for audio_mono.cpp: the call
   reads the game's snapshot through a stand-in HOS_SETTING keyed by the setting's name. */
#include <stdint.h>
#include <string.h>
#include "game/settings_abi.h"

int output_choice;
static int setting_value(const char *field, int otherwise) {
    return strcmp(field, "audio_output") == 0 && otherwise == 0 ? output_choice : -1;
}
#define HOS_SETTING(field, otherwise) ((void)sizeof(((const LsSettings *)0)->field), setting_value(#field, (otherwise)))

#include "cut/host_audio_mono.inc"

void mono(int16_t *pcm, int frames, int channels, int enabled) { audio_mono(pcm, frames, channels, enabled); }
void mix_output(int16_t *pcm, int FRAME, int out_channels) {
#include "cut/host_audio_mono_call.inc"
    ;
}
