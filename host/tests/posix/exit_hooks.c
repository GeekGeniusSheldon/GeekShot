/* host/posix/win32_posix.c ExitProcess ends with _exit, which runs no atexit: before it, the log's queue is closed
   (hos_log_close) and HOS_PRESENT_TRACE is ended (hos_vi_present_trace_end), whose last rows wait in memory. Both
   run, in a child that exits through it, and the child's code is the one asked for. */
#include <windows.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include "c_check.h"
static int out = -1;
void hos_log_close(void) { (void)!write(out, "log ", 4); }
void hos_vi_present_trace_end(void) { (void)!write(out, "trace ", 6); }
int main(void) {
    int fd[2];
    if (pipe(fd) != 0) return 2;
    const pid_t child = fork();
    if (child < 0) return 3;
    if (child == 0) {
        close(fd[0]);
        out = fd[1];
        ExitProcess(7);
    }
    close(fd[1]);
    char got[64] = {0};
    ssize_t n, len = 0;
    while (len < (ssize_t)sizeof got - 1 && (n = read(fd[0], got + len, sizeof got - 1 - (size_t)len)) > 0) len += n;
    int status = 0;
    CHECK(waitpid(child, &status, 0) == child);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 7);
    CHECK(strstr(got, "log ") != NULL);
    CHECK(strstr(got, "trace ") != NULL);
    return LS_DONE();
}
