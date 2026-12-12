// ScopedEnv's empty value on Windows (check.h): the C runtime's _putenv_s removes a variable given "", so the process's
// own block is set to "" here and the programs a check starts (run_self) see it set and empty. Its own file, in the
// doctest libraries: a check that stands in for a Win32 call of the same name still compiles.
#ifdef _WIN32
#include <windows.h>

void ls_env_set_empty(const char* name) { SetEnvironmentVariableA(name, ""); }
#endif
