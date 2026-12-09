"""The SDL video driver order a run asks for (host/hos_video_order.h).

Wayland first, for its mailbox present. X11 first when Steam started the process on a Steam Deck's desktop session,
because Steam follows the focus of an X11 window and not of a native Wayland one, and only a followed window gets the
game's controller layout instead of the desktop's keys. Only the Deck: on other desktops the cost of leaving Wayland's
mailbox present is unmeasured, so they keep Wayland. Under gamescope SDL keeps its own order.

python -I -B tests/test_video_order.py [--cc clang]
"""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
RUN_ALL_ARGS = ["--cc", "{cc}"]

FIXTURE = r'''#include <stdio.h>
#include <string.h>
/* (the files host/deck_identity.h reads are served from memory here, so an arm can say what the firmware carries and who
   it says made the machine. The paths the header asks for are recorded, which is what catches a path being edited or a
   suffix glued onto it: the read is checked, not only the name it is matched against) */
static const char *g_product, *g_sys_vendor, *g_board_vendor;
static char g_opened[8][96];
static int g_opened_n;
static FILE *mem_file(const char *body) {
    if (!body) return NULL;
    FILE *f = tmpfile();
    if (!f) return NULL;
    fwrite(body, 1, strlen(body), f);
    rewind(f);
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
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); return 1; } } while (0)
int main(void) {
    /* the two models the Deck reports, and nothing else */
    CHECK(hos_sdl_deck_name("Jupiter"));
    CHECK(hos_sdl_deck_name("Galileo"));
    CHECK(hos_sdl_deck_name("Jupiter\n"));
    CHECK(!hos_sdl_deck_name("ROG Ally RC71L"));
    /* the model name whole, not inside another word: a desktop board sold as "Jupiter X300" is not a Steam Deck, and
       neither is a name that merely carries the word. Case is folded, since the value comes from firmware a player can
       rewrite by hand */
    CHECK(!hos_sdl_deck_name("Jupiter X300"));
    CHECK(!hos_sdl_deck_name("NotJupiter"));
    CHECK(!hos_sdl_deck_name("Galileo 8GB"));
    CHECK(hos_sdl_deck_name("jupiter"));
    /* the read itself, not only the name helper: the model and the maker on the firmware together decide, and the exact
       paths are the ones the kernel exports. (a) a Deck's own pair; (b) the same model name with a desktop maker written
       on the firmware, which is the "Jupiter X300" class of false positive the fifth review found; (c) the OLED with only
       board_vendor naming Valve, since that is the file Valve's own updater asks; (d) a model name that carries the word
       but is not the model; (e) no folder at all, which is Windows, a container or a VM, where the renderer's name is the
       answer instead; (f) the two maker files disagreeing, where either one naming Valve is enough */
    g_product = "Jupiter\n"; g_sys_vendor = "Valve\n"; g_board_vendor = NULL; g_opened_n = 0;
    CHECK(hos_sdl_is_deck());
    /* (the exact paths, and the order: the maker is asked first, and the model is only read once the maker agrees) */
    CHECK(g_opened_n == 2 &&
          !strcmp(g_opened[0], "/sys/devices/virtual/dmi/id/sys_vendor") &&
          !strcmp(g_opened[1], "/sys/devices/virtual/dmi/id/product_name"));
    g_product = "Jupiter\n"; g_sys_vendor = "ASUSTeK Inc.\n"; g_board_vendor = NULL;
    CHECK(!hos_sdl_is_deck());
    g_product = "Galileo\n"; g_sys_vendor = NULL; g_board_vendor = "Valve\n"; g_opened_n = 0;
    CHECK(hos_sdl_is_deck());   /* (the other vendor file is asked when the first cannot be read: Valve's updater asks it) */
    CHECK(g_opened_n == 3 && !strcmp(g_opened[0], "/sys/devices/virtual/dmi/id/sys_vendor") &&
          !strcmp(g_opened[1], "/sys/devices/virtual/dmi/id/board_vendor") &&
          !strcmp(g_opened[2], "/sys/devices/virtual/dmi/id/product_name"));
    /* (f) the two vendor files disagree. Either one naming Valve is enough, so a Deck whose sys_vendor was rewritten
       by hand, or a board whose board_vendor was, still draws like a Deck; and where the first file names Valve the
       second is never opened, which is what the count below pins */
    g_product = "Jupiter\n"; g_sys_vendor = "ASUSTeK Inc.\n"; g_board_vendor = "Valve\n"; g_opened_n = 0;
    CHECK(hos_sdl_is_deck());
    CHECK(g_opened_n == 3 && !strcmp(g_opened[1], "/sys/devices/virtual/dmi/id/board_vendor"));
    g_product = "Jupiter\n"; g_sys_vendor = "Valve\n"; g_board_vendor = "ASUSTeK Inc.\n"; g_opened_n = 0;
    CHECK(hos_sdl_is_deck());
    CHECK(g_opened_n == 2);
    g_product = "Jupiter X300\n"; g_sys_vendor = "Valve\n"; g_board_vendor = "Valve\n";
    CHECK(!hos_sdl_is_deck());
    g_product = NULL; g_sys_vendor = NULL; g_board_vendor = NULL;
    CHECK(!hos_sdl_is_deck());
    CHECK(!hos_sdl_deck_name("B850M DS3H"));
    CHECK(!hos_sdl_deck_name("") && !hos_sdl_deck_name(NULL));
    /* and which model each name is: the LCD's Jupiter, the OLED's Galileo */
    CHECK(deck_identity_name("Jupiter") == DECK_ID_LCD);
    CHECK(deck_identity_name("Galileo") == DECK_ID_OLED);
    CHECK(deck_identity_name("ROG Ally RC71L") == DECK_ID_UNKNOWN);
    /* a Deck started without Steam keeps Wayland first, for its mailbox present */
    CHECK(!strcmp(hos_sdl_video_order(0, 0, 1), "wayland,x11"));
    /* started by Steam on a Deck's desktop: X11 first, so Steam follows the window's focus */
    CHECK(!strcmp(hos_sdl_video_order(1, 0, 1), "x11,wayland"));
    /* another machine keeps Wayland: the presentation cost there is not measured */
    CHECK(!strcmp(hos_sdl_video_order(1, 0, 0), "wayland,x11"));
    /* Game Mode: SDL's own order, whatever Steam set */
    CHECK(hos_sdl_video_order(1, 1, 1) == NULL && hos_sdl_video_order(0, 1, 0) == NULL);
    printf("PASS: X11 first only for a Steam start on a Deck's desktop; Wayland elsewhere; gamescope untouched\n");
    return 0;
}
'''


