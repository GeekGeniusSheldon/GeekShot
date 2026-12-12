// dynamic_state's topology and primitive restart (vk_draw.cpp, cut) with command spies: set at a vertex draw only when they
// change or the command buffer's state is unknown, never for a mesh draw.
#include "check.h"
#include <cstdint>
#include <cstring>

struct DynState { uint32_t topo, restart; };
struct CmdBound { DynState dyn{}; bool dyn_valid = false; } cb;
enum { VK_PRIMITIVE_TOPOLOGY_MAX_ENUM = 0x7fffffff, VK_PRIMITIVE_TOPOLOGY_POINT_LIST = 0, VK_PRIMITIVE_TOPOLOGY_LINE_LIST = 1,
       VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST = 3, VK_PRIMITIVE_TOPOLOGY_PATCH_LIST = 10 };
using VkPrimitiveTopology = uint32_t;
#include "cut/u8_restart.inc"
int topology_calls = 0, restart_calls = 0;
uint32_t actual_topology = 999, actual_restart = 999;
void vkCmdSetPrimitiveTopology(int, uint32_t v) { topology_calls++, actual_topology = v; }
void vkCmdSetPrimitiveRestartEnable(int, uint32_t v) { restart_calls++, actual_restart = v; }
enum { FC_DYN_CALLS };
#define FINE_X(c, n) ((void)0)
#include "cut/mesh_dyn_macro.inc"

void run(bool mesh, uint32_t topo, uint32_t restart) {
    int cmd = 1;
    DynState d{};
    struct { uint32_t restart; } s{restart};
#include "cut/mesh_dyn_state.inc"
    ;
#include "cut/mesh_dyn_commands.inc"

#include "cut/mesh_dyn_snapshot.inc"
}

TEST_CASE("topology and restart: mesh and vertex draws, repeated states, invalidation") {
    run(true, 3, 0);
    CHECK((topology_calls == 0 && restart_calls == 0));
    run(false, 3, 0);
    CHECK((topology_calls == 1 && restart_calls == 1 && actual_topology == 3 && actual_restart == 0));
    run(false, 3, 0);
    CHECK((topology_calls == 1 && restart_calls == 1));
    run(true, 0, 0), run(true, 0, 0), run(false, 0, 0);
    CHECK((topology_calls == 2 && restart_calls == 2 && actual_topology == 0));
    run(false, 4, 1);
    CHECK((topology_calls == 3 && restart_calls == 3 && actual_restart == 1));
    cb.dyn_valid = false;
    run(false, 4, 1);
    CHECK((topology_calls == 4 && restart_calls == 4));
}
