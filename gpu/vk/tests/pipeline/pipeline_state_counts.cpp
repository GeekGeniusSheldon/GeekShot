// The pipeline state list's reader (vk_draw.cpp state_list_read, cut) on made-up files: bad counts, targets and formats a
// pipeline cannot have are rejected record by record, valid records around them kept, a truncated tail ignored.
#include "check.h"
#include "gpu/render/nvn_api.h"
#include "gpu/vk/compat/longshot_env.h"
#include "settings_stand_in.h"
#include <cstring>
#include <type_traits>
constexpr uint32_t VK_PRIMITIVE_TOPOLOGY_PATCH_LIST = 10;
enum VkFormat : uint32_t { VK_FORMAT_UNDEFINED = 0 };
typedef uint32_t VkFormatFeatureFlags;
constexpr uint32_t VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT = 0x80, VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT = 0x200;
struct VkFormatProperties { uint32_t linearTilingFeatures, optimalTilingFeatures, bufferFeatures; };
struct { void* physical = (void*)1; } dev;
static void vkGetPhysicalDeviceFormatProperties(void*, VkFormat f, VkFormatProperties* p) {   // (draws RGBA8, D32 depth)
    p->optimalTilingFeatures = f == 37 ? VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT : f == 126 ? VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT : 0;
}
static bool is_depth_format(VkFormat f) { return f >= 124 && f <= 130; }
#include "cut/state_counts_targets_ok.inc"
#include "cut/state_recs.inc"
static bool state_v1_portable(StateRec& r) { return !r.mesh; }
static bool state_v2_resolve(const StateRec2&, StateRec&) { return false; }
#include "cut/state_list_read.inc"

static void write(const std::string& path, const std::vector<StateRec>& records, size_t tail = 0) {
    std::string b(kStateMagic, 8);
    const uint32_t size = sizeof(StateRec);
    b.append((const char*)&size, 4);
    for (const auto& r : records) b.append((const char*)&r, sizeof r);
    b.append(tail, '\0');
    write_file(path, b.data(), b.size());
}

TEST_CASE("the reader bounds counts, keeps valid records and ignores a truncated tail") {
    StateRec maximum{}, zero{};
    maximum.code[0] = 11, maximum.nanswers = 24, maximum.nquestions = 32, maximum.samples = 1, maximum.n = 8, maximum.nvattr = 16;
    for (uint32_t i = 0; i < 24; i++) maximum.answers[i] = 100 + i;
    for (uint32_t i = 0; i < 32; i++) maximum.questions[i] = uint8_t(i);
    zero.code[0] = 22, zero.samples = 1;
    StateRec bad_n = maximum, neg_n = maximum, bad_samples = maximum, no_samples = maximum, bad_topo = maximum, bad_vattr = maximum;
    bad_n.n = 9, neg_n.n = 0xFFFFFFFFu, bad_samples.samples = 3, no_samples.samples = 0, bad_topo.topo = 99, bad_vattr.nvattr = 17;
    StateRec drawn = maximum, bad_color = maximum, bad_depth = maximum;
    drawn.color_format[0] = 37, drawn.has_depth = 1, drawn.depth_format = 126;
    bad_color.color_format[7] = 0x7fffffffu, bad_depth.has_depth = 1, bad_depth.depth_format = 37;
    StateRec bad_answers = maximum, bad_questions = maximum, huge = maximum;
    bad_answers.nanswers = 25, bad_questions.nquestions = 33, huge.nanswers = huge.nquestions = UINT32_MAX;
    TempDir dir;
    for (const char* name : {"longshot_pipeline_states.bin", "longshot_pipeline_states_shipped.bin"}) {   // (the same reader)
        const std::string path = dir / name;
        auto check = [&](const std::vector<StateRec>& in, const std::vector<StateRec>& want, const char* what, size_t tail = 0) {
            CAPTURE(what);
            write(path, in, tail);
            const auto got = state_list_read(path);
            REQUIRE(got.size() == want.size());
            for (size_t i = 0; i < got.size(); ++i) CHECK(std::memcmp(&got[i], &want[i], sizeof(StateRec)) == 0);
        };
        check({maximum}, {maximum}, "valid maximum counts");
        check({bad_answers}, {}, "answer count above array");
        check({bad_questions}, {}, "question count above array");
        check({huge}, {}, "maximum integer counts");
        check({bad_n, neg_n, bad_samples, no_samples, bad_topo, bad_vattr}, {}, "targets a pipeline cannot have");
        check({bad_n, maximum, bad_topo}, {maximum}, "a valid record between bad targets");
        check({bad_color, drawn, bad_depth}, {drawn}, "formats the device does not draw to");
        check({maximum, bad_answers, zero, bad_questions, maximum, huge, zero}, {maximum, zero, maximum, zero}, "valid records around rejected ones");
        check({maximum}, {maximum}, "a truncated trailing record", sizeof(StateRec) - 1);
        check({}, {}, "a truncated record only", sizeof(StateRec) - 1);
    }
}
