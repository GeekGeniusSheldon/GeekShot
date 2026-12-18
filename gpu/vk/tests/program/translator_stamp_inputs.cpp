// What the translator's stamp holds (vk_shader.cpp translator_stamp): it drops every player's translated programs when it
// moves, so it holds what can change a record and nothing else: no sizeof of a type no record holds as it lies (#1510),
// the C++ library's version, the static_asserts kProgramCacheFormat was set for, every included gpu/vk header stamped or
// listed with why it changes no record.
#include "check.h"
#include "source_text.h"
#include <filesystem>
#include <map>
#include <regex>
#include <set>

static std::string code(const std::string& t) { return std::regex_replace(t, std::regex("//[^\\n]*|/\\*[\\s\\S]*?\\*/"), ""); }
static std::string braces(const std::string& t, const std::string& marker) {   // (the body after the marker's first {)
  const std::string b = src_block(t, marker);
  return b.substr(b.find('{'));
}

TEST_CASE("translator_stamp holds the record's inputs only") {
  const std::string stamp = code(braces(read_repo_file("gpu/vk/vk_shader.cpp"), "uint64_t translator_stamp()"));
  const std::regex size_of("sizeof\\(([^()]+)\\)");
  for (auto it = std::sregex_iterator(stamp.begin(), stamp.end(), size_of); it != std::sregex_iterator(); ++it) {
    const std::string t = (*it)[1];
    if (t.find("::") == std::string::npos && !isupper((unsigned char)t[0])) continue;
    CHECK_MESSAGE((t == "Shader::Info" || t == "std::vector<uint32_t>"), "sizeof(", t, "): no record holds it as it lies");
  }
  for (const char* m : {"(uint32_t)_LIBCPP_VERSION", "(uint32_t)_MSVC_STL_VERSION", "(uint32_t)_GLIBCXX_RELEASE", "mesh_fallback_layout()"})
    CHECK_MESSAGE(src_has(stamp, m), m);
}

TEST_CASE("kProgramCacheFormat and the static_asserts it was set for change together") {
  const std::string cache = read_repo_file("gpu/vk/vk_progcache.cpp");
  const size_t at = src_at(cache, "constexpr uint32_t kProgramCacheFormat");
  const std::string block = code(cache.substr(at, src_at(cache, "\nuint64_t program_cache_stamp", at) - at));
  std::smatch m;
  REQUIRE(std::regex_search(block, m, std::regex("kProgramCacheFormat = (\\d+);")));
  std::string held;
  const std::regex sa("static_assert\\([\\s\\S]*?;");
  for (auto it = std::sregex_iterator(block.begin(), block.end(), sa); it != std::sregex_iterator(); ++it)
    for (char c : it->str())
      if (!isspace((unsigned char)c)) held += c;
  uint64_t h = 0xcbf29ce484222325ull;
  for (unsigned char c : held) h = (h ^ c) * 0x100000001b3ull;
  // (a changed layout takes a new kProgramCacheFormat; then write both here)
  CHECK(m[1].str() == "6");
  CHECK(h == 0x654adadbf840f624ull);
}

TEST_CASE("every gpu/vk header a stamped file includes is stamped or changes no record") {
  // (why each changes no record: flat_map a container; sim_turf, vk_draw, vk_internal, options, vk_program_hooks
  // declarations; mesh_mode, switches, vk_api read by value into the stamp; vk_jobs, vk_new, vk_paths, vk_progcache,
  // vk_shader: threads, allocation, paths, the cache's own format, the structs under its static_asserts; setting_text a switch's
  // name in a log line; spirv_profile RX_VK_SPV_PROFILE's size report, beside the kept module)
  const std::set<std::string> unstamped = {"flat_map.h", "settings/sim_turf.h", "mesh_mode.h",
                                           "switches.h", "vk_api.h", "vk_draw.h", "vk_internal.h", "vk_jobs.h",
                                           "settings/options.h", "vk_new.h", "vk_paths.h", "vk_progcache.h",
                                           "vk_program_hooks.h", "vk_shader.h", "setting_text.h", "spirv_profile.h"};
  const std::set<std::string> stamped = {"vk_shader.cpp", "vk_bank.cpp", "vk_state.h", "game_upscale_policy.h"};
  std::set<std::string> found;
  const std::regex inc("(^|\\n)#include \"([^\"]+)\"");
  for (const auto& f : stamped) {
    const std::string t = read_repo_file("gpu/vk/" + f);
    for (auto it = std::sregex_iterator(t.begin(), t.end(), inc); it != std::sregex_iterator(); ++it) {
      const std::string h = (*it)[2];
      if (std::filesystem::is_regular_file(repo_path("gpu/vk/" + h)) && !stamped.count(h)) found.insert(h);
    }
  }
  for (const auto& h : found) CHECK_MESSAGE(unstamped.count(h), h, ": stamp it (shader_stamp.rs FILES) or list it here with why");
  for (const auto& h : unstamped) CHECK_MESSAGE(found.count(h), h, ": listed but no longer included");
}
