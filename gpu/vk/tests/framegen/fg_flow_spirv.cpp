// gpu/vk/shaders/fg_flow.comp compiled by glslang now: Vulkan 1.2 SPIR-V that validates, the same bytes twice, its LDS
// tiles in Workgroup memory (<= 16 KB at RADIUS 8, <= 32 KB at RADIUS 16) behind an OpControlBarrier, SpecId 0 (RADIUS)
// kept, no Function-scope pa[64]; and the untiled fallback (FG_FLOW_UNTILED=1) with no Workgroup memory and SpecId 0.
#include "check.h"
#include "std_all.h"
#include <tuple>
namespace {
std::vector<uint32_t> compile(const TempDir& dir, const std::string& name, const std::string& defines) {
    const std::string out = dir / name;
    const int r = run_command(std::string("\"") + LS_GLSLANG + "\" -V --target-env vulkan1.2 " + defines + " -o \"" + out +
                              "\" \"" + repo_path("gpu/vk/shaders/fg_flow.comp") + "\"");
    REQUIRE_MESSAGE(r == 0, "glslang failed on fg_flow.comp ", defines);
    CHECK_MESSAGE(run_command(std::string("\"") + LS_SPIRV_VAL + "\" --target-env vulkan1.2 \"" + out + "\"") == 0,
                  "spirv-val on fg_flow.comp ", defines);
    const std::string bytes = read_file(out);
    REQUIRE(bytes.size() >= 20);
    REQUIRE(bytes.size() % 4 == 0);
    std::vector<uint32_t> w(bytes.size() / 4);
    std::memcpy(w.data(), bytes.data(), bytes.size());
    REQUIRE(w[0] == 0x07230203u);
    return w;
}
struct Module {
    std::map<uint32_t, std::vector<uint32_t>> types;   // (id: OpTypeInt/Float {kind, width}, OpTypeArray {2, elem, len})
    std::map<uint32_t, std::pair<uint32_t, uint32_t>> ptrs;
    std::map<uint32_t, std::vector<uint32_t>> consts;   // (id: {0 const, value} {1 spec, default} {2 specop, op, operands...})
    std::map<uint32_t, uint32_t> spec_ids;
    std::vector<uint32_t> wg_vars, fn_vars;   // (their pointer types)
    int barriers = 0;
    explicit Module(const std::vector<uint32_t>& w) {
        for (size_t i = 5; i < w.size();) {
            const uint32_t n = w[i] >> 16, op = w[i] & 0xffff;
            REQUIRE_MESSAGE((n && i + n <= w.size()), "malformed instruction");
            const uint32_t* a = &w[i + 1];
            if (op == 21) types[a[0]] = {0, a[1]};
            else if (op == 22) types[a[0]] = {1, a[1]};
            else if (op == 28) types[a[0]] = {2, a[1], a[2]};
            else if (op == 32) ptrs[a[0]] = {a[1], a[2]};
            else if (op == 43) consts[a[1]] = {0, a[2]};
            else if (op == 50) consts[a[1]] = {1, a[2]};
            else if (op == 52) { std::vector<uint32_t> v{2}; v.insert(v.end(), a + 2, a + n - 1); consts[a[1]] = v; }
            else if (op == 71 && n >= 4 && a[1] == 1) spec_ids[a[0]] = a[2];
            else if (op == 59 && a[2] == 4) wg_vars.push_back(a[0]);
            else if (op == 59 && a[2] == 7) fn_vars.push_back(a[0]);
            else if (op == 224) barriers++;
            i += n;
        }
    }
    bool has_spec0() const {
        for (auto& [id, s] : spec_ids) if (s == 0) return true;
        return false;
    }
    uint64_t eval(uint32_t id, uint64_t radius) const {
        auto it = consts.find(id);
        REQUIRE_MESSAGE(it != consts.end(), "cannot evaluate array length id ", id);
        const auto& c = it->second;
        if (c[0] == 0) return c[1];
        if (c[0] == 1) { auto s = spec_ids.find(id); return s != spec_ids.end() && s->second == 0 ? radius : c[1]; }
        const uint64_t x = eval(c[2], radius), y = eval(c[3], radius);
        if (c[1] == 128) return x + y;
        if (c[1] == 130) return x - y;
        if (c[1] == 132) return x * y;
        FAIL("unsupported OpSpecConstantOp ", c[1]);
        return 0;
    }
};
}  // namespace

TEST_CASE("fg_flow.comp's SPIR-V: deterministic, valid, LDS tiles behind a barrier, RADIUS a spec constant") {
    TempDir dir;
    const auto w1 = compile(dir, "fg_flow_1.spv", ""), w2 = compile(dir, "fg_flow_2.spv", "");
    CHECK_MESSAGE(w1 == w2, "two glslang runs differed");
    const Module m(w1);
    CHECK_MESSAGE(m.has_spec0(), "lost SpecId 0 (RADIUS)");
    CHECK_MESSAGE(m.barriers >= 1, "no OpControlBarrier after the LDS load");
    REQUIRE_MESSAGE(!m.wg_vars.empty(), "no Workgroup (shared) variables");
    for (uint32_t p : m.fn_vars) {
        auto pt = m.ptrs.find(p);
        if (pt == m.ptrs.end()) continue;
        auto t = m.types.find(pt->second.second);
        if (t != m.types.end() && t->second[0] == 2)
            CHECK_MESSAGE(m.eval(t->second[2], 8) < 16, "a Function-scope array (register spill)");
    }
    for (auto [radius, limit] : {std::pair<uint64_t, uint64_t>{8, 16384}, {16, 32768}}) {
        uint64_t total = 0;
        for (uint32_t p : m.wg_vars) {
            auto pt = m.ptrs.find(p);
            REQUIRE(pt != m.ptrs.end());
            auto t = m.types.find(pt->second.second);
            REQUIRE_MESSAGE((t != m.types.end() && t->second[0] == 2), "a Workgroup variable that is not an array");
            auto e = m.types.find(t->second[1]);
            REQUIRE_MESSAGE((e != m.types.end() && e->second[0] <= 1), "unexpected Workgroup element type");
            total += m.eval(t->second[2], radius) * (e->second[1] / 8);
        }
        CAPTURE(radius);
        CHECK(total <= limit);
    }
}

TEST_CASE("fg_flow.comp untiled (FG_FLOW_UNTILED=1): no Workgroup memory, SpecId 0 kept") {
    TempDir dir;
    const Module m(compile(dir, "fg_flow_untiled.spv", "-DFG_FLOW_UNTILED=1"));
    CHECK(m.has_spec0());
    CHECK(m.wg_vars.empty());
}
