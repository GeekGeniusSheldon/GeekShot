// rt_refl_spirv.h alone: each module named is patched and written beside it as <name>.refl.spv, for spirv-val.
//   clang++ -std=c++20 -I.. rt_refl_spirv_test.cpp -o rt_refl_spirv_test
//   rt_refl_spirv_test [--set N] [--gi] <module.spv> ...        (--gi: rt_gi_spirv.h's patch first, as vk_progcache.cpp does)
//   rt_refl_spirv_test --cache <run folder> [--val <spirv-val> <every Nth>]
// --cache: every fragment module of a program cache (longshot_programs.bin),
// counted by what the patch says of it; with --val every Nth patched module is written to a temporary file and checked.
// The modules are game data: they stay local.
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>

#include "rt_gi_spirv.h"
#include "rt_refl_spirv.h"
#include "shaders/rt_refl_lookup_frag_spv.h"

static bool write(const std::string& to, const std::vector<uint32_t>& w) {
    FILE* f = fopen(to.c_str(), "wb");
    const bool ok = f && fwrite(w.data(), 4, w.size(), f) == w.size();
    if (f) fclose(f);
    return ok;
}

int main(int argc, char** argv) {
    const rt_refl_spirv::Lookup lk(RT_REFL_LOOKUP_FRAG_SPV, sizeof RT_REFL_LOOKUP_FRAG_SPV / 4);
    if (!lk.ok) return printf("the lookup: %s\n", lk.why), 1;
    uint32_t set = 1;
    bool gi = false;
    int bad = 0;
    for (int i = 1; i < argc; i++) {
        const std::string arg = argv[i];
        if (arg == "--set" && i + 1 < argc) { set = (uint32_t)atoi(argv[++i]); continue; }
        if (arg == "--gi") { gi = true; continue; }
        if (arg == "--cache" && i + 1 < argc) {
            const std::string run = argv[++i];
            std::string val;
            int every = 0;
            if (i + 3 < argc && std::string(argv[i + 1]) == "--val") val = argv[i + 2], every = atoi(argv[i + 3]), i += 3;
            FILE* f = fopen((run + "/longshot_programs.bin").c_str(), "rb");
            if (!f) return printf("no program cache in %s\n", run.c_str()), 1;
            std::map<std::string, long long> said;
            std::vector<uint8_t> buf(64 << 20);
            std::vector<uint32_t> in, mid, out;
            long long modules = 0, fragments = 0, patched = 0, checked = 0, invalid = 0, carry = 0;
            // (modules are found by their magic and walked to their last OpFunctionEnd, as progspv.py does; a module cut by
            // the buffer's end is read again from its start)
            for (;;) {
                const size_t got = fread(buf.data() + carry, 1, buf.size() - (size_t)carry, f);
                const size_t have = (size_t)carry + got;
                if (!have) break;
                size_t at = 0, keep = have;
                while (at + 20 <= have) {
                    if (memcmp(&buf[at], "\x03\x02\x23\x07", 4)) { at++; continue; }
                    size_t p = at + 20, last = 0;
                    bool cut = false;
                    uint32_t model = ~0u;
                    while (true) {
                        if (p + 4 > have) { cut = got != 0; break; }
                        uint32_t w;
                        memcpy(&w, &buf[p], 4);
                        const uint32_t count = w >> 16, op = w & 0xffff;
                        if (!count || op > 7000) break;
                        if (p + (size_t)count * 4 > have) { cut = got != 0; break; }
                        if (op == 15) memcpy(&model, &buf[p + 4], 4);
                        p += (size_t)count * 4;
                        if (op == 56) last = p;
                    }
                    if (cut) { keep = at; break; }
                    if (!last) { at += 4; continue; }
                    modules++;
                    if (model == 4) {
                        fragments++;
                        in.resize((last - at) / 4);
                        memcpy(in.data(), &buf[at], last - at);
                        const char* why = "";
                        const std::vector<uint32_t>* src = &in;
                        if (gi && rt_gi_spirv::patch(in, mid)) src = &mid;
                        if (rt_refl_spirv::patch(*src, out, lk, src == &mid ? 2 : 1, &why)) {
                            patched++;
                            if (every && patched % every == 0) {
                                const std::string tmp = run + "/rt_refl_test.spv";
                                write(tmp, out);
                                checked++;
                                if (system(("\"\"" + val + "\" --target-env vulkan1.3 --scalar-block-layout \"" + tmp + "\"\"").c_str())) {   // (cmd takes the outer quotes off)
                                    invalid++;
                                    write(run + "/rt_refl_test_bad" + std::to_string(invalid) + ".spv", out);
                                }
                                remove(tmp.c_str());
                            }
                        } else {
                            said[why]++;
                        }
                    }
                    at = last;
                }
                if (!got) break;
                carry = (long long)(have - keep);
                memmove(buf.data(), buf.data() + keep, (size_t)carry);
                if (keep == have) carry = 0;
            }
            fclose(f);
            printf("%lld modules, %lld fragment, %lld patched, %lld checked, %lld invalid\n", modules, fragments, patched, checked, invalid);
            for (const auto& s : said) printf("  left alone, %s: %lld\n", s.first.c_str(), s.second);
            bad += (int)invalid;
            continue;
        }
        std::vector<uint32_t> in, mid, out;
        FILE* f = fopen(argv[i], "rb");
        if (!f) { printf("%s: not read\n", argv[i]); bad++; continue; }
        fseek(f, 0, SEEK_END);
        in.resize((size_t)ftell(f) / 4);
        fseek(f, 0, SEEK_SET);
        const size_t got = fread(in.data(), 4, in.size(), f);
        fclose(f);
        const char* why = "";
        const bool with_gi = gi && rt_gi_spirv::patch(in, mid);
        if (got != in.size() || !rt_refl_spirv::patch(with_gi ? mid : in, out, lk, with_gi ? 2 : set, &why)) {
            printf("%s: left alone: %s\n", argv[i], why);
            continue;
        }
        const std::string to = std::string(argv[i]) + ".refl.spv";
        if (!write(to, out)) { printf("%s: not written\n", to.c_str()); bad++; }
        printf("%s: patched%s, %zu -> %zu words\n", argv[i], with_gi ? " (after gi's)" : "", in.size(), out.size());
    }
    return bad;
}