def source_checks():
    display = (ROOT / "host" / "posix" / "display_sdl.c").read_text(encoding="utf-8")
    header = (ROOT / "host" / "hos_video_order.h").read_text(encoding="utf-8")
    ident = (ROOT / "host" / "deck_identity.h").read_text(encoding="utf-8")
    defects = []
    if '#include "../hos_video_order.h"' not in display:
        defects.append("display_sdl.c does not include host/hos_video_order.h")
    if "hos_sdl_video_order(" not in display:
        defects.append("display_sdl.c does not ask hos_sdl_video_order for the order")
    if "hos_sdl_is_deck()" not in display:
        defects.append("display_sdl.c does not confine the rule to the Deck")
    # the choice lives in one place: the call site must not carry the literal orders again
    for literal in ('"wayland,x11"', '"x11,wayland"'):
        if literal in display:
            defects.append("display_sdl.c still hard-codes %s beside the call" % literal)
    if "SteamGameId" not in display or "SteamAppId" not in display:
        defects.append("display_sdl.c: the Steam start is not detected from SteamGameId/SteamAppId")
    # a variable exported empty is a placeholder, not a Steam launch
    if "hos_env_set(\"SteamGameId\")" not in display:
        defects.append("display_sdl.c: an empty SteamGameId would count as a Steam launch")
    if "gamescope" not in display:
        defects.append("display_sdl.c: gamescope is not detected")
    if '"wayland,x11"' not in header or '"x11,wayland"' not in header:
        defects.append("hos_video_order.h: the two orders are not both there")
    for model in ("Jupiter", "Galileo"):
        if model not in ident:
            defects.append("deck_identity.h: the Deck model %s is not recognised" % model)
    if "/sys/devices/virtual/dmi/id/product_name" not in ident:
        defects.append("deck_identity.h: the model is not read from the folder the kernel exports")
    # (the maker on the firmware has to agree: Valve's own Deck updater asks board_vendor Valve with board_name Jupiter
    # or Galileo, so a desktop board that carries one of those words keeps its own picture)
    if "if (!deck_vendor_is_valve()) return DECK_ID_UNKNOWN;" not in ident:
        defects.append("deck_identity.h: the model name is taken on its own, with no vendor on the firmware agreeing")
    for path in ('"/sys/devices/virtual/dmi/id/sys_vendor"', '"/sys/devices/virtual/dmi/id/board_vendor"'):
        if path not in ident:
            defects.append("deck_identity.h: the vendor %s is not read" % path)
    for gone in ('strstr(product, "Jupiter")', 'strstr(product, "Galileo")'):
        if gone in ident:
            defects.append("deck_identity.h: the model name is matched as a substring again (%s)" % gone)
    if '#include "deck_identity.h"' not in header:
        defects.append("hos_video_order.h: does not take the Deck models from host/deck_identity.h")
    if "deck_identity_name(product)" not in header:
        defects.append("hos_video_order.h: recognises the Deck models itself again, beside the shared helper")
    return defects


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cc", default=os.environ.get("CC", "gcc"))
    a = p.parse_args()
    defects = source_checks()
    if defects:
        for d in defects:
            print(f"FAIL: {d}")
        raise SystemExit(1)
    with tempfile.TemporaryDirectory() as d:
        c, exe = Path(d) / "video_order.c", Path(d) / "video_order"
        c.write_text(FIXTURE, encoding="utf-8")
        subprocess.run([a.cc, "-std=c11", "-Wall", "-Werror", "-I", str(ROOT / "host"), "-o", str(exe), str(c)],
                       check=True)
        r = subprocess.run([str(exe)], capture_output=True, text=True)
        print(r.stdout, end="")
        if r.returncode:
            print(r.stderr, end="")
            raise SystemExit(1)


if __name__ == "__main__":
    main()
