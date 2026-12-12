// A clock and sleep a check owns, for code cut into `namespace fake`: there `std::` names this std, whose
// chrono::steady_clock::now() and this_thread::sleep_for the check defines; everything else is the real std's.
#pragma once
#include "std_all.h"
namespace fake {
namespace std {
using namespace ::std;
namespace chrono {
using namespace ::std::chrono;
struct steady_clock {
    using time_point = ::std::chrono::steady_clock::time_point;
    using duration = ::std::chrono::steady_clock::duration;
    static time_point now();
};
}  // namespace chrono
namespace this_thread {
void sleep_for(::std::chrono::milliseconds d);
}
}  // namespace std
}  // namespace fake
