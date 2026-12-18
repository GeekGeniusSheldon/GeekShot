// vk_draw.cpp's gameplay TAAU stand-in (cut: taau_key, taau_stand_in) over spies: seven RX_VK_TAAU_KEYS / mma
// configurations, one process each (the keys are read into a static). A rejection reads no key; an eligible call
// forwards its views, level, key and text to typed_upscale; the RGBA16F scene swaps both views.
#include "self_run.h"
#include "std_all.h"
#include "gpu/vk/game_upscale_policy.h"
using namespace mkwvk;
static const char *configured_keys, *no_f16;
static int key_reads;
static const char* fixture_getenv(const char* name) {
  if (!strcmp(name, "RX_VK_TAAU_KEYS")) return ++key_reads, configured_keys;
  return !strcmp(name, "RX_VK_NO_F16") ? no_f16 : nullptr;
}
#define getenv fixture_getenv
static bool fixture_env_on(const char* name) { const char* v = fixture_getenv(name); return v && !env_value_off(v); }
#define env_on fixture_env_on
namespace Shader::Backend::SPIRV { static bool mma_software = true; }
using VkCommandBuffer = int;
using VkImageView = int;
constexpr int VK_IMAGE_VIEW_TYPE_2D = 2, VK_FORMAT_B10G11R11_UFLOAT_PACK32 = 7, VK_FORMAT_R16G16B16A16_SFLOAT = 97, VK_FORMAT_UNDEFINED = 0;
static bool tone = false, resolve_input = true, rgba_views = true;
static bool scene_rgba16f() { return tone; }
enum class ViewUse { Sample, Storage };
struct Desc { unsigned count = 1; int format = 23; };
struct Info { std::vector<Desc> texture_descriptors, image_descriptors; };
struct Stage { Info info; };
struct NvnState {};
struct Program { uint64_t key; std::vector<Stage> stages; };
struct Texture { int format = VK_FORMAT_B10G11R11_UFLOAT_PACK32; };
static Texture texture, input_texture{VK_FORMAT_R16G16B16A16_SFLOAT};
static struct { bool push_descriptor = false; } dev;
static bool vkCmdPushDescriptorSetKHR = true;
struct ImageInfo { VkImageView imageView; };
static struct DrawWork { std::vector<ImageInfo> imgs; } draw_work;
static DrawWork& dw() { return draw_work; }
static unsigned handle_value = 5;
static bool resolve_image = true, upscale_result = true;
static int upscale_calls, view_calls, handle_calls;
static struct { VkCommandBuffer cmd; VkImageView input, output; Texture* tex; uint32_t level; uint64_t key; std::string text; bool temporal; } fwd;
static uint32_t handle_of(const NvnState&, const Stage&, const Desc&, uint32_t index) { return ++handle_calls, index == 0 ? handle_value : 0; }
static int image_format(int f) { return f + 100; }
static VkImageView texture_view_of(uint32_t handle, int type, ViewUse use, int format, Texture** out = nullptr, uint32_t* level = nullptr) {
  ++view_calls;
  if (handle != 5 || type != VK_IMAGE_VIEW_TYPE_2D) return 0;
  if (use == ViewUse::Storage && format == 123) return *out = resolve_image ? &texture : nullptr, *level = 7, 99;
  if (use == ViewUse::Sample && format == VK_FORMAT_UNDEFINED) return *out = resolve_input ? &input_texture : nullptr, 98;
  if (format == VK_FORMAT_R16G16B16A16_SFLOAT && rgba_views) return use == ViewUse::Sample ? 51 : 52;
  return 0;
}
static bool typed_upscale(VkCommandBuffer cmd, VkImageView input, VkImageView output, Texture* out, uint32_t level, uint64_t key,
                          const char* text, bool temporal) {
  ++upscale_calls, fwd = {cmd, input, output, out, level, key, text, temporal};
  return upscale_result;
}
namespace upscale_route { enum class Route { Network, StandIn, Blit, Engine, Stretch }; static bool wanted() { return false; } }
namespace upscaler_rows { enum { GAME = 0 }; }
static bool gameplay_network(uint64_t) { return false; }
static void route_publish(upscale_route::Route, bool, const Texture*, const Texture*, uint32_t, int = 0, bool = false) {}
#include "cut/taau_stand_in_fns.inc"

