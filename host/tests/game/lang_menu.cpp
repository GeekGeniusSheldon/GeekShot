// gpu/vk/vk_lang.cpp's game_language(): the language the renderer words its texts in, by the same rule, the host's
// answer (T_PLAYED) first.

#include "game/settings_abi.h"
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <mutex>
#include <string>
#include <utility>
#include <vector>
namespace mkwvk {
std::string game_module_string() { return getenv("T_EXE"); }
bool organized_game() { return false; }
std::string options_path() { const char* p = getenv("T_OPTIONS"); return p ? p : ""; }
// (the start's snapshot as the game makes it from the settings, settings_start(): game_language its line's code, any case,
// as its place in the game's languages plus one; options_store.rs language_value. The cut's kGameLangs, defined after it)
const LsSettings& settings_start();
}
static int hos_atomic_write(const char* path, const void* data, size_t size) {
    FILE* f = fopen(path, "wb");
    if (!f) return 0;
    const bool ok = fwrite(data, 1, size, f) == size;
    return fclose(f) == 0 && ok;
}
namespace mkwvk::i18n {
// (the host's answer, MkwVkHost.game_language: T_PLAYED; unset, none, and the renderer's own rule)
const char* (*played_language)() = [] { return (const char*)getenv("T_PLAYED"); };
#include "cut/lang_menu.inc"
}  // namespace mkwvk::i18n
static bool same_code(const char* a, const char* b) {
    while (*a && std::tolower((unsigned char)*a) == std::tolower((unsigned char)*b)) a++, b++;
    return !*a && !*b;
}
const LsSettings& mkwvk::settings_start() {
    static LsSettings s{};
    static bool made = false;
    if (made) return s;
    made = true;
    FILE* f = fopen(options_path().c_str(), "r");
    char line[256], text[64] = "";
    while (f && fgets(line, sizeof line, f))
        if (!strncmp(line, "game_language=", 14)) snprintf(text, sizeof text, "%.*s", (int)strcspn(line + 14, " \t\r\n"), line + 14);
    if (f) fclose(f);
    for (int i = 0; i < mkwvk::i18n::kGameLangCount; i++)
        if (same_code(mkwvk::i18n::kGameLangs[i].code, text)) s.game_language = i + 1;
    return s;
}
using namespace mkwvk::i18n;
extern "C" int fixture_main(void) {
    printf("started: %s\n", game_language().c_str());
    return 0;
}
