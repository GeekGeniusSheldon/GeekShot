#include "gpu/vk/shot_publish.h"

#include <algorithm>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <fstream>
#include <string>
#include <vector>

namespace shot_publish = mkwvk::shot_publish;
using shot_publish::no_replace;
using shot_publish::Result;

void logf(const char*, ...) {}
/* PRODUCTION */

static std::string read(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), {});
}

int main() {
    const auto folder = std::filesystem::current_path();
    const auto staged = folder / "capture.part";
    const auto destination = folder / "companion.png";
    std::ofstream(staged, std::ios::binary) << "complete PNG";
    std::ofstream(destination, std::ios::binary) << "previous PNG";
    assert(no_replace(staged, destination) == Result::occupied);
    assert(read(destination) == "previous PNG");
    assert(read(staged) == "complete PNG");

    std::filesystem::remove(destination);
    assert(no_replace(staged, destination) == Result::published);
    assert(read(destination) == "complete PNG");
    if (std::filesystem::exists(staged)) std::filesystem::remove(staged);
    assert(no_replace(staged, folder / "missing.png") == Result::failed);
    assert(!std::filesystem::exists(folder / "missing.png"));

    const auto unicode_folder = folder / std::filesystem::path(u8"capture-\u6355\u7372");
    std::filesystem::create_directory(unicode_folder);
    const auto primary = unicode_folder / "capture.png";
    const uint8_t annotated[] = {91, 42, 15, 255};
    const uint8_t clean[] = {11, 42, 15, 255};
    std::string companion_name;
    assert(write_shot_pair(shot_utf8(primary), annotated, clean, 1, 1, companion_name) == 1);
    const auto companion = std::filesystem::path(std::u8string(companion_name.begin(), companion_name.end()));
    assert(companion.parent_path() == unicode_folder);
    const auto marked_png = read(primary), clean_png = read(companion);
    assert(marked_png.substr(1, 3) == "PNG" && clean_png.substr(1, 3) == "PNG" && marked_png != clean_png);
    std::string refused;
    assert(write_shot_pair(shot_utf8(primary), clean, annotated, 1, 1, refused) == 0);
    assert(refused.empty() && read(primary) == marked_png && read(companion) == clean_png);
    assert(std::distance(std::filesystem::directory_iterator(unicode_folder), std::filesystem::directory_iterator()) == 2);
}
