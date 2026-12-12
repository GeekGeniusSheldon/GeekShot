/* host/game_settings.h's readers as a host check's cut reads them (C or C++): HOS_SETTING asks setting_value(field,
   otherwise), which the check defines; the start's snapshot and the hold readers as a game with none. Include it
   in one source of a check (it defines them). */
#pragma once
#include "game/settings_abi.h"
#include <string.h>
#define HOS_SETTING(field, otherwise) ((void)sizeof(((const LsSettings *)0)->field), setting_value(#field, (otherwise)))
#undef HOS_SETTING_START
#define HOS_SETTING_START(field, otherwise) ((void)sizeof(((const LsSettings *)0)->field), (otherwise))
#ifdef __cplusplus
extern "C" {
#endif
int setting_value(const char *field, int otherwise);
int hos_input_held(void) { return setting_value("input_held", 0); }
const LsSettings *game_settings(void) { return 0; }
uint32_t hos_hold_toggles(const LsSettings *s) { (void)s; return (uint32_t)setting_value("hold_toggles", 0); }
#ifdef __cplusplus
}
#endif
