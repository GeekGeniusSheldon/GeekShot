// gpu/vk/vk_ui.cpp popout_keys: the hosts' marked Page Up/Down and list-key repeats reach the UI as navigation repeats,
// Enter confirms once and never repeats, a rejected repeat or text leaves the controller prompts alone.
#include "check.h"
#include "gpu/vk/vk_api.h"
#include "gpu/vk/ui_draw.h"
#include <algorithm>
#include <iterator>
#include "cut/popout_vk.inc"
uint32_t reserved_keys[8] = {};
static bool pad_last = false;
#include "cut/popout_ui.inc"

TEST_CASE("pop-out keys through the renderer") {
    MkwVkPopout pop{};
    pop.nkeys = 1, pop.keys[0] = VK_RETURN, pop.nrepeats = 5;
    const uint16_t sent[] = {VK_PRIOR, VK_NEXT, VK_DOWN, 'S', VK_RETURN};
    for (int i = 0; i < 5; i++) pop.repeats[i] = MKW_VK_POPOUT_REPEAT | sent[i];
    MkwUiInput in{};
    std::vector<uint16_t> keys, repeats;
    std::string typed;
    popout_keys(in, keys, repeats, typed, pop, 0);
    const uint16_t expected[] = {VK_PRIOR, VK_NEXT, VK_DOWN, 'S'};
    REQUIRE(in.nrepeat_keys == std::size(expected));
    CHECK(std::equal(std::begin(expected), std::end(expected), in.repeat_keys));
    CHECK(keys == std::vector<uint16_t>({VK_RETURN}));
    CHECK(in.nav == MKW_UI_NAV_CONFIRM);
    keys.clear(), repeats.clear();
    in = {};
    popout_keys(in, keys, repeats, typed, pop, MKW_UI_OUT_LISTENS);   // (a Keybind listening: the fresh press only)
    CHECK(keys == std::vector<uint16_t>({VK_RETURN}));
    CHECK(repeats.empty());

    MkwVkPopout rej{};
    rej.nrepeats = 1, rej.repeats[0] = MKW_VK_POPOUT_REPEAT | VK_F2, rej.ntext = 1, rej.text[0] = 0x7F;
    in = {};
    in.nav = MKW_UI_NAV_DOWN;
    keys.clear(), repeats.clear();
    pad_last = true;
    popout_keys(in, keys, repeats, typed, rej, 0);
    CHECK(pad_last);
    CHECK(in.nav == MKW_UI_NAV_DOWN);
    CHECK((keys.empty() && repeats.empty()));
    popout_keys(in, keys, repeats, typed, rej, MKW_UI_OUT_TEXT);
    CHECK((pad_last && typed.empty()));
    rej.text[0] = 'x';
    popout_keys(in, keys, repeats, typed, rej, MKW_UI_OUT_TEXT);
    CHECK((!pad_last && typed == "x"));
}
