#pragma once

// A transient user service owns the manual clock. It survives a game crash and
// watches the PID and start tick, so PID reuse cannot extend the hold.
// The only arguments are decimal device numbers, PID and start tick. No mod,
// setting text or user-supplied command is evaluated.
#include <cerrno>
#include <cstdio>
#include <spawn.h>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/wait.h>
#include <unistd.h>
#include <thread>
#include <chrono>

namespace gpu_clock {

inline constexpr char kDeckClockService[] = R"clock(
set -eu
case $(</sys/class/dmi/id/product_name) in Jupiter|Galileo) ;; *) exit 1;; esac
helper=/usr/bin/holo-polkit-helpers/holo-priv-write
[[ -x $helper ]]
process=/proc/$3
owner=$4
alive() {
    local entry
    # A comm can include closing parentheses and newlines. Strip through the last one.
    entry=$(<"$process/stat") || return 1
    local -a fields
    read -ra fields <<< "${entry##*) }"
    [[ ${fields[19]:-} == "$owner" && ${fields[0]} != [ZX] ]]
}
alive || exit 1
# Keep this lock through the EXIT trap. A successor waits for the previous
# service to relinquish its clock before looking at the driver's level.
exec 9>>"/run/user/$UID/longshot-deck-gpu.lock"
flock -n 9 || exit 1
for card in /sys/class/drm/card[0-9]*; do
    node=$card/device/drm/renderD$2/dev
    if [[ -r $node && $(<"$node") == "$1:$2" ]]; then
        level=$card/device/power_dpm_force_performance_level
        clock=$card/device/pp_od_clk_voltage
        break
    fi
done
read_state() {
    local label
    read -r mode < "$level" &&
        { read -r label && read -r _ low && read -r _ high; } < "$clock" &&
        [[ $label == OD_SCLK: && $low == +([0-9])Mhz && $high == +([0-9])Mhz ]]
}
snapshot() {
    for attempt in 1 2 3; do
        if read_state; then return 0; fi
        sleep .1
    done
    return 1
}
write_clock() {
    if [[ -w $1 ]]; then printf '%s' "$2" > "$1"
    else "$helper" "$1" "$2"
    fi
}
# Never take over a manual range or another application's profile.
snapshot && [[ $mode == auto && $low == 200Mhz && $high == 1600Mhz ]] || exit 1
held=0
restore() {
    trap - EXIT
    local delay=.1
    until read_state; do
        # Keep the lock through a driver reset. Never write on stale observations.
        [[ -d $card ]] || return 1
        sleep "$delay"
        case $delay in .1) delay=.2;; .2) delay=.4;; .4) delay=.8;; *) delay=1;; esac
    done
    [[ $mode == manual && $high == 1600Mhz ]] || return 0
    [[ $low == 1600Mhz || ($held == 0 && $low == 200Mhz) ]] || return 0
    write_clock "$clock" 's 0 200' && write_clock "$clock" c || echo "GPU clock range reset failed" >&2
    write_clock "$level" auto
}
trap 'exit 1' HUP INT TERM
trap restore EXIT
write_clock "$level" manual
snapshot && [[ $mode == manual && $low == 200Mhz && $high == 1600Mhz ]] || exit 1
write_clock "$clock" 's 0 1600'
write_clock "$clock" c
snapshot && [[ $mode == manual && $low == 1600Mhz && $high == 1600Mhz ]] || exit 1
held=1
systemd-notify --ready
while alive; do
    sleep 1
    snapshot || continue
    if [[ $mode != manual || $low != 1600Mhz || $high != 1600Mhz ]]; then
        trap - EXIT
        exit 0
    fi
done
)clock";

// Field 22 of proc_pid_stat, counted from the state after the final ')'.
inline unsigned long long start_tick(const char* entry) {
    const char* p = strrchr(entry, ')');
    if (!p || p[1] != ' ') return 0;
    p += 2;
    for (int field = 3; field < 22; ++field) {
        p = strchr(p, ' ');
        if (!p) return 0;
        ++p;
    }
    char* end;
    const auto tick = strtoull(p, &end, 10);
    return end != p && *end == ' ' ? tick : 0;
}

// A busy service may be recovering from a driver reset. Defer the clock
// decision until it releases ownership, without delaying the first frame.
// The waiting thread stops on renderer unload even if the lock never clears.
// False if coordination is unavailable. The caller may still use the driver.
template<class Apply>
inline bool after_release(const char* path, std::jthread& pending, Apply apply) {
    const int fd = openat(AT_FDCWD, path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) {
        if (errno != ENOENT) return false;
        apply();
        return true;
    }
    if (flock(fd, LOCK_SH | LOCK_NB) == 0) {
        close(fd);
        apply();
        return true;
    }
    if (errno != EWOULDBLOCK && errno != EINTR) {
        close(fd);
        return false;
    }
    try {
        pending = std::jthread([fd, apply](std::stop_token stop) mutable {
            while (!stop.stop_requested()) {
                if (flock(fd, LOCK_SH | LOCK_NB) == 0) {
                    close(fd);
                    if (!stop.stop_requested()) apply();
                    return;
                }
                if (errno != EWOULDBLOCK && errno != EINTR) break;
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
            close(fd);
        });
    } catch (const std::system_error&) {
        close(fd);
        return false;
    }
    return true;
}

inline bool deck_maximum(long long major_number, long long minor_number) {
    FILE* proc = fopen("/proc/self/stat", "r");
    if (!proc) return false;
    char record[4096];
    const auto len = fread(record, 1, sizeof record - 1, proc);
    fclose(proc);
    record[len] = 0;
    const auto tick = start_tick(record);
    if (!tick) return false;
    char maj[32], min[32], pid[32], owner[32];
    snprintf(maj, sizeof maj, "%lld", major_number);
    snprintf(min, sizeof min, "%lld", minor_number);
    snprintf(pid, sizeof pid, "%ld", (long)getpid());
    snprintf(owner, sizeof owner, "%llu", tick);
    // Wait for READY after readback, not for the lifetime of the service.
    const char* args[] = {"/usr/bin/systemd-run", "--user", "--quiet", "--collect", "--expand-environment=no",
                          "--service-type=notify", "--property=NotifyAccess=all", "--property=TimeoutStartSec=5",
                          "--", "/usr/bin/bash", "-c", kDeckClockService,
                          "longshot-deck-gpu", maj, min, pid, owner, nullptr};
    pid_t child;
    if (posix_spawn(&child, args[0], nullptr, nullptr, const_cast<char**>(args), environ)) return false;
    int status;
    while (waitpid(child, &status, 0) < 0)
        if (errno != EINTR) return false;
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

} // namespace gpu_clock
