/* tests/py/test_builder_integration.py: the confined game's file layer (host/hos_file_windows.c) with a builder that
   refuses everything and every native open refused (hos_file_test_force: Wine has no AppContainer):
   - SHGetKnownFolderPath(FOLDERID_ProgramData) refused: the builder's folder answered, logged once (#3085, NGX's models);
   - a refusal said with who asked: an add-on's DLL's (addon.dll, a folder of its own) and Streamline's (sl.*.dll, #3109),
     once a path, never the program's own; past 256 paths none said again; a driver's module in the Windows folder usual;
   - on Windows itself (argv[2] "native"): Windows' shell looked past, and failed DLL loads said. */
#include <windows.h>
#include <shlobj.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "hos_file_windows.h"
#include "../game/game.h"

typedef int (*Open)(const wchar_t *);
__declspec(dllimport) int addon_open(const wchar_t *path);
__declspec(dllimport) int addon_through_shell(Open shell_open, const wchar_t *path);
__declspec(dllimport) int addon_load(int how, const char *a, const wchar_t *w);
__declspec(dllimport) int plugin_open(const wchar_t *path);
__attribute__((weak)) int hos_file_refused_usual(const wchar_t *module);   /* (weak: a layer without it fails, not the link) */

int game_builder_file(int op, uint32_t access, uint32_t share, uint32_t disp, uint32_t flags, const char *path,
                      const char *path2, uint8_t *out, size_t cap, size_t *out_n) {
    (void)op, (void)access, (void)share, (void)disp, (void)flags, (void)path, (void)path2, (void)out, (void)cap;
    *out_n = 0;
    return GAME_BUILDER_E_POLICY;
}
int game_builder_file_match(const char *pattern, const char *name) { (void)pattern, (void)name; return 0; }

static int failed, checks, said_n;
static char last[2048];
#define CHECK(name, cond) do { checks++; if (cond) printf("ok %s\n", name); else { printf("FAIL %s (said %d: %s)\n", name, said_n, last); failed = 1; } } while (0)
static void log_fn(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(last, sizeof last, fmt, ap);
    va_end(ap);
    said_n++;
}
static HRESULT ask(REFKNOWNFOLDERID id, HANDLE token, wchar_t *got) {   /* (through the import table, as NGX asks) */
    PWSTR p = NULL;
    const HRESULT hr = SHGetKnownFolderPath(id, 0, token, &p);
    got[0] = 0;
    if (p) wcsncpy(got, p, 1023), got[1023] = 0;
    CoTaskMemFree(p);
    return hr;
}

