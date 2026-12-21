// The controller speaker's routes read from the player's sound archives (host/audio_source.c, as it is, over the RomFS
// reader and zs.c with third_party/zstd): a RomFS folder made here (made-up names and sounds: Pack/ZsDic.pack.zs, a
// dictionary in a SARC, and Sound/Resource/*.bars.zs as zstd frames of raw blocks), one archive in the "game's memory",
// the archives read again when the routes change (#2725). Each mode a process of its own (the table is the process's).
#include "c_check.h"
#include "ls_paths.h"
#include <cstdarg>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
extern "C" {
#include "audio_source.h"
unsigned char test_guest[0x40000];
const char* hos_romfs_dir;
struct HosRomfsIndex* hos_romfs_index;
void hos_audio_source_load(void);
int hos_audio_source_of(uint64_t data, uint32_t* crc);
}
namespace fs = std::filesystem;
static const uint64_t GUEST = TEST_GUEST_BASE;
static char logged[4096];
static uint64_t mapped_from = GUEST, asked_most;
static int far_asks;   // (searches past where a first channel can start)
enum { R_VOICE = 1, R_RUN = 2, R_CALL = 3, R_FLUTE = 4, R_ALARM = 10 };
static uint64_t generation = 1;
static int moved;   // (the routes after a change: Npc_Fox's call goes to the run's route)
extern "C" {
void hos_log(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  const size_t at = strlen(logged);
  vsnprintf(logged + at, sizeof logged - at - 2, fmt, ap);
  va_end(ap);
  strcat(logged, "\n");
}
void hos_romfs_unreadable(uint64_t, uint64_t, unsigned long) {}
int hos_mem_region(uint64_t addr, uint64_t size) {
  if (size > asked_most) asked_most = size;
  if (size > 0x280) far_asks++;
  return addr >= mapped_from && addr + size <= GUEST + sizeof test_guest;
}
uint64_t game_pad_routes_generation(void) { return generation; }
int game_pad_route_wants(const char* a) {
  return !strcmp(a, "Npc_Fox") || !strncmp(a, "VO_", 3) || !strcmp(a, "Flute") || !strcmp(a, "Tree") || !strncmp(a, "Item_", 5);
}
int game_pad_route_of(const char* archive, const char* asset) {
  if (!strcmp(archive, "Npc_Fox")) return strstr(asset, "SE_Fox_Call") ? (moved ? R_RUN : R_CALL) : strstr(asset, "SE_Fox_") ? R_RUN : 0;
  if (!strncmp(archive, "VO_", 3)) return R_VOICE;
  if (!strcmp(archive, "Flute")) return R_FLUTE;
  if (!strcmp(archive, "Tree")) return strstr(asset, "SE_Alarm") ? R_ALARM : 0;
  return 0;
}
}

using Bytes = std::string;
template <class T> static void put(Bytes& b, size_t at, T v) {
  if (b.size() < at + sizeof v) b.resize(at + sizeof v);
  memcpy(&b[at], &v, sizeof v);
}
template <class T> static void add(Bytes& b, T v) { put(b, b.size(), v); }
static void pad(Bytes& b, size_t to) { b.resize((b.size() + to - 1) / to * to); }

