// A state list record with variant 0 and no answers or questions stands for the variant nothing bound makes: state_list_prepare
// prepares it with seed_plain_of, only when its own variant is not found, and finds it loaded by its answers (#2134).
#include "check.h"
#include "src_rules.h"

TEST_CASE("plain records are prepared with the variant nothing bound makes, after their own, and once") {
    const std::string shader = read_repo_file("gpu/vk/vk_shader.cpp");
    src_has_all(src_block(shader, "static const Program* seed_variant_made("), {"if (questions) questions_in = questions"});
    src_has_all(src_block(shader, "const Program* seed_plain_of("), {"nullptr, nullptr"});
    src_has_all(src_block(shader, "const Program* seed_variant_of("), {"&questions, &answers"});
    src_has_all(src_block(shader, "const Program* program_find_plain("),
                {"texture_answers == slots", "canonical_answer(*p, a, declared_of(*p, a))"});
    CHECK(src_count(src_block(shader, "void record_answers(Program& p, const NvnState& s, bool textures, const std::vector<Program::Answer>& texel) {"), "declared_answer(p, k, i,") == 2);
    const std::string prep = repo_block("gpu/vk/vk_draw.cpp", "void state_list_prepare(");
    src_has_all(prep, {"!r.variant && !r.nanswers && !r.nquestions", "seed_plain_of("});
    const size_t found = src_at(prep, "const Program* p = program_find_portable(key, r.variant);", src_at(prep, "plain_of.emplace"));
    CHECK(src_at(prep, "if (!p && plain(r))", found) - found <= 120);
    CHECK(src_has(prep.substr(found), "program_find_plain(key)"));
    const size_t q = src_at(prep, "std::vector<size_t> variant_of;");
    src_has_all(prep.substr(q, src_at(prep, "total = want.size() + variant_of.size();", q) - q), {"!(plain(r) && program_find_plain(key))"});
}
