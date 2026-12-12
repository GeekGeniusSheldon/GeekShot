// (longshot) The GPU's clock on the Steam Deck: whether the renderer asks amdgpu for a stable power state (vk_gpu_clock.cpp
// asks), and which. On by default on the Steam Deck (choose: Adapt's rule, the standard state and the peak where the game
// waits for the GPU); RX_VK_GPU_CLOCK=peak holds the peak throughout, as before; RX_VK_GPU_CLOCK=0 leaves the clocks to the
// driver. The rules
// alone: no Vulkan, no system calls (gpu/vk/tests/device/gpu_clock.cpp).
//
// The Deck's automatic clocks hold its GPU at about 1040 MHz of its 1600 in play, while the GPU is what the frame waits for:
// 99% busy, the APU at about 9 W of its 15 W cap (Kokiri Forest, 2026-11-14, docs/user/steam-deck-playbook.md). An amdgpu context may ask
// the driver for a stable power state, as profilers do (RADV's RADV_PROFILE_PSTATE): no privilege, only the render node every
// user has. On the Deck's APU the peak state holds the GPU at 1300 MHz: 13.9 fps where automatic clocks gave 11.7 (three
// interleaved runs each), the APU at about 13.4 W, still under its cap. The driver gives the level back when the context goes
// (the game's end, a crash too), and a write to the device's power_dpm_force_performance_level (the player's tools,
// SteamOS's GPU clock) goes over it.
#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>

#include "../../host/deck_identity.h"   // (the Deck's own model name, Jupiter and Galileo: the same read host/hos_video_order.h makes)