// prefetch: each channel's +0x30 where its samples are in the whole wave (past this one), its +0x34 where they are here
static Bytes bwav(uint32_t crc, unsigned channels, bool prefetch, size_t each = 0x1c40) {
  const size_t first = (0x10 + channels * 0x4c + 0x3f) & ~size_t(0x3f);
  Bytes b = "BWAV";
  add<uint16_t>(b, 0xfeff), add<uint16_t>(b, 1), add(b, crc), add<uint16_t>(b, 1), add<uint16_t>(b, (uint16_t)channels);
  for (unsigned ch = 0; ch < channels; ch++) {
    const size_t info = 0x10 + ch * 0x4c, at = first + ch * each;
    put<uint16_t>(b, info, 1), put<uint32_t>(b, info + 4, 48000), put<uint32_t>(b, info + 8, 14336), put<uint32_t>(b, info + 12, 14336);
    put<uint32_t>(b, info + 0x30, (uint32_t)(prefetch ? at + ch * 0x8000 : at)), put<uint32_t>(b, info + 0x34, (uint32_t)at);
  }
  b.resize(first);
  for (size_t i = 0; i < channels * each; i++) b += (char)(i * 7);
  return b;
}
static Bytes amta(const std::string& name) {
  Bytes body(0x28, 0);
  body += name, body += '\0', pad(body, 4);
  Bytes b = "AMTA";
  add<uint16_t>(b, 0xfeff), add<uint16_t>(b, 5), add<uint32_t>(b, (uint32_t)(12 + body.size()));
  return b + body;
}
struct Asset { const char* name; uint32_t crc; unsigned channels; bool prefetch; size_t at; };
static Bytes bars(const std::vector<Asset>& assets) {
  const size_t n = assets.size();
  Bytes b = "BARS";
  add<uint32_t>(b, 0), add<uint16_t>(b, 0xfeff), add<uint16_t>(b, 0x102), add<uint32_t>(b, (uint32_t)n);
  b.resize(b.size() + 12 * n);
  std::vector<uint32_t> metas;
  for (auto& a : assets) metas.push_back((uint32_t)b.size()), b += amta(a.name);
  for (size_t i = 0; i < n; i++) {
    uint32_t wave = 0xffffffff;
    if (assets[i].channels) {
      if (assets[i].at) b.resize(assets[i].at);
      else pad(b, 0x40);
      wave = (uint32_t)b.size();
      b += bwav(assets[i].crc, assets[i].channels, assets[i].prefetch);
    }
    put(b, 0x10 + 4 * n + 8 * i, metas[i]), put(b, 0x14 + 4 * n + 8 * i, wave);
  }
  put<uint32_t>(b, 4, (uint32_t)b.size());
  return b;
}
static Bytes sarc(const std::vector<std::pair<std::string, Bytes>>& files) {
  Bytes nodes, names, data;
  for (auto& [name, content] : files) {
    add<uint32_t>(nodes, 0), add<uint32_t>(nodes, 0x01000000 | (uint32_t)(names.size() / 4));
    add<uint32_t>(nodes, (uint32_t)data.size()), add<uint32_t>(nodes, (uint32_t)(data.size() + content.size()));
    names += name, names += '\0', pad(names, 4);
    data += content, pad(data, 4);
  }
  const uint32_t head = (uint32_t)(0x14 + 0x0c + nodes.size() + 8 + names.size());
  Bytes b = "SARC";
  add<uint16_t>(b, 0x14), add<uint16_t>(b, 0xfeff), add<uint32_t>(b, head + (uint32_t)data.size()), add(b, head), add<uint32_t>(b, 0x100);
  b += "SFAT", add<uint16_t>(b, 0x0c), add<uint16_t>(b, (uint16_t)files.size()), add<uint32_t>(b, 0x65), b += nodes;
  b += "SFNT", add<uint16_t>(b, 8), add<uint16_t>(b, 0);
  return b + names + data;
}
// A Zstandard frame (RFC 8878) of raw blocks: single segment, its size in the header, no dictionary id, no checksum
static Bytes zstd_frame(const Bytes& content) {
  Bytes b;
  add<uint32_t>(b, 0xFD2FB528), add<uint8_t>(b, (2 << 6) | (1 << 5)), add<uint32_t>(b, (uint32_t)content.size());
  const size_t step = 128 * 1024;
  for (size_t at = 0; at < std::max(content.size(), size_t(1)); at += step) {
    const Bytes part = content.substr(at, step);
    const uint32_t head = (at + step >= content.size()) | (uint32_t)(part.size() << 3);
    b.append((const char*)&head, 3) += part;
  }
  return b;
}
static void save(const fs::path& p, const Bytes& b) { std::ofstream(p, std::ios::binary) << b; }

static Bytes navi() {
  return bars({{"SE_Fox_Call", 0xb2db631e, 1, false, 0x200}, {"SE_Fox_Run", 0x7da57872, 2, false, 0x2000},
               {"SE_Dm_Fox_Bed_02", 0xa4a6a6ef, 1, false, 0x6000}, {"SE_Fox_Emote00", 0x62e5b743, 0, false, 0},
               {"SE_Fox_Emote01", 0x5eed2725, 2, true, 0x8000}});
}
// (a folder name outside ASCII, made as Unicode: a narrow path is the system's code page on Windows, not UTF-8)
static fs::path romfs_made(const fs::path& tmp) {
  const fs::path romfs = tmp / u8"romfs_雪";
  fs::create_directories(romfs / "Pack"), fs::create_directories(romfs / "Sound/Resource");
  const Bytes n = navi();
  Bytes samples;
  for (int k = 0; k < 4; k++) samples += n;
  save(romfs / "Pack/ZsDic.pack.zs", zstd_frame(sarc({{"pack.zsdic", "other"}, {"zs.zsdic", samples.substr(0, 0x4000)}})));
  const std::pair<const char*, Bytes> archives[] = {
      {"Npc_Fox", n},
      {"VO_en_Fox", bars({{"VO_en_Fox_Hey01", 0x0c6a85b0, 1, false, 0}})},
      {"Flute", bars({{"Flute_G", 0xa96bbafa, 1, false, 0}, {"PlayNote", 0x0211f355, 3, false, 0}})},
      {"Tree_Old", bars({{"SE_TreeRustle02", 0xa03bfd8c, 1, false, 0}})},
      {"Tree", bars({{"SE_TreeRustle03", 0xa03bfd8d, 1, false, 0}, {"SE_Alarm", 0x5eed1e55, 1, false, 0}})}};
  for (auto& [name, content] : archives) save(romfs / "Sound/Resource" / (std::string(name) + ".bars.zs"), zstd_frame(content));
  save(romfs / "Sound/Resource/Item_Broken.bars.zs", zstd_frame("not an archive at all"));
  save(romfs / "Sound/Resource/Item_Notes.txt", "x");
  return romfs;
}

