// Game's own gameplay upscaling path on this GPU (gpu/vk/game_upscale_policy.h): the path the menu's hint reports (Native,
// Software multiplies, Fallback) for each card, resolution and switch; the network the renderer's effective resolution picks
// (Auto under host DRS, Game's own snapping, ascending numerical resolution order); and a kept WMMA16 network that fails the
// fit check still reported as software multiplies on the next launch when saved by either runtime translation or shader
// preparation, and when loaded from a seeded program cache without the key file (vk_shader.cpp cut).
#include "check.h"
#include "source_text.h"
#include "std_all.h"
#include "gpu/vk/drs.h"
#include "gpu/vk/game_upscale_policy.h"
#ifdef _WIN32
#include <windows.h>
#endif

namespace gup = mkwvk::game_upscale_policy;
namespace ur = mkwvk::upscaler_rows;
using Path = gup::Path;

// vk_shader.cpp's key file and save/prepare/load commit paths, over stubs
static std::string g_file;
static std::string left_out_path() { return g_file; }
static struct {
  std::atomic<bool> coopmat_ready{true};
  void* device = reinterpret_cast<void*>(1);
  struct { unsigned vendorID = 1; } props;
} dev;
struct ProgramUpscaleFlags {
  bool left_out = false;
  bool software = false;
};
static void* host = reinterpret_cast<void*>(1);
#include "cut/game_upscale_key_file.inc"

namespace Shader {
enum class Stage { Compute };
struct Info {
  bool uses_cooperative_matrix = false;
  bool uses_int8 = false;
  bool uses_int16 = false;
};
namespace IR {
struct Program {
  Stage stage = Stage::Compute;
  std::array<uint32_t, 3> workgroup_size{1, 1, 1};
  uint32_t shared_memory_size = 0;
  Info info;
};
}   // namespace IR
struct Profile {};
namespace Backend::SPIRV {
static bool mma_wmma16 = true;
static bool mma_software = false;
static bool g_wmma16_fits = true;
static int g_wmma16_fit_calls = 0;
static bool Wmma16Fits(const Profile&, const IR::Program&) {
  g_wmma16_fit_calls++;
  return g_wmma16_fits;
}
}   // namespace Backend::SPIRV
}   // namespace Shader

static const Shader::Profile& profile_pinned(uint64_t) {
  static const Shader::Profile p{};
  return p;
}
struct Stage {
  Shader::Info info;
};
struct Program {
  uint64_t key = 0;
  bool compute = true;
  bool failed = false;
  std::array<uint32_t, 3> workgroup{32, 1, 1};
  uint32_t shared_memory = 0;
  std::vector<Stage> stages;
};
#include "cut/game_upscale_note_loaded.inc"

struct MockProgram {
  uint64_t key = 0;
  uint64_t variant = 1;
  bool wmma16_software = false;
};
struct Try {
  std::unique_ptr<MockProgram> p;
  std::vector<std::vector<uint32_t>> spirv;
};
struct SeedResult {
  size_t variants = 0;
  bool failed = false;
};
static size_t g_saved_programs = 0;
static void spv_profile_lines(const MockProgram&, const std::vector<std::vector<uint32_t>>&) {}
static void program_cache_save(const MockProgram&, const std::vector<std::vector<uint32_t>>&) { g_saved_programs++; }

static void run_translate_save(MockProgram& p, std::vector<std::vector<uint32_t>> kept,
                               std::vector<std::vector<uint32_t>>* seed_capture) {
#include "cut/game_upscale_translate_save.inc"
}

static SeedResult run_seed_commit(std::vector<Try>& kept, std::unordered_set<uint64_t>& variants) {
  SeedResult r;
  const std::function<bool(const MockProgram&)> before_save;
  const std::function<void(MockProgram&)> made;
  const auto drop = [](Try&) {};
#include "cut/game_upscale_seed_commit.inc"
  return r;
}

// (a new run: nothing read yet, as at the start of the process)
static void restart() {
  left_out_keys.clear();
  wmma16_fit_checked.clear();
  left_out_loaded = false;
  dev.coopmat_ready.store(true, std::memory_order_release);
  Shader::Backend::SPIRV::mma_wmma16 = true;
  Shader::Backend::SPIRV::mma_software = false;
  Shader::Backend::SPIRV::g_wmma16_fits = true;
  Shader::Backend::SPIRV::g_wmma16_fit_calls = 0;
}

