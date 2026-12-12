#include "state.h"
[[gnu::noinline]] Owner from_b() {
    ProfScopeHot hot(1);
    ProfScope exact(0);
    return {&arena(), &prof_t};
}
[[gnu::noinline]] void queue_b(int value) {
    rec::Enc encoder;
    const auto call = [value] { record(value); };
    encoder.emit(rec::OP_vkCmdDraw, call, call);
}
[[gnu::noinline]] void drain_b() { rec::boundary(rec::B_vkEndCommandBuffer); }
