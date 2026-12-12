// Which argument of the game's command line is its image (host/hos_main.c's argument loop): not the mods' --mod-dev or
// --mod-tests <folder> (`mod run` passes --mod-dev with no image: "cannot open --mod-dev").
#include "check.h"
#include "prepare_args.h"
static const char* hos_romfs_dir;
static int hos_trace;
int rx_prepare_shaders(void) { return 0; }
static int arg_loop(int argc, char** argv, const char*& image) {
#include "cut/game_image_arg.inc"
    return -1;
}
static std::string image_of(std::vector<std::string> args) {
    args.insert(args.begin(), "game");
    std::vector<char*> v;
    for (auto& a : args) v.push_back(a.data());
    v.push_back(nullptr);
    const char* image = NULL;
    CHECK(arg_loop((int)args.size(), v.data(), image) == -1);
    (void)hos_romfs_dir, (void)hos_trace;
    return image ? image : "(none)";
}

TEST_CASE("the image among the arguments") {
    const std::pair<std::vector<std::string>, const char*> cases[] = {
        {{"image.bin"}, "image.bin"}, {{"--mod-dev"}, "(none)"}, {{"--mod-dev", "image.bin"}, "image.bin"},
        {{"image.bin", "--mod-dev"}, "image.bin"}, {{"--mod-tests", "a-folder"}, "(none)"},
        {{"--mod-tests", "a-folder", "image.bin"}, "image.bin"}, {{"--romfs", "a-folder", "--set", "a/b:c=1", "--mod-dev"}, "(none)"}};
    for (const auto& [args, want] : cases) CHECK(image_of(args) == want);
}
