/* host/zs.c as it is, beside a hos.h of the check's (the cut drops its include): hos_zs_keep, hos_zs_write, hos_zs_decode. */
#include <stdint.h>
#include <stddef.h>
void hos_log(const char *fmt, ...);
void hos_log(const char *fmt, ...) { (void)fmt; }
void hos_romfs_unreadable(uint64_t at, uint64_t n, unsigned long error) { (void)at, (void)n, (void)error; }
const char *hos_romfs_dir;
struct HosRomfsIndex;
struct HosRomfsIndex *hos_romfs_index;
#include "cut/zs_c.inc"
