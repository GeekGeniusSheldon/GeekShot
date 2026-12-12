// DLSS Frame Generation through Streamline: Reflex's frame limit for the frames shown (vk_dlssg.cpp frame_limit_us), held
// below the refresh as NVIDIA's driver holds them with G-SYNC (refresh - refresh^2 / 3600), with V-Sync Auto or On; none
// with V-Sync Off (at 60 Hz and 2x the game rendered 29.5 fps), with DLSS-G off, or where the refresh is not known.
#include "std_all.h"
#include "check.h"
int mhz = 0;
int display_refresh_mhz() { return mhz; }
int vsync = 0;   /* the menu's V-Sync: 0 Auto, 1 On, 2 Off */
int vsync_row() { return vsync; }
#include "cut/frame_limit_us.inc"
TEST_CASE("Reflex holds DLSS Frame Generation's frames below the display's refresh, but for V-Sync Off") {
    /* the frames shown held below the refresh as NVIDIA's driver holds them with G-SYNC: refresh - refresh^2 / 3600 */
    vsync = 0;
    mhz = 120000;
    CHECK(frame_limit_us(true) == 8621);   /* 116 fps */
    mhz = 144000;
    CHECK(frame_limit_us(true) == 7234);   /* 138.24 */
    mhz = 240000;
    CHECK(frame_limit_us(true) == 4464);   /* 224 */
    mhz = 60000;
    CHECK(frame_limit_us(true) == 16949);  /* 59 */
    CHECK(frame_limit_us(false) == 0);     /* DLSS-G off: no limit */
    vsync = 1;
    CHECK(frame_limit_us(true) == 16949);  /* V-Sync On: held as with Auto */
    /* V-Sync Off: no limit, as NVIDIA's driver sets none without V-Sync (at 60 Hz and 2x the game rendered 29.5 fps
       where main renders 60) */
    vsync = 2;
    CHECK(frame_limit_us(true) == 0);
    mhz = 240000;
    CHECK(frame_limit_us(true) == 0);
    vsync = 0;
    mhz = 0;
    CHECK(frame_limit_us(true) == 0);      /* the refresh not known */
}
