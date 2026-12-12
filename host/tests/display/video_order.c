/* host/hos_video_order.h: Wayland first, X11 first only when Steam starts the game on a Steam Deck's desktop (Steam follows
   an X11 window's focus), SDL's own order under gamescope; the Deck told by deck_identity.h's firmware reads. */
#include <stdio.h>
#include <string.h>
#include "c_check.h"
static const char *g_product, *g_sys_vendor, *g_board_vendor;   /* (the firmware's files, served from memory) */
static char g_opened[8][96];
static int g_opened_n;
static FILE *mem_file(const char *body) {
    if (!body) return NULL;
    FILE *f = tmpfile();
    if (f) fwrite(body, 1, strlen(body), f), rewind(f);
    return f;
}
static FILE *stub_fopen(const char *path, const char *mode) {
    (void)mode;
    if (g_opened_n < 8) snprintf(g_opened[g_opened_n++], sizeof g_opened[0], "%s", path);
    if (!strcmp(path, "/sys/devices/virtual/dmi/id/product_name")) return mem_file(g_product);
    if (!strcmp(path, "/sys/devices/virtual/dmi/id/sys_vendor")) return mem_file(g_sys_vendor);
    if (!strcmp(path, "/sys/devices/virtual/dmi/id/board_vendor")) return mem_file(g_board_vendor);
    return NULL;
}
#define fopen stub_fopen
#include "hos_video_order.h"
#define DMI "/sys/devices/virtual/dmi/id/"
static void firmware(const char *product, const char *sys, const char *board) { g_product = product, g_sys_vendor = sys, g_board_vendor = board, g_opened_n = 0; }
int main(void) {
    CHECK(hos_sdl_deck_name("Jupiter") && hos_sdl_deck_name("Galileo") && hos_sdl_deck_name("Jupiter\n") && hos_sdl_deck_name("jupiter"));
    CHECK(!hos_sdl_deck_name("ROG Ally RC71L") && !hos_sdl_deck_name("Jupiter X300") && !hos_sdl_deck_name("NotJupiter"));
    CHECK(!hos_sdl_deck_name("Galileo 8GB") && !hos_sdl_deck_name("B850M DS3H") && !hos_sdl_deck_name("") && !hos_sdl_deck_name(NULL));
    firmware("Jupiter\n", "Valve\n", NULL);   /* (the maker asked first, the model only once it agrees) */
    CHECK(hos_sdl_is_deck() && g_opened_n == 2 && !strcmp(g_opened[0], DMI "sys_vendor") && !strcmp(g_opened[1], DMI "product_name"));
    firmware("Jupiter\n", "ASUSTeK Inc.\n", NULL);
    CHECK(!hos_sdl_is_deck());
    firmware("Galileo\n", NULL, "Valve\n");   /* (board_vendor, Valve's updater's file, when sys_vendor can't be read) */
    CHECK(hos_sdl_is_deck() && g_opened_n == 3 && !strcmp(g_opened[0], DMI "sys_vendor") && !strcmp(g_opened[1], DMI "board_vendor"));
    CHECK(!strcmp(g_opened[2], DMI "product_name"));
    firmware("Jupiter\n", "ASUSTeK Inc.\n", "Valve\n");   /* (either maker file naming Valve is enough) */
    CHECK(hos_sdl_is_deck() && g_opened_n == 3 && !strcmp(g_opened[1], DMI "board_vendor"));
    firmware("Jupiter\n", "Valve\n", "ASUSTeK Inc.\n");
    CHECK(hos_sdl_is_deck() && g_opened_n == 2);
    firmware("Jupiter X300\n", "Valve\n", "Valve\n");
    CHECK(!hos_sdl_is_deck());
    firmware(NULL, NULL, NULL);
    CHECK(!hos_sdl_is_deck());
    CHECK(deck_identity_name("Jupiter") == DECK_ID_LCD && deck_identity_name("Galileo") == DECK_ID_OLED);
    CHECK(deck_identity_name("ROG Ally RC71L") == DECK_ID_UNKNOWN);
    CHECK(!strcmp(hos_sdl_video_order(0, 0, 1), "wayland,x11"));   /* (steam, gamescope, deck) */
    CHECK(!strcmp(hos_sdl_video_order(1, 0, 1), "x11,wayland"));
    CHECK(!strcmp(hos_sdl_video_order(1, 0, 0), "wayland,x11"));
    CHECK(hos_sdl_video_order(1, 1, 1) == NULL && hos_sdl_video_order(0, 1, 0) == NULL);
    return LS_DONE();
}
