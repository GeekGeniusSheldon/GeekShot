// SPDX-License-Identifier: GPL-3.0-or-later
// (longshot, RX_VK_SPV_PROFILE) gpu/vk/spirv_profile.h through the real back end, without game files or a GPU, for
// tests/test_spv_profile.py: tests/seg_shader_ir.cpp's synthetic programs (its storage, global memory, texel and image buffer, storage
// image, texel codec and fragment programs, built by its own functions: that file is compiled into this one) emitted with this Mac's
// translation (Profile::emulate_null_descriptors, materialize_image_reads and bound_forwarded_depth on; descriptors in pieces and texel
// codecs where the program has them; fetch bounds on, as on every GPU but NVIDIA's), and once more without each feature, each from a
// fresh IR. Every module is written out and its spirv_profile::count printed (COUNTS lines), which test_spv_profile.py checks
// against its own walk of the words. Then the renderer's path, spirv_profile::emit_measured, on another fresh IR:
//   - off (RX_VK_SPV_PROFILE unset): the module the plain emission makes, byte for byte, and nothing measured or kept;
//   - on: the same module, and each feature's words and inlined words measured by emitting the same IR again (MEASURED lines), which
//     must equal what the fresh emissions with and without the feature differ by (FRESH lines);
//   - the measure is kept for the module's line (spirv_profile::take, once) and the line is printed (LINE lines);
// and the line cap: kLines numbers, then the cap's line once, then nothing.
//   spv_profile_ir <output folder>
#define main seg_shader_ir_main
#include "seg_shader_ir.cpp"
#undef main

#include "spirv_profile.h"

