// The keys UI takes from the window's queue (vk_ui.cpp take_keys, drop_untaken_keys: cut): a debug page's own key is
// left for the game with the menu closed, so it closes the page (#2434); keys pressed in play are dropped, not given to
// the menu when it opens again; a press as the menu takes the keyboard is kept.
#include "check.h"
#include "source_text.h"
#include "gpu/vk/vk_ui_keys.h"
#include <algorithm>
#include <atomic>
#include <iterator>
#include <vector>
enum { VK_UP = 0x26, VK_DOWN = 0x28, VK_LEFT = 0x25, VK_RIGHT = 0x27, VK_RETURN = 0x0D, VK_ESCAPE = 0x1B, VK_PRIOR = 0x21, VK_NEXT = 0x22, VK_DELETE = 0x2E };
enum { MKW_UI_NAV_UP = 1, MKW_UI_NAV_DOWN = 2, MKW_UI_NAV_LEFT = 4, MKW_UI_NAV_RIGHT = 8, MKW_UI_NAV_CONFIRM = 16, MKW_UI_NAV_BACK = 32,
       MKW_UI_NAV_TAB_PREV = 64, MKW_UI_NAV_TAB_NEXT = 128, MKW_UI_NAV_RESET = 256 };
enum : uint32_t { MKW_UI_IN_POINTER_IN = 2, MKW_UI_IN_POINTER_STILL = 1024 };
struct MkwUiInput { uint32_t nav; };
namespace ui_keys = mkwvk::ui_keys;
static bool held[256];   // (the keys down, as GetAsyncKeyState reads them)
static int GetAsyncKeyState(int vk) { return held[vk & 255] ? 0x8000 : 0; }
static int queue[256];   // (the window's latched presses)
static int take(int vk) { const int g = queue[vk]; return queue[vk] = 0, g; }
static struct { int (*take_key_press)(int); } host_v{take}, *host = &host_v;
static bool pad_last = true;
static uint32_t reserved_keys[8];   // (the game's keys of this present, ui_begin)
static void reserve(int vk, bool on) { reserved_keys[vk >> 5] = on ? reserved_keys[vk >> 5] | 1u << (vk & 31) : reserved_keys[vk >> 5] & ~(1u << (vk & 31)); }
#define MKW_UI_OUT_LISTENS 2048u
std::atomic<uint32_t> asked{0};
static bool keys_taken;
#include "cut/ui_take_keys.inc"
#include "cut/ui_repeat_keys.inc"
static std::vector<uint16_t> present(bool takes) {   // (as ui_tick: take_keys while the keys are UI's, then the drop)
  keys_taken = false;
  MkwUiInput in{};
  std::vector<uint16_t> keys;
  if (takes) take_keys(in, keys);
  drop_untaken_keys();
  return keys;
}

TEST_CASE("a debug page's key is left in the queue with the menu closed") {
  reserve('K', true);   // (Enemy Names' Open debug page on K)
  queue['K'] = queue['J'] = 1;
  MkwUiInput in{};
  std::vector<uint16_t> keys;
  take_keys(in, keys);
  CHECK(keys == std::vector<uint16_t>{'J'});
  CHECK(queue['K'] == 1);
  reserve('K', false);   // (the menu open: its page takes K)
  keys.clear();
  take_keys(in, keys);
  CHECK((keys == std::vector<uint16_t>{'K'} && queue['K'] == 0));
}

TEST_CASE("keys pressed in play don't move the menu when it opens") {
  present(true);
  reserve('K', true), reserve(0x70, true);   // (a debug page's key and F1: the game's this present)
  for (int i = 0; i < 100; i++) {
    queue['W'] = queue['A'] = queue['S'] = queue['D'] = queue[' '] = queue['K'] = queue[0x70] = 1;
    present(false);
    REQUIRE((queue['K'] == 1 && queue[0x70] == 1));
  }
  reserve('K', false), queue['K'] = 0;
  CHECK(present(true).empty());
  queue['W'] = 1, present(false);
  queue['D'] = 1;
  CHECK(present(true) == std::vector<uint16_t>{'D'});
  CHECK(src_has(src_block(read_repo_file("gpu/vk/vk_ui.cpp"), "void ui_tick()"), "~DropUntaken() { drop_untaken_keys(); }"));
}

// the renderer's held keys: the letters that repeat are the four at W A S D's places on the Keyboard layout's keyboard, as
// UI's output names them (MkwUiOutput.moves, repeat_moves); AZERTY's Z and Q move held and its A, a tab key there, changes
// the tab once
static int64_t at = 0;
/// Key vk pressed and held 0.4 s, then let go: whether a repeat of it came (and the moves it gave)
static bool repeats(int vk, uint32_t* nav = nullptr) {
  const int64_t ms = 1000000;
  MkwUiInput in{};
  std::vector<uint16_t> keys{(uint16_t)vk};
  held[vk] = true;
  repeat_keys(in, keys, true, (at += 1000) * ms);
  keys.clear(), in.nav = 0;
  repeat_keys(in, keys, true, (at += 400) * ms);
  const bool got = std::count(keys.begin(), keys.end(), (uint16_t)vk) == 1;
  if (nav) *nav = in.nav;
  held[vk] = false, keys.clear();
  repeat_keys(in, keys, true, (at += 100) * ms);
  CHECK(keys.empty());
  return got;
}

