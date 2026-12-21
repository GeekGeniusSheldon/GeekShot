// A read of the game's file that the system refuses (issue 4227): host/romfs_index.c hands on its place and the system's own
// error, for a real refused read on either system, and nothing for a read past the end; host/nn_fs.c says whose fault it is.
#include "check.h"
#include "doctest.h"
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
extern "C" {
#include "romfs_index.h"
size_t hos_zs_frame(void*, size_t, const void*, size_t) { return 0; }
}
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <cerrno>
#endif
#include "cut/fs_fault.inc"

struct Refused {
  uint64_t at, n;
  unsigned long error;
};
static std::vector<Refused> refused;
extern "C" void hos_romfs_unreadable(uint64_t at, uint64_t n, unsigned long error) { refused.push_back({at, n, error}); }

TEST_CASE("a refused read is told with its place and the system's error; the end of the file is not one") {
  TempDir dir;
  const std::string path = dir / "game.nup";
  FILE* made = std::fopen(path.c_str(), "wb");
  REQUIRE(made);
  std::fwrite(std::vector<char>(4096, 'x').data(), 1, 4096, made);
  std::fclose(made);
  char buf[64];
  const RomfsFile f = romfs_os_open(path.c_str());
  REQUIRE(f != ROMFS_NO_FILE);
  refused.clear();
  CHECK(romfs_game_read(f, 4090, buf, 64) == 6);
  CHECK(romfs_game_read(f, 5000, buf, 64) == 0);
  CHECK(refused.empty());
#ifdef _WIN32
  // (another program's lock on part of the file: the read of that part alone is refused)
  const HANDLE other = CreateFileA(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
  REQUIRE(other != INVALID_HANDLE_VALUE);
  OVERLAPPED at = {};
  at.Offset = 1024;
  REQUIRE(LockFileEx(other, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 16, 0, &at));
  CHECK(romfs_game_read(f, 0, buf, 64) == 64);
  CHECK(refused.empty());
  CHECK(romfs_os_read(f, 1000, buf, 64) == -1);   // (the index's own reads: the start says what is wrong itself)
  CHECK(refused.empty());
  CHECK(romfs_game_read(f, 1000, buf, 64) == -1);
  REQUIRE(refused.size() == 1);
  CHECK(refused[0].error == ERROR_LOCK_VIOLATION);
  CloseHandle(other);
#else
  // (a folder opens, and no byte of it can be read)
  const RomfsFile folder = romfs_os_open(dir.path.string().c_str());
  REQUIRE(folder != ROMFS_NO_FILE);
  CHECK(romfs_os_read(folder, 1000, buf, 64) == -1);   // (the index's own reads: the start says what is wrong itself)
  CHECK(refused.empty());
  CHECK(romfs_game_read(folder, 1000, buf, 64) == -1);
  REQUIRE(refused.size() == 1);
  CHECK(refused[0].error == EISDIR);
  romfs_os_close(folder);
#endif
  CHECK(refused[0].at == 1000);
  CHECK(refused[0].n == 64);
  romfs_os_close(f);
}

TEST_CASE("whose fault a refused read is, by the system's error; one not known here is still told") {
  auto fault = [](int windows, unsigned long error) {
    int whose = -1;
    CHECK(std::strlen(game_file_fault(windows, error, &whose)) > 0);
    return whose;
  };
  for (unsigned long e : {23, 27, 30, 31, 121, 483, 1117, 1392}) CHECK(fault(1, e) == FAULT_DRIVE);
  for (unsigned long e : {21, 433, 1006, 1167}) CHECK(fault(1, e) == FAULT_AWAY);
  for (unsigned long e : {32, 33}) CHECK(fault(1, e) == FAULT_LOCKED);
  for (unsigned long e : {6, 8, 14, 87, 995, 998, 1450, 1453, 1455, 1816}) CHECK(fault(1, e) == FAULT_OURS);
  for (unsigned long e : {5, 59, 64, 225, 1393, 99999}) CHECK(fault(1, e) == FAULT_OTHER);
  CHECK(fault(0, 5) == FAULT_DRIVE);   // (EIO)
  for (unsigned long e : {6, 19}) CHECK(fault(0, e) == FAULT_AWAY);
  for (unsigned long e : {4, 9, 12, 14, 22}) CHECK(fault(0, e) == FAULT_OURS);
  for (unsigned long e : {21, 23, 32, 110, 116, 117}) CHECK(fault(0, e) == FAULT_OTHER);
  CHECK(fault(0, ROMFS_DAMAGED) == FAULT_DAMAGED);
#ifdef _WIN32
  CHECK(fault(1, ROMFS_NO_MEMORY) == FAULT_OURS);
#else
  CHECK(fault(0, ROMFS_NO_MEMORY) == FAULT_OURS);
#endif
  CHECK(fault(1, ROMFS_DAMAGED) == FAULT_DAMAGED);
}

TEST_CASE("the player is told what to do about that kind of failure, whole") {
  auto text = [](unsigned long error) {
    char out[768];   // (the notice's own size: told_text)
    game_file_text(out, sizeof out, 1, error);
    CHECK(out[std::strlen(out) - 1] == '.');   // (not cut short)
    return std::string(out);
  };
  auto says = [](const std::string& t, const char* what) { return t.find(what) != std::string::npos; };
  CHECK(says(text(23), "a read failed its data check (error 23)"));
  CHECK(says(text(23), "check that the drive that holds the game file is connected"));   // (an I/O error may be a drive unplugged)
  CHECK(says(text(23), "copy the game file to another drive"));
  CHECK_FALSE(says(text(23), "is damaged"));
  CHECK(says(text(23), "back up your saves"));
  CHECK(says(text(1167), "Reconnect the drive"));
  CHECK_FALSE(says(text(1167), "damaged"));
  CHECK(says(text(33), "antivirus"));
  CHECK_FALSE(says(text(33), "Reconnect"));
  CHECK(says(text(ROMFS_DAMAGED), "Dump the game again"));
  CHECK_FALSE(says(text(ROMFS_DAMAGED), "error"));
  CHECK(says(text(59), "Close any program that may be using the file"));
}
