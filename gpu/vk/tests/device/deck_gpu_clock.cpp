// Run the service's actual ownership and EXIT paths with shell functions in
// place of the SteamOS controls. Never run systemd or touch the real GPU.
#include "check.h"
#include "gpu/vk/deck_clock.h"
#include <string>
#include <thread>
#include <atomic>

TEST_CASE("Deck service identity uses start time after the complete task name") {
    CHECK(gpu_clock::start_tick("24 (a ) name) S 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20 21 12345 23") == 12345);
    CHECK(gpu_clock::start_tick("24 (torn) S 4") == 0);
}

TEST_CASE("a replacement waits until the previous Deck service releases its lock") {
    char path[] = "deck-clock-XXXXXX";
    const int fd = mkstemp(path);
    REQUIRE(fd >= 0);
    REQUIRE(flock(fd, LOCK_EX | LOCK_NB) == 0);
    std::atomic<int> applied{0};
    {
        std::jthread cancelled;
        gpu_clock::after_release(path, cancelled, [&] { ++applied; });
        REQUIRE(cancelled.joinable());
    }
    std::jthread pending;
    gpu_clock::after_release(path, pending, [&] { ++applied; });
    REQUIRE(pending.joinable());
    usleep(210000);
    CHECK(applied.load() == 0);
    close(fd);
    pending.join();
    CHECK(applied.load() == 1);
    gpu_clock::after_release(path, pending, [&] { ++applied; });
    CHECK(applied.load() == 2);
    unlink(path);
}

TEST_CASE("the Deck GPU service releases only the manual clock it owns") {
    const std::string script = gpu_clock::kDeckClockService;
    const auto first = script.find("snapshot() {");
    const auto end = script.find("write_clock() {");
    const auto body = script.find("# Never take over");
    REQUIRE(first < end);
    REQUIRE(end < body);
    REQUIRE(body != std::string::npos);
    const std::string mock = R"clock(
set -eu
level=level clock=clock mode=auto low=200Mhz high=1600Mhz reads=0
card=.
read_state() {
    reads=$((reads+1))
    if [[ $scenario == retry || $scenario == changed ]]; then
        if (( reads >= 4 && reads <= 18 )); then return 1; fi
        if [[ $scenario == changed && $reads == 19 ]]; then low=1400Mhz; high=1400Mhz; fi
    fi
    return 0
}
alive() { return 1; }
sleep() { :; }
systemd-notify() {
    [[ $mode == manual && $low == 1600Mhz ]] || exit 10
    if [[ $scenario == player ]]; then low=1400Mhz; high=1400Mhz; fi
    if [[ $scenario == failure ]]; then return 1; fi
}
write_clock() {
    printf '%s|' "$2"
    case $2 in
        manual) mode=manual ;;
        's 0 1600') low=1600Mhz ;;
        's 0 200') low=200Mhz ;;
        c) ;;
        auto) mode=auto ;;
        *) exit 11 ;;
    esac
}
)clock";
    for (const char* name : {"normal", "failure", "player", "retry", "changed"}) {
        std::string run = std::string("out=$(\nscenario=") + name + "\n" + mock + script.substr(first, end - first) + script.substr(body);
        run += "\n";
        run += ")\n[[ $out == 'manual|s 0 1600|c|";
        if (std::string(name) != "player" && std::string(name) != "changed") run += "s 0 200|c|auto|";
        run += "' ]]\n";
        const char* args[] = {"/bin/bash", "-c", run.c_str(), nullptr};
        pid_t child;
        REQUIRE(posix_spawn(&child, args[0], nullptr, nullptr, const_cast<char**>(args), environ) == 0);
        int status;
        REQUIRE(waitpid(child, &status, 0) == child);
        CHECK(status == 0);
    }
}
