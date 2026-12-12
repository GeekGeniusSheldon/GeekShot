// A check whose cases each need a fresh process (the code under test reads its switches once, into statics): build it
// NO_DOCTEST and end it with LS_SELF_MAIN(run_case). `<exe> --case NAME` runs run_case(NAME) (its exit status the
// answer, what it prints its output); without --case doctest runs the TEST_CASEs, which ask run_self("NAME") for each.
// Set a case's environment with ScopedEnv around run_self: the child inherits it. doctest itself comes from
// ls_doctest_impl, which every NO_DOCTEST check links (support/doctest_impl.cpp), not from each check.
#pragma once
#include "check.h"

#include <cstdio>
#include <string>
#ifndef _WIN32
#include <sys/wait.h>
#endif

inline std::string& ls_self_exe() {
  static std::string exe;
  return exe;
}

struct SelfRun {
  int status = -1;
  std::string out;
};

inline SelfRun run_self(const std::string& name) {
  SelfRun r;
  const std::string cmd = "\"" + ls_self_exe() + "\" --case \"" + name + "\"";   // (a name may hold spaces or |)
#ifdef _WIN32
  // (cmd.exe /c strips the first and last quote of a line that starts with one: wrap the whole line in a pair more)
  FILE* p = _popen(("\"" + cmd + "\"").c_str(), "r");
#else
  // (exec: the shell becomes the check, so a crash is the check's signal, not a shell's exit 128+N, whatever sh is)
  FILE* p = popen(("exec " + cmd).c_str(), "r");
#endif
  if (!p) return r;
  char buf[4096];
  size_t n;
  while ((n = fread(buf, 1, sizeof buf, p)) > 0) r.out.append(buf, n);
#ifdef _WIN32
  r.status = _pclose(p);
#else
  const int st = pclose(p);
  r.status = WIFEXITED(st) ? WEXITSTATUS(st) : 128;
#endif
  return r;
}

#define LS_SELF_MAIN(run_case)                                                   \
  int main(int argc, char** argv) {                                              \
    if (argc >= 3 && std::string(argv[1]) == "--case") return run_case(argv[2]); \
    ls_self_exe() = argv[0];                                                     \
    doctest::Context ctx(argc, argv);                                            \
    return ctx.run();                                                            \
  }
