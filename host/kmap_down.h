/* A bound key's down, moved out of host/nn_hid.c so its checks include it (tests/README.md, "Cuts"). VK_RETURN and
   VK_MENU come first from the includer: <windows.h>, host/posix/windows.h or a check's own. */
#pragma once

/* A bound key is down: Enter held with Alt is no button (Alt+Enter is fullscreen, host/display.c and
   host/posix/display_sdl.c). host/tests/input/alt_enter.c */
static inline int kmap_down(int vk, int (*down)(int)) { return down(vk) && !(vk == VK_RETURN && down(VK_MENU)); }