#ifdef _WIN32
// (kernel32's and shell32's, declared here: windows.h's names would clash with the stand-ins above)
extern "C" __declspec(dllimport) const wchar_t* __stdcall GetCommandLineW(void);
extern "C" __declspec(dllimport) wchar_t** __stdcall CommandLineToArgvW(const wchar_t*, int*);
extern "C" __declspec(dllimport) void* __stdcall LocalFree(void*);
extern "C" __declspec(dllimport) unsigned long __stdcall GetModuleFileNameW(void*, wchar_t*, unsigned long);
// (this program's own path, whole: the buffer grown while the name fills it, as a cut name would; empty when it cannot
// be read)
static std::wstring self_path() {
  for (unsigned long size = 260; size <= 32768; size *= 2) {
    std::wstring w(size, L'\0');
    const unsigned long n = GetModuleFileNameW(nullptr, w.data(), size);
    if (!n) return L"";
    if (n < size) return w.substr(0, n);
  }
  return L"";
}
#endif
// (argument i as UTF-8, as the game is given its folder: on Windows from the wide command line, which holds any name;
// a narrow argv is the system's code page there)
static std::string utf8_arg(char** argv, int i) {
#ifdef _WIN32
  int n = 0;
  wchar_t** w = CommandLineToArgvW(GetCommandLineW(), &n);
  const std::u8string u = i < n ? fs::path(w[i]).u8string() : std::u8string();
  LocalFree(w);
  return std::string(u.begin(), u.end());
#else
  return argv[i];
#endif
}