static unsigned failures;
static void check(bool ok, const char* what) { if (!ok) ++failures, fprintf(stderr, "FAIL: %s\n", what); }
static int run_case(const char* c) {
  uint64_t target = 0xfd029a317a9a4b94ull;
  bool expected = true;
  if (!strcmp(c, "hardware")) Shader::Backend::SPIRV::mma_software = false, expected = false;
  else if (!strcmp(c, "no-f16")) Shader::Backend::SPIRV::mma_software = false, no_f16 = "1";
  else if (!strcmp(c, "empty")) configured_keys = "", expected = false;
  else if (!strcmp(c, "disabled")) configured_keys = "-", expected = false;
  else if (!strcmp(c, "custom")) configured_keys = "0123456789abcdef", target = 0x0123456789abcdefull;
  else if (!strcmp(c, "prefixes")) configured_keys = "abcd,fd029a";
  else if (strcmp(c, "software")) return 91;
  check(taau_key(target) == expected && !taau_key(0), "the key matcher");
  NvnState state{};
  Program program{target, {}};
  Stage stage;
  stage.info.texture_descriptors = {{1, 23}, {2, 23}}, stage.info.image_descriptors = {{1, 23}};
  program.stages.push_back(stage);
  key_reads = 0;
  for (int i = 0; i < 1001; i++) check(!taau_stand_in(19, state, program), "no push descriptors: rejected");
  check(key_reads == 0 && handle_calls == 0 && view_calls == 0 && upscale_calls == 0, "a rejection reads no key and touches nothing");
  if (!expected) return failures ? 1 : 0;
  dev.push_descriptor = true, dw().imgs = {{11}, {22}, {33}, {44}};
  auto rejected = [&](const char* what) {
    key_reads = 0;
    const int prior = upscale_calls;
    check(!taau_stand_in(19, state, program), what);
    check(key_reads == 0 && upscale_calls == prior, what);
  };
  vkCmdPushDescriptorSetKHR = false, rejected("missing push entry"), vkCmdPushDescriptorSetKHR = true;
  const auto stages = program.stages;
  program.stages.clear(), rejected("empty stages"), program.stages = stages;
  program.stages[0].info.texture_descriptors.clear(), rejected("no textures"), program.stages = stages;
  program.stages[0].info.image_descriptors.clear(), rejected("no images"), program.stages = stages;
  dw().imgs.pop_back(), rejected("descriptor span too short"), dw().imgs.push_back({44});
  dw().imgs[0].imageView = 0, rejected("no input view"), dw().imgs[0].imageView = 11;
  dw().imgs[3].imageView = 0, rejected("no output view"), dw().imgs[3].imageView = 44;
  handle_value = 0, rejected("no handle"), handle_value = 5;
  resolve_image = false, rejected("no resolved image"), resolve_image = true;
  texture.format = 0, rejected("wrong output format"), texture.format = VK_FORMAT_B10G11R11_UFLOAT_PACK32;
  auto accepted = [&](const char* text, bool result) {
    key_reads = 0, upscale_result = result;
    const int prior = upscale_calls;
    check(taau_stand_in(19, state, program) == result, "the helper's result forwarded");
    check(upscale_calls == prior + 1 && key_reads == (configured_keys ? 2 : 1), "an eligible call reads the keys as before");
    check(fwd.cmd == 19 && fwd.input == 11 && fwd.output == 44 && fwd.tex == &texture && fwd.level == 7 && fwd.key == target && fwd.temporal,
          "the arguments forwarded");
    check(fwd.text == text, "the current key text forwarded");
  };
  accepted(configured_keys ? configured_keys : "fd029a317a9a4b94", true);
  configured_keys = "later diagnostic override", accepted(configured_keys, false);
  configured_keys = nullptr, accepted("fd029a317a9a4b94", true);
  texture.format = VK_FORMAT_R16G16B16A16_SFLOAT;   // (an RGBA16F pair swaps both views)
  rejected("RGBA without the RGBA16F scene");
  tone = true;
  resolve_input = false, rejected("RGBA without input image"), resolve_input = true;
  input_texture.format = VK_FORMAT_B10G11R11_UFLOAT_PACK32, rejected("mixed packed/RGBA");
  input_texture.format = VK_FORMAT_R16G16B16A16_SFLOAT;
  rgba_views = false, rejected("missing matching typed views"), rgba_views = true;
  check(taau_stand_in(19, state, program), "the RGBA16F scene accepted");
  check(fwd.input == 51 && fwd.output == 52 && fwd.level == 7 && fwd.temporal, "both RGBA views forwarded");
  return failures ? 1 : 0;
}

TEST_CASE("the TAAU stand-in in seven key configurations") {
  for (const char* c : {"software", "hardware", "no-f16", "empty", "disabled", "custom", "prefixes"}) {
    const SelfRun r = run_self(c);
    CHECK_MESSAGE(r.status == 0, c, ": ", r.out);
  }
}
LS_SELF_MAIN(run_case)
