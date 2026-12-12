/* hos.h for hos_ab.c in its check: the real one's A/B declarations, a clock and a log the check keeps. */
#pragma once
#include <stddef.h>
#include <stdint.h>
enum { HOS_LOG_ERROR, HOS_LOG_WARN, HOS_LOG_INFO, HOS_LOG_DEBUG, HOS_LOG_TRACE };
void hos_log(const char *fmt, ...);
void hos_log_at(int level, const char *fmt, ...);
int64_t hos_now_ns(void);
/* (host/hos.h's own A/B declarations) */
#include "cut/hos_ab_decls.inc"
void hos_ab_end(void);
