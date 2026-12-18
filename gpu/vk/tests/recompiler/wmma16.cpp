// HMMA_nx2 through 16x16x16 cooperative matrices (AMD RDNA 3/4: mma_layout.h mma_wmma16): the pieces are wired in their
// functions (Sirit's store, the probe, the emitter, the program cache's stamp, the network gate, full subgroups only), and
// the tile layout DefineWmma16MatrixFunction and DefineWmma16PairFunction emit, read from their lanes' stores, multiplied
// as the device does (row major A and C, column major B, stride 8 words), gives each lane the console's fragment (PTX
// m16n8k16) of A*B+C. File-wide needles are in wiring.toml.
#include <regex>
#include <string>
#include <vector>

#include "check.h"
#include "text_checks.h"

static const std::string kSpirv = "gpu/vk/eden/shader_recompiler/backend/spirv/";

TEST_CASE("WMMA16 is wired where it runs") {
    const std::string arith = read_repo_file("gpu/vk/sirit/src/instructions/arithmetic.cpp");
    CHECK_MESSAGE(!src_has(must_block(arith, "Id Module::OpCooperativeMatrixStoreKHR("), "OpId{"),
                  "OpCooperativeMatrixStoreKHR has no result id, yet one is written");
    const std::string coop = read_repo_file("gpu/vk/vk_coopmat.cpp");
    const std::string init = must_block(coop, "void coopmat_init(");
    CHECK_MESSAGE((src_has(init, "shape16") &&
                   std::regex_search(init, std::regex(R"(if \(!shape && shape16\) \{[^\n]*\n\s*wmma16_init\(\);)"))),
                  "coopmat_init does not take the 16x16x16 path when 16x8x16 is missing");
    const std::string wi = must_block(coop, "void wmma16_init(");
    CHECK_MESSAGE(src_has(wi, "test_multiply_wmma16()"), "wmma16_init does not check the multiply");
    CHECK_MESSAGE(src_has(must_block(coop, "std::vector<uint32_t> build_shader("), "extra_interfaces"),
                  "the probe's workgroup tiles are not entry point interfaces");
    const std::string warp = read_repo_file(kSpirv + "emit_spirv_warp.cpp");
    const std::string mul = must_block(warp, "Id EmitMatrixMulAddF16(");
    CHECK_MESSAGE((src_has(mul, "ctx.wmma16_function") && src_has(mul, "ctx.software_matrix_function.value != 0")),
                  "EmitMatrixMulAddF16 does not call the function that was defined");
    // (the network gate: vk_shader.cpp feeds Wmma16Fits into game_upscale_policy::network_left_out, which keeps out on AMD only
    // what the WMMA16 tiles do not run)
    const std::string shader = read_repo_file("gpu/vk/vk_shader.cpp");
    const std::string translate = must_block(shader, "void translate_into(");
    const std::string gate_block = must_block(translate, "if (game_upscale_policy::network_left_out(kept_one, gate)) {");
    const std::string gate_code = std::regex_replace(gate_block, std::regex("//[^\\n]*|/\\*[\\s\\S]*?\\*/"), "");
    CHECK_MESSAGE((src_has(translate, "gate.networks_left_out = dev.policy.networks_left_out;") &&
                   src_has(translate, "Wmma16Fits(profile_pinned(uint64_t(wg[0]) * wg[1] * wg[2]), t->program)") &&
                   src_has(gate_code, "p.ready.store(true, std::memory_order_release);") &&
                   src_has(gate_code, "return;") &&
                   !std::regex_search(gate_code, std::regex("\\bthrow\\b"))),
                  "a network the WMMA16 tiles do not run is kept on AMD, or fails to publish p.ready and return without throwing");
    const std::string policy = read_repo_file("gpu/vk/game_upscale_policy.h");
    const std::string nlo = must_block(policy, "inline bool network_left_out(");
    CHECK_MESSAGE(src_has(nlo, "in.networks_left_out && !(in.mma_wmma16 && in.wmma16_fits)"),
                  "network_left_out does not gate non-kept AMD networks on Wmma16Fits");
    CHECK_MESSAGE(std::regex_search(wi, std::regex(R"(if \(!dev\.vk13\.computeFullSubgroups\) \{[^}]*software_multiplies)")),
                  "wmma16_init turns the tiles on without full compute subgroups");
    const size_t full = src_at(wi, "computeFullSubgroups"), on_full = src_at(wi, "mma_wmma16_full_subgroups = true;"),
                 on = src_at(wi, "mma_wmma16 = true;");
    CHECK_MESSAGE((full < on_full && on_full < on), "wmma16_init turns the tiles on before it knows of full subgroups");
    const std::string fn = must_block(warp, "bool DefineWmma16MatrixFunction(");
    const std::string call = "if (!Wmma16Fits(ctx.profile, program)) return false;";
    CHECK_MESSAGE((src_has(fn, call) && src_has(fn, "const u32 threads") && fn.find(call) < fn.find("const u32 threads")),
                  "DefineWmma16MatrixFunction does not take its tiles exactly where Wmma16Fits says");
    const std::string fits = must_block(warp, "bool Wmma16Fits(");
    const size_t threads = fits.find("const uint64_t threads");
    const std::string gate = threads == std::string::npos ? "" : fits.substr(0, threads);
    CHECK_MESSAGE((src_has(fits, "profile.support_explicit_workgroup_layout") && src_has(fits, "mma_wmma16_shared_limit")),
                  "Wmma16Fits does not follow the explicit layout and the shared memory limit");
    CHECK_MESSAGE((src_has(gate, "!mma_wmma16_full_subgroups") && src_has(gate, "program.workgroup_size[0] % 32 != 0") &&
                   src_has(gate, "return false;")),
                  "DefineWmma16MatrixFunction runs the tiles in a workgroup whose subgroups may lack lanes");
    CHECK_MESSAGE((src_has(gate, "program.stage != Stage::Compute") && src_has(fits, "32ull * mma_wmma16_max_subgroups")),
                  "WMMA16 must use a pinned compute workgroup within the subgroup limit");
    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp");
    const std::string pin = must_block(draw, "void pin_subgroup(");
    CHECK_MESSAGE((src_has(pin, "!(workgroup_x % 32) && dev.vk13.computeFullSubgroups") &&
                   src_has(pin, "REQUIRE_FULL_SUBGROUPS_BIT")),
                  "pin_subgroup no longer asks for full subgroups where the tiles are used");
    CHECK_MESSAGE(src_count(draw, "pin_subgroup(st, p.workgroup[0]") == 1, "a compute pipeline is not pinned with its workgroup width");
}

