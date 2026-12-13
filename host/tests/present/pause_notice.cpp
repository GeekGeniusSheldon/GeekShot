// HOS_OPT_GAME_PAUSED (host/nn_vi.c hos_vi_game_pause_notice, issue 3851): the renderer is told when the game's own pause
// goes up or away, once a change, never for the title or a load; every present asks, and the renderer's notices take it to
// the mirrors' long-idle clock (gpu/vk/settings/actions.cpp, memory_game_paused). The cut is the real function; the
// game's menu state and rx_option_set are stand-ins; the id is vk_api.h's.
#include "check.h"
#include "source_text.h"

#include <vector>
#include "gpu/vk/vk_api.h"   // (HOS_OPT_GAME_PAUSED)

namespace {

int menu_up, title_up, loading;
int game_menu_up(void) { return menu_up; }
int game_title_up(void) { return title_up; }
int game_loading(void) { return loading; }
std::vector<std::pair<int, int>> sent;   // (each rx_option_set: id, value)
void rx_option_set(int id, int value) { sent.emplace_back(id, value); }

#include "cut/pause_notice.inc"

/// The game's menu state now, then one present's notice: the values sent by it
std::vector<int> present(int menu, int title, int load) {
    menu_up = menu, title_up = title, loading = load;
    const size_t before = sent.size();
    hos_vi_game_pause_notice();
    std::vector<int> v;
    for (size_t i = before; i < sent.size(); ++i) {
        CHECK(sent[i].first == HOS_OPT_GAME_PAUSED);
        v.push_back(sent[i].second);
    }
    return v;
}

}  // namespace

TEST_CASE("the game's pause is told when it comes and goes, once a change, never for the title or a load") {
    using V = std::vector<int>;
    CHECK(present(1, 1, 0) == V{0});   // (the title: the game's menu up, not its pause; the first present tells its state)
    CHECK(present(1, 1, 0).empty());
    CHECK(present(0, 0, 1).empty());   // (a load)
    CHECK(present(1, 0, 1).empty());   // (a menu over a load: not paused)
    CHECK(present(0, 0, 0).empty());   // (play)
    CHECK(present(1, 0, 0) == V{1});   // (the pause menu opens)
    for (int i = 0; i < 100; ++i) CHECK(present(1, 0, 0).empty());   // (held: nothing more)
    CHECK(present(0, 0, 0) == V{0});   // (closed: the first present after it)
    CHECK(present(0, 0, 0).empty());
    CHECK(present(1, 0, 0) == V{1});
    CHECK(present(1, 1, 0) == V{0});   // (back to the title from the pause: not paused)
}

TEST_CASE("every present asks, and the renderer takes the notice to the mirrors' clock (issue 3851)") {
    const std::string vi = read_repo_file("host/nn_vi.c");
    CHECK(src_has(src_block(vi, "void hos_vi_native_presented("), "hos_vi_game_pause_notice();"));
    const std::string set = src_block(read_repo_file("gpu/vk/settings/actions.cpp"), "void renderer_option_set(int id, int value) {");
    const size_t at = set.find("if (id == HOS_OPT_GAME_PAUSED) {"), stored = set.find("memory_game_paused(value != 0);", at),
                 back = set.find("return;", at);
    REQUIRE(at != std::string::npos);
    CHECK(stored != std::string::npos);
    CHECK(back != std::string::npos);
    CHECK(stored < back);
}
