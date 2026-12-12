// dlssg_fatal_end's stand-in for Streamline's DLSS-G plugin: its detach at the process's end is the teardown that crashed.
#include <windows.h>
BOOL WINAPI DllMain(HINSTANCE, DWORD why, LPVOID) {
    if (why == DLL_PROCESS_DETACH) TerminateProcess(GetCurrentProcess(), 0xC0000005u);
    return TRUE;
}
