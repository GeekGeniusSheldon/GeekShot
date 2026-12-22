// The keys and buttons UI's input goes by (vk_ui.cpp): which gamepad buttons confirm and go back, and a held key's
// repeats. Plain arithmetic.
#pragma once

#include <cstdint>

namespace mkwvk::ui_keys {

// (the gamepad's face buttons by position, as vk_api.h's HOS_PAD_SOUTH ... HOS_PAD_NORTH)
enum { kSouth = 0, kEast = 1, kWest = 2, kNorth = 3 };

// (vk_api.h's HOS_PAD_UP ... HOS_PAD_RIGHT, the D-pad, and HOS_PAD_LS_UP ... HOS_PAD_LS_RIGHT, the left stick pushed that
//  way: host/nn_hid.c pads_read)
constexpr int kUp = 11, kDown = 12, kLeft = 13, kRight = 14, kStickUp = 22, kStickDown = 23, kStickLeft = 24,
              kStickRight = 25;

/// The pads' inputs (raw: 1 << HOS_PAD_*) as UI's four moves, bits 0 to 3 up, down, left, right: the D-pad, and the left
/// stick pushed that way when stick (the Insert menu open). Not in play: there the stick walks Link, and a mod's debug
/// page shown beside the game must not move with him
inline uint32_t pad_ways(uint32_t raw, bool stick) {
    constexpr int dpad[4] = {kUp, kDown, kLeft, kRight}, left_stick[4] = {kStickUp, kStickDown, kStickLeft, kStickRight};
    uint32_t ways = 0;
    for (int i = 0; i < 4; i++)
        if ((raw >> dpad[i] & 1) || (stick && (raw >> left_stick[i] & 1))) ways |= 1u << i;
    return ways;
}

/// The menu's moves from the pads, present by present: which are held (for the repeats) and which were pressed. A way is
/// held, the stick's too, whether or not the menu takes the stick, so a stick already pushed as the menu opens (Link
/// walking) is no press: it moves the menu once let go and pushed again, as the D-pad held through the opening does
struct PadWays {
    uint32_t held = 0;   // (every way held at the last present, the left stick's too: pad_ways(raw, true))
    /// raw: the pads' inputs (1 << HOS_PAD_*); stick: the Insert menu open (pad_ways). *down: the moves held now; the
    /// moves pressed this present
    uint32_t tick(uint32_t raw, bool stick, uint32_t* down) {
        *down = pad_ways(raw, stick);
        const uint32_t pressed = *down & ~held;
        held = pad_ways(raw, true);
        return pressed;
    }
};

/// a and b: the pad positions the Switch's A and B are bound to (-1 none); *confirm, *back: UI's, so it answers to A and
/// B as the game does. A binding it cannot use (none, or not a face button) falls back to the bottom button confirming
/// and the right one going back
inline void confirm_back(int a, int b, int* confirm, int* back) {
    const bool face_a = a >= kSouth && a <= kNorth, face_b = b >= kSouth && b <= kNorth;
    *confirm = face_a ? a : kSouth;
    *back = face_b && b != *confirm ? b : *confirm == kEast ? kSouth : kEast;
}

/// Which popped-out window has the UI's focus, of the one with the system's (`focused`, 0 none): it, until a button of
/// the controller is pressed. The controller is never a popped-out window's, so the UI's focus goes back with it to the
/// game's picture (the Insert menu, a page, a mod's window opened there since), until the player clicks or types in the
/// popped-out window again, or its focus changes. `held`: the controller's inputs down; `used`: a click, a key or text in
/// it since the last present; `captures`: a field is typed into or a Keybind listens, which keeps the focus where it is
struct PopoutFocus {
    uint64_t window = 0;
    uint32_t held_before = 0;
    bool away = false;
    uint64_t tick(uint64_t focused, uint32_t held, bool used, bool captures) {
        const bool press = (held & ~held_before) != 0;
        held_before = held;
        if (focused != window || used) away = false;
        window = focused;
        if (focused && press && !used && !captures) away = true;
        return away ? 0 : focused;
    }
};

struct FaceButtons {
    int confirm = kSouth, back = kEast, compact = -1, face = -1;
    bool custom = false;
};

inline bool insert_face_route(bool modal, bool hosting, bool popout_focused) {
    return modal && hosting && !popout_focused;
}

/// Use the Insert override only for Insert. Other surfaces read the game's original A and B bindings.
template<class MenuPair, class GameBinding>
FaceButtons face_buttons(bool insert, MenuPair menu_pair, GameBinding game_binding) {
    FaceButtons pair;
    if (insert) {
        const int packed = menu_pair();
        const int a = (packed >> 4) & 15, b = packed & 15, compact = (packed >> 8) & 15;
        if (a != b && a <= kNorth && b <= kNorth) {
            pair.confirm = a;
            pair.back = b;
            if (compact <= kNorth) pair.compact = compact;
            pair.face = ((packed >> 13) & 7) - 1;
            pair.custom = (packed & (1 << 12)) != 0;
            return pair;
        }
    }
    confirm_back(game_binding(0), game_binding(1), &pair.confirm, &pair.back);
    return pair;
}

/// Keep Back alone when both custom menu choices were pressed together. Defaults keep the game's layout behavior.
inline uint32_t menu_face_presses(uint32_t press, int confirm, int back, bool custom) {
    return custom && (press >> back & 1) ? press & ~(1u << confirm) : press;
}

/// A held key's or button's repeats: the first after 0.35 s, then 12 a second, 30 a second once held 1.5 s. Only a hold
/// whose press was taken repeats: one already down as a page opens, or one the keyboard row refused, does not.
struct HeldRepeats {
    int64_t since = 0, next = 0;
    bool taken = false;
    /// pressed: its press taken this present; down: held now; now: ns. Whether a repeat is due.
    bool tick(bool pressed, bool down, int64_t now) {
        if (pressed) taken = true, since = now, next = now + 350000000LL;
        if (!down) taken = false;
        if (!taken || pressed || now < next) return false;
        next = now + (now - since > 1500000000LL ? 33000000LL : 83000000LL);
        return true;
    }
};

} // namespace mkwvk::ui_keys
