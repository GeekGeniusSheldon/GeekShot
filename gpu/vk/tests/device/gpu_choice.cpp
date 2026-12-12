// The GPU device row (gpu/vk/gpu_choice.h, vk_main.cpp pick_device): Auto or the n-th usable GPU, saved as the card itself
// (vendor:device:n-th of that model) and found where it is in this run's list; RX_VK_DEVICE over the row.
#include "check.h"
#include "gpu/vk/gpu_choice.h"
using namespace mkwvk::gpu_choice;

TEST_CASE("the row's choice") {
    CHECK(menu_device(0, 2) == -1);
    CHECK(menu_device(1, 2) == 0);
    CHECK(menu_device(2, 2) == 1);
    CHECK(menu_device(2, 1) == -1);
    CHECK(menu_device(-1, 2) == -1);
    CHECK(menu_device(1, 0) == -1);
    const std::vector<Card> laptop = {{0x8086, 0xa7a0}, {0x10de, 0x2820}}, swapped = {{0x10de, 0x2820}, {0x8086, 0xa7a0}};
    const std::vector<Card> twins = {{0x1002, 0x744c}, {0x8086, 0xa7a0}, {0x1002, 0x744c}};
    CHECK(card_id(laptop, 1) == "10de:2820:0");
    CHECK(card_id(laptop, 0) == "8086:a7a0:0");
    CHECK(card_id(laptop, -1).empty());
    CHECK(card_id(laptop, 2).empty());
    CHECK(menu_of_card(laptop, "10de:2820:0") == 2);
    CHECK(menu_of_card(swapped, "10de:2820:0") == 1);
    CHECK(menu_of_card({{0x8086, 0xa7a0}}, "10de:2820:0") == 0);
    CHECK(menu_of_card({}, "10de:2820:0") == 0);
    CHECK(card_id(twins, 0) == "1002:744c:0");
    CHECK(card_id(twins, 2) == "1002:744c:1");
    CHECK(menu_of_card(twins, "1002:744c:0") == 1);
    CHECK(menu_of_card(twins, "1002:744c:1") == 3);
    CHECK(menu_of_card(laptop, "10de:2820:1") == 2);
    CHECK(menu_of_card(twins, card_id(twins, 1)) == 2);
    CHECK(menu_of_card(swapped, card_id(swapped, 0)) == 1);
    for (const char* bad : {"", "10de", "10de:2820", "10de:2820:0x", "10de:2820:-1", "nvidia"}) CHECK(menu_of_card(laptop, bad) == 0);
}
