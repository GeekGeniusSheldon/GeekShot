// vk_memory.cpp's publish_tex_spans (cut): the texture spans are looked over for ageing once a present, not at each
// submission; a span noted mid-present is published by the next; one unused for 1800 presents is dropped with its shadow.
#include "check.h"
#include "std_all.h"
struct Spans : std::map<uint64_t, std::pair<uint64_t, uint64_t>> {   // (lo -> hi, last present; walks counted)
  int walks = 0;
  iterator begin() { return walks++, std::map<uint64_t, std::pair<uint64_t, uint64_t>>::begin(); }
};
Spans tex_spans;
std::vector<std::pair<uint64_t, uint64_t>> tex_merged, tex_cap_ranges, dropped;
bool tex_spans_changed = false;
uint64_t tex_merged_bytes = 0, cap_ranges_ver = 0;
std::mutex shadow_mu, cap_ranges_mu;
void shadow_drop_range(uint64_t lo, uint64_t hi) { dropped.push_back({lo, hi}); }
#include "cut/tex_spans_publish.inc"

TEST_CASE("spans aged every 64 presents; unused for 1800 presents, dropped") {
  tex_spans.try_emplace(0x1000, 0x3000, 100), tex_spans.try_emplace(0x8000, 0x9000, 100);
  tex_spans_changed = true;
  publish_tex_spans(100);
  CHECK((tex_cap_ranges.size() == 2 && tex_merged_bytes == 0x3000 && cap_ranges_ver == 1 && !tex_spans_changed));
  const int after_first = tex_spans.walks;
  for (int i = 0; i < 19; i++) publish_tex_spans(100);
  CHECK((tex_spans.walks == after_first && cap_ranges_ver == 1 && dropped.empty()));
  tex_spans.try_emplace(0x20000, 0x21000, 100);
  tex_spans_changed = true;
  publish_tex_spans(100);
  CHECK((tex_cap_ranges.size() == 3 && tex_merged_bytes == 0x4000 && cap_ranges_ver == 2 && dropped.empty()));
  const int same_present = tex_spans.walks;
  publish_tex_spans(101), publish_tex_spans(163);
  CHECK((tex_spans.walks == same_present && cap_ranges_ver == 2));
  publish_tex_spans(164), publish_tex_spans(164);
  CHECK((tex_spans.walks == same_present + 1 && cap_ranges_ver == 2));
  tex_spans[0x8000].second = 1500;
  publish_tex_spans(1900);
  CHECK((dropped.empty() && tex_cap_ranges.size() == 3));
  publish_tex_spans(1964);
  CHECK(dropped == std::vector<std::pair<uint64_t, uint64_t>>{{0x1000, 0x3000}, {0x20000, 0x21000}});
  CHECK((tex_spans.size() == 1 && tex_cap_ranges.size() == 1 && tex_cap_ranges[0].first == 0x8000 && tex_merged_bytes == 0x1000));
  CHECK((cap_ranges_ver == 3 && !tex_spans_changed));
}
