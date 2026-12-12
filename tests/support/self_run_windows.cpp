// self_run_all.h's run_self_env on Windows: one case's process started with its own environment block (its "NAME=value"
// set, its "NAME" taken out), the others' cases running beside it in the same process, so no variable of this process is
// changed. The block is this process's own in UTF-16, as Windows keeps it (an inherited value no code page holds stays
// as it is), with the case's values added. Its stdout read through a pipe of its own (stderr too, or left as this
// process's), "\r\n" read as "\n" as _popen's text mode reads it; its exit status the case's. A Win32 call that fails
// ends the launch, its error in the output and -1 the status. Its own file, in the doctest libraries: windows.h stays out
// of the checks.
#ifdef _WIN32
#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cwchar>
#include <string>
#include <vector>

// (the case's values, the program's path and the command line are narrow strings in the code page, as argv and a narrow
// std::filesystem path give them)
static std::wstring wide(const std::string& s) {
  if (s.empty()) return L"";
  const int n = MultiByteToWideChar(CP_ACP, 0, s.data(), (int)s.size(), nullptr, 0);
  std::wstring w(n, L'\0');
  MultiByteToWideChar(CP_ACP, 0, s.data(), (int)s.size(), w.data(), n);
  return w;
}

static std::wstring env_name(const std::wstring& e) {
  return e.substr(0, e.find(L'=', 1));   // (from 1: Windows' own "=C:=C:\..." entries)
}

static bool same_name(const std::wstring& a, const std::wstring& b) { return _wcsicmp(a.c_str(), b.c_str()) == 0; }

static std::wstring env_block(const std::vector<std::string>& env) {
  std::vector<std::wstring> named, vars;
  for (const auto& c : env) named.push_back(env_name(wide(c)));
  if (wchar_t* block = GetEnvironmentStringsW()) {
    for (const wchar_t* p = block; *p; p += std::wcslen(p) + 1) {
      const std::wstring e = p;
      if (std::none_of(named.begin(), named.end(), [&](const std::wstring& n) { return same_name(n, env_name(e)); }))
        vars.push_back(e);
    }
    FreeEnvironmentStringsW(block);
  }
  for (const auto& c : env)
    if (c.find('=') != std::string::npos) vars.push_back(wide(c));
  std::sort(vars.begin(), vars.end(), [](const std::wstring& a, const std::wstring& b) {   // (sorted by name, as Windows keeps it)
    return _wcsicmp(env_name(a).c_str(), env_name(b).c_str()) < 0;
  });
  std::wstring out;
  for (const auto& v : vars) out += v + L'\0';
  return out + L'\0';
}

static int failed(std::string& out, const char* call) {
  char line[160];
  std::snprintf(line, sizeof line, "run_self_env: %s failed (Win32 error %lu)\n", call, (unsigned long)GetLastError());
  out += line;
  return -1;
}

int ls_run_env(const std::string& cmd, const std::vector<std::string>& env, bool stderr_too, std::string& out) {
  SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
  HANDLE rd = nullptr, wr = nullptr;
  if (!CreatePipe(&rd, &wr, &sa, 0)) return failed(out, "CreatePipe");
  if (!SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0)) {
    const int r = failed(out, "SetHandleInformation");
    CloseHandle(rd), CloseHandle(wr);
    return r;
  }
  HANDLE err = wr;   // (stderr left out: the child gets a copy of this process's, or none when this one has none)
  if (!stderr_too) {
    const HANDLE own = GetStdHandle(STD_ERROR_HANDLE);
    err = nullptr;
    if (own && own != INVALID_HANDLE_VALUE &&
        !DuplicateHandle(GetCurrentProcess(), own, GetCurrentProcess(), &err, 0, TRUE, DUPLICATE_SAME_ACCESS)) {
      const int r = failed(out, "DuplicateHandle (stderr)");
      CloseHandle(rd), CloseHandle(wr);
      return r;
    }
  }
  auto close_ours = [&] {
    CloseHandle(wr);
    if (err && err != wr) CloseHandle(err);
  };
  // (the child inherits only its own handles: the cases are started from several threads at once, and a pipe's write
  // end inherited by another case's process would hold that pipe open until that process ends)
  HANDLE handles[2] = {wr, err};
  const DWORD count = err && err != wr ? 2 : 1;
  SIZE_T size = 0;
  InitializeProcThreadAttributeList(nullptr, 1, 0, &size);   // (fails by design: it says the size)
  std::vector<char> attrs(size);
  auto* list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attrs.data());
  if (!size || !InitializeProcThreadAttributeList(list, 1, 0, &size)) {
    const int r = failed(out, "InitializeProcThreadAttributeList");
    close_ours(), CloseHandle(rd);
    return r;
  }
  if (!UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles, count * sizeof(HANDLE), nullptr,
                                 nullptr)) {
    const int r = failed(out, "UpdateProcThreadAttribute (the handle list)");
    DeleteProcThreadAttributeList(list), close_ours(), CloseHandle(rd);
    return r;
  }
  STARTUPINFOEXW si{};
  si.StartupInfo.cb = sizeof si;
  si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
  si.StartupInfo.hStdOutput = wr;
  si.StartupInfo.hStdError = err;
  si.lpAttributeList = list;
  std::wstring line = wide(cmd), block = env_block(env);
  PROCESS_INFORMATION pi{};
  const BOOL made = CreateProcessW(nullptr, line.data(), nullptr, nullptr, TRUE,
                                   EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT, block.data(), nullptr,
                                   &si.StartupInfo, &pi);
  const int made_error = made ? 0 : failed(out, "CreateProcessW");
  DeleteProcThreadAttributeList(list);
  close_ours();
  if (!made) {
    CloseHandle(rd);
    return made_error;
  }
  CloseHandle(pi.hThread);
  char buf[4096];
  DWORD n;
  while (ReadFile(rd, buf, sizeof buf, &n, nullptr) && n) out.append(buf, n);
  CloseHandle(rd);
  WaitForSingleObject(pi.hProcess, INFINITE);
  DWORD code = (DWORD)-1;
  GetExitCodeProcess(pi.hProcess, &code);
  CloseHandle(pi.hProcess);
  std::string text;   // ("\r\n" as "\n", as _popen's "r" reads it)
  for (size_t i = 0; i < out.size(); i++)
    if (!(out[i] == '\r' && i + 1 < out.size() && out[i + 1] == '\n')) text += out[i];
  out = text;
  return (int)code;
}
#endif
