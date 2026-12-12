// The screenshots' publication (shot_publish.h no_replace; vk_replay.cpp write_shot_pair, cut): a staged file published only
// where none is, a marked and clean pair written beside each other in a Unicode folder, a refused pair leaving both alone.
#include "check.h"
#include "gpu/vk/shot_publish.h"
#include "std_all.h"
#include <exception>
#include <fstream>
namespace shot_publish = mkwvk::shot_publish;
using shot_publish::no_replace;
using shot_publish::Result;
void logf(const char*, ...) {}
#include "cut/shot_pair_writer.inc"
static std::string read(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), {});
}

TEST_CASE("a capture is published without replacing a file, and a pair written beside it in a folder of any name") {
    TempDir tmp;
    const auto folder = tmp.path;
    const auto staged = folder / "capture.part";
    const auto destination = folder / "companion.png";
    std::ofstream(staged, std::ios::binary) << "complete PNG";
    std::ofstream(destination, std::ios::binary) << "previous PNG";
    CHECK(no_replace(staged, destination) == Result::occupied);
    CHECK(read(destination) == "previous PNG");
    CHECK(read(staged) == "complete PNG");
    std::filesystem::remove(destination);
    CHECK(no_replace(staged, destination) == Result::published);
    CHECK(read(destination) == "complete PNG");
    if (std::filesystem::exists(staged)) std::filesystem::remove(staged);
    CHECK(no_replace(staged, folder / "missing.png") == Result::failed);
    CHECK(!std::filesystem::exists(folder / "missing.png"));
    const auto unicode_folder = folder / std::filesystem::path(u8"capture-\u6355\u7372");
    std::filesystem::create_directory(unicode_folder);
    const auto primary = unicode_folder / "capture.png";
    const uint8_t annotated[] = {91, 42, 15, 255};
    const uint8_t clean[] = {11, 42, 15, 255};
    std::string companion_name;
    CHECK(write_shot_pair(shot_utf8(primary), annotated, clean, 1, 1, companion_name) == 1);
    const auto companion = std::filesystem::path(std::u8string(companion_name.begin(), companion_name.end()));
    CHECK(companion.parent_path() == unicode_folder);
    const auto marked_png = read(primary), clean_png = read(companion);
    CHECK((marked_png.substr(1, 3) == "PNG" && clean_png.substr(1, 3) == "PNG" && marked_png != clean_png));
    std::string refused;
    CHECK(write_shot_pair(shot_utf8(primary), clean, annotated, 1, 1, refused) == 0);
    CHECK((refused.empty() && read(primary) == marked_png && read(companion) == clean_png));
    CHECK(std::distance(std::filesystem::directory_iterator(unicode_folder), std::filesystem::directory_iterator()) == 2);
}
