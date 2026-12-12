// The GPUs whose task + mesh draws take the compute fallback by default (mesh_mode.h, Hookshot #996): AMD's Navi 21-23
// cards (device lost on Windows, Hookshot #1747), no other chip or maker; vk_main.cpp makes it the default on Windows only,
// and RX_VK_TASK_MESH_FALLBACK still decides over it.
#include "check.h"
#include "source_text.h"
#include "mesh_mode.h"
#include <regex>

TEST_CASE("the fallback's default devices") {
  // (device IDs: pci-ids.ucw.cz and libdrm's amdgpu.ids; every named card of Navi 21, 22 and 23)
  const unsigned in[] = {0x73A1, 0x73A2, 0x73A3, 0x73AB, 0x73AE, 0x73BF, 0x73AF, 0x73A5, 0x73DF, 0x73E0, 0x73E1, 0x73E3, 0x73EF, 0x73FF};
  // (RDNA 1; their chips' unnamed or USB IDs; Navi 24, held until a Windows run; RDNA 3)
  const unsigned out[] = {0x1114, 0x731F, 0x7340, 0x73A4, 0x73C3, 0x73C4, 0x73CE, 0x73DA, 0x73E4, 0x743F, 0x7421, 0x7422, 0x7423, 0x7424,
                          0x73F0, 0x744C, 0x7480};
  for (unsigned d : in) {
    CAPTURE(d);
    CHECK(mesh_rule::task_mesh_fallback_default(0x1002, d));
    CHECK_FALSE(mesh_rule::task_mesh_fallback_default(0x10DE, d));
    CHECK_FALSE(mesh_rule::task_mesh_fallback_default(0x8086, d));
  }
  for (unsigned d : out) CHECK_MESSAGE(!mesh_rule::task_mesh_fallback_default(0x1002, d), d);
  const std::string m = read_repo_file("gpu/vk/vk_main.cpp");
  const size_t at = src_at(m, "bool task_mesh_fallback = false;");
  const std::string block = m.substr(at, src_at(m, "dev.task_mesh_fallback =", at) - at);
  std::smatch win;
  REQUIRE(std::regex_search(block, win, std::regex("#ifdef _WIN32\\n([^#]*)#endif\\n")));
  CHECK(src_has(win[1].str(), "task_mesh_fallback = mesh_rule::task_mesh_fallback_default(dev.props.vendorID, dev.props.deviceID);"));
  CHECK(src_at(block, "settings_start().task_mesh_fallback") > (size_t)(win.position(0) + win.length(0)));
}
