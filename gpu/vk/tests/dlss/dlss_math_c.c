/* dlss_math.h builds as C (host/rx_backend.c includes it) and its jitter runs there. */
#include "gpu/vk/dlss_math.h"
int main(void) { float j[2]; dlss_jitter_pixels(3, 16, j); return j[0] < 0.5f ? 0 : 1; }
