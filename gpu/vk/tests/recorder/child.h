// A case run in a forked child: what is read once a process (the recorder's mode, a resolved row) read again, and a broken
// case that hangs or _Exits ends only the child.
#pragma once
#include "check.h"

#include "std_all.h"
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>

// fn() in a child with its output in *out; its exit code, or 128 + the signal (the alarm: a hang)
inline int in_child(const std::function<int()>& fn, std::string* out, unsigned timeout_s = 60) {
    TempDir d;
    const std::string f = d / "out.txt";
    std::fflush(stdout), std::fflush(stderr);
    const pid_t pid = fork();
    if (pid == 0) {
        const int fd = open(f.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
        dup2(fd, 1), dup2(fd, 2);
        std::setvbuf(stdout, nullptr, _IONBF, 0);
        alarm(timeout_s);
        const int rc = fn();
        std::fflush(stdout);
        _exit(rc);
    }
    int st = 0;
    waitpid(pid, &st, 0);
    std::ifstream in(f);
    std::stringstream s;
    s << in.rdbuf();
    *out = s.str();
    return WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
}
