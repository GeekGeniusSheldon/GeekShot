/* host/mod_module.h: which mod's code module an address is in, from the build's list of them (exefs_modules.txt,
   builder/crates/game-files/src/modules.rs list_text), as the line the game stops with says it. */
#include "host/mod_module.h"
#include <stdio.h>
#include <string.h>

static int failed;
#define CHECK(x) ((x) ? (void)0 : (void)(failed++, printf("%s:%d: %s\n", __FILE__, __LINE__, #x)))

/* What is said of `at` for the list `text` */
static const char *said(const char *text, size_t len, uint64_t at) {
    static char out[HOS_MOD_MODULE_CAP];
    FILE *f = tmpfile();
    if (!f) return "no temporary file";
    fwrite(text, 1, len, f);
    rewind(f);
    hos_mod_module_find(f, at, out, sizeof out);
    fclose(f);
    return out;
}
#define SAID(text, at) said(text, sizeof(text) - 1, at)

int main(void) {
    static const char list[] =
        "# The mods' code modules this game was built with: mod, file, FNV-1a of its bytes, built or left, note\n"
        "First mod\tsubsdk2\t01234567\tbuilt\t\t84f00000\t2000\n"
        "Not in\tsubsdk3\t01234567\tleft\tit is not a module the loader reads\t\t\n"
        "\xC3\x89p\xC3\xA9" "es \"2\"\tsubsdk9\t89abcdef\tbuilt\t\t84f02000\t1000\n";
    CHECK(!strcmp(SAID(list, 0x84f00000), ", in the code module subsdk2 of the mod \"First mod\""));
    CHECK(!strcmp(SAID(list, 0x84f01ffc), ", in the code module subsdk2 of the mod \"First mod\""));
    CHECK(!strcmp(SAID(list, 0x84f02000), ", in the code module subsdk9 of the mod \"\xC3\x89p\xC3\xA9" "es \"2\"\""));
    /* the game's own code, and past the last module: nothing is said */
    CHECK(!*SAID(list, 0x84effffc));
    CHECK(!*SAID(list, 0x84f03000));
    CHECK(!*SAID(list, 0));
    CHECK(!*SAID(list, UINT64_MAX));
    /* a list with Windows' line ends, and with no last line end */
    CHECK(strstr(SAID("a\tsubsdk0\t0\tbuilt\t\t1000\t1000\r\nb\tsubsdk1\t0\tbuilt\t\t2000\t1000", 0x2000), "mod \"b\""));
    /* an older build's list has no places; a damaged one's are none */
    CHECK(!*SAID("a\tsubsdk0\t0\tbuilt\t\n", 0));
    CHECK(!*SAID("a\tsubsdk0\t0\tbuilt\t\t\t\n", 0));
    CHECK(!*SAID("a\tsubsdk0\t0\tbuilt\t\tx000\t1000\n", 0));
    CHECK(!*SAID("a\tsubsdk0\t0\tleft\twhy\t1000\t1000\n", 0x1000));
    CHECK(!*SAID("", 0x1000));
    /* a line longer than the reader's is passed over whole: its rest, which reads as a line, is none */
    {
        static char big[2 * HOS_MOD_MODULE_LINE];
        static const char rest[] = "\td\t0\tbuilt\t\t3000\t1000\nc\tsubsdk1\t0\tbuilt\t\t3000\t1000\n";
        memset(big, 'x', HOS_MOD_MODULE_LINE - 1);
        memcpy(big + HOS_MOD_MODULE_LINE - 1, rest, sizeof rest - 1);
        CHECK(!strcmp(said(big, HOS_MOD_MODULE_LINE - 1 + sizeof rest - 1, 0x3000), ", in the code module subsdk1 of the mod \"c\""));
    }
    /* a name that would not fit is left out whole */
    {
        static char big[HOS_MOD_MODULE_LINE];
        memset(big, 'n', sizeof big);
        static const char rest[] = "\tsubsdk1\t0\tbuilt\t\t3000\t1000\n";
        memcpy(big + HOS_MOD_MODULE_CAP, rest, sizeof rest - 1);
        CHECK(!*said(big, HOS_MOD_MODULE_CAP + sizeof rest - 1, 0x3000));
    }
    return failed ? 1 : 0;
}
