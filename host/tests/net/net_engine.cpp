// Mods' network engine in a run with no builder (host/net_engine.c, compiled as it is): its address rule's special
// ranges; and MkwVkHost's builder op (version 51) then version 54-56's members, together and in order (gpu/vk/vk_api.h).
#include "check.h"
#include "source_text.h"
#include <regex>

extern "C" {
void game_free(void* p) { std::free(p); }
int game_builder_net_channel(void) { return -1; }
int game_builder_net_running(void) { return 0; }
int game_system_ipc(int i, const char** pattern) { (void)i, (void)pattern; return 0; }
int bnet_peer_refused(const char* text, int lan);
}

TEST_CASE("the in-process engine's address rule") {
    CHECK((bnet_peer_refused("192.0.0.8", 0) && bnet_peer_refused("192.88.99.1", 0)));   // (192.0.0/24, 192.88.99/24: local)
    CHECK((bnet_peer_refused("[2002:c0a8:0101::1]", 0) && !bnet_peer_refused("2002:cb00:7105::1", 0)));   // (6to4 of a private)
    CHECK((!bnet_peer_refused("203.0.113.5", 0) && !bnet_peer_refused("192.0.1.1", 0)));
}

TEST_CASE("MkwVkHost's builder op, then version 54-56's members, together and in order") {
    const std::string api = read_repo_file("gpu/vk/vk_api.h");
    std::smatch v;
    REQUIRE(std::regex_search(api, v, std::regex(R"(#define MKWVK_API_VERSION (\d+))")));
    CHECK(std::stoi(v[1]) >= 51);
    const std::string host = api.substr(src_at(api, "typedef struct MkwVkHost"));
    std::vector<std::string> members;
    const std::string table = host.substr(0, host.find("} MkwVkHost;"));
    const std::regex member(R"(\(\*(\w+)\))");
    for (std::sregex_iterator m(table.begin(), table.end(), member), end; m != end; ++m) members.push_back((*m)[1]);
    const std::vector<std::string> run = {"builder_perf_send", "game_texture_replacement", "game_texture_replacement_image",
                                          "game_texture_replacement_free", "game_post_report", "game_world_draws", "game_world_models"};
    CHECK(std::search(members.begin(), members.end(), run.begin(), run.end()) != members.end());
}