int main(int argc, char **argv) {
    if (argc < 2) return 2;
    const int native = argc > 2 && !strcmp(argv[2], "native");
    wchar_t own[1024], local[1024], got[1024];
    CHECK("Windows answers ProgramData itself", SUCCEEDED(ask(&FOLDERID_ProgramData, NULL, own)) && own[0]);
    const HRESULT local_hr = ask(&FOLDERID_LocalAppData, NULL, local);
    SetEnvironmentVariableW(L"LONGSHOT_SANDBOX_PROGRAMDATA", L"D:\\Datos de programa");
    hos_file_set_log(log_fn);
    CHECK("the layer installed", hos_file_hooks_install());
    CHECK("not refused: Windows' own answer kept", SUCCEEDED(ask(&FOLDERID_ProgramData, NULL, got)) && !wcscmp(got, own));
    CHECK("nothing answered yet", hos_file_program_data_answered() == 0 && !said_n);
    hos_file_test_force(1);
    CHECK("refused: the builder's folder given", ask(&FOLDERID_ProgramData, NULL, got) == S_OK && !wcscmp(got, L"D:\\Datos de programa"));
    CHECK("counted", hos_file_program_data_answered() == 1);
    CHECK("logged once, with Windows' error", said_n == 1 && strstr(last, "0x80070005") && strstr(last, "Datos de programa"));
    CHECK("again: given, not logged again", ask(&FOLDERID_ProgramData, NULL, got) == S_OK && said_n == 1);
    const HRESULT got_hr = ask(&FOLDERID_LocalAppData, NULL, got);
    CHECK("another known folder: Windows' answer kept",
          got_hr == local_hr && !wcscmp(got, local) && (FAILED(local_hr) || local[0]) && said_n == 1);
    CHECK("a token's: never answered", FAILED(ask(&FOLDERID_ProgramData, (HANDLE)(LONG_PTR)-4, got)) && !got[0]);
    const wchar_t *bad[] = {L"relative\\ProgramData", L"\\\\server\\share\\ProgramData", L"C:", L"C:\\Pro\tgramData", L"", NULL};
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
        SetEnvironmentVariableW(L"LONGSHOT_SANDBOX_PROGRAMDATA", bad[i]);
        char name[96];
        snprintf(name, sizeof name, "not a drive's whole path, or none (%zu): still refused", i);
        CHECK(name, ask(&FOLDERID_ProgramData, NULL, got) == E_ACCESSDENIED && !got[0]);
    }

    said_n = 0;
    HANDLE h = CreateFileW(L"C:\\nowhere\\own.txt", GENERIC_READ, 0, NULL, OPEN_EXISTING, 0, NULL);
    CHECK("the program's own refusal: refused, not said", h == INVALID_HANDLE_VALUE && said_n == 0);
    CHECK("an add-on's: refused", !addon_open(L"C:\\nowhere\\addon.ini"));
    CHECK("said, with the path and the DLL", said_n == 1 && strstr(last, "addon.ini") && strstr(last, "addon.dll") &&
                                             strstr(last, "an add-on's?"));
    CHECK("once a path", !addon_open(L"C:\\nowhere\\addon.ini") && said_n == 1);
    CHECK("another path said", !addon_open(L"C:\\nowhere\\other.ini") && said_n == 2);
    CHECK("Streamline's DLL beside the program: said", !plugin_open(L"C:\\nowhere\\plugin.ini") && said_n == 3 &&
                                                       strstr(last, "plugin.ini") && strstr(last, "sl.test.dll"));
    wchar_t win[MAX_PATH * 2];
    const UINT n = GetSystemWindowsDirectoryW(win, MAX_PATH);
    wcscpy(win + n, L"\\System32\\DriverStore\\FileRepository\\x\\nvdriver.dll");
    CHECK("a driver's in the Windows folder is usual", hos_file_refused_usual && hos_file_refused_usual(win));
    wcscpy(win + n, L"\\System32\\vulkan-1.dll");
    CHECK("the Vulkan loader's is not: it asks for the layers' files", hos_file_refused_usual && !hos_file_refused_usual(win));
    wcscpy(win + n, L"-mods\\x.dll");
    CHECK("one in a folder whose name only starts so is not", hos_file_refused_usual && !hos_file_refused_usual(win));
    CHECK("nor one in ProgramData", hos_file_refused_usual && !hos_file_refused_usual(L"C:\\ProgramData\\x\\x64.dll"));
    if (native) {
        wchar_t shell[1024];
        MultiByteToWideChar(CP_ACP, 0, argv[1], -1, shell, 1000);
        wcscat(shell, L"\\windows.storage.dll");
        HMODULE sm = LoadLibraryExW(shell, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
        Open shell_open = sm ? (Open)(void *)GetProcAddress(sm, "shell_open") : NULL;
        CHECK("the stand-in for Windows' shell loaded", shell_open != NULL);
        const int before = said_n;
        CHECK("the program's own through Windows' shell: not said", shell_open && !shell_open(L"C:\\nowhere\\Documents") && said_n == before);
        CHECK("an add-on's through Windows' shell: said as the add-on's", shell_open &&
              !addon_through_shell(shell_open, L"C:\\nowhere\\shell.ini") && said_n == before + 1 && strstr(last, "addon.dll"));
        static const char *const ways[4] = {"LoadLibraryW", "LoadLibraryExW", "LoadLibraryA", "LoadLibraryExA"};
        for (int i = 0; i < 4; i++) {   /* (a folder by a DLL's name: Windows answers ERROR_ACCESS_DENIED) */
            char a[1024], name[128];
            wchar_t w[1024];
            snprintf(a, sizeof a, "%s\\denied%d.dll", argv[1], i);
            MultiByteToWideChar(CP_ACP, 0, a, -1, w, 1024);
            const int b = said_n, e = addon_load(i, a, w);
            snprintf(name, sizeof name, "%s refused (error %d): said, with the path and the DLL", ways[i], e);
            CHECK(name, e == ERROR_ACCESS_DENIED && said_n == b + 1 && strstr(last, "refused loading") && strstr(last, "denied") &&
                            strstr(last, "addon.dll"));
        }
        const int b = said_n, e = addon_load(2, "not-there-at-all.dll", NULL);
        CHECK("a DLL that is not there is not said, its error kept", e == ERROR_MOD_NOT_FOUND && said_n == b);
    }
    for (int i = 0; i < 400; i++) {
        wchar_t many[64];
        swprintf(many, 64, L"C:\\nowhere\\many%d.ini", i);
        addon_open(many);
    }
    const int full = said_n;
    for (int i = 0; i < 50; i++) addon_open(L"C:\\nowhere\\many399.ini");
    CHECK("past 256 paths: none said again at every open", full <= 256 && said_n == full);
    printf("checks %d\n", checks);
    return failed;
}
