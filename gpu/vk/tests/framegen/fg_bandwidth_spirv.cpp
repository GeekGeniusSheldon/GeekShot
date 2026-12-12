// SPIR-V built by glslangValidator as gen-shaders builds it: fg_scale.comp's push constants (both builds) at the
// 32-byte scalar offsets vk_framegen.cpp pushes, and dlss_prep.comp's DLSS_PREP_PACKED storage image R11fG11fB10f.
#include "check.h"
#include "std_all.h"
#include <regex>
static std::vector<uint32_t> spirv(const TempDir& dir, const char* shader, const char* target, const char* defines) {
  const std::string out = dir / "out.h";
  REQUIRE(run_command(std::string("\"") + LS_GLSLANG + "\" -V --target-env " + target + " " + defines + " --vn X -o \"" + out + "\" \"" +
                      repo_path(std::string("gpu/vk/shaders/") + shader) + "\" > \"" + (dir / "log.txt") + "\"") == 0);
  const std::string text = read_file(out);
  std::vector<uint32_t> w;
  const std::regex hex("0x[0-9a-fA-F]{8}");
  for (auto it = std::sregex_iterator(text.begin(), text.end(), hex); it != std::sregex_iterator(); ++it)
    w.push_back((uint32_t)std::stoul(it->str(), nullptr, 16));
  REQUIRE((w.size() > 5 && w[0] == 0x07230203));
  return w;
}
template <class F> static void each_op(const std::vector<uint32_t>& w, F f) {
  for (size_t i = 5; i < w.size();) {
    const uint32_t n = w[i] >> 16;
    REQUIRE((n > 0 && i + n <= w.size()));
    f(w[i] & 0xFFFF, &w[i], n);
    i += n;
  }
}

TEST_CASE("fg_scale.comp's push constants are the 32-byte scalar struct") {
  TempDir dir;
  for (const char* defines : {"", "-DFG_SCALE_PQ"}) {
    CAPTURE(defines);
    std::map<uint32_t, uint32_t> ptr_target;
    std::set<uint32_t> pc_ptrs;
    std::map<uint32_t, std::map<uint32_t, uint32_t>> offsets;
    each_op(spirv(dir, "fg_scale.comp", "vulkan1.2", defines), [&](uint32_t op, const uint32_t* w, uint32_t n) {
      if (op == 32 && n >= 4 && w[2] == 9) ptr_target[w[1]] = w[3];   // (OpTypePointer PushConstant)
      if (op == 59 && n >= 4 && w[3] == 9) pc_ptrs.insert(w[1]);      // (OpVariable PushConstant)
      if (op == 72 && n >= 5 && w[3] == 35) offsets[w[1]][w[2]] = w[4];   // (OpMemberDecorate Offset)
    });
    REQUIRE(pc_ptrs.size() == 1);
    std::vector<uint32_t> got;
    for (const auto& [member, at] : offsets[ptr_target[*pc_ptrs.begin()]]) got.push_back(at);
    CHECK(got == std::vector<uint32_t>{0, 4, 8, 12, 16, 20, 24, 28});
  }
}

TEST_CASE("dlss_prep.comp's packed build stores R11fG11fB10f, not RGBA16F") {
  TempDir dir;
  std::set<uint32_t> formats;
  each_op(spirv(dir, "dlss_prep.comp", "vulkan1.3", "-DDLSS_PREP_PACKED=1"), [&](uint32_t op, const uint32_t* w, uint32_t) {
    if (op == 25) formats.insert(w[8]);   // (OpTypeImage's format)
  });
  CHECK(formats.count(8));   // (R11fG11fB10f)
  CHECK_FALSE(formats.count(2));   // (Rgba16f)
}
