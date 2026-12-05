// The keys and buttons UI's input goes by (vk_ui.cpp): which gamepad buttons confirm and go back, and a held key's
// repeats. Plain arithmetic.
#pragma once

#include <cstdint>

namespace mkwvk::ui_keys {

// (the gamepad's face buttons by position, as vk_api.h's HOS_PAD_SOUTH ... HOS_PAD_NORTH)
enum { kSouth = 0, kEast = 1, kWest = 2, kNorth = 3 };

/// a and b: the pad positions the Switch's A and B are bound to (-1 none); *confirm, *back: UI's, so it answers to A and
/// B as the game does. A binding it cannot use (none, or not a face button) falls back to the bottom button confirming
/// and the right one going back
inline void confirm_back(int a, int b, int* confirm, int* back) {
    const bool face_a = a >= kSouth && a <= kNorth, face_b = b >= kSouth && b <= kNorth;
    *confirm = face_a ? a : kSouth;
    *back = face_b && b != *confirm ? b : *confirm == kEast ? kSouth : kEast;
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
