// The CPU upload's deswizzle (vk_texture.cpp unswizzle_upload, cut): texture_tiles takes whole-GOB 2D levels, the rest
// falls back to texdecode's deswizzle (checked by texdecode.cpp), the result the same either way; a refused level is
// zeroed and said once; texture_tiles::unswizzle refuses short spans and odd geometry.
#include "check.h"
#include "gpu/vk/texture_tiles.h"
#include "texdecode/texdecode.h"
#include "std_all.h"
#include <random>
namespace texture_tiles = mkwvk::texture_tiles;
using texture_tiles::unswizzle;
namespace texdecode = mkwvk::texdecode;
namespace mkwvk::texdecode {
unsigned fallback_calls;
bool counted_deswizzle(std::span<uint8_t> linear, std::span<const uint8_t> swizzled, uint32_t bpb, uint32_t width, uint32_t height,
                       uint32_t depth, uint32_t tile_h, uint32_t tile_d) {
  ++fallback_calls;
  return deswizzle(linear, swizzled, bpb, width, height, depth, tile_h, tile_d);
}
}  // namespace mkwvk::texdecode
unsigned refusals;
void texdecode_refused(const char*, const char*) { ++refusals; }
#define deswizzle counted_deswizzle
#include "cut/tex_unswizzle_upload.inc"
#undef deswizzle

TEST_CASE("the upload equals the reference deswizzle; texture_tiles takes whole GOBs only") {
  std::mt19937 random(817);
  for (unsigned bpb : {1u, 2u, 3u, 4u, 6u, 8u, 12u, 16u})
    for (unsigned width : {8u, 17u, 21u, 32u, 64u, 85u, 128u})
      for (unsigned height : {3u, 8u, 16u, 24u, 72u})
        for (unsigned tile : {0u, 1u, 3u, 5u})
          for (unsigned depth : {1u, 2u}) {
            const unsigned tile_d = depth == 2 ? 1 : 0;
            const size_t pitch = width * bpb, rows = 8u << tile, cols = ((((width + 1u) & ~1u) * bpb) + 63u) / 64u;
            std::vector<uint8_t> input(cols * 64 * rows * ((height + rows - 1) / rows) * depth + 5);
            for (auto& v : input) v = uint8_t(random());
            const auto src = std::span<const uint8_t>(input).subspan(5);
            std::vector<uint8_t> result(pitch * height * depth + 32, 0x7f), ref = result;
            const auto output = std::span(result).subspan(7, pitch * height * depth);
            REQUIRE(texdecode::deswizzle(std::span(ref).subspan(7, output.size()), src, bpb, width, height, depth, tile, tile_d));
            const unsigned before = texdecode::fallback_calls;
            unswizzle_upload(output, src, bpb, width, height, depth, tile, tile_d);
            INFO(bpb, " ", width, "x", height, "x", depth, " tile ", tile);
            REQUIRE(ref == result);
            const bool complete = pitch % 64 == 0 && height % 8 == 0;
            REQUIRE(texdecode::fallback_calls == before + (depth != 1 || !complete));
            REQUIRE(refusals == 0);
            if (depth != 1) continue;
            REQUIRE(unswizzle(output, src, pitch, height, tile) == complete);
            if (complete) {
              REQUIRE_FALSE(unswizzle(output.first(output.size() - 1), src, pitch, height, tile));
              REQUIRE_FALSE(unswizzle(output, src.first(src.size() - 1), pitch, height, tile));
            }
          }
  std::vector<uint8_t> in(512, 0x55), out(64 * 8 * 2, 0x7f);   // (a source shorter than the level: zero, said once)
  unswizzle_upload(out, std::span<const uint8_t>(in).first(100), 1, 64, 8, 2, 0, 1);
  CHECK(refusals == 1);
  CHECK(out == std::vector<uint8_t>(out.size(), 0));
  uint8_t a[512]{};
  CHECK_FALSE(unswizzle(a, a, UINT64_MAX - 63, 8, 0));
  CHECK_FALSE(unswizzle(a, a, 64, 8, 32));
  CHECK_FALSE(unswizzle(a, a, 0, 8, 0));
  CHECK_FALSE(unswizzle(a, a, 64, 0, 0));
}