namespace gpu_clock {

/// amdgpu's stable power states (include/uapi/drm/amdgpu_drm.h, AMDGPU_CTX_STABLE_PSTATE_*): NONE the driver's own clocks,
/// STANDARD a fixed middle clock (1100 MHz on the Deck), PEAK the profile's peak (1300 MHz on the Deck)
enum Pstate : unsigned { NONE = 0, STANDARD = 1, PEAK = 4 };

/// Which Steam Deck this PC is, from the two answers a Deck gives. Its own firmware names the model: the LCD's "Jupiter",
/// the OLED's "Galileo" (host/deck_identity.h, world-readable, and what Valve's Deck updater and Steam's own content system
/// read). Its graphics chip names itself too: the LCD "Custom GPU 0405 (RADV VANGOGH)", the OLED
/// "Custom GPU 0932 (RADV VANGOGH)". The model name wins where both are known, because it is the device rather than a
/// driver's string; the reported name is what works where the model folder is not readable, and it is also what the GPU's
/// own policies use, because those ask the render node (deck_apu, vk_gpu_clock.cpp). Nothing keys on the PCI id: one Mesa
/// build has been seen to report an OLED under another one. The name is matched over any case, because that has changed
/// between Mesa versions, and as a whole word at both ends, so a card whose name only begins with the model's four digits,
/// or has them inside another word, is not read as a Deck
enum DeckVariant { kNotDeck = 0, kDeckLcd = 1, kDeckOled = 2 };
// (does the text at hand say this model? Folded over ASCII case by hand, so no locale and no signed-char trap, and
// compared from `at`, which walks the reported name: the model may sit anywhere inside it, as "AMD Custom GPU 0405
// (RADV VANGOGH)", "custom gpu 0405" and a name with another word in front all do, which is how drivers have written
// it. Both ends of it have to be words: the model's four digits have to end there, so "Custom GPU 04050" is another card,
// and it has to start as its own word, so "NotCustom GPU 0405" says nothing about this one)
inline char fold_ascii(char c) { return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c; }
inline bool name_word(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
inline bool name_says(const char* at, const char* model) {
    for (const char* m = model; *m; ++m, ++at)
        if (fold_ascii(*at) != fold_ascii(*m)) return false;   // (a shorter name, or none, falls out here: 0 folds to 0)
    return !name_word(*at);
}
inline DeckVariant deck_variant(const char* device_name) {
    if (!device_name) return kNotDeck;
    for (const char* p = device_name; *p; ++p) {
        if (p != device_name && name_word(p[-1])) continue;   // (mid-word: not where a model name starts)
        if (name_says(p, "custom gpu 0405")) return kDeckLcd;
        if (name_says(p, "custom gpu 0932")) return kDeckOled;
    }
    return kNotDeck;
}
/// Which Deck this PC is, from both answers it gives: the model its own firmware carries (the LCD's Jupiter, the OLED's
/// Galileo) and the name its graphics chip reports. The machine's own identity comes first, because it is the device
/// rather than a driver's string - it survives a Mesa version that renames the GPU, and it is what Valve's own Deck
/// updater keys on - and the reported name is the fallback for where that folder is not readable (Windows, a container) or
/// for a Deck's APU passed through to something that is not a Deck's firmware. Either one alone is enough to say
/// "Steam Deck"; the GPU's own facts stay the GPU's (deck_apu below, vk_gpu_clock.cpp), which is what the clock rules ask
inline DeckVariant deck_variant(DeckIdentity identity, const char* device_name) {
    if (identity == DECK_ID_LCD) return kDeckLcd;
    if (identity == DECK_ID_OLED) return kDeckOled;
    return deck_variant(device_name);
}
/// The Steam Deck's own APU by its name: LCD (Custom GPU 0405) or OLED (Custom GPU 0932)
inline bool deck_apu(const char* device_name) { return deck_variant(device_name) != kNotDeck; }
/// The Steam Deck's APU, or Steam's flag (SteamDeck=1) on an integrated GPU: as vk_main.cpp auto_profile's hw.handheld (Steam
/// sets the flag in Gaming Mode on desktops with a discrete card too)
inline bool steam_deck(const char* device_name, const char* steamdeck_env, bool integrated) {
    return (steamdeck_env && atoi(steamdeck_env) == 1 && integrated) || deck_apu(device_name);   // (atoi, as vk_main.cpp's)
}

/// (RX_VK_GPU_CLOCK=adaptive off the Deck) A handheld-class AMD APU, where Adapt's rule is taken when asked for by name;
/// the default stays the Deck's, where it was measured. An APU by amdgpu's own flag (its device-info query's
/// AMDGPU_IDS_FLAGS_FUSION, Mesa's is_apu, as host/hos_main.c's unified GPU memory reads it), with at most 16 compute units
/// (the Deck's Van Gogh 8, Ryzen Z1 4, Krackan 8, Rembrandt, Phoenix and Hawk Point 12, Strix Point and the Z2 Extreme 16;
/// Strix Halo 32 or 40), a memory bus under 256 bits where the driver says one (Strix Halo's is 256 bits wide, which keeps
/// its 16-unit Radeon 8040S out), and a battery the system runs on (a desktop or mini PC with the same APU stays out; a
/// controller's or a mouse's battery, scope Device, is not one). Not by its power limit: amdgpu shows hwmon's power1_cap
/// files on APUs only for Van Gogh (GC 10.3.1) and MI300A (amdgpu_pm.c hwmon_attributes_visible), so a limit would find the
/// Deck alone; it is read for the log where there is one. Why not every APU: on a Strix Halo (Ryzen AI MAX+ 395, Linux,
/// 45-120 W) explicit Adaptive gave 66.8 and 65.2 fps where the driver's clocks gave 88.1 and 90.5 (Market, Hyrule Field;
/// #3561's farm run, 2026-12-10): the standard state is a ceiling where the GPU sets the pace with power to spare
struct Apu {
    bool read = false;       // (amdgpu's device-info query answered)
    bool fusion = false;     // (its ids_flags' AMDGPU_IDS_FLAGS_FUSION: an APU)
    uint32_t cus = 0;        // (cu_active_number)
    uint32_t bus_bits = 0;   // (vram_bit_width; 0: not said, as an older kernel's shorter answer leaves it)
    bool battery = false;    // (a power supply of type Battery whose scope is not Device)
    int64_t power_uw = -1;   // (the card's hwmon power1_cap_default, in microwatts; -1: no such file; -2: one there but not
                             // read, or not a number, or the hwmon folders not listed)
};
constexpr uint32_t kHandheldCus = 16, kWideBusBits = 256;
/// Why the GPU is not a handheld-class AMD APU, or null where it is one
inline const char* not_handheld(const Apu& a) {
    if (!a.read) return "amdgpu's device info was not read";
    if (!a.fusion) return "not an APU (amdgpu's FUSION flag unset)";
    if (a.cus == 0) return "its compute units not said";
    if (a.cus > kHandheldCus) return "more than 16 compute units";
    if (a.bus_bits >= kWideBusBits) return "a memory bus of 256 bits or more";
    if (!a.battery) return "no battery";
    return nullptr;
}

struct Facts {
    bool amd = false;              // (the GPU's vendor is AMD, 0x1002)
    bool deck = false;             // (steam_deck: the Deck's APU, or SteamDeck=1 on an integrated GPU)
    bool handheld = false;         // (RX_VK_GPU_CLOCK=adaptive off the Deck: a handheld-class AMD APU, Apu; start reads it)
    bool auto_adapt = false;       // (dev.policy.gpu_clock_adapt, device_policy.h's rule: the Deck's own APU, on Linux; Auto's
                                   // rule holds only there, as measured)
    const char* level = nullptr;   // (the device's power_dpm_force_performance_level, its newline cut; null: not read)
    const char* env = nullptr;     // (RX_VK_GPU_CLOCK)
    bool render_thread = false;    // (the render thread replays the game's frames: vk_internal.h replay_render_thread_on)
};
struct Choice {
    unsigned pstate = NONE;
    const char* why = "";
    bool adapt = false;   // (RX_VK_GPU_CLOCK=adaptive: pstate is where it starts, Adapt moves it)
};

/// Whether a set RX_VK_GPU_CLOCK asks for anything: empty, 0 or off do not (the clocks stay the driver's, nothing is read).
/// Unset is the default, the Steam Deck's rule (choose)
inline bool asked(const char* env) {
    return env && *env && strcmp(env, "0") && strcmp(env, "off");
}

/// The Steam Deck's rule by default: Adapt's (the standard state, the peak while the game waits for the GPU) on its APU while
/// its level is auto, so that a level someone chose (manual, a profile) stays theirs. The peak held throughout (#1053) costs
/// about 4 W where the APU is under its 15 W limit, for +19% to +46% (the OLED) and +8% to +20% (the LCD) against automatic
/// clocks; Adapt keeps that where the GPU limits and gives the CPU the budget where it does not (Deck OLED, 15 W, 12 pairs,
/// 2026-12-07: 1% lows +5.1%, CPU time a frame -2.7%, frames over 50 ms 11 -> 4, fps +0.8%). With the render thread, the
/// peak (Adapt's numbers are the Deck's without it). Unset or 1: that rule; elsewhere the driver's own, where it was not
/// measured (on a discrete card the peak state may sit below the clock the driver boosts to). peak or standard: that state on
/// any AMD GPU, whatever its level (asked by name: peak is the Deck's default before Adapt); adaptive: Adapt's rule where 1
/// asks for it, the Deck's APU (or SteamDeck=1 on an integrated GPU), and on a handheld-class AMD APU (Apu), whose level is auto (the level the driver gives back at
/// the end is auto, so a level someone chose is never taken), and the driver's own on any other GPU: its thresholds and its
/// two states were measured on the Deck only, and on a discrete card the states may sit below the clock the driver boosts
/// to. Empty, 0 or off: the driver's own. (These are the values as the renderer is given them. The game's launcher takes the
/// switch through the setting's own values, 0, peak, standard and adaptive (mod.toml switchValues; its empty entry is
/// Auto's, which no launch value picks): an empty value, 1, off and any other leave the saved setting in place, with a
/// warning in the log, and never reach this)
inline Choice adapt_or_peak(const Facts& f, const char* why, const char* why_rt) {
    // (with the render thread the frame limiter's wait holds its replay of the frame too: the share is not the GPU's alone,
    // and the rule's numbers are the Deck's without it)
    if (f.render_thread) return {PEAK, why_rt};
    return {STANDARD, why, true};
}
inline Choice choose(const Facts& f) {
    const char* e = f.env;
    if (e && !asked(e)) return {NONE, "RX_VK_GPU_CLOCK=0"};
    if (!f.amd) return {NONE, "not an AMD GPU"};
    if (e && !strcmp(e, "peak")) return {PEAK, "RX_VK_GPU_CLOCK=peak"};
    if (e && !strcmp(e, "standard")) return {STANDARD, "RX_VK_GPU_CLOCK=standard"};
    if (e && !strcmp(e, "adaptive")) {   // (only from auto: the driver gives back the level it found as auto at the end)
        if (!f.deck && !f.handheld)
            return {NONE, "RX_VK_GPU_CLOCK=adaptive is taken on the Steam Deck and on handheld-class AMD APUs only (peak or "
                          "standard asks a state here)"};
        if (!f.level) return {NONE, "the GPU's power level could not be read"};
        if (strcmp(f.level, "auto")) return {NONE, "the GPU's power level was chosen (not auto): it stays"};
        if (!f.deck)
            return adapt_or_peak(f, "RX_VK_GPU_CLOCK=adaptive on a handheld-class AMD APU",
                                 "RX_VK_GPU_CLOCK=adaptive on a handheld-class AMD APU with the render thread, whose waits are "
                                 "not the GPU's alone: the peak");
        return adapt_or_peak(f, "RX_VK_GPU_CLOCK=adaptive",
                             "RX_VK_GPU_CLOCK=adaptive with the render thread, whose waits are not the GPU's alone: the peak");
    }
    if (e && strcmp(e, "1")) return {NONE, "RX_VK_GPU_CLOCK is not 0, 1, peak, standard or adaptive"};
    if (!(e ? f.deck : f.auto_adapt))   // (unset: where the device policy says, the Deck's own APU on Linux; another handheld
                                        // with SteamDeck=1 was not measured)
        return {NONE, "measured on the Steam Deck only (peak or standard asks a state here)"};
    if (!f.level) return {NONE, "the GPU's power level could not be read"};
    if (strcmp(f.level, "auto")) return {NONE, "the GPU's power level was chosen (not auto): it stays"};
    return e ? adapt_or_peak(f, "RX_VK_GPU_CLOCK=1 on the Steam Deck's APU",
                             "RX_VK_GPU_CLOCK=1 on the Steam Deck's APU with the render thread, whose waits are not the GPU's "
                             "alone: the peak")
             : adapt_or_peak(f, "the default on the Steam Deck's APU",
                             "the default on the Steam Deck's APU with the render thread, whose waits are not the GPU's alone: "
                             "the peak");
}

/// Whether anything is read or opened at all: an AMD GPU, and RX_VK_GPU_CLOCK asking for something, or unset where the device
/// policy holds Auto's rule (the Steam Deck's own APU, on Linux). Elsewhere, unset, nothing is read and no line is logged, as
/// before the switch
inline bool looked_at(const Facts& f) {
    return f.amd && (f.env ? asked(f.env) : f.auto_adapt);
}

/// (the Deck's default; RX_VK_GPU_CLOCK=adaptive) The standard state while the frame waits for the CPU, the peak while it
/// waits for the GPU. At the Deck's 15 W the CPU and the GPU share one budget: the standard state's 1100 MHz leaves the CPU
/// more of it where the GPU is not what the frame waits for (Hyrule Field +5.2 %, Market +1.2 % against the peak), and costs where it is (Kokiri
/// Forest -5.8 %; Deck OLED, 15 W, 3 pairs each, 2026-12-05). The sign is the time the game waits for the GPU (WaitSpan:
/// nvnSyncWait's and the frame limiter's waits, overlapping waits once, and the frame limiter's that hands the wait back
/// after a part of it too; with the recorder thread, the Deck's Auto, they hold its waits for work not yet recorded too, as
/// they did when measured), as a share of the time. At the standard state, 2026-12-05, as the host's "GPU waits in 5 s"
/// line sums them: Kokiri Forest 14.4-15.4 %, Hyrule Field 6.3-7.1 %, Market 5.5-5.9 %. Rechecked 2026-12-08 with this
/// signal on main efa57d9d (one run a scene and the runs of #3487's comment 116156; no wait began while another was
/// under way, so the span was the sum): the looks that moved to the peak read Kokiri Forest 10.3-14.0 % and Hyrule
/// Field 10.1-14.3 %, and Market 3.4-6.6 % a 5 s piece, at the standard throughout. Hyrule Field now waits for the GPU
/// as Kokiri Forest does: the peak, with tries of the standard (the standard held there, 2026-12-07: -2.6 % fps, better
/// lows). At the peak the scenes overlap (Kokiri 7.4-8.0 %, Hyrule 5.5-8.0 %), so the peak cannot tell when the
/// standard would do: it is left now and then for a try of the standard, held longer after each try that came straight
/// back. A tick about every half second (step), the times in ns from any one clock, and the waits' running total. Each
/// tick counts alike in its look, however late it came, and its share only up to kTickCap: a burst of waits (a load, a
/// hitch) of up to a second, wherever it falls, does not move the clock in a steady scene whose own share is under 8.3
/// % (it caps at most two ticks of one look and one of the next: a scene at 7.1 %, Hyrule Field's on 2026-12-05, gives
/// 11.05 % and 9.1 %; a wait counts in the tick it ends in, so right under that line one that ends just past a tick can
/// tip it). A longer burst, or one over an uneven share, may: the peak for its hold, as by default (30 s; up to 240 s
/// during a try after a scene that waited for the GPU). A wait counts whole in the tick it ends in: a frame that waits
/// for the GPU in many short waits (Kokiri Forest: ~18 of ~4 ms a tick) is seen as it is; one wait longer than a tick,
/// a frame under 2 fps, is capped to a tick's 15 %
struct Adapt {
    static constexpr int64_t kSettleNs = 500'000'000;        // (after a change: not looked at, the frames in flight)
    static constexpr int kLookTicks = 4;                     // (one look: this many ticks, about 2 s)
    static constexpr double kUp = 0.10;                      // (a look's share above this: the GPU is what the frame waits for)
    static constexpr double kTickCap = 1.5 * kUp;            // (a tick's share counted up to this)
    static constexpr int kUpLooks = 2;                       // (that many such looks in a row at the standard: the peak)
    static constexpr int64_t kHoldNs = 30'000'000'000;       // (the peak held this long before a try of the standard)
    static constexpr int64_t kHoldMaxNs = 240'000'000'000;   // (doubled after each try that came straight back, up to this)
    static constexpr int64_t kTryNs = 6'000'000'000;         // (a try back at the peak within this came straight back)

    unsigned state = STANDARD;
    int64_t since = 0;          // (when the state was set)
    bool looking = false;       // (false: settling)
    int look_n = 0;             // (this look's ticks so far)
    double look_sum = 0;        // (their shares, each up to kTickCap)
    int64_t tick_t = -1;        // (the last tick)
    int64_t tick_w = 0;         // (the waits' total then)
    int ups = 0;                // (looks in a row above kUp at the standard)
    bool trying = false;        // (the standard is a try, after the peak)
    int64_t hold = kHoldNs;     // (the peak's hold before the next try)
    double share = 0;           // (the last look's share, for the log)
    int64_t held_for = 0;       // (the last change's time in the state it left, to the change made, for the log)
    int64_t held_from = 0;      // (when the state the last change left was set)

    unsigned change(unsigned to, int64_t now) {
        trying = to == STANDARD && state == PEAK;
        held_from = since, held_for = now - since;
        state = to, since = now, looking = false, ups = 0;
        return to;
    }
    /// The change step asked for was made at now (its hold and its settling from there)
    void applied(int64_t now) { since = now, held_for = now - held_from; }
    /// The change step asked for was not made (the level not read): the rule as before that tick, its looks begun again
    /// (what they saw is old by the time the level can be read), its hold and its try kept; that tick's waits dropped (the
    /// next tick counts from it)
    void not_made(const Adapt& before) {
        const int64_t t = tick_t, w = tick_w;
        *this = before;
        look_n = 0, look_sum = 0, ups = 0;
        tick_t = t, tick_w = w;
    }
    /// The state to hold now: state, which a change sets
    unsigned step(int64_t now, int64_t waited) {
        const bool first = tick_t < 0;
        const int64_t dt = now - tick_t, dw = waited - tick_w;
        tick_t = now, tick_w = waited;
        if (state == PEAK) return now - since >= hold ? change(STANDARD, now) : state;
        if (!looking) {
            if (now - since >= kSettleNs) looking = true, look_n = 0, look_sum = 0;
            return state;
        }
        if (first || dt <= 0) return state;   // (no time since the last tick: nothing to count)
        look_sum += std::min(double(dw) / double(dt), kTickCap);
        if (++look_n < kLookTicks) return state;
        share = look_sum / look_n;
        look_n = 0, look_sum = 0;
        ups = share > kUp + 1e-9 ? ups + 1 : 0;   // (above: 10 % exactly, summed in floating point, is not)
        if (ups < kUpLooks) return state;
        hold = trying && now - since <= kTryNs ? std::min(hold * 2, kHoldMaxNs) : kHoldNs;
        return change(PEAK, now);
    }
};

/// The time the game waits for the GPU, as Adapt reads it: the time at least one of its threads waits, overlapping waits
/// counted once. nvnSyncWait may be called from any of the game's threads, and the frame limiter waits at its own site: two
/// threads that wait over the same 30 ms are 30 ms of the game's time, not 60 (summed, a scene that waits for the CPU could
/// look like one that waits for the GPU). begin and end at each wait's start and end, as they happen (vk_gpu_clock.h
/// gpu_clock_timed, the time read there); total: the time counted so far, up to the last begin or end, so that a wait alone
/// counts whole in the tick it ends in, as Adapt says. A time before the last one (another thread's clock read late) counts
/// nothing, and a begin's from the last end then: the clock is read before the word is changed, so a thread may come to it
/// with a time from before another's whole wait, which must not count twice. Without a lock: one word holds the waits
/// under way (its top 8 bits) and the last begin or end (its low 56 bits: the times are ns from the process's start,
/// vk_gpu_clock.h gpu_clock_now, under 2^56 for 834 days of the game running; a time past that is held there, and nothing
/// more is counted), changed by compare-and-swap, and the time each change counts is the word's own, so no two
/// count the same time. A game thread whose fence is done then never waits for another's bookkeeping (under a lock, one
/// taken by a thread the scheduler stopped would hold it up, and count that time as the GPU's). What is counted, each clock
/// read coming just before its swap: no less than the time some wait was under way from its begin's swap to its end's clock
/// read, and no more than the time one was from its begin's clock read to its end's swap, each instant once. A thread stopped
/// between a read and its swap may so count its stop as a wait, as a timer read around any call counts the caller's stops (the
/// lock this replaced, taken after the wait answered, did too). A wait's time is added at the changes, after the swap, so a
/// total added just after the rule's thread read it counts in the next tick, as a wait that ends just after a tick does; and a
/// thread stopped between its swap and its add brings its share in the tick it runs again, as one stopped between its wait's
/// answer and its end's swap does (the rule reads the waits as they end: a wait longer than a tick counts at its end too).
/// begin answers -1 at 255 waits under way (the game has far fewer threads): that wait is not counted, and no end is made for
/// it (vk_gpu_clock.h gpu_clock_timed). begin and end otherwise answer the time they counted
struct WaitSpan {
    static constexpr int kTimeBits = 56;
    static constexpr uint64_t kTimeMask = (uint64_t{1} << kTimeBits) - 1, kMaxUnderWay = 255;
    std::atomic<uint64_t> word{0};   // (waits under way << kTimeBits | the last begin or end)
    std::atomic<int64_t> total{0};
    /// A wait begun at t: the time counted (0 or more), or -1 with kMaxUnderWay under way (not counted: no end for it)
    int64_t begin(int64_t t) { return change(t, true); }
    /// A wait begun (begin answered 0 or more) ended at t: the time counted
    int64_t end(int64_t t) { return std::max<int64_t>(change(t, false), 0); }
    int under_way() const { return int(word.load(std::memory_order_relaxed) >> kTimeBits); }

private:
    int64_t change(int64_t t, bool begin) {
        const uint64_t at = t <= 0 ? 0 : std::min(uint64_t(t), kTimeMask);   // (ns from the process's start; held at 2^56 - 1)
        uint64_t old = word.load(std::memory_order_relaxed), next;
        int64_t counted;
        do {
            const uint64_t n = old >> kTimeBits, since = old & kTimeMask;
            if (begin ? n == kMaxUnderWay : n == 0) return -1;   // (an end with no begin: nothing under way)
            const bool later = at > since;
            counted = n > 0 && later ? int64_t(at - since) : 0;
            next = (begin ? n + 1 : n - 1) << kTimeBits | (later ? at : since);
        } while (!word.compare_exchange_weak(old, next, std::memory_order_relaxed, std::memory_order_relaxed));
        if (counted) total.fetch_add(counted, std::memory_order_relaxed);
        return counted;
    }
};

/// The state's name for the log
inline const char* name(unsigned pstate) {
    return pstate == PEAK ? "peak" : pstate == STANDARD ? "standard" : "none";
}

/// The rule's thread, tick by tick (vk_gpu_clock.cpp adapt_start ticks it every half second on a thread of its own with the
/// device; gpu/vk/tests/device/gpu_clock.cpp with a made-up one). Io: now() and waited() (ns: a clock, and the game's waits for the
/// GPU so far, vk_gpu_clock.h), level(out, n) (the device's power_dpm_force_performance_level, its newline cut; false: not
/// read), set(state) (amdgpu's stable power state asked on the start's context; false: refused), and what is logged:
/// unread(held), theirs(level, held), refused(want, held), changed(want, a, changes). The level is read before each change:
/// a level someone set meanwhile (SteamOS's GPU clock, a tool's write to power_dpm_force_performance_level, which takes
/// over from the context) ends the adapting, the clocks theirs. What it cannot tell: a write of the very level held, and one
/// between the read and the change (the driver says nothing of who set its level, and has no change-if; the start's read of
/// auto has the same window, as the held states' does). A level not read now (a GPU asleep, say) is no change: the rule as
/// before that tick (Adapt not_made), said once. A change the driver refused ends the adapting with the clocks as the
/// driver left them (amdgpu sets the level only once the change is made, and may have set some of its limits before it
/// failed: the Deck's vangogh_set_performance_level sets them one by one), as a held state's refused start does, since a
/// request for that same level again is answered without a change
constexpr int64_t kReadGapNs = 2000000;   // (Worker::tick: 2 ms between the clock's two reads at most, 0.4 % of a tick)
template <class Io>
struct Worker {
    Io& io;
    Adapt a;
    int changes = 0;
    bool unread = false;   // (a read of the level failed: said once)
    // (the start's read back of its state failed: the level is read at each tick until it can be, nothing sampled nor asked
    // meanwhile; the rule begins once it reads the state asked (Io begin(): the game's waits sampled from there), and ends
    // where the first level read is another)
    bool confirming = false;
    Worker(Io& io_, unsigned start, bool confirm = false) : io(io_), confirming(confirm) {
        a.state = start;
        a.change(start, io.now());
    }
    /// One tick: false once the adapting ends
    bool tick() {
        if (confirming) {
            char level[48] = "";
            if (!io.level(level, sizeof level)) return true;   // (not yet: the start said so)
            if (strcmp(level, a.state == PEAK ? "profile_peak" : "profile_standard")) {
                io.theirs(level, a.state);
                return false;
            }
            confirming = false;
            a.change(a.state, io.now());   // (the rule from here: its settling, then its looks)
            io.begin();
            return true;
        }
        const Adapt before = a;
        const unsigned held = a.state;
        // (the waits' total read between two reads of the clock, retried while a pause of the thread came between them:
        // waits counted in a tick whose time did not hold them would overstate its share; and in a fixed order, as a
        // call's arguments are not)
        int64_t t = io.now(), w = io.waited(), t2 = io.now();
        for (int i = 0; i < 3 && t2 - t > kReadGapNs; i++) t = t2, w = io.waited(), t2 = io.now();
        if (t2 - t > kReadGapNs) return true;   // (still apart after the tries: this tick not counted, the next one's span holds it)
        const unsigned want = a.step(t, w);
        if (want == held) return true;   // (no change: nothing asked of the driver)
        char level[48] = "";
        if (!io.level(level, sizeof level)) {
            if (!unread) io.unread(held);
            unread = true;
            a.not_made(before);
            return true;
        }
        if (strcmp(level, held == PEAK ? "profile_peak" : "profile_standard")) {
            io.theirs(level, held);
            return false;
        }
        if (!io.set(want)) {
            io.refused(want, held);
            return false;
        }
        a.applied(io.now());   // (the hold and the settling from the change itself, however late it came)
        io.changed(want, a, ++changes);
        return true;
    }
};

/// What became of the start's state with no thread for the rule (std::thread refused: a task limit, say)
enum class NoWorker { peak, unread, theirs, refused };
/// The start's standard is Auto's only with the rule's thread to raise it to the peak where the game waits for the GPU.
/// With no thread: the peak, Auto's state where the rule does not run (with the render thread, and before Adapt), asked on
/// the start's context where the level is still the standard it set. A level someone set since stays theirs; a level not
/// read leaves the standard, as a change not made does
template <class Io>
NoWorker no_worker(Io& io, unsigned start) {
    if (start == PEAK) return NoWorker::peak;
    char level[48] = "";
    if (!io.level(level, sizeof level)) return NoWorker::unread;
    if (strcmp(level, "profile_standard")) return NoWorker::theirs;
    return io.set(PEAK) ? NoWorker::peak : NoWorker::refused;
}

/// The start, at the device's creation (vk_gpu_clock.cpp gpu_clock_device_created with the device, DrmStart;
/// gpu/vk/tests/device/gpu_clock.cpp with a made-up one), from the device's facts f: nothing at all where it is not looked at; the
/// render node (Io node(): false where it is not known); the level read from it (level(out, n), as Worker's) and the render
/// thread (render_thread()) known before the choice; a state chosen asked on a context of the node's own file (open(): -1
/// where it is not the device's render node; context(fd, id): amdgpu's context made on it; state(fd, id, pstate): asked on
/// it; close(fd): the file, the context with it, where either is refused) and the file kept open once it is held (the
/// driver puts the level back at the process's end); the rule's thread started last (adapt(fd, id, pstate)). Logged:
/// own(choice, level) for the driver's own clocks chosen, held(choice, level) once the state is held (its answer, Readback:
/// the level read back as asked, not read, or another), and each refusal by the Io's call that met it. The rule's thread
/// starts where the level read back is the state asked, and where it could not be read, to read it first (Worker
/// confirming); not where it reads another, set elsewhere meanwhile, which the thread would take for its own
enum class Readback { as_asked, unread, other };
template <class Io>
void start(Io& io, Facts f) {
    if (!looked_at(f)) return;   // (no line: not the Deck and not asked, =0, or another vendor, with no such state)
    if (!io.node()) return;
    // (adaptive off the Deck: whether this is a handheld-class AMD APU, read and said only here; f.amd: looked_at)
    if (f.env && !strcmp(f.env, "adaptive") && !f.deck) f.handheld = io.handheld();
    char level[48] = "";
    f.level = io.level(level, sizeof level) ? level : nullptr;
    f.render_thread = io.render_thread();
    const Choice c = choose(f);
    if (c.pstate == NONE) {
        io.own(c, f.level);
        return;
    }
    const int fd = io.open();
    if (fd < 0) return;
    uint32_t id = 0;
    if (!io.context(fd, id)) {
        io.close(fd);
        return;
    }
    if (!io.state(fd, id, c.pstate)) {
        io.close(fd);   // (the context with it)
        return;
    }
    // (the file stays open, and the context on it, until the process ends)
    const Readback r = io.held(c, f.level);
    if (r != Readback::other && c.adapt) io.adapt(fd, id, c.pstate, r == Readback::unread);
}

} // namespace gpu_clock