static Path path(int resolution, const gup::Inputs& in) { return gup::classify(gup::gameplay_key_for_resolution(resolution), in); }
// (a card that runs the game's network where the console does: an RTX; push descriptors, shader float16)
static gup::Inputs rtx() {
  gup::Inputs in;
  in.native_mma = in.shader_f16 = in.push_descriptor = true;
  return in;
}
static gup::Inputs wmma16() { gup::Inputs in = rtx(); in.networks_left_out = in.mma_wmma16 = true; return in; }   // (RDNA 3, 3.5, 4)
static gup::Inputs software() { gup::Inputs in = rtx(); in.networks_left_out = in.mma_software = true; return in; }   // (Steam Deck, RDNA 2)

TEST_CASE("a card with native matrix multiplies runs every gameplay network") {
  for (int r : {1, 9, 2, 3, 4}) CHECK(path(r, rtx()) == Path::Native);
  for (int r : {1, 2, 3}) CHECK(path(r, wmma16()) == Path::Native);
}

TEST_CASE("software multiplies: 100% runs the kept network, 75% is replaced by the stand-in, the rest are left out") {
  CHECK(path(12, software()) == Path::Software);
  CHECK(path(11, software()) == Path::Software);   // (92% snaps to 100%)
  CHECK(path(10, software()) == Path::Software);   // (83% runs 100% network)
  for (int r : {0, 9, 8, 7, 6, 5, 4}) CHECK_MESSAGE(path(r, software()) == Path::Fallback, "twelfth ", r);
  gup::Inputs no_stand_in = software();
  no_stand_in.env_taau_keys = "-";
  CHECK(path(9, no_stand_in) == Path::Software);
  CHECK(path(8, no_stand_in) == Path::Fallback);   // (a fixed share's network is left out: not kept)
  gup::Inputs no_push = software();
  no_push.push_descriptor = false;
  CHECK(path(9, no_push) == Path::Software);
  CHECK(path(8, no_push) == Path::Fallback);
}

TEST_CASE("switches and missing features that leave the networks out") {
  gup::Inputs in = rtx();
  in.shader_f16 = false;
  for (int r : {12, 9}) CHECK(path(r, in) == Path::Fallback);
  in = rtx(), in.no_f16 = true;
  for (int r : {12, 9}) CHECK(path(r, in) == Path::Fallback);
  in = rtx(), in.native_mma = false;
  for (int r : {12, 9}) CHECK(path(r, in) == Path::Fallback);
  in = rtx(), in.env_taau_keys = "9dc98871eb7fc101";   // (the 100% network chosen for the stand-in)
  CHECK(path(12, in) == Path::Fallback);
  CHECK(path(9, in) == Path::Native);
  in = software(), in.env_network_keep = "-";
  CHECK(path(12, in) == Path::Fallback);
}

TEST_CASE("a WMMA16 network that fails the fit check: kept ones run the software multiplies, the others are left out") {
  gup::Inputs in = wmma16();
  in.wmma16_fits = false;
  CHECK(path(12, in) == Path::Software);
  CHECK(path(9, in) == Path::Software);
  CHECK(path(8, in) == Path::Fallback);
  in = wmma16(), in.cached_left_out = true;   // (a rejection the left-out file holds)
  CHECK(path(8, in) == Path::Fallback);
  CHECK(path(12, in) == Path::Fallback);
}