TEST_CASE("the held keys that repeat are the Keyboard layout's moves") {
  uint32_t nav = 0;
  // (QWERTY, and an older game's output, all 0: W A S D)
  const uint8_t us[4] = {0, 0, 0, 0}, azerty[4] = {'Z', 'Q', 'S', 'D'}, dvorak[4] = {0xBC, 'A', 'O', 'E'};
  repeat_moves(us);
  CHECK((repeats('W') && repeats('A') && repeats('S') && repeats('D')));
  CHECK((!repeats('Q') && !repeats('E') && !repeats('Z')));   // (the tab keys: one press)
  CHECK((repeats(VK_UP, &nav) && nav == MKW_UI_NAV_UP));
  repeat_moves(azerty);
  CHECK((repeats('Z') && repeats('Q') && repeats('S') && repeats('D')));
  CHECK(!repeats('A'));   // (AZERTY's A is the previous tab: held, one press, not the tabs flicking by)
  CHECK((!repeats('W') && !repeats('E')));
  repeat_moves(dvorak);
  CHECK((repeats(0xBC) && repeats('O') && repeats('E') && repeats('A')));
  CHECK((!repeats('W') && !repeats('S') && !repeats('D')));
  CHECK(repeats(VK_NEXT));
  asked = MKW_UI_OUT_LISTENS;   // (a Keybind listens: no repeat is a key chosen)
  CHECK(!repeats('O'));
  asked = 0;
}

TEST_CASE("a move key the layout changes does not repeat from the old key's hold") {
  const uint8_t us[4] = {0, 0, 0, 0}, azerty[4] = {'Z', 'Q', 'S', 'D'};
  repeat_moves(us);
  MkwUiInput in{};
  std::vector<uint16_t> keys{'W'};
  held['W'] = true;
  repeat_keys(in, keys, true, (at += 1000) * 1000000);   // (W pressed and held: its repeat is running)
  repeat_moves(azerty);                                  // (the layout is AZERTY now: that slot is Z's)
  held['W'] = false, held['Z'] = true;                   // (Z already down, never pressed through the window)
  keys.clear();
  repeat_keys(in, keys, true, (at += 2000) * 1000000);
  CHECK(keys.empty());
  held['Z'] = false;
  repeat_keys(in, keys, true, (at += 100) * 1000000);
  repeat_moves(us);
}

// the handoff: ui_tick gives the output's moves to the repeats right after ui_present fills them
TEST_CASE("ui_tick hands UI's output moves to the repeats") {
  const std::string tick = src_block(read_repo_file("gpu/vk/vk_ui.cpp"), "void ui_tick()");
  const size_t present = tick.find("host->ui_present(&in, tw, th, &out)"), moves = tick.find("repeat_moves(out.moves);");
  CHECK((present != std::string::npos && moves != std::string::npos && present < moves));
}

TEST_CASE("a delayed first cursor sample after a controller reopen is not a move") {
  menu_pointer_moved(true, 0, 0);
  CHECK_FALSE(menu_pointer_moved(false, 12, 20));
  CHECK(menu_pointer_moved(false, 15, 20));
  // No pointer callback while closed or during the first frames of the new menu.
  menu_pointer_moved(true, 0, 0);
  CHECK_FALSE(menu_pointer_moved(false, 500, 200));
  CHECK(menu_pointer_moved(false, 500, 212));
}

TEST_CASE("the mouse is still while the host's count of its moves stays the same") {
  CHECK_FALSE(pointer_still(7));   // (the first read)
  CHECK(pointer_still(7));
  CHECK_FALSE(pointer_still(8));
  CHECK(pointer_still(8));
  CHECK_FALSE(pointer_still(0));   // (a host that does not count them: never said to be still)
  CHECK_FALSE(pointer_still(0));
}

TEST_CASE("a mouse left out of the window that leaves fullscreen is still, until it moves") {
  const uint32_t in = MKW_UI_IN_POINTER_IN, still = MKW_UI_IN_POINTER_STILL;
  CHECK(pointer_flags(true, 20) == in);
  CHECK(pointer_flags(true, 20) == (in | still));
  CHECK(pointer_flags(false, 20) == still);   // (the window no longer covers it)
  CHECK(pointer_flags(true, 20) == (in | still));
  CHECK(pointer_flags(false, 21) == 0);   // (moved out by the player)
}
