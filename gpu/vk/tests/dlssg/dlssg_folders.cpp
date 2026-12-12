// Streamline is not loaded where its plugins cannot resolve the folders they resolve while loading (#3109): each asks
// Microsoft's std::filesystem::weakly_canonical of its own folder and NVIDIA's models folder, and Windows refusing the open
// or the final path throws inside the half-loaded plugin. vk_dlssg.cpp's folder_resolves makes the same calls first: run
// here on a made-up tree with Windows stand-ins, and dlssg_load's lines from that check to the load.
#include "std_all.h"
#include <cwchar>
#include <filesystem>
#include "check.h"
using DWORD = unsigned long;
using HANDLE = void*;
#define INVALID_HANDLE_VALUE ((HANDLE)(long long)-1)
constexpr DWORD FILE_READ_ATTRIBUTES = 0x80, FILE_SHARE_READ = 1, FILE_SHARE_WRITE = 2, FILE_SHARE_DELETE = 4,
                OPEN_EXISTING = 3, FILE_FLAG_BACKUP_SEMANTICS = 0x02000000, VOLUME_NAME_DOS = 0, VOLUME_NAME_NT = 2;
constexpr DWORD ERROR_FILE_NOT_FOUND = 2, ERROR_PATH_NOT_FOUND = 3, ERROR_ACCESS_DENIED = 5, ERROR_BAD_NETPATH = 53,
                ERROR_NETNAME_DELETED = 64, ERROR_INVALID_NAME = 123, ERROR_BAD_PATHNAME = 161, ERROR_DIRECTORY = 267;
struct CREATEFILE2_EXTENDED_PARAMETERS { DWORD dwSize, dwFileAttributes, dwFileFlags; };

// (a made-up tree: what each path answers; a path not named resolves)
struct Answer { DWORD open = 0, dos = 0, nt = 0; };
static std::map<std::wstring, Answer> tree;
static std::vector<std::wstring> asked;
static std::vector<Answer> handles;
static DWORD last_error;
static int opened, closed;
static bool as_the_library = true;
static std::string said;
DWORD GetLastError() { return last_error; }
HANDLE CreateFile2(const wchar_t* p, DWORD access, DWORD share, DWORD disposition, CREATEFILE2_EXTENDED_PARAMETERS* x) {
    as_the_library = as_the_library && access == FILE_READ_ATTRIBUTES && share == 7 && disposition == OPEN_EXISTING && x &&
                     x->dwSize == sizeof *x && x->dwFileFlags == FILE_FLAG_BACKUP_SEMANTICS;
    asked.push_back(p);
    const Answer a = tree.count(p) ? tree[p] : Answer{};
    if (a.open) return last_error = a.open, INVALID_HANDLE_VALUE;
    opened++;
    handles.push_back(a);
    return (HANDLE)(long long)handles.size();
}
DWORD GetFinalPathNameByHandleW(HANDLE h, wchar_t* out, DWORD cap, DWORD kind) {
    const Answer a = handles[(size_t)(long long)h - 1];
    const DWORD e = kind == VOLUME_NAME_NT ? a.nt : a.dos;
    if (e) return last_error = e, 0;
    if (cap) out[0] = L'x';
    return 1;
}
int CloseHandle(HANDLE) { return closed++, 1; }
constexpr unsigned CP_UTF8 = 65001;
// (ASCII only; as Windows: no room asks for the length, too little room fails)
int WideCharToMultiByte(unsigned, DWORD, const wchar_t* w, int, char* out, int cap, const char*, int*) {
    const int n = (int)wcslen(w) + 1;
    if (!cap) return n;
    if (cap < n) return 0;
    for (int i = 0; i < n; i++) out[i] = (char)w[i];
    return n;
}
void logf(const char* fmt, ...) {
    char b[8192];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    said += b;
    said += '\n';
}
#include "cut/dlssg_folder_check.inc"