namespace {

using Kind = SegEntry::Kind;

/// What vk_shader.cpp make_profile gives the translator on this Mac (MoltenVK 1.4.2, no nullDescriptor)
Profile apple(Profile p) {
    p.emulate_null_descriptors = true;
    p.materialize_image_reads = true;
    p.bound_forwarded_depth = true;
    return p;
}

struct Case {
    std::string name;
    std::function<void(Fixture&)> build;
    Profile profile;
    RuntimeInfo rt;
};

std::vector<u32> fresh(const Case& c, const Profile& p, const RuntimeInfo& rt) {
    Fixture f;
    c.build(f);
    return emit(f, p, rt);
}

void print_counts(const std::string& module, const spirv_profile::Counts& c) {
    std::printf("COUNTS module=%s ok=%d words=%llu functions=%u calls=%u loads=%u stores=%u access_chains=%u image_ops=%u atomics=%u "
                "cas=%u branches=%u labels=%u loops=%u selections=%u switches=%u phis=%u barriers=%u array_lengths=%u "
                "function_vars=%u private_vars=%u largest_words=%llu largest_id=%u entry_words=%llu entry_id=%u inlined=%llu "
                "top_id=%u top_copies=%llu top_words=%llu",
                module.c_str(), c.ok ? 1 : 0, (unsigned long long)c.words, c.functions, c.calls, c.loads, c.stores, c.access_chains,
                c.image_ops, c.atomics, c.cas, c.branches, c.labels, c.loops, c.selections, c.switches, c.phis, c.barriers,
                c.array_lengths, c.function_vars, c.private_vars, (unsigned long long)c.largest_words, c.largest_id,
                (unsigned long long)c.entry_words, c.entry_id, (unsigned long long)c.inlined, c.top_id,
                (unsigned long long)c.top_copies, (unsigned long long)c.top_words);
    for (int k = 0; k < spirv_profile::kCategories; k++)
        std::printf(" %s=%u,%u,%llu,%llu", spirv_profile::category_name(k), c.share[k].functions, c.share[k].calls,
                    (unsigned long long)c.share[k].words, (unsigned long long)c.share[k].inlined);
    std::printf("\n");
}

spirv_profile::Counts counted(const std::string& module, const std::vector<u32>& code) {
    save(module, code);
    const spirv_profile::Counts c{spirv_profile::count(code.data(), code.size())};
    print_counts(module, c);
    if (!c.ok) fail(module, "the profile does not walk the module");
    return c;
}

const char* state_name(spirv_profile::FeatureWords::State s) {
    switch (s) {
    case spirv_profile::FeatureWords::kNotMeasured: return "not-measured";
    case spirv_profile::FeatureWords::kOff: return "off";
    case spirv_profile::FeatureWords::kMeasured: return "measured";
    case spirv_profile::FeatureWords::kFailed: return "failed";
    }
    return "?";
}

void run(const Case& c) {
    using spirv_profile::FeatureWords;
    const std::vector<u32> all{fresh(c, c.profile, c.rt)};
    const spirv_profile::Counts all_counts{counted(c.name + "-all", all)};
    // (each feature off, from a fresh IR: what the feature adds, as the renderer cannot measure it)
    std::array<bool, spirv_profile::kFeatures> on{c.profile.emulate_null_descriptors, c.profile.materialize_image_reads,
                                                  c.profile.bound_forwarded_depth, !c.rt.texel_codecs.empty(), !c.rt.segmented.empty()};
    for (int f = 0; f < spirv_profile::kFeatures; f++) {
        if (!on[f]) {
            std::printf("FRESH case=%s feature=%s state=off\n", c.name.c_str(), spirv_profile::feature_name(f));
            continue;
        }
        Profile p{c.profile};
        RuntimeInfo r{c.rt};
        if (f == spirv_profile::kNnul) p.emulate_null_descriptors = false;
        if (f == spirv_profile::kRord) p.materialize_image_reads = false;
        if (f == spirv_profile::kMsld) p.bound_forwarded_depth = false;
        if (f == spirv_profile::kTxcd) r.texel_codecs.clear();
        if (f == spirv_profile::kSegmented) r.segmented.clear();
        const spirv_profile::Counts off{counted(c.name + "-off-" + spirv_profile::feature_name(f), fresh(c, p, r))};
        std::printf("FRESH case=%s feature=%s state=measured words=%lld inlined=%lld\n", c.name.c_str(), spirv_profile::feature_name(f),
                    (long long)all_counts.words - (long long)off.words, (long long)all_counts.inlined - (long long)off.inlined);
    }
    const auto emit_with = [](Fixture& fixture) {
        return [&fixture](const Profile& q, const RuntimeInfo& r, Backend::Bindings& b) {
            return Backend::SPIRV::EmitSPIRV(r.segmented.empty() ? q : without_compute_subgroups(q), r, fixture.program, b);   // (as emit)
        };
    };
    {   // (off: the one emission, the same words, nothing measured or kept)
        Fixture f;
        c.build(f);
        Backend::Bindings bindings{};
        FeatureWords measured;
        const std::vector<u32> code{spirv_profile::emit_measured(false, 0, c.profile, c.rt, bindings, emit_with(f), &measured)};
        if (code != all) fail(c.name, "emit_measured off made other words than the plain emission");
        if (measured.again != FeatureWords::kNotMeasured) fail(c.name, "emit_measured off measured");
        if (spirv_profile::take(code.data(), code.size()).again != FeatureWords::kNotMeasured) fail(c.name, "emit_measured off kept a measure");
    }
    {   // (on, the module not over the size: the same words, nothing measured)
        Fixture f;
        c.build(f);
        Backend::Bindings bindings{};
        FeatureWords measured;
        const std::vector<u32> code{spirv_profile::emit_measured(true, all.size(), c.profile, c.rt, bindings, emit_with(f), &measured)};
        if (code != all) fail(c.name, "emit_measured on, under the size, made other words than the plain emission");
        if (measured.again != FeatureWords::kNotMeasured) fail(c.name, "emit_measured measured a module not over the size");
    }
    Fixture f;
    c.build(f);
    Backend::Bindings bindings{};
    FeatureWords measured;
    const std::vector<u32> code{spirv_profile::emit_measured(true, 0, c.profile, c.rt, bindings, emit_with(f), &measured)};
    if (code != all) fail(c.name, "emit_measured on made other words than the plain emission");
    std::printf("MEASURED case=%s again=%s again_words=%llu again_inlined=%llu\n", c.name.c_str(), state_name(measured.again),
                (unsigned long long)measured.again_words, (unsigned long long)measured.again_inlined);
    for (int k = 0; k < spirv_profile::kFeatures; k++) {
        const FeatureWords::One& one{measured.feature[k]};
        std::printf("MEASURED case=%s feature=%s state=%s words=%lld inlined=%lld\n", c.name.c_str(), spirv_profile::feature_name(k),
                    state_name(one.state), (long long)one.words, (long long)one.inlined);
    }
    {   // (the same words again, as a seed try may make them: the measure kept, not made again; the same)
        Fixture g;
        c.build(g);
        Backend::Bindings b{};
        FeatureWords again;
        if (spirv_profile::emit_measured(true, 0, c.profile, c.rt, b, emit_with(g), &again) != all) fail(c.name, "a second emission differs");
        bool same{again.again_words == measured.again_words && again.again_inlined == measured.again_inlined};
        for (int k = 0; k < spirv_profile::kFeatures; k++)
            same = same && again.feature[k].state == measured.feature[k].state && again.feature[k].words == measured.feature[k].words &&
                   again.feature[k].inlined == measured.feature[k].inlined;
        if (!same) fail(c.name, "the same words measured otherwise");
    }
    const FeatureWords kept{spirv_profile::take(code.data(), code.size())};
    if (kept.again != measured.again || kept.again_words != measured.again_words) fail(c.name, "the measure was not kept for its line");
    if (spirv_profile::take(code.data(), code.size()).again != FeatureWords::kNotMeasured) fail(c.name, "a kept measure taken twice");
    const std::string text{spirv_profile::line(1, "compute", 0x0123456789abcdefull, 0xfedcba9876543210ull, "compute", all_counts, kept)};
    std::printf("LINE case=%s %s\n", c.name.c_str(), text.c_str());
}

}   // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: spv_profile_ir <output folder>\n");
        return 2;
    }
    out_dir = argv[1];
    std::filesystem::create_directories(out_dir);
    try {
        Backend::SPIRV::fetch_bounds = Backend::SPIRV::fetch_bounds_buffers = true;   // (every GPU but NVIDIA's: mma_layout.h)
        const Profile mac{apple(renderer_profile())};
        Profile codecs{mac};
        codecs.support_texel_codecs = true;
        RuntimeInfo storage{};
        storage.segmented = {{Kind::Storage, 0, 3}};
        RuntimeInfo global{};
        global.segmented = {{Kind::Storage, 0, 3}, {Kind::Table, 1, 2}};
        RuntimeInfo texel{};
        texel.segmented = {{Kind::TexBuf, 0, 3}, {Kind::ImgBuf, 0, 2}};
        RuntimeInfo fragment{};
        fragment.segmented = {{Kind::Storage, 0, 2}};
        RuntimeInfo codec{};
        codec.texel_codecs = {{Kind::TexBuf, 0, TexelCodec::Rgb8Unorm}, {Kind::ImgBuf, 0, TexelCodec::Rgb8Unorm},
                              {Kind::ImgBuf, 1, TexelCodec::Rgb8Unorm}};
        codec.segmented = {{Kind::TexBuf, 0, 3}, {Kind::ImgBuf, 0, 2}, {Kind::ImgBuf, 1, 4}};
        const std::vector<Case> cases{
            {"storage", [](Fixture& x) { build_storage(x, true); }, mac, storage},
            {"global", [](Fixture& x) { build_global(x, false); }, mac, global},
            {"texel", build_texel_run, mac, texel},
            {"images", build_images, mac, {}},
            {"codec", [](Fixture& x) { build_texel_codec(x, 1); }, codecs, codec},
            {"fragment", build_fragment, mac, fragment},
            {"plain-storage", [](Fixture& x) { build_storage(x, true); }, renderer_profile(), {}},   // (another GPU's: nothing on)
        };
        for (const Case& c : cases) run(c);
        // (the cap: kLines numbered lines, the cap's line once, then none)
        int numbered{}, cap_lines{}, last{};
        for (int i = 0; i < spirv_profile::kLines + 5; i++) {
            bool cap_line{};
            const int n{spirv_profile::take_line(&cap_line)};
            numbered += n != 0;
            cap_lines += cap_line;
            if (n) last = n;
            if (n && n != i + 1) fail("cap", "line " + std::to_string(i + 1) + " numbered " + std::to_string(n));
        }
        std::printf("CAP numbered=%d cap_lines=%d last=%d left=%d\n", numbered, cap_lines, last, spirv_profile::lines_left() ? 1 : 0);
        std::printf("INTRO %s\nCAPLINE %s\n", spirv_profile::intro(spirv_profile::kMinWords).c_str(), spirv_profile::cap_reached().c_str());
        // (the widest line: every count at its widest, every word count at the saturation (count saturates there, so a feature's
        // difference is at most that, negative), a long top name, every feature measured)
        spirv_profile::Counts wide;
        wide.ok = true;
        wide.words = wide.largest_words = wide.entry_words = wide.inlined = wide.top_copies = wide.top_words = spirv_profile::kSaturated;
        for (uint32_t* n : {&wide.functions, &wide.calls, &wide.loads, &wide.stores, &wide.access_chains, &wide.image_ops, &wide.atomics,
                            &wide.cas, &wide.branches, &wide.labels, &wide.loops, &wide.selections, &wide.switches, &wide.phis,
                            &wide.barriers, &wide.array_lengths, &wide.function_vars, &wide.private_vars})
            *n = 0xffffffffu;
        for (spirv_profile::Share& s : wide.share) s = {0xffffffffu, 0xffffffffu, spirv_profile::kSaturated, spirv_profile::kSaturated};
        wide.top_id = 0xffffffffu;
        wide.top_name = std::string(64, 'x');
        spirv_profile::FeatureWords widest;
        widest.again = spirv_profile::FeatureWords::kMeasured;
        widest.again_words = widest.again_inlined = spirv_profile::kSaturated;
        for (spirv_profile::FeatureWords::One& one : widest.feature)
            one = {spirv_profile::FeatureWords::kMeasured, -static_cast<int64_t>(spirv_profile::kSaturated),
                   -static_cast<int64_t>(spirv_profile::kSaturated)};
        std::printf("WIDE %s\n", spirv_profile::line(spirv_profile::kLines, "mesh fallback graphics", ~0ull, ~0ull, "fragment", wide, widest).c_str());
    } catch (const std::exception& e) {
        std::printf("FAIL: %s\n", e.what());
        return 1;
    }
    if (failures) {
        std::printf("%d failures\n", failures);
        return 1;
    }
    std::printf("PASS\n");
    return 0;
}