static int run(const std::string& mode, const std::string& romfs) {
  hos_romfs_dir = romfs.c_str();
  const Bytes n = navi();   // (the archive as the game holds it, at 0x10040 of its memory)
  memcpy(test_guest + 0x10040, n.data(), n.size());
  const uint64_t b = GUEST + 0x10040;
  uint32_t crc = 0;
  CHECK(hos_audio_source_of(b + 0x200 + 0x80, &crc) == -1);   // (before the archives are read: nothing routed)
  hos_audio_source_load();
  fputs(logged, stdout);
  if (mode == "none") {   // (no archives: no routes, said once)
    CHECK(strstr(logged, "audio: 0 sounds routed from 0 archives (none)"));
    CHECK(strstr(logged, "audio: 0 routes with sounds, 0 of 0 sound archives read"));
    CHECK(hos_audio_source_of(b + 0x200 + 0x80, &crc) == AUDIO_SOURCE_NONE);
    return LS_DONE();
  }
  CHECK(strstr(logged, "audio: 7 sounds routed from 4 archives (route 1: 1, route 2: 2, route 3: 1, route 4: 2, route 10: 1)"));
  CHECK(strstr(logged, "audio: 5 routes with sounds, 4 of 5 sound archives read"));
  CHECK(strstr(logged, "Item_Broken.bars.zs is not read as a sound archive"));
  CHECK(!strstr(logged, "Tree_Old"));   // (an archive no route wants is not opened)
  CHECK(hos_audio_source_of(GUEST + 0x30000, &crc) == -1);   // (a streamed sound's buffer: searched far once)
  asked_most = 0;
  CHECK(hos_audio_source_of(GUEST + 0x30000, &crc) == -1);
  CHECK(asked_most <= 0x280);   // (come round again: only where a first channel can start)
  const uint64_t call = b + 0x200 + 0x80, run2 = b + 0x2000 + 0xc0, run2b = run2 + 0x1c40;
  far_asks = 0;   // (a mono sound played again and again: right behind its header, never searched far)
  for (int i = 0; i < 100; i++) CHECK((hos_audio_source_of(call, &crc) == R_CALL && crc == 0xb2db631e));
  CHECK(far_asks == 0);
  // (a stereo prefetch wave: its first channel, then its second by the address the first's header gave; #2725)
  const uint64_t pre = b + 0x8000 + 0xc0;
  CHECK((hos_audio_source_of(pre, &crc) == R_RUN && crc == 0x5eed2725));
  CHECK((hos_audio_source_of(pre + 0x1c40, &crc) == R_RUN && crc == 0x5eed2725));
  CHECK(far_asks == 0);
  // (a later channel queued before its first: searched far once, then by its address)
  for (int i = 0; i < 10; i++) CHECK((hos_audio_source_of(run2b, &crc) == R_RUN && crc == 0x7da57872));
  CHECK(far_asks == 1);
  CHECK(hos_audio_source_of(run2, &crc) == R_RUN);
  CHECK(far_asks == 1);
  for (int round = 0; round < 100; round++)   // (a streamed ring: each place searched far once)
    for (int i = 0; i < 8; i++) CHECK(hos_audio_source_of(GUEST + 0x30000 + i * 0x1000, &crc) == -1);
  CHECK(far_asks == 1 + 7);
  for (int i = 0; i < 2048; i++) (void)hos_audio_source_of(GUEST + 0x28000 + (uint64_t)i * 0x40, &crc);   // (kept pushed out)
  const int evicted = far_asks;
  for (int i = 0; i < 10; i++) CHECK(hos_audio_source_of(run2b, &crc) == R_RUN);
  CHECK(far_asks <= evicted + 1);
  CHECK((hos_audio_source_of(b + 0x6000 + 0x80, &crc) == AUDIO_SOURCE_NONE && crc == 0xa4a6a6ef));   // (found, not routed)
  CHECK(hos_audio_source_of(call + 0x40, &crc) == -1);   // (the middle of a sound)
  CHECK(hos_audio_source_of(0, &crc) == -1);
  CHECK(hos_audio_source_of(GUEST + 0x40, &crc) == -1);   // (too near the memory's start for a header)
  mapped_from = b + 0x200;
  CHECK(hos_audio_source_of(call, &crc) == R_CALL);   // (mapped from the header on)
  mapped_from = b + 0x200 + 0x40;
  CHECK(hos_audio_source_of(call, &crc) == -1);   // (the header not mapped: not read)
  mapped_from = GUEST;
  moved = 1, generation++, logged[0] = 0;   // (the routes changed: read again)
  hos_audio_source_load();
  CHECK(strstr(logged, "audio: 7 sounds routed from 4 archives (route 1: 1, route 2: 3, route 4: 2, route 10: 1)"));
  CHECK((hos_audio_source_of(call, &crc) == R_RUN && crc == 0xb2db631e));
  return LS_DONE();
}

int main(int argc, char** argv) {
  if (argc == 3) return run(argv[1], utf8_arg(argv, 2));
  // (the build folder from the environment, ls_paths.h's LS_BUILD; on Windows read wide, as the environment holds it: a
  // narrow getenv is the system's code page there)
  (void)LS_BUILD;   // (it stops the check when the variable is not set)
#ifdef _WIN32
  const fs::path tmp = fs::path(_wgetenv(L"LS_BUILD")) / "tmp" / "audio_source_load";
#else
  const fs::path tmp = fs::path(LS_BUILD) / "tmp" / "audio_source_load";
#endif
  fs::remove_all(tmp);
  fs::create_directories(tmp / "empty");
  const fs::path romfs = romfs_made(tmp);
  int bad = 0;
#ifdef _WIN32
  const std::wstring self = self_path();
  if (self.empty()) {
    fprintf(stderr, "FAIL: this program's own path cannot be read (GetModuleFileNameW)\n");
    return 1;
  }
#endif
  for (auto& [mode, dir] : {std::pair<std::string, fs::path>{"none", tmp / "empty"}, {"full", romfs}}) {
#ifdef _WIN32
    // (a wide line, the folder's whole path in it: cmd /c drops the first and the last quote of a line holding more
    // than two, so the line has a pair more)
    const std::wstring line = L"\"\"" + self + L"\" " + fs::path(mode).wstring() + L" \"" + dir.wstring() + L"\"\"";
    bad |= _wsystem(line.c_str()) != 0;
#else
    bad |= std::system(("\"" + std::string(argv[0]) + "\" " + mode + " \"" + dir.string() + "\"").c_str()) != 0;
#endif
  }
  if (!bad) fs::remove_all(tmp);
  return bad;
}