// (the tree's paths as the check builds them: std::filesystem joins with Windows' own separator there)
template <class S> static S native(S s) {
    for (auto& c : s)
        if (c == '/') c = (typename S::value_type)std::filesystem::path::preferred_separator;
    return s;
}
static void run(const char* name, const std::wstring& folder, const std::map<std::wstring, Answer>& answers, bool want,
                const std::string& log, size_t calls) {
    tree.clear(), asked.clear(), handles.clear(), said.clear(), opened = closed = 0;
    for (const auto& [path, answer] : answers) tree[native(path)] = answer;
    const std::string in_log = native(log);
    const bool got = folder_resolves(native(folder).c_str());
    const bool log_ok = in_log.empty() ? said.empty() : said.find(in_log) != std::string::npos;
    CAPTURE(name);
    CAPTURE(said);
    CHECK(got == want);
    CHECK(log_ok);
    CHECK(opened == closed);
    CHECK(as_the_library);
    CHECK(asked.size() == calls);
}
TEST_CASE("folder_resolves answers as the plugins' std::filesystem::weakly_canonical would") {
    const std::wstring f = L"/data/nvidia/models";
    const Answer gone{ERROR_FILE_NOT_FOUND}, denied{ERROR_ACCESS_DENIED};
    run("resolves", f, {}, true, "", 1);
    run("the open refused", f, {{f, denied}}, false, "cannot be opened (CreateFile2, error 5): /data/nvidia/models", 1);
    run("the final path refused", f, {{f, {0, 5, 0}}}, false,
        "(GetFinalPathNameByHandleW, error 5; its NT form: 0): /data/nvidia/models", 1);
    run("both forms refused", f, {{f, {0, 5, 5}}}, false, "its NT form: 5", 1);
    // (no DOS name: the library asks for the NT one instead)
    run("no DOS name", f, {{f, {0, ERROR_PATH_NOT_FOUND, 0}}}, true, "", 1);
    run("no DOS name, the NT one refused", f, {{f, {0, ERROR_PATH_NOT_FOUND, 5}}}, false, "error 5", 1);
    // (not there: its parents from the top, up to the first that is not there)
    run("not there", f, {{f, gone}}, true, "", 4);
    run("no parent there", f, {{f, gone}, {L"/data", gone}}, true, "", 2);
    run("not there, a parent's open refused", f, {{f, gone}, {L"/data/nvidia", denied}}, false,
        "(CreateFile2, error 5): /data/nvidia\n", 3);
    run("not there, a parent's final path refused", f, {{f, gone}, {L"/data", {0, 5, 0}}}, false,
        "its NT form: 0): /data\n", 2);
    const std::wstring deep = L"/" + std::wstring(4000, L'a');
    run("a long name said whole", deep, {{deep, denied}}, false, "/" + std::string(4000, 'a') + "\n", 1);
}
namespace load_side {   // (dlssg_load's lines, over stand-ins of their own)
static int loads;
static std::vector<std::wstring> asked;
static std::wstring refused;
void* LoadLibraryW(const wchar_t*) { return loads++, (void*)1; }
#define _wgetenv fake_wgetenv   // (Windows' own headers declare _wgetenv)
const wchar_t* _wgetenv(const wchar_t*) { return L"C:\\ProgramData"; }
bool folder_resolves(const wchar_t* f) { return asked.push_back(f), refused != f; }
void logf(const char*, ...) {}
struct State { std::wstring dir = L"G:\\game\\"; void* module = nullptr; };
static void* load() {
    State s;
    const std::wstring path = s.dir + L"sl.interposer.dll";
    #include "cut/dlssg_folder_load.inc"
    return s.module;
}
}  // namespace load_side

TEST_CASE("dlssg_load loads sl.interposer.dll only where both folders resolve") {
    namespace ls = load_side;
    const std::wstring models = L"C:\\ProgramData\\NVIDIA\\NGX\\models";
    const auto run = [&](const char* name, const std::wstring& no, bool want, size_t calls) {
        CAPTURE(name);
        ls::loads = 0, ls::asked.clear(), ls::refused = no;
        const bool got = ls::load() != nullptr;
        CHECK(got == want);
        CHECK(ls::loads == (want ? 1 : 0));
        CHECK(ls::asked.size() == calls);
    };
    run("both resolve", L"", true, 2);
    CHECK_MESSAGE((ls::asked == std::vector<std::wstring>{L"G:\\game\\", models}), "other folders asked");
    run("the plugins' folder refused", L"G:\\game\\", false, 1);
    run("the models folder refused", models, false, 2);
}
