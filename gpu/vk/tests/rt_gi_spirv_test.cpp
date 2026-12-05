// rt_gi_spirv.h alone: each module named is patched and written beside it as <name>.gi.spv, for spirv-val.
//   clang++ -std=c++20 -I.. rt_gi_spirv_test.cpp -o rt_gi_spirv_test && rt_gi_spirv_test <module.spv> ...
// The modules come out of a local program cache (game data: they stay local).
#include <cstdio>
#include <string>

#include "rt_gi_spirv.h"

int main(int argc, char** argv) {
    int bad = 0;
    for (int i = 1; i < argc; i++) {
        std::vector<uint32_t> in, out;
        FILE* f = fopen(argv[i], "rb");
        if (!f) { printf("%s: not read\n", argv[i]); bad++; continue; }
        fseek(f, 0, SEEK_END);
        in.resize((size_t)ftell(f) / 4);
        fseek(f, 0, SEEK_SET);
        const size_t got = fread(in.data(), 4, in.size(), f);
        fclose(f);
        const char* why = "";
        if (got != in.size() || !rt_gi_spirv::patch(in, out, &why)) { printf("%s: left alone: %s\n", argv[i], why); continue; }
        const std::string to = std::string(argv[i]) + ".gi.spv";
        f = fopen(to.c_str(), "wb");
        if (!f || fwrite(out.data(), 4, out.size(), f) != out.size()) { printf("%s: not written\n", to.c_str()); bad++; }
        if (f) fclose(f);
        printf("%s: patched, %zu -> %zu words\n", argv[i], in.size(), out.size());
    }
    return bad;
}
