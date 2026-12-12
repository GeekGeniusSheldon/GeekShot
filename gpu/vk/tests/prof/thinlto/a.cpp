#include "state.h"
[[gnu::noinline]] Owner from_a() {
    ProfScope exact(0);
    return {&arena(), &prof_t};
}
[[gnu::noinline]] void queue_a(int value) {
    rec::Enc encoder;
    const auto call = [value] { record(value); };
    encoder.emit(rec::OP_vkCmdDraw, call, call);
}
