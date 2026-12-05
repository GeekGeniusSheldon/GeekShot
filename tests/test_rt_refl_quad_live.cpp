// tests/test_rt_refl_quad_live.py's linker run: gpu/vk/rt_refl_spirv.h links a compiled rt_refl_lookup.frag into a small
// fragment module and writes the result, for spirv-val and the Python checks.
//   test_rt_refl_quad_live <lookup.spv> <module.spv> <out.spv>
#include <cstdio>
#include <vector>

#include "../gpu/vk/rt_refl_spirv.h"

static bool read(const char* path, std::vector<uint32_t>& w) {
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    uint32_t word;
    while (fread(&word, 4, 1, f) == 1) w.push_back(word);
    fclose(f);
    return !w.empty();
}

int main(int argc, char** argv) {
    if (argc != 4) return printf("usage: test_rt_refl_quad_live <lookup.spv> <module.spv> <out.spv>\n"), 2;
    std::vector<uint32_t> lookup, in, out;
    if (!read(argv[1], lookup) || !read(argv[2], in)) return printf("not read\n"), 1;
    const rt_refl_spirv::Lookup lk(lookup.data(), lookup.size());
    if (!lk.ok) return printf("the lookup: %s\n", lk.why), 1;
    const char* why = "";
    if (!rt_refl_spirv::patch(in, out, lk, 1, &why)) return printf("not patched: %s\n", why), 1;
    FILE* f = fopen(argv[3], "wb");
    const bool ok = f && fwrite(out.data(), 4, out.size(), f) == out.size();
    if (f) fclose(f);
    if (!ok) return printf("not written\n"), 1;
    printf("ok\n");
    return 0;
}
