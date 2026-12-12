/* host/sandbox_win_plan.h, the Windows sandbox's game side in plain C: the start decision (HOS_SANDBOX, a container, the
   builder's --prepare-shaders), the hello's note lines, the .nup's handle text and the needs list read back. */
#include "sandbox_win_plan.h"
#include <stdlib.h>
#include "c_check.h"
#define D(v, in, prep) sbxw_decide(sbx_mode_of(v), in, prep)

int main(void) {
    CHECK(D(NULL, 0, 0) == SBXW_RUN && D("", 0, 0) == SBXW_RUN && D("0", 0, 0) == SBXW_RUN && D("maybe", 0, 0) == SBXW_RUN);
    CHECK(D("1", 0, 0) == SBXW_REFUSE && D("strict", 0, 0) == SBXW_REFUSE);
    CHECK(D("off", 0, 0) == SBXW_RUN && D("FALSE", 0, 0) == SBXW_RUN && D("no", 0, 0) == SBXW_RUN);
    CHECK(D("0", 1, 0) == SBXW_INSIDE && D(NULL, 1, 0) == SBXW_INSIDE && D("1", 1, 1) == SBXW_INSIDE);   /* (in a container) */
    CHECK(D("1", 0, 1) == SBXW_RUN && D(NULL, 0, 1) == SBXW_RUN);   /* (--prepare-shaders) */
    CHECK(sbxw_note_line_ok("sandbox: confined", 17) && !sbxw_note_line_ok("vk: hello there", 15) &&
          !sbxw_note_line_ok("sandbox: a\033[2J", 14));
    uint64_t h = 0;   /* (the .nup's handle, opened by the builder: a player's read grant failed with error 5) */
    CHECK(sbxw_handle_parse("0x1a4", &h) && h == 0x1a4);
    CHECK(!sbxw_handle_parse("1a4", &h) && !sbxw_handle_parse("0x", &h) && !sbxw_handle_parse("0x1a4g", &h) &&
          !sbxw_handle_parse("0x100000000", &h) && !sbxw_handle_parse("0x1a6", &h) && !sbxw_handle_parse("0x0", &h) &&
          !sbxw_handle_parse(NULL, &h));
    char one[SBXW_PATH_MAX];
    size_t at = 0;
    CHECK(sbxw_needs_next("D:\\Game|E:\\a.nup", &at, one, sizeof one) && !strcmp(one, "D:\\Game"));
    CHECK(sbxw_needs_next("D:\\Game|E:\\a.nup", &at, one, sizeof one) && !strcmp(one, "E:\\a.nup"));
    CHECK(!sbxw_needs_next("D:\\Game|E:\\a.nup", &at, one, sizeof one));
    at = 0;
    CHECK(sbxw_needs_next("||D:\\x|", &at, one, sizeof one) && !strcmp(one, "D:\\x"));
    return LS_DONE();
}