// ---- the tiles: A, B's two halves and C in 4 regions of 128 words, each word two halves ----

static int a_val(int r, int k) { return ((r * 7 + k * 3 + 1) % 5) - 2; }
static int b_val(int k, int n) { return ((k * 5 + n * 11 + 2) % 4) - 1; }
static int c_val(int r, int n) { return ((r * 3 + n * 13) % 9) - 4; }
static int region_of(const std::string& r) {
    return r == "region_a" ? 0 : r == "region_b_lo" ? 1 : r == "region_b_hi" ? 2 : r == "region_c" ? 3 : -1;
}
struct Store { int region, rows, words; std::string value, mat; int idx; };
struct Word { bool set = false; int h[2] = {0, 0}; };

// (D = A (B_lo + B_hi) + C over the tiles as the device reads them; how many of the lanes' elements, at the console's
// positions for the columns asked, are not A*B+C)
static int wrong(const std::vector<Word>& mem, int columns) {
    bool unset = false;   // (a word of the whole 16x16 product no lane wrote: wrong, whatever is read)
    const auto half = [&](int base, int index) {
        const Word& w = mem[base + index / 2];
        unset = unset || !w.set;
        return w.h[index & 1];
    };
    const auto row = [&](int base, int r, int c) { return half(base, r * 16 + c); };
    const auto col = [&](int base, int r, int c) { return half(base, c * 16 + r); };
    int d[16][16];
    for (int r = 0; r < 16; r++)
        for (int n = 0; n < 16; n++) {
            d[r][n] = row(384, r, n);
            for (int k = 0; k < 16; k++) d[r][n] += row(0, r, k) * (col(128, k, n) + col(256, k, n));
        }
    int bad = unset ? 1 : 0;
    for (int t = 0; t < 32; t++) {
        const int g = t / 4, i = t % 4;
        for (int part = 0; part < columns / 8; part++)
            for (int e = 0; e < 4; e++) {
                const int r = g + (e >> 1) * 8, n = 2 * i + (e & 1) + part * 8;
                int want = c_val(r, n);
                for (int k = 0; k < 16; k++) want += a_val(r, k) * b_val(k, n);
                bad += d[r][n] != want;
            }
    }
    return bad;
}

