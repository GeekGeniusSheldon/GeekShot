// A sparse texture's upload that runs out of staging memory part-way binds what it queued first (vk_texture.cpp upload_inner):
// left queued, the next flush, made for another texture, bound that memory into the other texture's image.
#include "check.h"
#include "src_rules.h"

TEST_CASE("every return false after the first staging call flushes the sparse binds queued before it") {
    const std::string tex = read_repo_file("gpu/vk/vk_texture.cpp");
    const size_t at = src_at(tex, "bool upload_inner(Texture& tex, const Ranges* dirty, uint64_t* moved) {");
    const std::string body = tex.substr(at, tex.find("\n}\n", at) - at);
    const size_t queued = src_at(body, "texture_resident_queue(&tex");
    const size_t from = src_at(body, "const Staging st = staging(");
    REQUIRE(from < queued);
    const std::string loop = body.substr(from, queued - from);
    int returns = 0;
    for (size_t r = loop.find("return false;"); r != std::string::npos; r = loop.find("return false;", r + 1), returns++) {
        const std::string before = loop.substr(r > 400 ? r - 400 : 0, r > 400 ? 400 : r);
        CHECK_MESSAGE(src_has(before.substr(before.rfind('{')), "texture_resident_flush(&tex);"), "a return at ", r);
    }
    CHECK(returns > 0);
    src_lacks(body, {"if (!st.buffer) return false;"});
}
