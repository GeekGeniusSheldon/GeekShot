/* What the fullscreen checks share: the lock, the log and the settings as a game with none (host/fullscreen_monitor.c). */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#define CHECK(x) do {if(!(x)){fprintf(stderr,"FAIL %d %s\n",__LINE__,#x);exit(1);}}while(0)
static void hos_log(const char *s,...) {(void)s;}
typedef int SRWLOCK;
#define SRWLOCK_INIT 0
static int locked;
static void AcquireSRWLockExclusive(SRWLOCK *p){(void)p;CHECK(!locked);locked=1;}
static void ReleaseSRWLockExclusive(SRWLOCK *p){(void)p;CHECK(locked);locked=0;}
static void AcquireSRWLockShared(SRWLOCK *p){AcquireSRWLockExclusive(p);}
static void ReleaseSRWLockShared(SRWLOCK *p){ReleaseSRWLockExclusive(p);}
const char *hos_options_file(void){return "";}
int game_setting_line(const char *k,char *o,size_t c){(void)k;(void)o;(void)c;return 0;}   /* (the game's lines: none) */
int game_setting_by_run(const char *k){(void)k;return 0;}
#include "game_settings.h"
static int settings_reads;   /* (how often the host read the game's settings: the screen's shape must come before) */
const LsSettings *game_settings_at_start(void){settings_reads++;return 0;}   /* (the start's snapshot: none, every field its otherwise) */
