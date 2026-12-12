// The overlays over the window's image (gpu/vk/settings/tick.cpp record_overlays): UI's frame (the mods' UI, the start-up
// screen, the settings page) on the painter in one frame and one recording, in order; nothing but ui::idle while none
// shows. A headless shot (record_overlays_image, RX_VK_SHOT_MENU) draws the same with the window's Colour vision mode.
#define EXPECTED_COLOUR_MODE 2
#include "check.h"
#include "std_all.h"
using VkCommandBuffer = int;
using VkImage = int;
using VkImageView = int;
void ui_shot_size(uint32_t w, uint32_t h) { CHECK((w == 640 && h == 360)); }
std::atomic<bool> startup_on{false};
std::string calls;
bool can_draw = true, test_hud = false;
bool test_hud_enabled() { return test_hud; }
void draw_test_context(uint32_t, uint32_t) { calls += "t"; }
float ease_step = 0;
int64_t prof_now() { return 1000; }
namespace paint { struct List; }
namespace ui {
paint::List* frame_list() { return nullptr; }
bool begin(uint32_t, uint32_t) { calls += "b"; return can_draw; }
void idle() { calls += "i"; }
void record(VkCommandBuffer cmd, uint32_t index, uint32_t w, uint32_t h, int colour_mode = 0) {
    CHECK((cmd == 1 && index == 2 && w == 640 && h == 360));
    CHECK(colour_mode == EXPECTED_COLOUR_MODE);
    calls += "r";
}
void record_to(VkCommandBuffer cmd, VkImage image, VkImageView view, uint32_t w, uint32_t h, int colour_mode = 0) {
    CHECK((cmd == 1 && image == 3 && view == 4 && w == 640 && h == 360));
    CHECK(colour_mode == EXPECTED_COLOUR_MODE);
    calls += "r";
}
}
namespace mkwvk::rec {   // (RX_VK_RECORDER: the boundary before each painter's recording, logged as "d")
enum Bound { B_DIRECT };
void boundary(Bound) { calls += "d"; }
}
bool ui_on = false;   // (vk_ui.h: UI's frame has something)
bool ui_shown() { return ui_on; }
void ui_draw(paint::List*) { calls += "2"; }
