// run_self for many cases at once: each case a process of its own with its own environment ("NAME=value" set,
// "NAME" unset), up to 16 at a time, so a check of many slow cases takes about as long as its slowest.
#pragma once
#include "self_run.h"

#include <atomic>
#include <functional>
#include <future>
#include <vector>

struct SelfCase {
  std::string name;
  std::vector<std::string> env;
  bool stderr_too = true;   // (false: its stderr left out of out, as run_self does)
};

#ifdef _WIN32
int ls_run_env(const std::string& cmd, const std::vector<std::string>& env, bool stderr_too, std::string& out);   // (support/self_run_windows.cpp)
#endif

inline SelfRun run_self_env(const SelfCase& c) {
#ifdef _WIN32
  // (its own environment block, made from this process's: the cases run side by side, so none sets a variable here)
  SelfRun r;
  r.status = ls_run_env("\"" + ls_self_exe() + "\" --case \"" + c.name + "\"", c.env, c.stderr_too, r.out);
  return r;
#else
  std::string cmd = "exec env";   // (exec: a crash is the check's signal, whatever sh is)
  for (const auto& e : c.env)   // (env takes its -u options before the values it sets)
    if (e.find('=') == std::string::npos) cmd += " -u '" + e + "'";
  for (const auto& e : c.env)
    if (e.find('=') != std::string::npos) cmd += " '" + e + "'";
  cmd += " \"" + ls_self_exe() + "\" --case \"" + c.name + "\"" + (c.stderr_too ? " 2>&1" : "");
  SelfRun r;
  FILE* p = popen(cmd.c_str(), "r");
  if (!p) return r;
  char buf[4096];
  size_t n;
  while ((n = fread(buf, 1, sizeof buf, p)) > 0) r.out.append(buf, n);
  const int st = pclose(p);
  r.status = WIFEXITED(st) ? WEXITSTATUS(st) : 128;
  return r;
#endif
}

inline std::vector<SelfRun> run_self_all(const std::vector<SelfCase>& cases) {
  // (16 at a time, each worker taking the next case as its last ends: one slow case holds up no batch behind it)
  std::vector<SelfRun> out(cases.size());
  std::atomic<size_t> next{0};
  std::vector<std::future<void>> workers;
  for (size_t w = 0; w < 16 && w < cases.size(); w++)
    workers.push_back(std::async(std::launch::async, [&] {
      for (size_t i; (i = next++) < cases.size();) out[i] = run_self_env(cases[i]);
    }));
  for (auto& w : workers) w.get();
  return out;
}
