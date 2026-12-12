// The mesh draws' "log the first N" counters (vk_shader.cpp mesh_program_locked, vk_replay.cpp NOP_DRAW_MESH; cut) stop
// counting once they stop logging: counted on every draw, the int overflowed after 2^31 draws and logged every draw again.
#include "check.h"

struct NvnState {};
struct DrawMesh { int kind, x, y, z; unsigned long long indirect, count_addr; int max, stride; };
int stage_logs = 0, args_logs = 0;
void log_program_stages(const NvnState&, const char*) { ++stage_logs; }
void logf(const char*, ...) { ++args_logs; }
int logged, logged_mesh;

void shader_draw(const NvnState& s) {
#include "cut/mesh_log_stages.inc"
}
void replay_draw() {
    const DrawMesh d{};
#include "cut/mesh_log_args.inc"
}

TEST_CASE("after 1000 mesh draws each counter stopped at its limit") {
    NvnState s;
    for (int i = 0; i < 1000; i++) shader_draw(s), replay_draw();
    CHECK(stage_logs == 6);
    CHECK(logged == 6);
    CHECK(args_logs == 8);
    CHECK(logged_mesh == 8);
}
