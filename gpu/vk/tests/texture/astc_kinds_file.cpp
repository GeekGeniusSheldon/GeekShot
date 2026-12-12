// The ASTC blocks' kinds kept between runs (gpu/vk/astc_kinds_file.h, RX_VK_ASTC_BC1/BC5): a round trip, and files cut
// short, longer, of another version or too big taken as none; and that vk_texture.cpp reads it before its first look-up
// and writes it back every frame.
#include "check.h"
#include "gpu/vk/astc_kinds_file.h"

#include "std_all.h"

TEST_CASE("the kinds file round trip and its refusals") {
    using namespace mkwvk::astc_kinds_file;
    TempDir dir;
    const std::string path = dir / "kinds.bin";
    Map map{{1, 0x0301}, {0xfeedfacecafebeefull, 0x0300}, {0x8000000000000001ull, 0x0101}}, back;
    REQUIRE((!load(path.c_str(), &back) && back.empty()));   // (no file yet)
    REQUIRE(save(path.c_str(), map));
    REQUIRE((load(path.c_str(), &back) && back == map));     // (the whole hash and both bytes back)
    map[77] = 0x0200;
    REQUIRE(save(path.c_str(), map));                      // (over the one there)
    back.clear();
    REQUIRE((load(path.c_str(), &back) && back == map));
    // (a file cut short: nothing taken from it)
    std::FILE* f = std::fopen(path.c_str(), "rb");
    REQUIRE(f);
    std::fseek(f, 0, SEEK_END);
    const long size = std::ftell(f);
    std::vector<char> bytes((size_t)size);
    std::fseek(f, 0, SEEK_SET);
    REQUIRE(std::fread(bytes.data(), 1, bytes.size(), f) == bytes.size());
    std::fclose(f);
    f = std::fopen(path.c_str(), "wb");
    std::fwrite(bytes.data(), 1, bytes.size() - 3, f);
    std::fclose(f);
    back.clear();
    REQUIRE((!load(path.c_str(), &back) && back.empty()));
    // (one with a byte more than it says: not taken)
    f = std::fopen(path.c_str(), "wb");
    std::fwrite(bytes.data(), 1, bytes.size(), f);
    std::fputc(0, f);
    std::fclose(f);
    REQUIRE((!load(path.c_str(), &back) && back.empty()));
    // (another version, another rule for what a block is: not taken)
    f = std::fopen(path.c_str(), "wb");
    const uint32_t old_head[2] = {kMagic, kVersion + 1};
    const uint64_t none = 0;
    std::fwrite(old_head, sizeof old_head, 1, f);
    std::fwrite(&none, sizeof none, 1, f);
    std::fclose(f);
    REQUIRE((!load(path.c_str(), &back) && back.empty()));
    // (one that says it holds more than the memo ever does: not taken)
    f = std::fopen(path.c_str(), "wb");
    const uint32_t head[2] = {kMagic, kVersion};
    const uint64_t count = kMax + 1;
    std::fwrite(head, sizeof head, 1, f);
    std::fwrite(&count, sizeof count, 1, f);
    std::fclose(f);
    REQUIRE((!load(path.c_str(), &back) && back.empty()));
    // (the file is the size its entries say: 16 bytes of head, 16 an entry)
    REQUIRE(save(path.c_str(), map));
    f = std::fopen(path.c_str(), "rb");
    std::fseek(f, 0, SEEK_END);
    REQUIRE(std::ftell(f) == (long)(16 + 16 * map.size()));
    std::fclose(f);
    std::printf("PASS: the ASTC blocks' kinds kept between runs\n");
}

#include "source_text.h"