TEST_CASE("the WMMA16 tiles give A*B+C at the console's positions") {
    const std::string warp = read_repo_file(kSpirv + "emit_spirv_warp.cpp");
    const std::string fn = must_block(warp, "bool DefineWmma16MatrixFunction(");
    std::vector<Store> stores;
    const std::regex store_re(
        R"(store\(word\((region_\w+), (\d+), (\d+)\), (part\((matrix_\w), (\d)\)|zero|mma_wmma16_fast \? part\(matrix_b, 1\) : zero)\);)");
    for (std::sregex_iterator m(fn.begin(), fn.end(), store_re), end; m != end; ++m)
        stores.push_back({region_of((*m)[1]), std::stoi((*m)[2]), std::stoi((*m)[3]), (*m)[4], (*m)[5],
                          (*m)[6].matched ? std::stoi((*m)[6]) : 0});
    REQUIRE_MESSAGE(stores.size() >= 14, "the lanes' stores were not found");
    CHECK_MESSAGE((src_has(fn, "stride{imm(8)}") && src_has(fn, "region * 128 + plus_rows * 8 + plus_words")),
                  "the tile addressing changed");
    std::vector<Word> mem(512);
    for (int t = 0; t < 32; t++) {
        const int g = t / 4, i = t % 4;
        // (the console's fragments, vk_coopmat.cpp console_a/b/c, as pairs of halves per word)
        int a[8], b[4], c[4];
        for (int e = 0; e < 8; e++) a[e] = a_val(g + ((e >> 1) & 1) * 8, 2 * i + (e & 1) + (e >> 2) * 8);
        for (int e = 0; e < 4; e++) b[e] = b_val(2 * i + (e & 1) + (e >> 1) * 8, g), c[e] = c_val(g + (e >> 1) * 8, 2 * i + (e & 1));
        for (const Store& s : stores) {
            REQUIRE(s.region >= 0);
            Word& w = mem[s.region * 128 + s.rows * 8 + s.words + g * 8 + i];
            w.set = true;
            if (s.value == "zero" || s.value.rfind("mma_wmma16_fast", 0) == 0) {
                w.h[0] = w.h[1] = 0;
                continue;
            }
            const int* f = s.mat.back() == 'a' ? a : s.mat.back() == 'b' ? b : c;
            w.h[0] = f[2 * s.idx], w.h[1] = f[2 * s.idx + 1];
        }
    }
    bool written = true;
    for (int w = 0; w < 128; w++) written = written && mem[w].set && mem[384 + w].set;
    CHECK_MESSAGE(written, "A or C tiles have words no lane writes");
    CHECK_MESSAGE(wrong(mem, 8) == 0, "elements of D are not A*B+C at the console's positions");

    // DefineWmma16PairFunction's 16x16 N-paired layout ([B0|B1], [C0|C1] -> [D0|D1], 256 elements)
    const std::string pfn = must_block(warp, "void DefineWmma16PairFunction(");
    std::vector<Store> pstores;
    const std::regex pstore_re(R"(store\(pword\((region_\w+), (\d+), (\d+)\), (part\((p[abc]\d?), (\d)\)|zero)\);)");
    for (std::sregex_iterator m(pfn.begin(), pfn.end(), pstore_re), end; m != end; ++m)
        pstores.push_back({region_of((*m)[1]), std::stoi((*m)[2]), std::stoi((*m)[3]), (*m)[4], (*m)[5],
                           (*m)[6].matched ? std::stoi((*m)[6]) : 0});
    REQUIRE_MESSAGE(pstores.size() >= 16, "the paired lanes' stores were not found");
    std::vector<Word> pmem(512);
    for (int t = 0; t < 32; t++) {
        const int g = t / 4, i = t % 4;
        int fa[8], fb0[4], fb1[4], fc0[4], fc1[4];
        for (int e = 0; e < 8; e++) fa[e] = a_val(g + ((e >> 1) & 1) * 8, 2 * i + (e & 1) + (e >> 2) * 8);
        for (int e = 0; e < 4; e++) {
            fb0[e] = b_val(2 * i + (e & 1) + (e >> 1) * 8, g), fb1[e] = b_val(2 * i + (e & 1) + (e >> 1) * 8, g + 8);
            fc0[e] = c_val(g + (e >> 1) * 8, 2 * i + (e & 1)), fc1[e] = c_val(g + (e >> 1) * 8, 2 * i + (e & 1) + 8);
        }
        for (const Store& s : pstores) {
            REQUIRE(s.region >= 0);
            Word& w = pmem[s.region * 128 + s.rows * 8 + s.words + g * 8 + i];
            w.set = true;
            if (s.value == "zero") {
                w.h[0] = w.h[1] = 0;
                continue;
            }
            const int* f = s.mat == "pa" ? fa : s.mat == "pb0" ? fb0 : s.mat == "pb1" ? fb1 : s.mat == "pc0" ? fc0 : fc1;
            REQUIRE((s.mat == "pa" || s.mat == "pb0" || s.mat == "pb1" || s.mat == "pc0" || s.mat == "pc1"));
            w.h[0] = f[2 * s.idx], w.h[1] = f[2 * s.idx + 1];
        }
    }
    bool pwritten = true;
    for (const Word& w : pmem) pwritten = pwritten && w.set;
    CHECK_MESSAGE(pwritten, "paired tiles have words no lane writes");
    CHECK_MESSAGE(wrong(pmem, 16) == 0, "elements of paired [D0|D1] are not A*[B0|B1]+[C0|C1]");
}