TEST_CASE("the network follows the renderer's effective resolution, not the saved row") {
  // (canonical twelfths: 0 Auto, 4 33%, 5 42%, 6 50%, 7 58%, 8 67%, 9 75%, 10 83%, 11 92%, 12 100%)
  // Auto under host DRS starts Game's own at 100%: the 100% network, which the software multiplies run (F7)
  mkwvk::drs::State st;
  const int auto_id = mkwvk::drs::effective_resolution(st, 0, ur::GAME, false, true);
  CHECK(ur::percent(auto_id) == 100);
  CHECK(gup::gameplay_key_for_resolution(auto_id) == gup::kGameplay100Key);
  CHECK(path(auto_id, software()) == Path::Software);
  CHECK(path(0, software()) == Path::Fallback);   // (the saved row: Auto, the 75% network: the old, wrong report)
  // Strictly ascending numerical resolution order (33%..100%) snaps monotonically under Game's own
  const int expected_pct[] = {33, 42, 50, 58, 67, 75, 83, 92, 100};
  int prev_snapped_pct = 0;
  for (int t = 4; t <= 12; t++) {
    CHECK(ur::percent(t) == expected_pct[t - 4]);
    const int snapped_pct = ur::percent(ur::snap_render(ur::GAME, t));
    CHECK(snapped_pct >= prev_snapped_pct);
    prev_snapped_pct = snapped_pct;
  }
  // Direct twelfth mapping includes 42% (5) -> kFixedShare42Key and 83% (10) -> kGameplay100Key
  CHECK(gup::gameplay_key_for_resolution(5) == gup::kFixedShare42Key);
  CHECK(gup::gameplay_key_for_resolution(10) == gup::kGameplay100Key);
  // Game's own takes only its steps: a saved 58% runs the 50% network, 33% and 42% too, 83% and 92% the 100%
  const auto key_of = [](int saved) { return gup::gameplay_key_for_resolution(ur::snap_render(ur::GAME, saved)); };
  CHECK(key_of(4) == gup::kFixedShare50Key);
  CHECK(key_of(5) == gup::kFixedShare50Key);
  CHECK(key_of(6) == gup::kFixedShare50Key);
  CHECK(key_of(7) == gup::kFixedShare50Key);
  CHECK(key_of(8) == gup::kFixedShare67Key);
  CHECK(key_of(9) == gup::kGameplay75Key);
  CHECK(key_of(10) == gup::kGameplay100Key);
  CHECK(key_of(11) == gup::kGameplay100Key);
  CHECK(key_of(12) == gup::kGameplay100Key);
  // (host DRS off, Auto saved: the game's own dynamic size, the 75% network)
  CHECK(gup::gameplay_key_for_resolution(ur::snap_render(ur::GAME, 0)) == gup::kGameplay75Key);
}

TEST_CASE("a kept network's software multiplies are still reported after a restart when saved by runtime translation") {
  const TempDir dir;
  g_file = (dir.path / "left_out.bin").string();
  g_saved_programs = 0;
  restart();
  const uint64_t key = gup::kGameplay100Key;
  const auto status = [&] {   // (what settings/caps.cpp game_upscale_path reads: the keys of this run and the earlier ones)
    gup::Inputs in = wmma16();
    in.wmma16_fits = !program_software_known(key);
    in.cached_left_out = program_left_out_known(key);
    return gup::classify(key, in);
  };
  // first launch: runtime translation fails WMMA16 fit and saves the kept network to the program cache
  CHECK(status() == Path::Native);
  MockProgram p{key, 1, true};
  run_translate_save(p, {{0x07230203u}}, nullptr);
  CHECK(g_saved_programs == 1);
  CHECK(status() == Path::Software);
  // second launch: the program is read from the cache, translate_into does not run, nothing noted in this run
  restart();
  CHECK(status() == Path::Software);
  // an unrelated network, and one this translator or card has no file for, are not reported
  CHECK(!program_software_known(gup::kGameplay75Key));
  CHECK(!program_left_out_known(key));
  g_file = (dir.path / "other_card.bin").string();
  restart();
  CHECK(status() == Path::Native);
}

