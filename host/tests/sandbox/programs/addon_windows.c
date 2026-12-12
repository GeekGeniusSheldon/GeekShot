/* tests/py/test_builder_integration.py: another's DLL, its calls through its own import table (which the layer patches):
   addon.dll (default), sl.test.dll (-DPLUGIN: Streamline's, beside the program), windows.storage.dll (-DSHELL: a stand-in
   for Windows' shell, which opens for whoever calls it). */
#include <windows.h>
static int open_it(const wchar_t *path) {
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    CloseHandle(h);
    return 1;
}
#if defined(PLUGIN)
__declspec(dllexport) int plugin_open(const wchar_t *path) { return open_it(path); }
#elif defined(SHELL)
__declspec(dllexport) int shell_open(const wchar_t *path) { return open_it(path); }
#else
typedef int (*Open)(const wchar_t *);
__declspec(dllexport) int addon_open(const wchar_t *path) { return open_it(path); }
__declspec(dllexport) int addon_through_shell(Open shell_open, const wchar_t *path) { return shell_open(path) + 0; }
__declspec(dllexport) int addon_load(int how, const char *a, const wchar_t *w) {
    HMODULE m = how == 0 ? LoadLibraryW(w) : how == 1 ? LoadLibraryExW(w, NULL, 0) : how == 2 ? LoadLibraryA(a) : LoadLibraryExA(a, NULL, 0);
    return m ? 0 : (int)GetLastError();
}
#endif