TEST_CASE("a kept network saved by shader preparation is reported as software multiplies on subsequent launches") {
  const TempDir dir;
  g_file = (dir.path / "prepared_left_out.bin").string();
  g_saved_programs = 0;
  restart();
  const uint64_t key = gup::kGameplay100Key;
  const auto status = [&] {
    gup::Inputs in = wmma16();
    in.wmma16_fits = !program_software_known(key);
    in.cached_left_out = program_left_out_known(key);
    return gup::classify(key, in);
  };
  // Shader preparation (seed_compute): translate_into runs with seed_capture != nullptr (forced != nullptr) so it does not save
  // directly; seed_compute commits the kept variant to program_cache_save and records its software-multiply status.
  CHECK(status() == Path::Native);
  std::vector<std::vector<uint32_t>> captured;
  MockProgram prep{key, 1, true};
  run_translate_save(prep, {{0x07230203u}}, &captured);
  CHECK(g_saved_programs == 0);
  CHECK(!captured.empty());
  std::vector<Try> kept;
  kept.push_back({std::make_unique<MockProgram>(prep), std::move(captured)});
  std::unordered_set<uint64_t> variants;
  const SeedResult sr = run_seed_commit(kept, variants);
  CHECK(sr.variants == 1);
  CHECK(g_saved_programs == 1);
  CHECK(status() == Path::Software);
  // Subsequent launch: the program cache hit skips translate_into, yet the menu still reports Path::Software.
  restart();
  CHECK(status() == Path::Software);
  CHECK(!program_software_known(gup::kGameplay75Key));
  CHECK(!program_left_out_known(key));
  // Re-preparing when the variant is already in longshot_programs.bin (variants already contains it) still heals a missing key file.
  g_file = (dir.path / "healed_left_out.bin").string();
  restart();
  CHECK(status() == Path::Native);
  std::vector<Try> already_cached;
  already_cached.push_back({std::make_unique<MockProgram>(prep), {{0x07230203u}}});
  const SeedResult sr2 = run_seed_commit(already_cached, variants);
  CHECK(sr2.variants == 0);
  CHECK(status() == Path::Software);
  restart();
  CHECK(status() == Path::Software);
  // Seeded program cache copied into a fresh game folder without longshot_left_out_*.bin: program_note_loaded checks
  // Wmma16Fits once on cache load (zero Wmma16Fits work on repeat program_software_known() status polls).
  g_file = (dir.path / "seeded_folder_left_out.bin").string();
  restart();
  CHECK(status() == Path::Native);
  Program loaded_fit;
  loaded_fit.key = gup::kGameplay75Key;
  loaded_fit.stages.push_back(Stage{{true, false, false}});
  Shader::Backend::SPIRV::g_wmma16_fits = true;
  program_note_loaded(loaded_fit);
  program_note_loaded(loaded_fit);   // second cached variant of a fitting key does not re-run Wmma16Fits
  CHECK(Shader::Backend::SPIRV::g_wmma16_fit_calls == 1);
  for (int i = 0; i < 8; i++) CHECK(!program_upscale_flags(gup::kGameplay75Key).software);
  CHECK(Shader::Backend::SPIRV::g_wmma16_fit_calls == 1);

  Program loaded_sw;
  loaded_sw.key = key;
  loaded_sw.stages.push_back(Stage{{true, false, false}});
  Shader::Backend::SPIRV::g_wmma16_fits = false;
  Shader::Backend::SPIRV::g_wmma16_fit_calls = 0;
  program_note_loaded(loaded_sw);
  CHECK(Shader::Backend::SPIRV::g_wmma16_fit_calls == 1);
  // A second cached variant of the same key short-circuits via left_out_known(~key) without re-running Wmma16Fits.
  program_note_loaded(loaded_sw);
  CHECK(Shader::Backend::SPIRV::g_wmma16_fit_calls == 1);
  CHECK(status() == Path::Software);
  CHECK(Shader::Backend::SPIRV::g_wmma16_fit_calls == 1);
  restart();   // the remembered key file now answers without reloading or re-checking Wmma16Fits
  CHECK(status() == Path::Software);
  CHECK(Shader::Backend::SPIRV::g_wmma16_fit_calls == 0);
}

TEST_CASE("status queries before coopmat_init completes do not latch left_out_loaded against the wrong path") {
  const TempDir dir;
  const std::string real_file = (dir.path / "real_left_out.bin").string();
  const std::string early_file = (dir.path / "early_pre_coopmat.bin").string();
  const uint64_t key = gup::kGameplay100Key;
  g_file = real_file;
  restart();
  software_remember(key);
  // Simulate a fresh launch where fill_renderer_status polls before coopmat_init() finishes.
  restart();
  g_file = early_file;
  dev.coopmat_ready.store(false, std::memory_order_release);
  CHECK(!program_left_out_known(key));
  CHECK(!program_software_known(key));
  const ProgramUpscaleFlags early = program_upscale_flags(key);
  CHECK(!early.left_out);
  CHECK(!early.software);
  CHECK(!left_out_loaded);
  // Once coopmat_init() finishes and left_out_path() resolves to the final device path, the real key file loads.
  g_file = real_file;
  dev.coopmat_ready.store(true, std::memory_order_release);
  const ProgramUpscaleFlags loaded = program_upscale_flags(key);
  CHECK(loaded.software);
  CHECK(!loaded.left_out);
  CHECK(program_software_known(key));
  CHECK(!program_left_out_known(key));
}

TEST_CASE("both program_cache_read and program_cache_read_light call program_note_loaded") {
  const std::string src = read_repo_file("gpu/vk/vk_progcache.cpp");
  const std::string read_body = src_block(src, "void program_cache_read(");
  const std::string light_body = src_block(src, "std::unique_ptr<Program> program_cache_read_light(");
  CHECK(read_body.find("program_note_loaded(*p);") != std::string::npos);
  CHECK(light_body.find("program_note_loaded(*p);") != std::string::npos);
}
