// gpu_clock.h: when the renderer holds amdgpu's stable power state (choose, Adapt, start, Worker, no_worker with a made-up
// device), the waits as the renderer's entries time them, and the ioctl's numbers against <drm/amdgpu_drm.h>. OLD_DRM: an
// amdgpu_drm.h from before Linux 5.18, without the stable power states (Ubuntu 22.04's).
#include "check.h"
#ifdef OLD_DRM
#include <drm/amdgpu_drm.h>
#undef AMDGPU_CTX_OP_GET_STABLE_PSTATE
#undef AMDGPU_CTX_OP_SET_STABLE_PSTATE
#undef AMDGPU_CTX_STABLE_PSTATE_FLAGS_MASK
#undef AMDGPU_CTX_STABLE_PSTATE_NONE
#undef AMDGPU_CTX_STABLE_PSTATE_STANDARD
#undef AMDGPU_CTX_STABLE_PSTATE_MIN_SCLK
#undef AMDGPU_CTX_STABLE_PSTATE_MIN_MCLK
#undef AMDGPU_CTX_STABLE_PSTATE_PEAK
#endif
#include "cut/gpu_clock_rules.inc"   // (gpu/vk/gpu_clock.h, whole: cuts.toml)
#include "cut/gpu_clock_waits.inc"   // (gpu/vk/vk_gpu_clock.h, whole: gpu_clock_timed and gpu_clock_waits, the waits as the
                                     // renderer's entries time them)
#include "gpu_clock_mutant.h"   // (a mutant's run: the line that proves its own check failed)
#include "std_all.h"
#include <cstddef>
#include <initializer_list>
namespace mkwvk {
std::atomic<bool> gpu_clock_adapting{false};
}

// (Adapt's numbers, as measured and tuned on the Deck OLED (gpu_clock.h's comment): a change to one is a new tuning, with
// these and the scene tests below changed with it)
using A = gpu_clock::Adapt;
static_assert(A::kSettleNs == 500'000'000 && A::kLookTicks == 4 && A::kUp == 0.10 && A::kTickCap == 1.5 * 0.10 && A::kUpLooks == 2,
              "Adapt's look: 4 half-second ticks, each capped at 15 %, two above 10 % for the peak, half a second's settle");
static_assert(A::kHoldNs == 30'000'000'000 && A::kHoldMaxNs == 240'000'000'000 && A::kTryNs == 6'000'000'000,
              "Adapt's hold: 30 s at the peak, doubled to 240 s after a try back within 6 s");

// (Adapt: a scene as the share of the time the game waits for the GPU, ticks alternating lo and hi at the standard state,
// peak at the peak; ticks every half second as vk_gpu_clock.cpp's thread makes them, or late)
struct Run {
    gpu_clock::Adapt a;
    int64_t now = 0, waited = 0, at_standard = 0, at_peak = 0;
    long n = 0;
    std::vector<std::pair<int64_t, unsigned>> changes;   // (when, to which state)
    void go(double lo, double hi, double peak, double seconds, int64_t tick = 500'000'000) {
        for (int64_t end = now + (int64_t)(seconds * 1e9); now < end; n++) {
            const unsigned held = a.state;
            waited += (int64_t)((held == gpu_clock::PEAK ? peak : n % 2 ? hi : lo) * (double)tick);
            (held == gpu_clock::PEAK ? at_peak : at_standard) += tick;
            now += tick;
            if (a.step(now, waited) != held) changes.push_back({now, a.state}), a.applied(now);   // (as the worker, once made)
        }
    }
    int to(unsigned s, int64_t after = 0) const {
        int k = 0;
        for (auto& c : changes) k += c.first > after && c.second == s;
        return k;
    }
    int64_t first(unsigned s, int64_t after = 0) const {
        for (auto& c : changes)
            if (c.first > after && c.second == s) return c.first;
        return -1;
    }
};

// (the numbers vk_gpu_clock.cpp writes out, as the kernel's header has them, where the system has that header)
#if defined(__linux__) && __has_include(<drm/amdgpu_drm.h>)
#include <drm/amdgpu_drm.h>
#ifndef AMDGPU_CTX_OP_SET_STABLE_PSTATE
// (the stable power states came with Linux 5.18's amdgpu_drm.h; an older header, such as Ubuntu 22.04's linux-libc-dev 5.15,
// has the context ioctl without them. Their values as the kernel's include/uapi/drm/amdgpu_drm.h gives them; the rest of
// the ioctl is still checked against this header below)
#define AMDGPU_CTX_OP_SET_STABLE_PSTATE 6
#define AMDGPU_CTX_STABLE_PSTATE_NONE 0
#define AMDGPU_CTX_STABLE_PSTATE_STANDARD 1
#define AMDGPU_CTX_STABLE_PSTATE_PEAK 4
#define AMDGPU_HEADER_WITHOUT_PSTATE 1
#endif
static_assert(gpu_clock::NONE == AMDGPU_CTX_STABLE_PSTATE_NONE && gpu_clock::STANDARD == AMDGPU_CTX_STABLE_PSTATE_STANDARD &&
                  gpu_clock::PEAK == AMDGPU_CTX_STABLE_PSTATE_PEAK,
              "gpu_clock's states are amdgpu's");
static_assert(AMDGPU_CTX_OP_ALLOC_CTX == 1 && AMDGPU_CTX_OP_SET_STABLE_PSTATE == 6, "vk_gpu_clock.cpp's ops");
static_assert(DRM_COMMAND_BASE == 0x40 && DRM_AMDGPU_CTX == 0x02 && DRM_IOCTL_BASE == 'd', "vk_gpu_clock.cpp's ioctl number");
static_assert(sizeof(union drm_amdgpu_ctx) == 16, "vk_gpu_clock.cpp's Ctx");
// (and CtxIn's fields in the kernel's order, which this check reads in vk_gpu_clock.cpp: op, flags, ctx_id, priority)
static_assert(offsetof(struct drm_amdgpu_ctx_in, op) == 0 && offsetof(struct drm_amdgpu_ctx_in, flags) == 4 &&
                  offsetof(struct drm_amdgpu_ctx_in, ctx_id) == 8 && offsetof(struct drm_amdgpu_ctx_in, priority) == 12,
              "vk_gpu_clock.cpp's CtxIn");
static_assert(offsetof(union drm_amdgpu_ctx_out, alloc.ctx_id) == 0, "vk_gpu_clock.cpp's CtxOut: the context's number first");
#define HAVE_AMDGPU_HEADER 1
#endif

// (gpu_clock::Worker and no_worker with a made-up device: a clock, the game's waits, the level as amdgpu would report it,
// and each request made of it)
struct FakeIo {
    int64_t t = 0, w = 0;
    const char* lvl = "profile_standard";   // (the level read; null: not read)
    bool refuse = false;                     // (the next requests refused)
    int64_t set_ns = 0;                      // (a request's own time, as the driver takes 5-11 ms)
    int reads = 0, unreads = 0, theirs_n = 0, refused_n = 0;
    std::vector<std::pair<int64_t, unsigned>> asked;   // (each request: when, which state)
    std::vector<unsigned> changed_to;
    int64_t now() const { return t; }
    int64_t waited() const { return w; }
    bool level(char* out, size_t n) {
        reads++;
        if (!lvl) return false;
        std::snprintf(out, n, "%s", lvl);
        return true;
    }
    bool set(unsigned s) {
        asked.push_back({t, s});
        t += set_ns;
        if (refuse) return false;
        lvl = s == gpu_clock::PEAK ? "profile_peak" : "profile_standard";   // (as amdgpu reports the state held)
        return true;
    }
    void unread(unsigned) { unreads++; }
    void theirs(const char*, unsigned) { theirs_n++; }
    void refused(unsigned, unsigned) { refused_n++; }
    void changed(unsigned to, const gpu_clock::Adapt&, int) { changed_to.push_back(to); }
    int begun = 0;   // (Worker confirming: the rule begun, the waits sampled from there)
    void begin() { begun++; }
};
// (gpu_clock::start with a made-up device: each call in order, a letter each (n node, p the handheld APU check, l level,
// r render thread, o own, f open, c context, s state, x close, h held, a adapt), and what it was given)
struct FakeStart {
    bool known = true;          // (the render node known)
    const char* lvl = "auto";   // (the level read; null: not read)
    bool rt = false;            // (the render thread)
    int fd = 7;                 // (open's answer: -1, not the device's render node)
    bool ctx_ok = true, state_ok = true;
    std::string calls;
    unsigned asked = gpu_clock::NONE, adapted = gpu_clock::NONE;
    int closed = -1, state_fd = -1, adapt_fd = -1;
    uint32_t state_id = 0, adapt_id = 0;
    std::string own_level = "-", held_level = "-";
    bool node() { calls += 'n'; return known; }
    bool hh = false;   // (handheld's answer: a handheld-class AMD APU)
    bool handheld() { calls += 'p'; return hh; }
    bool level(char* out, size_t n) {
        calls += 'l';
        if (!lvl) return false;
        std::snprintf(out, n, "%s", lvl);
        return true;
    }
    bool render_thread() { calls += 'r'; return rt; }
    void own(const gpu_clock::Choice&, const char* l) { calls += 'o'; own_level = l ? l : "(null)"; }
    int open() { calls += 'f'; return fd; }
    bool context(int f, uint32_t& id) {
        calls += 'c';
        if (f != fd || !ctx_ok) return false;
        id = 42;
        return true;
    }
    bool state(int f, uint32_t id, unsigned p) {
        calls += 's';
        asked = p, state_fd = f, state_id = id;
        return state_ok;
    }
    void close(int f) { calls += 'x'; closed = f; }
    gpu_clock::Readback held_ok = gpu_clock::Readback::as_asked;   // (held's answer: the level read back)
    gpu_clock::Readback held(const gpu_clock::Choice&, const char* l) {
        calls += 'h';
        held_level = l ? l : "(null)";
        return held_ok;
    }
    bool confirm = false;   // (adapt's: the level read back first)
    void adapt(int f, uint32_t id, unsigned p, bool c) { calls += 'a'; adapt_fd = f, adapt_id = id, adapted = p, confirm = c; }
};

// (FakeIo whose thread pauses, the game's waits going on at `rate` meanwhile. pauses: the first right after the tick's
// first read, whichever it is (the clock's or the waits': a sample read in an order the code does not fix is torn either
// way), the rest right after the next reads of the clock's, in turn. arm(): a tick's pauses, its first read to come)
struct PausingIo : FakeIo {
    mutable int64_t pt = 0, pw = 0;
    mutable std::vector<int64_t> pauses;
    mutable bool first = true;
    mutable int clock_reads = 0, wait_reads = 0;   // (now()'s and waited()'s calls: a tick tried again reads both again)
    double rate = 0.099;
    void arm(std::vector<int64_t> p) { pauses = std::move(p), first = true; }
    void pause() const {
        first = false;
        if (pauses.empty()) return;
        pt += pauses.front(), pw += (int64_t)(rate * pauses.front());
        pauses.erase(pauses.begin());
    }
    int64_t now() const {
        const int64_t r = pt;
        clock_reads++;
        pause();
        return r;
    }
    int64_t waited() const {
        const int64_t r = pw;
        wait_reads++;
        if (first) pause();
        return r;
    }
    // (the sample the rule last counted is one point: its waits are those the fake had at its time, as pw = rate * pt here)
    bool one_point(const gpu_clock::Adapt& a) const {
        return a.tick_t < 0 || std::llabs(a.tick_w - (int64_t)(rate * a.tick_t)) < 1'000;
    }
};

// (a tick every half second as adapt_start makes them, the game waiting for the GPU share of each)
static bool tick(gpu_clock::Worker<FakeIo>& wk, double share) {
    wk.io.t += 500'000'000;
    wk.io.w += (int64_t)(share * 500'000'000);
    return wk.tick();
}
// (a negative control that names the check meant to catch it, its GPU_CLOCK_MUTANT_CATCH (cuts.toml): that check's failure
// prints the line the mutant's `output` asks for and ends the run (gpu_clock_mutant.h); a control that fails only at
// other checks, or crashes first, ends without it and is reported not caught)
static void expect(bool ok, const char* what) {
    CHECK_MESSAGE(ok, what);
#ifdef GPU_CLOCK_MUTANT_CATCH
    if (!ok && strstr(what, GPU_CLOCK_MUTANT_CATCH)) gpu_clock_mutant::caught();
#endif
}

TEST_CASE("the GPU clock's rules and its thread") {
    const auto test_start = std::chrono::steady_clock::now();   // (the waits' clock, from the process's start, is within it)
    using namespace gpu_clock;
    expect(steam_deck("AMD Custom GPU 0405 (RADV VANGOGH)", nullptr, true), "the Deck LCD by its name");
    expect(steam_deck("AMD Custom GPU 0932 (RADV VANGOGH)", nullptr, true), "the Deck OLED by its name");
    expect(steam_deck("AMD Radeon 780M (RADV PHOENIX)", "1", true), "SteamOS's SteamDeck=1");
    expect(steam_deck("AMD Radeon 780M (RADV PHOENIX)", "01", true) && !steam_deck("AMD Radeon 780M (RADV PHOENIX)", "2", true),
           "SteamDeck's flag read as the device policy reads it (atoi): 01 is 1, 2 is not");
    expect(!steam_deck("AMD Radeon 780M (RADV PHOENIX)", "0", true) && !steam_deck("AMD Radeon 780M (RADV PHOENIX)", nullptr, true),
           "another APU is not the Deck");
    expect(!steam_deck("AMD Radeon RX 7900 XTX (RADV NAVI31)", "1", false),
           "Steam's SteamDeck=1 on a discrete card (Gaming Mode on a desktop) is not the Deck");
    expect(deck_apu("AMD Custom GPU 0932 (RADV VANGOGH)") && !deck_apu("AMD Radeon 780M (RADV PHOENIX)") && !deck_apu(nullptr),
           "the Deck's own APU by its name only");
    // (the name is read over any case, because Mesa's has changed between versions, and the model's four digits have to end
    // there, so a card that only begins with them is not read as a Deck and given a Deck's picture)
    expect(deck_variant("amd custom gpu 0405 (radv vangogh)") == kDeckLcd && deck_variant("AMD Custom GPU 0932") == kDeckOled,
           "a Deck's name in any case: still that Deck");
    expect(deck_variant("AMD Custom GPU 04050 (RADV VANGOGH)") == kNotDeck && deck_variant("AMD Custom GPU 093") == kNotDeck &&
           deck_variant("") == kNotDeck, "a model that only begins with a Deck's digits: not a Deck");
    // (the token may sit anywhere in the reported name, because that is how drivers have written it; where two are present,
    // the first one whose four digits end there decides)
    expect(deck_variant(DECK_ID_UNKNOWN, "Mesa preview AMD Custom GPU 0932 (RADV VANGOGH)") == kDeckOled &&
           deck_variant(DECK_ID_UNKNOWN, "custom gpu 0932 custom gpu 0405") == kDeckOled &&
           deck_variant(DECK_ID_UNKNOWN, "AMD Custom GPU 040") == kNotDeck,
           "where the model's name sits in the reported name: inside it, twice, or one digit short");
    // (both answers a Deck gives, weighed together: its own model name says which Deck it is whatever its driver answers
    // by, and the reported name still says a Deck where that folder cannot be read - Windows, a container, a VM)
    expect(deck_variant(DECK_ID_LCD, "AMD Radeon RX 6600 (RADV NAVI23)") == kDeckLcd &&
           deck_variant(DECK_ID_OLED, "") == kDeckOled, "the machine's own model name, with nothing to fall back on");
    expect(deck_variant(DECK_ID_UNKNOWN, "AMD Custom GPU 0932 (RADV VANGOGH)") == kDeckOled &&
           deck_variant(DECK_ID_UNKNOWN, "Intel Arc A750") == kNotDeck,
           "no model name read: the reported name decides, and a normal card is still not a Deck");
    // (the model has to be its own word inside the driver's name, at both ends: a card named with the digits inside another
    // word, or with one glued after them, is not this machine and must not be given a Deck's picture)
    expect(deck_variant("NotCustom GPU 0405") == kNotDeck && deck_variant("AMD Custom GPU 0405M") == kNotDeck &&
           deck_variant("Mesa preview AMD Custom GPU 0932X (RADV VANGOGH OLED)") == kNotDeck,
           "the model's digits inside another word, or run on past them: not a Deck");
    // (where the two answers disagree, the machine's own model name decides: a Deck whose driver answers with the other
    // variant's APU is still the Deck its firmware says, and one Mesa version has already reported an OLED elsewhere)
    expect(deck_variant(DECK_ID_LCD, "AMD Custom GPU 0932 (RADV VANGOGH)") == kDeckLcd &&
           deck_variant(DECK_ID_OLED, "AMD Custom GPU 0405 (RADV VANGOGH)") == kDeckOled,
           "the two answers disagree: the machine's own model name wins over the driver's");
    // (the clock rules are measured on the Steam Deck only: its own APU as the integrated GPU, by the name its driver
    // reports for it, on a machine whose firmware does not name another computer. Every other machine keeps the
    // driver's clocks, whatever its firmware or name says)
    expect(measured_deck(true, false, "AMD Custom GPU 0405 (RADV VANGOGH)") &&
           measured_deck(true, false, "AMD Custom GPU 0932 (RADV VANGOGH)") &&
           measured_deck(true, false, "Mesa preview AMD Custom GPU 0932 (RADV VANGOGH)"),
           "measured_deck: the Steam Deck LCD and OLED by the GPU's name, integrated, with no firmware naming another machine");
    expect(!measured_deck(true, false, "AMD Ryzen Z1 Extreme (RADV PHOENIX)") &&
           !measured_deck(true, false, "AMD Radeon RX 6600 (RADV NAVI23)") &&
           !measured_deck(true, false, "Intel Arc A750") && !measured_deck(true, false, nullptr),
           "measured_deck: another GPU is not the Steam Deck, whatever its firmware says or does not say");
    expect(!measured_deck(true, true, "AMD Custom GPU 0405 (RADV VANGOGH)") && !measured_deck(true, true, "AMD Custom GPU 0932 (RADV VANGOGH)"),
           "measured_deck: the Deck APU's name inside a machine whose firmware names another computer is not the Steam Deck");
    expect(!measured_deck(false, false, "AMD Custom GPU 0405 (RADV VANGOGH)") && !measured_deck(false, false, "AMD Custom GPU 0932 (RADV VANGOGH)"),
           "measured_deck: the Deck APU's name on a discrete GPU is not the Deck's integrated GPU");
    Facts unset;
    unset.amd = true, unset.deck = true, unset.auto_adapt = true, unset.level = "auto";
    expect(choose(unset).pstate == PEAK && !choose(unset).adapt && looked_at(unset),
           "unset on the Deck's APU, its level auto: balanced by default");
    unset.render_thread = true;
    expect(choose(unset).pstate == PEAK && !choose(unset).adapt && looked_at(unset),
           "unset on the Deck's APU with the render thread: the peak held, not adaptive");
    unset.render_thread = false;
    unset.env = "peak";
    expect(choose(unset).pstate == PEAK && !choose(unset).adapt, "RX_VK_GPU_CLOCK=peak on the Deck: the peak held throughout, as before");
    unset.env = nullptr;
    unset.level = "manual";
    expect(choose(unset).pstate == NONE, "unset on the Deck with a level someone chose: left alone");
    unset.level = nullptr;
    expect(choose(unset).pstate == NONE, "unset on the Deck, its level unread: left alone");
    Facts flagged = unset;
    flagged.auto_adapt = false, flagged.level = "auto";
    expect(choose(flagged).pstate == NONE && !looked_at(flagged),
           "unset on another handheld with SteamDeck=1: not by default, nothing read");
    flagged.env = "1";
    expect(choose(flagged).pstate == STANDARD && choose(flagged).adapt && looked_at(flagged),
           "but RX_VK_GPU_CLOCK=1 there: the Deck's rule (Adapt's)");
    Facts desk;
    desk.amd = true, desk.level = "auto";
    expect(choose(desk).pstate == NONE && !looked_at(desk), "unset on another AMD GPU: the driver's own, nothing read");
    unset.env = "";
    unset.level = "auto";
    expect(choose(unset).pstate == NONE && !looked_at(unset), "an empty RX_VK_GPU_CLOCK: off, on the Deck too");
    expect(!asked(nullptr) && !asked("") && !asked("0") && !asked("off") && asked("1") && asked("peak"),
           "asked: only a value other than 0 or off");
    Facts deck;
    deck.amd = true, deck.deck = true, deck.auto_adapt = true, deck.level = "auto", deck.env = "1";
    expect(choose(deck).pstate == STANDARD && choose(deck).adapt, "RX_VK_GPU_CLOCK=1, the Deck, its level auto: Adapt's rule");
    deck.render_thread = true;
    expect(choose(deck).pstate == PEAK && !choose(deck).adapt, "RX_VK_GPU_CLOCK=1, the Deck, the render thread: the peak");
    deck.render_thread = false;
    Facts chosen = deck;
    for (const char* level : {"manual", "high", "low", "profile_standard", "profile_peak", "profile_min_sclk"}) {
        chosen.level = level;
        expect(choose(chosen).pstate == NONE, "the Deck with a level someone chose: left alone");
    }
    chosen.level = nullptr;
    expect(choose(chosen).pstate == NONE, "the Deck, its level unread: left alone");
    Facts apu;
    apu.amd = true, apu.level = "auto", apu.env = "1";
    expect(choose(apu).pstate == NONE, "RX_VK_GPU_CLOCK=1 on another AMD GPU: not measured, left to the driver");
    Facts off = deck;
    for (const char* e : {"0", "off"}) {
        off.env = e;
        expect(choose(off).pstate == NONE && !looked_at(off), "RX_VK_GPU_CLOCK=0 or off: the driver's own, on the Deck too");
    }
    Facts asked = apu;
    asked.env = "peak";
    expect(choose(asked).pstate == PEAK, "RX_VK_GPU_CLOCK=peak on another AMD GPU");
    expect(!choose(asked).adapt, "RX_VK_GPU_CLOCK=peak: held, not adaptive");
    asked.env = "standard";
    expect(choose(asked).pstate == STANDARD && !choose(asked).adapt, "RX_VK_GPU_CLOCK=standard: held, not adaptive");
    asked.env = "maximum";
    expect(choose(asked).pstate == PEAK && looked_at(asked), "maximum uses the AMD peak profile outside SteamOS");
    for (const char* mode : {"maximum", "standard", "peak"}) {
        asked.env = mode;
        asked.level = "manual";
        expect(choose(asked).pstate == NONE, "performance choices respect a manual clock");
        asked.level = nullptr;
        expect(choose(asked).pstate == NONE, "performance choices require a known automatic level");
    }
    asked.level = "manual";
    asked.env = "1";
    expect(choose(asked).pstate == NONE, "RX_VK_GPU_CLOCK=1 with a level someone chose: left alone");
    asked.env = "yes";
    expect(choose(asked).pstate == NONE, "a value it does not know: the driver's own");
    Facts nvidia;
    nvidia.deck = false, nvidia.level = "auto", nvidia.env = "peak";
    expect(choose(nvidia).pstate == NONE, "not AMD: nothing, even asked");
    expect(!strcmp(name(PEAK), "peak") && !strcmp(name(STANDARD), "standard"), "the names for the log");
    {   // (the game's waits as one span: overlapping waits once)
        struct Seen {
            int64_t total;
            int n;
        };
        const auto span = [](std::initializer_list<std::pair<int, int64_t>> events) {   // (+1 begin, -1 end, at a time)
            WaitSpan w;
            for (auto& [e, at] : events) e > 0 ? w.begin(at) : w.end(at);
            return Seen{w.total.load(), w.under_way()};
        };
        expect(span({{1, 0}, {-1, 30}}).total == 30, "waits: one wait, its time");
        expect(span({{1, 0}, {1, 0}, {-1, 30}, {-1, 30}}).total == 30, "waits: two threads over the same 30 ms: 30, not 60");
        constexpr int64_t kHalf = int64_t{1} << 55, kTop = (int64_t{1} << 56) - 1;   // (half the word's clock; its top)
        expect(span({{1, 1}, {-1, 2}, {1, kHalf + 10}, {-1, kHalf + 20}}).total == 11 &&
                   span({{1, 0}, {-1, kHalf + 5}}).total == kHalf + 5,
               "waits: times compared as they are: a wait half the word's clock after another, and one that long, counted");
        const Seen top = span({{1, kTop - 5}, {-1, kTop + 100}, {1, kTop + 200}, {-1, kTop + 300}});
        expect(top.total == 5 && top.n == 0, "waits: a time past the word's 2^56 held at its top: nothing more counted, none left under way");
        expect(span({{1, 0}, {1, 20}, {-1, 30}, {-1, 50}}).total == 50, "waits: two that overlap: the time either waits");
        expect(span({{1, 0}, {1, 10}, {-1, 20}, {-1, 100}}).total == 100, "waits: one within another: the outer one's time");
        expect(span({{1, 0}, {-1, 10}, {1, 20}, {-1, 30}}).total == 20, "waits: two apart: both, not the time between");
        expect(span({{1, 0}, {-1, 30}, {1, 20}, {-1, 40}}).total == 40,
               "waits: a begin whose time was read before the last end (another thread's, read late): from that end, not twice");
        const Seen odd = span({{-1, 5}, {1, 10}, {1, 8}, {-1, 20}, {-1, 25}});
        expect(odd.total == 15 && odd.n == 0, "waits: an end with no begin, or a time read late, counts nothing more");
        const Seen open = span({{1, 0}, {1, 10}, {-1, 40}});
        expect(open.total == 40 && open.n == 1, "waits: counted up to the last begin or end while one is still under way");
        WaitSpan full;   // (255 under way at most: the next begin is refused, and makes no end)
        bool all = true;
        for (int k = 0; k < 255; k++) all = all && full.begin(10 + k) >= 0;
        const int64_t refused = full.begin(300);
        expect(all && refused == -1 && full.under_way() == 255, "waits: 255 under way at most, the next begin refused (-1)");
    }
    {   // (the review's case: two threads each wait over the same 30 ms of every half-second tick, 6 % of the time: summed,
        // 12 %, the peak in 4.5 s; as one span, the standard stays)
        Adapt one, summed;
        WaitSpan w;
        int64_t sum = 0;
        for (int64_t k = 1; k <= 120; k++) {
            const int64_t t0 = k * 500'000'000 - 100'000'000;
            w.begin(t0), w.begin(t0), w.end(t0 + 30'000'000), w.end(t0 + 30'000'000);
            sum += 2 * 30'000'000;
            one.step(k * 500'000'000, w.total);
            summed.step(k * 500'000'000, sum);
        }
        expect(one.state == STANDARD && summed.state == PEAK,
               "waits: two threads over the same 30 ms a tick: 6 % of the time as one span (the standard), not 12 % (the peak)");
    }
    {   // (the waits' clock from the process's start: gpu_clock_origin set before main, and gpu_clock_now the steady clock's time
        // from it, between the steady clock's own reads around the call, however long anything paused; the origin a time
        // of the process's, past the steady clock's own (the system's boot), which a clock from that is as far behind as
        // the uptime the process began at, so a pause after the call that long would hide it)
        const auto ns = [](std::chrono::steady_clock::duration d) {
            return int64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(d).count());
        };
        const auto r0 = std::chrono::steady_clock::now();
        const int64_t t = mkwvk::gpu_clock_now();
        const auto r1 = std::chrono::steady_clock::now();
        expect(mkwvk::gpu_clock_origin.time_since_epoch().count() > 0 && mkwvk::gpu_clock_origin <= test_start &&
                   ns(r0 - mkwvk::gpu_clock_origin) <= t && t <= ns(r1 - mkwvk::gpu_clock_origin),
               "waits: the clock counts from the process's start");
    }
    {   // (a begin refused at 255 under way: gpu_clock_timed makes no end for it, which would end another's wait)
        mkwvk::gpu_clock_adapting = true;
        for (int k = 0; k < 255; k++) mkwvk::gpu_clock_waits.begin(mkwvk::gpu_clock_now());
        mkwvk::gpu_clock_timed(1'000'000'000, [] { return 1; });
        const int left = mkwvk::gpu_clock_waits.under_way();
        for (int k = 0; k < 255; k++) mkwvk::gpu_clock_waits.end(mkwvk::gpu_clock_now());
        expect(left == 255 && mkwvk::gpu_clock_waits.under_way() == 0, "waits: a wait not counted (255 under way) makes no end");
        mkwvk::gpu_clock_adapting = false;
    }
    {   // (gpu_clock_timed, as the renderer's entries time the game's waits: while adapting, whatever the wait answers)
        mkwvk::gpu_clock_adapting = true;
        const int64_t before = mkwvk::gpu_clock_waits.total.load();
        const int r = mkwvk::gpu_clock_timed(1'000'000'000, [] {   // (the frame limiter's: 30 ms waited, then no part: -1)
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
            return -1;
        });
        const int64_t after_skip = mkwvk::gpu_clock_waits.total.load();
        const int64_t d0 = mkwvk::gpu_clock_now();
        const int done = mkwvk::gpu_clock_timed(1'000'000'000, [] { return 1; });   // (the host's wait then: its fence done)
        const int64_t d1 = mkwvk::gpu_clock_now(), after_done = mkwvk::gpu_clock_waits.total.load();
        // (the done fence's count is within its own call, however late the scheduler ran it: nothing of the wait before)
        expect(r == -1 && done == 1 && after_skip - before >= 30'000'000 && after_done - after_skip <= d1 - d0,
               "waits: the frame limiter's wait that hands back -1 after 30 ms counts its 30 ms; the done fence after it, its own");
        const int64_t at = mkwvk::gpu_clock_waits.total.load();
        mkwvk::gpu_clock_timed(0, [] {   // (a poll: no timeout)
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            return 0;
        });
        expect(mkwvk::gpu_clock_waits.total.load() == at, "waits: a poll is not a wait");
        mkwvk::gpu_clock_adapting = false;
        mkwvk::gpu_clock_timed(1'000'000'000, [] {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            return 1;
        });
        expect(mkwvk::gpu_clock_waits.total.load() == at, "waits: not timed while the clock does not follow them");
    }
    {   // (two threads' waits through gpu_clock_timed, one within the other: the outer one's time, not both. The outer wait
        // begins first and ends only after the inner one has, however late either thread runs; each is timed as it ran. The
        // count lies within the outer call, from just before it to just after it, and covers the outer wait's own time; both
        // are under way in the span inside the inner one, which a count of each wait's own time, apart, is not: each of these
        // holds whatever the schedule)
        mkwvk::gpu_clock_adapting = true;
        const int64_t before = mkwvk::gpu_clock_waits.total.load();
        std::atomic<bool> outer_in{false}, inner_done{false};
        int64_t outer_ns = 0, outer_call_ns = 0, inner_ns = 0;
        int inner_seen = 0;   // (the waits under way in the span, seen from within the inner one: both)
        std::thread outer([&] {
            const int64_t c0 = mkwvk::gpu_clock_now();
            mkwvk::gpu_clock_timed(1'000'000'000, [&] {
                const int64_t t0 = mkwvk::gpu_clock_now();
                outer_in = true;
                while (!inner_done) std::this_thread::sleep_for(std::chrono::milliseconds(1));
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
                outer_ns = mkwvk::gpu_clock_now() - t0;
                return 1;
            });
            outer_call_ns = mkwvk::gpu_clock_now() - c0;
        });
        while (!outer_in) std::this_thread::yield();
        mkwvk::gpu_clock_timed(1'000'000'000, [&] {
            const int64_t t0 = mkwvk::gpu_clock_now();
            inner_seen = mkwvk::gpu_clock_waits.under_way();
            std::this_thread::sleep_for(std::chrono::milliseconds(40));
            inner_ns = mkwvk::gpu_clock_now() - t0;
            return 1;
        });
        inner_done = true;
        outer.join();
        const int64_t spent = mkwvk::gpu_clock_waits.total.load() - before;
        expect(inner_seen == 2 && inner_ns >= 40'000'000 && spent >= outer_ns && spent <= outer_call_ns,
               "waits: a wait within another's, on two threads: counted once (the outer one's time, not both)");
        mkwvk::gpu_clock_adapting = false;
    }
    {   // (the span's own adds from threads at once: the total is the sum of what each begin and end answered it counted, none
        // lost to another's add, and none under way after them)
        WaitSpan w;
        std::atomic<int64_t> answered{0};
        std::vector<std::thread> threads;
        for (int k = 0; k < 4; k++)
            threads.emplace_back([&] {
                int64_t mine = 0;
                for (int i = 0; i < 100'000; i++) {
                    const int64_t began = w.begin(mkwvk::gpu_clock_now());   // (a begin counts too, with others under way)
                    if (began < 0) continue;
                    mine += began + w.end(mkwvk::gpu_clock_now());
                }
                answered.fetch_add(mine);
            });
        for (auto& th : threads) th.join();
        expect(w.total.load() == answered.load() && w.total.load() > 0 && w.under_way() == 0,
               "waits: from threads at once, the total is every change's count, none lost");
    }
    {   // (the span from threads at once: 4 threads of 100,000 waits; after them none under way, and never more than the time)
        mkwvk::gpu_clock_adapting = true;
        const int64_t t0 = mkwvk::gpu_clock_now(), before = mkwvk::gpu_clock_waits.total.load();
        std::vector<std::thread> threads;
        for (int k = 0; k < 4; k++)
            threads.emplace_back([] {
                for (int i = 0; i < 100'000; i++) mkwvk::gpu_clock_timed(1, [] { return 1; });
            });
        for (auto& th : threads) th.join();
        const int64_t spent = mkwvk::gpu_clock_waits.total.load() - before, wall = mkwvk::gpu_clock_now() - t0;
        expect(mkwvk::gpu_clock_waits.under_way() == 0 && spent > 0 && spent <= wall,
               "waits: from threads at once, every begin ended and the span no longer than the time it took");
        mkwvk::gpu_clock_adapting = false;
    }
    // (RX_VK_GPU_CLOCK=adaptive: asked by name where 1 asks for Adapt's rule, the Deck's APU (deck: or SteamDeck=1 on an
    // integrated GPU) whose level is auto; from the standard. Any other GPU: the driver's own, looked at and said)
    asked = apu;
    asked.env = "adaptive";
    expect(choose(asked).pstate == NONE && !choose(asked).adapt && looked_at(asked),
           "adaptive on another AMD GPU: not measured, left to the driver, said");
    asked.render_thread = true;
    expect(choose(asked).pstate == NONE && !choose(asked).adapt, "adaptive on another AMD GPU with the render thread: left to the driver");
    asked.render_thread = false, asked.auto_adapt = true;   // (the policy alone does not make another GPU the Deck)
    expect(choose(asked).pstate == NONE, "adaptive on another AMD GPU, the policy's rule set: left to the driver");
    // (a handheld-class AMD APU, Apu: adaptive taken there as on the Deck, from the standard, its level auto; the default
    // and 1 stay the Deck's)
    Facts handheld = apu;
    handheld.handheld = true, handheld.env = "adaptive";
    expect(choose(handheld).pstate == STANDARD && choose(handheld).adapt && looked_at(handheld) &&
               !strcmp(choose(handheld).why, "RX_VK_GPU_CLOCK=adaptive on a handheld-class AMD APU"),
           "adaptive on a handheld-class AMD APU: Adapt's rule, from the standard, said as such");
    handheld.render_thread = true;
    expect(choose(handheld).pstate == PEAK && !choose(handheld).adapt, "adaptive on a handheld-class APU with the render thread: the peak");
    handheld.render_thread = false;
    for (const char* level : {"manual", "profile_standard", "profile_peak"}) {
        handheld.level = level;
        expect(choose(handheld).pstate == NONE, "adaptive on a handheld-class APU with a level someone chose: left alone");
    }
    handheld.level = nullptr;
    expect(choose(handheld).pstate == NONE, "adaptive on a handheld-class APU, the level unread: left alone");
    handheld.level = "auto";
    handheld.env = nullptr;
    expect(choose(handheld).pstate == NONE && !looked_at(handheld), "unset on a handheld-class APU: the default stays the Deck's");
    handheld.env = "1";
    expect(choose(handheld).pstate == NONE, "RX_VK_GPU_CLOCK=1 on a handheld-class APU: the Deck's rule, not taken here");
    Facts nv_handheld = nvidia;
    nv_handheld.handheld = true, nv_handheld.env = "adaptive";
    expect(choose(nv_handheld).pstate == NONE, "adaptive, handheld set but not AMD: nothing");
    Facts on_deck = deck;   // (on the Deck itself, its APU and SteamOS as they are)
    on_deck.env = "adaptive";
    expect(choose(on_deck).pstate == STANDARD && choose(on_deck).adapt && looked_at(on_deck), "adaptive on the Steam Deck: from the standard");
    on_deck.auto_adapt = false;   // (SteamDeck=1 on an integrated GPU, or the Deck under Windows' policy: as 1 does)
    expect(choose(on_deck).pstate == STANDARD && choose(on_deck).adapt, "adaptive where deck holds without the policy: from the standard");
    on_deck.auto_adapt = true, on_deck.render_thread = true;
    expect(choose(on_deck).pstate == PEAK && !choose(on_deck).adapt, "adaptive on the Steam Deck with the render thread: the peak");
    for (bool rt : {false, true}) {   // (a level someone chose, or one unread, stays theirs, with the render thread too)
        on_deck.render_thread = rt;
        for (const char* level : {"manual", "high", "low", "profile_standard", "profile_peak", "profile_min_sclk", "profile_min_mclk", "profile_exit", "perf_determinism"}) {
            on_deck.level = level;
            expect(choose(on_deck).pstate == NONE && !choose(on_deck).adapt, "adaptive on the Deck with a level someone chose: left alone");
        }
        on_deck.level = nullptr;
        expect(choose(on_deck).pstate == NONE && !choose(on_deck).adapt, "adaptive on the Deck, the level unread: left alone");
        on_deck.level = "auto";
    }
    nvidia.env = "adaptive";
    expect(choose(nvidia).pstate == NONE && !choose(nvidia).adapt, "adaptive, not AMD: nothing");
    asked = nvidia, asked.render_thread = true, asked.deck = true;
    expect(choose(asked).pstate == NONE && !choose(asked).adapt, "adaptive with the render thread, not AMD (deck set): nothing");
    Facts by_default = deck;
    by_default.env = nullptr;
    expect(choose(by_default).pstate == PEAK && !choose(by_default).adapt, "unset on the Deck: balanced by default");
    by_default.env = "peak";
    expect(choose(by_default).pstate == PEAK && !choose(by_default).adapt, "peak on the Deck: held, not adaptive (the old default)");
    const int64_t s = 1'000'000'000;
    {   // (Market and Hyrule Field as measured, their ticks spread around their share: never the peak)
        Run market, hyrule;
        market.go(0.03, 0.084, 0.039, 600);
        hyrule.go(0.04, 0.102, 0.067, 600);
        expect(market.changes.empty() && hyrule.changes.empty(), "adaptive: a scene that waits for the CPU stays at the standard");
    }
    {   // (Kokiri Forest as measured: 15 % at the standard, its ticks 10 and 20 %; 7.7 % at the peak)
        Run kokiri;
        kokiri.go(0.10, 0.20, 0.077, 900);
        const int64_t p0 = kokiri.first(PEAK);
        // (a settling half second, then two looks of four half-second ticks)
        expect(p0 == 4'500'000'000, "adaptive: a scene that waits for the GPU: the peak in 4.5 s");
        // (each try of the standard after a hold of 30, 60, 120, 240 and 240 s, and back at the peak within 6 s of it)
        int64_t at = p0;
        bool ladder = true;
        for (int64_t hold : {30, 60, 120, 240, 240}) {
            const int64_t tried = kokiri.first(STANDARD, at), back = kokiri.first(PEAK, tried);
            ladder = ladder && tried == at + hold * s && back - tried == 4'500'000'000;
            at = back;
        }
        expect(ladder, "adaptive: the standard tried after 30, 60, 120, 240, 240 s at the peak, each try back at the peak in 4.5 s");
        expect(kokiri.at_standard < kokiri.at_peak / 15, "adaptive: under ~7 % of the time at the standard in a scene that waits for the GPU");
    }
    {   // (a second of 60 % waits, a load or a hitch, wherever it falls, over Hyrule Field's share: not the scene)
        for (double at : {20.0, 20.5, 21.0, 21.5, 22.0}) {
            Run burst;
            burst.go(0.071, 0.071, 0.067, at);
            burst.go(0.60, 0.60, 0.60, 1);
            burst.go(0.071, 0.071, 0.067, 60);
            expect(burst.changes.empty(), "adaptive: a second's burst of waits does not move the clock");
        }
        // (and two ticks a second late with it, as a thread held up by the same hitch would make them)
        for (double at : {20.0, 20.5, 21.0, 21.5, 22.0}) {
            Run late;
            late.go(0.071, 0.071, 0.067, at);
            late.go(0.60, 0.60, 0.60, 2, s);
            late.go(0.071, 0.071, 0.067, 60);
            expect(late.changes.empty(), "adaptive: a late tick counts as one tick, its share capped");
        }
    }
    {   // (the cap is 15 % a tick: ticks of 5.2 and 16 %, 10.1 % a look once capped, go to the peak in 4.5 s; with a cap of
        // 14.8 % or less they would be 10 % or less and stay)
        Run capped;
        capped.go(0.052, 0.16, 0.08, 10);
        expect(capped.first(gpu_clock::PEAK) == 4'500'000'000, "adaptive: a tick's share capped at 15 %, not lower");
    }
    {   // (a tick's share is of the time it took: a steady 9 % scene, one tick in four a second long, stays a 9 % scene)
        Run slow;
        for (int k = 0; k < 40; k++) {
            slow.go(0.09, 0.09, 0.09, 1.5);
            slow.go(0.09, 0.09, 0.09, 1, s);
        }
        expect(slow.changes.empty(), "adaptive: a long tick's waits are over its own length, not half a second");
        Run busy;   // (and a steady 10.5 % scene with the same long ticks is a 10.5 % scene: the peak, at its second look)
        for (int k = 0; k < 4; k++) {
            busy.go(0.105, 0.105, 0.08, 1.5);
            busy.go(0.105, 0.105, 0.08, 1, s);
        }
        expect(busy.first(gpu_clock::PEAK) == 5'500'000'000, "adaptive: a long tick's waits count whole, up to the cap");
    }
    {   // (a second of 60 % waits over a scene's 8.3 %, the most Adapt's comment says it holds for (Hyrule Field's was 7.1 % on 2026-12-05),
        // wherever it falls within the ticks: every 50 ms of offset)
        bool held = true;
        for (int64_t off = -500'000'000; off < 1'000'000'000; off += 50'000'000) {   // (from 19.5 s: either side of a look's end)
            Adapt a;
            int64_t waited = 0;
            const int64_t b0 = 20 * s + off, b1 = b0 + s;
            for (int64_t t = 500'000'000; t <= 60 * s; t += 500'000'000) {
                const int64_t t0 = t - 500'000'000, in = std::max<int64_t>(0, std::min(t, b1) - std::max(t0, b0));
                waited += (int64_t)(0.083 * 5e8 + (0.60 - 0.083) * (double)in);
                held = held && a.step(t, waited) == STANDARD;
            }
        }
        expect(held, "adaptive: a second's burst, at any offset within the ticks, does not move the clock");
        // (and a share of 10 % exactly, as floating point sums it, is not above it)
        Adapt a;
        int64_t t = 0, waited = 0;
        for (int i = 0; i < 40; i++) {
            const int64_t ms[] = {40, 20, 70, 70};   // (the first tick is no look's: each look sums 20, 70, 70, 40 ms, 0.10000000000000002)
            t += 500'000'000, waited += ms[i % 4] * 1'000'000;
            a.step(t, waited);
        }
        expect(a.state == STANDARD, "adaptive: 10 % exactly is not above the line");
    }
    {   // (the scene changes: Kokiri, then Hyrule Field, then Kokiri again)
        Run trip;
        trip.go(0.10, 0.20, 0.077, 500);
        const int64_t hold_kokiri = trip.a.hold;
        trip.go(0.04, 0.102, 0.067, 300);
        expect(hold_kokiri == Adapt::kHoldMaxNs && trip.a.state == STANDARD,
               "adaptive: back at the standard by the next try once the GPU is not what the frame waits for");
        const int64_t left = trip.now;
        trip.go(0.10, 0.20, 0.077, 20);
        const int64_t again = trip.first(PEAK, left);
        expect(again > left && again - left <= 6 * s && trip.a.hold == Adapt::kHoldNs,
               "adaptive: the peak again within 6 s, its hold back to 30 s (the standard had held)");
    }
    {   // (a try back at the peak later than 4.5 s, its ticks late: straight back still within 6 s; after one look below: not)
        Adapt a;
        a.change(PEAK, 0);
        a.step(Adapt::kHoldNs, 0);   // (the try of the standard: the hold was 30 s)
        int64_t t = Adapt::kHoldNs, w = 0, back = -1;   // (back: the tick the peak came back at)
        const int64_t ticks[] = {500, 500, 1500, 500, 500, 500, 500, 500, 500};   // (one tick a second late: back at 5.5 s)
        for (int64_t ms : ticks) t += ms * 1'000'000, w += ms * 150'000, a.step(t, w), back = back < 0 && a.state == PEAK ? t : back;
        expect(a.state == PEAK && back - Adapt::kHoldNs == 5'500'000'000 && a.hold == 2 * Adapt::kHoldNs,
               "adaptive: a try back at the peak in 5.5 s came straight back: the hold doubled");
        Adapt b;
        b.change(PEAK, 0);
        b.step(Adapt::kHoldNs, 0);
        t = Adapt::kHoldNs, w = 0, back = -1;
        for (int i = 0; i < 13; i++)
            t += 500'000'000, w += (i >= 1 && i <= 4 ? 25 : 75) * 1'000'000, b.step(t, w), back = back < 0 && b.state == PEAK ? t : back;   // (one look of 5 %)
        expect(b.state == PEAK && back - Adapt::kHoldNs == 6'500'000'000 && b.hold == Adapt::kHoldNs,
               "adaptive: a try back at the peak in 6.5 s, after a look below the line, had held: the hold stays 30 s");
    }
    {   // (the standard's log: the time at the peak, the hold's 30 s, or 40 s where the level was not read for 10 s after it)
        Adapt a;
        a.change(PEAK, 0);
        const Adapt before = a;
        expect(a.step(Adapt::kHoldNs, 0) == STANDARD && a.held_for == Adapt::kHoldNs,
               "adaptive: the standard tried after the hold, its time at the peak 30 s");
        Adapt late = a;
        late.applied(Adapt::kHoldNs + 3'000'000'000);
        expect(late.held_for == Adapt::kHoldNs + 3'000'000'000 && late.since == Adapt::kHoldNs + 3'000'000'000,
               "adaptive: the standard made 3 s after the tick that asked it: its time at the peak 33 s");
        a.not_made(before);
        expect(a.step(Adapt::kHoldNs + 10'000'000'000, 0) == STANDARD && a.held_for == Adapt::kHoldNs + 10'000'000'000,
               "adaptive: the standard tried 10 s after the hold (the level not read meanwhile), its time at the peak 40 s");
    }
    {   // (a try back at the peak in 6.5 s, both looks above the line, a tick 2.5 s late: later than 6 s, so not straight back)
        Adapt a;
        a.change(PEAK, 0);
        a.step(Adapt::kHoldNs, 0);
        int64_t t = Adapt::kHoldNs, w = 0, back = -1;   // (back: the tick the peak came back at)
        const int64_t ticks[] = {500, 500, 500, 500, 500, 500, 500, 500, 2500};
        for (int64_t ms : ticks) t += ms * 1'000'000, w += ms * 150'000, a.step(t, w), back = back < 0 && a.state == PEAK ? t : back;
        expect(a.state == PEAK && back - Adapt::kHoldNs == 6'500'000'000 && a.hold == Adapt::kHoldNs,
               "adaptive: a try back at the peak in 6.5 s, every look above the line: the hold stays 30 s");
    }
    {   // (a try back at the peak in 6.0 s exactly, a tick 1.5 s late: straight back, the hold doubled)
        Adapt a;
        a.change(PEAK, 0);
        a.step(Adapt::kHoldNs, 0);
        int64_t t = Adapt::kHoldNs, w = 0, back = -1;   // (back: the tick the peak came back at)
        const int64_t ticks[] = {500, 500, 500, 500, 500, 500, 500, 500, 2000};
        for (int64_t ms : ticks) t += ms * 1'000'000, w += ms * 150'000, a.step(t, w), back = back < 0 && a.state == PEAK ? t : back;
        expect(a.state == PEAK && back - Adapt::kHoldNs == Adapt::kTryNs && a.hold == 2 * Adapt::kHoldNs,
               "adaptive: a try back at the peak in 6.0 s exactly came straight back");
    }
    {   // (a change not made, the level not read: what the looks saw is dropped, so a scene that waits for the CPU by the
        // time the level can be read does not get the peak from it)
        Adapt a;
        int64_t t = 0, w = 0;
        for (int i = 0; i < 8; i++) t += 500'000'000, w += 75'000'000, a.step(t, w);   // (one look of 15 %, three ticks of the next)
        const Adapt before = a;
        t += 500'000'000, w += 300'000'000;   // (the tick whose change is not made: 60 % waits)
        expect(a.step(t, w) == PEAK, "adaptive: the peak asked for");
        a.not_made(before);
        expect(a.state == STANDARD && a.look_n == 0 && a.ups == 0, "adaptive: a change not made: the state held, the looks begun again");
        // (from here a look of 9 %, then one of 10.5 %: one fresh look above, not two. The tick not made, counted in the first,
        // would make it 10.5 % too: the peak)
        bool moved = false;
        for (int i = 0; i < 8; i++) t += 500'000'000, w += i < 4 ? 45'000'000 : 52'500'000, moved |= a.step(t, w) != STANDARD;
        expect(!moved, "adaptive: no peak from looks, or the tick, before a change not made");
        // (and the ticks after it timed from the tick not made: eight of 10.5 %, the peak at the eighth)
        Adapt b = before;
        int64_t tb = before.tick_t + 500'000'000, wb = before.tick_w + 300'000'000;
        b.step(tb, wb);
        b.not_made(before);
        int at = 0;
        for (int i = 1; i <= 8 && !at; i++) tb += 500'000'000, wb += 52'500'000, at = b.step(tb, wb) == PEAK ? i : 0;
        expect(at == 8, "adaptive: after a change not made, the ticks timed from it: the peak at the eighth of 10.5 %");
    }
    {   // (a try of the standard not made at the end of a 60 s hold: the peak, its hold still 60 s, the try asked again)
        Adapt a;
        a.hold = 2 * Adapt::kHoldNs;
        a.change(PEAK, 0);
        a.step(1 * s, 0);
        const Adapt before = a;
        expect(a.step(2 * Adapt::kHoldNs, 0) == STANDARD, "adaptive: the try asked for after 60 s");
        a.not_made(before);
        expect(a.state == PEAK && a.hold == 2 * Adapt::kHoldNs && a.step(2 * Adapt::kHoldNs + 500'000'000, 0) == STANDARD,
               "adaptive: a try not made: the peak, its hold kept, the try asked again at the next tick");
    }
    {   // (a change made late, the thread held up between the choice and the driver's answer: the hold from the change)
        Adapt a;
        a.change(PEAK, 0);
        a.applied(30 * s);
        expect(a.step(31 * s, 0) == PEAK && a.step(59 * s, 0) == PEAK && a.step(60 * s, 0) == STANDARD,
               "adaptive: the peak's hold counted from the change made");
        a.applied(70 * s);
        a.step(70 * s + 400'000'000, 0);
        expect(!a.looking, "adaptive: the settling counted from the change made");
    }
    {   // (looks above and below in turn, 12 %, 7 %, 12 %, 7 %...: never two above in a row)
        Adapt a;
        int64_t t = 0, w = 0;
        bool moved = false;
        for (int i = 0; i < 81; i++) t += 500'000'000, w += ((i - 1) / 4 % 2 ? 35 : 60) * 1'000'000, moved |= a.step(t, w) != STANDARD;
        expect(!moved, "adaptive: a look below the line begins the count again");
    }
    {   // (the half second after a change is the frames in flight: not looked at)
        Adapt a;
        a.change(PEAK, 0);
        a.step(Adapt::kHoldNs, 0);   // (the try of the standard begins)
        expect(a.state == STANDARD && a.trying, "adaptive: the try of the standard after the peak's hold");
        a.step(Adapt::kHoldNs + 400'000'000, 80'000'000);
        expect(!a.looking, "adaptive: no look within the settling time");
        a.step(Adapt::kHoldNs + 900'000'000, 100'000'000);
        expect(a.looking && a.look_n == 0 && a.look_sum == 0, "adaptive: the look begins after it, its waits from there");
    }
    {   // (a clock that goes back, or stands still: nothing counted)
        Adapt a;
        a.step(1 * s, 0);   // (looking from here)
        a.step(2 * s, 0);   // (one tick of no waits)
        a.step(1 * s, 1 * s);
        a.step(1 * s, 2 * s);
        expect(a.look_n == 1 && a.look_sum == 0 && a.state == STANDARD, "adaptive: no time since the last tick: nothing counted");
    }
    // (the rule's thread, its ticks with a made-up device: gpu_clock::Worker, as adapt_start runs it)
    {   // (a scene that waits for the GPU: the peak asked at 4.5 s, once; the standard tried after the peak's 30 s, from the
        // change made, a request's own time included)
        FakeIo io;
        io.set_ns = 8'000'000;
        Worker<FakeIo> wk(io, STANDARD);
        bool on = true;
        while (on && io.t < 36 * s) on = tick(wk, 0.12);
        expect(on && io.asked.size() == 2 && io.asked[0].first == 4'500'000'000 && io.asked[0].second == PEAK,
               "worker: a scene that waits for the GPU: the peak asked at 4.5 s");
        expect(io.asked.size() == 2 && io.asked[1].second == STANDARD && io.asked[1].first == 34'508'000'000,
               "worker: the standard tried 30 s after the peak's change was made (4.508 s: its request took 8 ms)");
        expect(io.changed_to == std::vector<unsigned>{PEAK, STANDARD} && !io.unreads && !io.theirs_n && !io.refused_n,
               "worker: both changes logged as made");
        expect(io.reads == 2, "worker: the level read once before each change, and at no other tick");
    }
    {   // (the peak's hold timed from the change made: a request of 200 ms, a tick 30.1 s after it was asked is still in the
        // hold, one 30 s after it was made is not)
        FakeIo io;
        io.set_ns = 200'000'000;
        Worker<FakeIo> wk(io, STANDARD);
        while (io.asked.empty() && io.t < 10 * s) tick(wk, 0.12);   // (asked at 4.5 s, made at 4.7 s)
        io.t = 4'500'000'000 + 30 * s + 100'000'000;
        wk.tick();
        const size_t in_hold = io.asked.size();
        io.t = 4'700'000'000 + 30 * s;
        wk.tick();
        expect(in_hold == 1 && io.asked.size() == 2 && io.asked[1].second == STANDARD,
               "worker: the peak's hold from the change made, not from when it was asked");
    }
    {   // (the standard's try timed from the change made too: a request of 200 ms. The try asked at 34.7 s is made at 34.9 s;
        // the game waits on, and the peak comes back at the look that ends 5.94 s after the try was made, 6.14 s after it
        // was asked: within kTryNs of the change made, so the hold doubles to 60 s, and the next try is 60 s on)
        FakeIo io;
        io.set_ns = 200'000'000;
        Worker<FakeIo> wk(io, STANDARD);
        while (io.asked.size() < 2 && io.t < 40 * s) tick(wk, 0.12);   // (the peak at 4.5 s, the try at 34.7 s, made at 34.9 s)
        const bool tried = io.asked.size() == 2 && io.asked[1] == std::make_pair(int64_t(34'700'000'000), unsigned(STANDARD));
        const auto at = [&](int64_t t) {   // (a tick at t, the game waiting 12 % of the time since the last)
            io.w += (t - io.t) * 12 / 100;
            io.t = t;
            wk.tick();
        };
        at(35'400'000'000);   // (settled: the looks begin)
        for (int k = 1; k <= 8; k++) at(35'400'000'000 + k * int64_t(680'000'000));   // (two looks of four ticks: the last at 40.84 s)
        const bool back = io.asked.size() == 3 && io.asked[2].first == 40'840'000'000 && io.asked[2].second == PEAK;
        while (io.asked.size() == 3 && io.t < 110 * s) tick(wk, 0.12);
        expect(tried && back && io.asked.size() == 4 && io.asked[3].second == STANDARD && io.asked[3].first >= 101 * s,
               "worker: the standard's try timed from the change made: back at the peak 5.94 s after it, the hold doubled (60 s)");
    }
    {   // (a pause of the rule's thread between its read of the clock and its read of the waits, 250 ms at a tick of each
        // look, the game waiting 9.9 % of the time throughout: the pause's waits are not charged to the tick before it,
        // so the scene stays at the standard (sol round 76: read in that order once, its tick was 14.85 % and the look 10.3 %))
        PausingIo io;
        Worker<PausingIo> wk(io, STANDARD);
        bool on = true, one = true;
        for (int i = 1; on && i <= 240; i++) {
            io.pt += 500'000'000, io.pw += (int64_t)(io.rate * 500'000'000);
            io.arm(i % 4 == 1 ? std::vector<int64_t>{250'000'000} : std::vector<int64_t>{});
            on = wk.tick();
            one = one && io.one_point(wk.a);
        }
        expect(on && io.asked.empty(), "worker: a pause between the clock's read and the waits' read: 9.9 % waits stay at the standard");
        expect(one, "worker: each counted tick's time and waits from one point, after the retry");
    }
    {   // (pauses at every try: three of 3 ms, then 250 ms before the last read of the waits, at a tick of each look; the
        // reads still apart after the tries, the tick is not counted, and the scene stays at the standard (sol round 77:
        // counted, its tick was 14.76 % and the look 10.29 %))
        PausingIo io;
        Worker<PausingIo> wk(io, STANDARD);
        bool on = true;
        bool skipped = true;
        for (int i = 1; on && i <= 240; i++) {
            io.pt += 500'000'000, io.pw += (int64_t)(io.rate * 500'000'000);
            io.arm(i % 4 == 1 ? std::vector<int64_t>{3'000'000, 3'000'000, 3'000'000, 250'000'000} : std::vector<int64_t>{});
            const int64_t before = wk.a.tick_t;
            on = wk.tick();
            if (i % 4 == 1 && i > 1) skipped = skipped && wk.a.tick_t == before;   // (its pauses' tick: not counted)
        }
        expect(on && io.asked.empty(), "worker: reads still apart after the tries: the tick not counted, 9.9 % waits stay at the standard");
        expect(skipped, "worker: a tick whose reads stay 3 ms and more apart through the tries is not counted");
    }
    {   // (a 3 ms pause after the first read of the clock at every tick, the game waiting 15 %: the second try reads close
        // together, so the ticks count and the peak comes; read once only, every tick would be skipped)
        PausingIo io;
        io.rate = 0.15;
        Worker<PausingIo> wk(io, STANDARD);
        bool on = true;
        bool retried = true;
        for (int i = 1; on && i <= 40 && io.asked.empty(); i++) {
            io.pt += 500'000'000, io.pw += (int64_t)(io.rate * 500'000'000);
            io.arm({3'000'000});
            const int reads = io.clock_reads, waits = io.wait_reads;
            on = wk.tick();
            // (3 ms apart: read again, not taken; the waits read again with the clock, not kept from the first try)
            retried = retried && io.clock_reads - reads >= 3 && io.wait_reads - waits >= 2;
        }
        expect(retried, "worker: two clock reads 3 ms apart are read again, the waits with them, not counted as they are");
        expect(on && io.asked.size() == 1 && io.asked[0].second == PEAK,
               "worker: a short pause at every tick's first read: the tries read again, the ticks count, 15 % waits ask the peak");
    }
    {   // (the start's read back failed: the thread reads the level at each tick, sampling and asking nothing, the game
        // waiting for the GPU half the time; once it reads the standard the rule begins, settles and looks, then the peak)
        FakeIo io;
        io.lvl = nullptr;
        Worker<FakeIo> wk(io, STANDARD, true);
        bool on = true;
        for (int i = 0; i < 6 && on; i++) on = tick(wk, 0.5);
        const bool waited_quietly = on && io.reads == 6 && io.asked.empty() && !io.begun && !io.unreads && !io.theirs_n;
        io.lvl = "profile_standard";
        on = tick(wk, 0.5);
        const bool begun = on && io.begun == 1 && io.asked.empty() && wk.a.since == io.t;
        const int64_t from = io.t;
        while (on && io.asked.empty() && io.t < from + 20 * s) on = tick(wk, 0.5);
        expect(waited_quietly && begun && io.asked.size() == 1 && io.asked[0].second == PEAK && io.asked[0].first >= from + 2 * s,
               "worker confirming: the level read until it can be, nothing asked; the rule from its read of the standard (L1)");
    }
    {   // (confirming, the first level read another: someone else's, the adapting ends with nothing asked nor begun)
        FakeIo io;
        io.lvl = nullptr;
        Worker<FakeIo> wk(io, STANDARD, true);
        bool on = tick(wk, 0.5);
        io.lvl = "manual";
        const bool ended = on && !tick(wk, 0.5);
        expect(ended && io.theirs_n == 1 && !io.begun && io.asked.empty(),
               "worker confirming: the first level read is another: it ends, nothing asked, the rule never begun (L1)");
    }
    {   // (a 3 ms pause after a tick's first clock read, then 250 ms after its closing one: the try after it reads the waits
        // again, past the long pause, and the tick counted is the last try's clock and waits, one point; a rule given the
        // first try's waits with the last try's clock is not)
        PausingIo io;
        Worker<PausingIo> wk(io, STANDARD);
        bool on = true, one = true;
        for (int i = 1; on && i <= 40; i++) {
            io.pt += 500'000'000, io.pw += (int64_t)(io.rate * 500'000'000);
            io.arm({3'000'000, 250'000'000});
            const int64_t started = io.pt;   // (the tick's first clock read: the tries' reads come 3 ms and 253 ms after it)
            on = wk.tick();
            one = one && io.one_point(wk.a) && wk.a.tick_t >= started + 253'000'000;   // (the last try's, past both pauses)
        }
        expect(on && one, "worker: a tick tried again past a long pause counts its last try's clock and waits together, not a try before");
    }
    {   // (a scene that waits for the CPU: nothing read, nothing asked)
        FakeIo io;
        Worker<FakeIo> wk(io, STANDARD);
        bool on = true;
        while (on && io.t < 120 * s) on = tick(wk, 0.06);
        expect(on && io.asked.empty() && !io.reads, "worker: a scene that waits for the CPU: no request, the level never read");
    }
    {   // (a level someone else set: the adapting ends, nothing asked; the level as found at the change)
        for (const char* other : {"manual", "auto", "profile_peak", "high"}) {
            FakeIo io;
            Worker<FakeIo> wk(io, STANDARD);
            bool on = true;
            int ticks = 0;
            while (on && ticks < 100) {
                if (io.t == 3 * s) io.lvl = other;
                on = tick(wk, 0.12), ticks++;
            }
            expect(!on && io.t == 4'500'000'000 && io.asked.empty() && io.theirs_n == 1,
                   "worker: a level that is not the state held (someone else's) ends the adapting at the change, nothing asked");
        }
    }
    {   // (a level someone else set while the peak is held: at the standard's try the adapting ends, nothing more asked)
        for (const char* other : {"manual", "auto", "profile_standard", "high"}) {
            FakeIo io;
            Worker<FakeIo> wk(io, STANDARD);
            bool on = true;
            while (on && io.t < 40 * s) {
                if (io.asked.size() == 1 && io.t >= 10 * s) io.lvl = other;   // (set during the peak's 30 s)
                on = tick(wk, 0.12);
            }
            expect(!on && io.asked.size() == 1 && io.asked[0].second == PEAK && io.theirs_n == 1 && io.t == 34'500'000'000,
                   "worker: a level someone set while the peak is held ends the adapting at the standard's try, nothing asked");
        }
    }
    {   // (a change refused: the adapting ends, the one request made, nothing logged as changed)
        FakeIo io;
        io.refuse = true;
        Worker<FakeIo> wk(io, STANDARD);
        bool on = true;
        while (on && io.t < 20 * s) on = tick(wk, 0.12);
        expect(!on && io.t == 4'500'000'000 && io.asked.size() == 1 && io.asked[0].second == PEAK && io.refused_n == 1 &&
                   io.changed_to.empty(),
               "worker: a change refused ends the adapting");
    }
    {   // (the standard refused at the peak's end: the adapting ends, the peak the one change made)
        FakeIo io;
        Worker<FakeIo> wk(io, STANDARD);
        bool on = true;
        while (on && io.asked.empty() && io.t < 10 * s) on = tick(wk, 0.12);   // (the peak at 4.5 s)
        io.refuse = true;
        while (on && io.t < 40 * s) on = tick(wk, 0.12);
        expect(!on && io.t == 34'500'000'000 && io.asked.size() == 2 && io.asked[1].second == STANDARD && io.refused_n == 1 &&
                   io.changed_to == std::vector<unsigned>{PEAK},
               "worker: the standard refused at the peak's end ends the adapting, the peak the one change made");
    }
    {   // (the level not read at the change: nothing asked, said once; read again: the change comes after two more looks)
        FakeIo io;
        Worker<FakeIo> wk(io, STANDARD);
        io.lvl = nullptr;
        bool on = true;
        while (on && io.t < 10 * s) on = tick(wk, 0.12);
        expect(on && io.asked.empty() && io.unreads == 1 && io.reads == 2,
               "worker: the level unread at each change asked for (4.5 s, 8.5 s): nothing asked, said once, the rule goes on");
        io.lvl = "profile_standard";
        int64_t back = -1;
        while (on && io.t < 20 * s && back < 0) {
            on = tick(wk, 0.12);
            if (!io.asked.empty()) back = io.asked[0].first;
        }
        expect(on && back == 12'500'000'000 && io.asked[0].second == PEAK && io.unreads == 1,
               "worker: read again, the peak asked at the next two looks' end (12.5 s)");
    }
    {   // (the level unread at a change, then someone's level when it is read again: theirs all the same, the adapting
        // ends, nothing asked)
        FakeIo io;
        Worker<FakeIo> wk(io, STANDARD);
        io.lvl = nullptr;
        bool on = true;
        while (on && !io.unreads && io.t < 10 * s) on = tick(wk, 0.12);   // (unread at 4.5 s)
        io.lvl = "high";
        while (on && io.t < 20 * s) on = tick(wk, 0.12);
        expect(!on && io.t == 8'500'000'000 && io.asked.empty() && io.unreads == 1 && io.theirs_n == 1,
               "worker: someone's level read after an unread one: theirs, the adapting ends at 8.5 s, nothing asked");
    }
    {   // (the same with the peak held: the level unread at the standard's try (34.5 s), then someone's at the retry)
        FakeIo io;
        Worker<FakeIo> wk(io, STANDARD);
        bool on = true;
        while (on && io.asked.empty() && io.t < 10 * s) on = tick(wk, 0.12);   // (the peak at 4.5 s)
        io.lvl = nullptr;
        while (on && !io.unreads && io.t < 40 * s) on = tick(wk, 0.12);   // (unread at the standard's try)
        const int64_t unread_at = io.t;
        io.lvl = "high";
        while (on && io.t < 60 * s) on = tick(wk, 0.12);
        expect(unread_at == 34'500'000'000 && !on && io.t == 35'000'000'000 && io.asked.size() == 1 &&
                   io.asked[0].second == PEAK && io.unreads == 1 && io.theirs_n == 1,
               "worker: the peak held, someone's level read at the next tick after an unread one: theirs, nothing asked");
    }
    {   // (the peak held, the level unread at the standard's try, then the peak's own at the retry: still ours, the
        // standard made)
        FakeIo io;
        Worker<FakeIo> wk(io, STANDARD);
        bool on = true;
        while (on && io.asked.empty() && io.t < 10 * s) on = tick(wk, 0.12);   // (the peak at 4.5 s)
        io.lvl = nullptr;
        while (on && !io.unreads && io.t < 40 * s) on = tick(wk, 0.12);   // (unread at the standard's try)
        io.lvl = "profile_peak";
        while (on && io.asked.size() < 2 && io.t < 60 * s) on = tick(wk, 0.12);
        expect(on && io.asked.size() == 2 && io.asked[1] == std::make_pair(int64_t(35'000'000'000), unsigned(STANDARD)) &&
                   io.unreads == 1 && !io.theirs_n && io.changed_to == std::vector<unsigned>{PEAK, STANDARD},
               "worker: the peak held, its own level read after an unread one: still ours, the standard made at the next tick");
    }
    {   // (the peak held, the level unread at the standard's try and at the next tick, then the peak's own: the rule goes
        // on through both, said once, the standard made at the tick after)
        FakeIo io;
        Worker<FakeIo> wk(io, STANDARD);
        bool on = true;
        while (on && io.asked.empty() && io.t < 10 * s) on = tick(wk, 0.12);   // (the peak at 4.5 s)
        io.lvl = nullptr;
        while (on && io.reads < 3 && io.t < 40 * s) on = tick(wk, 0.12);   // (unread at 34.5 s and 35 s)
        const int64_t second = io.t;
        io.lvl = "profile_peak";
        while (on && io.asked.size() < 2 && io.t < 60 * s) on = tick(wk, 0.12);
        expect(second == 35'000'000'000 && on && io.unreads == 1 && !io.theirs_n &&
                   io.asked.size() == 2 && io.asked[1] == std::make_pair(int64_t(35'500'000'000), unsigned(STANDARD)),
               "worker: the peak held, two unread levels in a row, then its own: the rule goes on, the standard made at 35.5 s");
    }
    // (no thread for the rule: the start's standard is not left without it)
    {
        FakeIo io;
        expect(no_worker(io, STANDARD) == NoWorker::peak && io.asked.size() == 1 && io.asked[0].second == PEAK,
               "no thread: the peak asked, where the level is still the start's standard");
        FakeIo theirs;
        theirs.lvl = "manual";
        expect(no_worker(theirs, STANDARD) == NoWorker::theirs && theirs.asked.empty(), "no thread: a level someone set stays theirs");
        FakeIo unread;
        unread.lvl = nullptr;
        expect(no_worker(unread, STANDARD) == NoWorker::unread && unread.asked.empty(),
               "no thread: the level unread, nothing asked (the standard stays)");
        FakeIo refused;
        refused.refuse = true;
        expect(no_worker(refused, STANDARD) == NoWorker::refused && refused.asked.size() == 1, "no thread: the peak refused, said");
        FakeIo at_peak;
        at_peak.lvl = "profile_peak";
        expect(no_worker(at_peak, PEAK) == NoWorker::peak && at_peak.asked.empty() && !at_peak.reads,
               "no thread at the peak already: nothing to do");
    }

    // (gpu_clock.h Apu: which APUs are handheld-class, as amdgpu and the system say them)
    {
        Apu van_gogh;   // (the Deck: Van Gogh, 8 units, 128 bits, its battery, 15 W by default)
        van_gogh.read = van_gogh.fusion = van_gogh.battery = true, van_gogh.cus = 8, van_gogh.bus_bits = 128, van_gogh.power_uw = 15'000'000;
        expect(!not_handheld(van_gogh), "the Deck's APU: handheld-class");
        Apu ally = van_gogh;   // (Phoenix in a ROG Ally or a Legion Go: no power file, as amdgpu has it on APUs but Van Gogh)
        ally.cus = 12, ally.power_uw = -1;
        expect(!not_handheld(ally), "a Phoenix handheld, no power file: handheld-class (the limit is not asked)");
        Apu z2e = ally;   // (Strix Point, the Z2 Extreme: 16 units, the most that count)
        z2e.cus = 16;
        expect(!not_handheld(z2e), "16 compute units: handheld-class");
        z2e.cus = 17;
        expect(not_handheld(z2e) && strstr(not_handheld(z2e), "16 compute units"), "17 compute units: not");
        Apu halo = ally;   // (Strix Halo, Ryzen AI MAX+ 395: 40 units, 256 bits, in a laptop with a battery)
        halo.cus = 40, halo.bus_bits = 256;
        expect(not_handheld(halo) != nullptr, "a Strix Halo laptop: not handheld-class");
        Apu halo16 = halo;   // (its 16-unit Radeon 8040S: kept out by its bus)
        halo16.cus = 16;
        expect(not_handheld(halo16) && strstr(not_handheld(halo16), "256 bits"), "a 16-unit Strix Halo, 256-bit bus: not");
        halo16.bus_bits = 512;
        expect(not_handheld(halo16) != nullptr, "a wider bus still: not");
        Apu old_kernel = ally;   // (an older kernel's shorter answer: the bus not said, the rest as read)
        old_kernel.bus_bits = 0;
        expect(!not_handheld(old_kernel), "the bus not said: the units and the battery decide");
        old_kernel.bus_bits = 255;
        expect(!not_handheld(old_kernel), "a bus under 256 bits: handheld-class");
        Apu desktop = ally;   // (an 8700G or a 7840HS mini PC: no battery)
        desktop.battery = false;
        expect(not_handheld(desktop) && strstr(not_handheld(desktop), "battery"), "the same APU with no battery: not");
        Apu discrete = ally;
        discrete.fusion = false;
        expect(not_handheld(discrete) && strstr(not_handheld(discrete), "FUSION"), "not an APU, in a laptop: not");
        Apu unread_info = ally;
        unread_info.read = false;
        expect(not_handheld(unread_info) != nullptr, "the device info not read: not");
        Apu no_units = ally;
        no_units.cus = 0;
        expect(not_handheld(no_units) != nullptr, "no compute units said: not");
        Apu with_power = ally;   // (a power limit, where there is one, decides nothing)
        with_power.power_uw = 54'000'000;
        expect(!not_handheld(with_power), "a power limit read: logged, not asked");
    }

    // (the start: what is asked of the device, in what order, for each answer it gives)
    {
        Facts deck;
        deck.amd = deck.deck = deck.auto_adapt = true;
        FakeStart balanced;
        start(balanced, deck);
        expect(balanced.calls == "nlrfcsh" && balanced.asked == PEAK && balanced.adapted == NONE,
               "Deck Auto holds peak without the render thread");
        deck.env = "adaptive";
        FakeStart io;
        start(io, deck);
        expect(io.calls == "nlrfcsha" && io.asked == STANDARD && io.state_fd == 7 &&
                   io.state_id == 42 && io.adapted == STANDARD && io.adapt_fd == 7 && io.adapt_id == 42 && io.closed == -1 &&
                   io.held_level == "auto",
               "start, the Deck's Adaptive, its level auto: the node, the level and the render thread, then the standard asked on "
               "the context made on the node's file, held, kept open, and the rule's thread last");
        expect(!io.confirm, "start, the level read back as asked: the rule's thread begins at once");
        FakeStart elsewhere;
        elsewhere.held_ok = Readback::other;
        start(elsewhere, deck);
        expect(elsewhere.calls == "nlrfcsh" && elsewhere.asked == STANDARD && elsewhere.adapted == NONE && elsewhere.closed == -1,
               "start, the Deck's Adaptive, the level read back someone else's: said, no rule's thread (it would take it for its own)");
        FakeStart unread_back;
        unread_back.held_ok = Readback::unread;
        start(unread_back, deck);
        expect(unread_back.calls == "nlrfcsha" && unread_back.adapted == STANDARD && unread_back.confirm && unread_back.closed == -1,
               "start, the Deck's Adaptive, the level not read back: the rule's thread, to read it first (BeanBot L1)");
        FakeStart rt;
        rt.rt = true;
        start(rt, deck);
        expect(rt.calls == "nlrfcsh" && rt.asked == PEAK && rt.adapted == NONE,
               "start with the render thread: the peak held, no rule's thread");
        Facts adaptive = deck;
        adaptive.env = "adaptive";
        FakeStart asked_rt;
        asked_rt.rt = true;
        start(asked_rt, adaptive);
        expect(asked_rt.calls == "nlrfcsh" && asked_rt.asked == PEAK && asked_rt.adapted == NONE,
               "start, RX_VK_GPU_CLOCK=adaptive with the render thread: the peak held, no rule's thread");
        FakeStart chosen;
        chosen.lvl = "manual";
        start(chosen, deck);
        expect(chosen.calls == "nlro" && chosen.own_level == "manual",
               "start, a level someone chose: the driver's own, said with the level, nothing opened");
        FakeStart unread;
        unread.lvl = nullptr;
        start(unread, deck);
        expect(unread.calls == "nlro" && unread.own_level == "(null)",
               "start, the level unread: the driver's own, said as not read, nothing opened");
        FakeStart no_node;
        no_node.known = false;
        start(no_node, deck);
        expect(no_node.calls == "n", "start, no render node known: nothing read or opened");
        Facts other = deck;
        other.amd = false;
        FakeStart not_looked;
        start(not_looked, other);
        expect(not_looked.calls.empty(), "start, not looked at: nothing asked of the device");
        FakeStart not_node;
        not_node.fd = -1;
        start(not_node, deck);
        expect(not_node.calls == "nlrf", "start, the file not the device's render node: no context");
        FakeStart no_ctx;
        no_ctx.ctx_ok = false;
        start(no_ctx, deck);
        expect(no_ctx.calls == "nlrfcx" && no_ctx.closed == 7,
               "start, no context: the file closed, nothing asked");
        FakeStart refused;
        refused.state_ok = false;
        start(refused, deck);
        expect(refused.calls == "nlrfcsx" && refused.closed == 7 && refused.adapted == NONE,
               "start, the state refused: the file closed with its context, no rule's thread");
        Facts peak = deck;
        peak.env = "peak";
        FakeStart asked;
        asked.lvl = "manual";
        start(asked, peak);
        expect(asked.calls == "nlro" && asked.own_level == "manual",
               "start, RX_VK_GPU_CLOCK=peak: the manual level stays");
        FakeStart fd0;
        fd0.fd = 0;   // (a valid file: descriptor 0 free when the node is opened)
        start(fd0, deck);
        expect(fd0.calls == "nlrfcsha" && fd0.state_fd == 0 && fd0.adapt_fd == 0,
               "start, the render node opened on descriptor 0: a file like any other");
        FakeStart fd0_no_ctx;
        fd0_no_ctx.fd = 0, fd0_no_ctx.ctx_ok = false;
        start(fd0_no_ctx, deck);
        expect(fd0_no_ctx.calls == "nlrfcx" && fd0_no_ctx.closed == 0, "start on descriptor 0, no context: descriptor 0 closed");
        FakeStart fd0_refused;
        fd0_refused.fd = 0, fd0_refused.state_ok = false;
        start(fd0_refused, deck);
        expect(fd0_refused.calls == "nlrfcsx" && fd0_refused.closed == 0, "start on descriptor 0, the state refused: descriptor 0 closed");
        FakeStart peak_unread;
        peak_unread.lvl = nullptr;
        start(peak_unread, peak);
        expect(peak_unread.calls == "nlro" && peak_unread.asked == NONE,
               "start, RX_VK_GPU_CLOCK=peak with the level unread: no state requested");
        Facts standard = deck;
        standard.env = "standard";
        FakeStart held_standard;
        start(held_standard, standard);
        expect(held_standard.calls == "nlrfcsh" && held_standard.asked == STANDARD && held_standard.adapted == NONE,
               "start, RX_VK_GPU_CLOCK=standard: the standard held, no rule's thread to raise it");
        FakeStart standard_unread;
        standard_unread.lvl = nullptr;
        start(standard_unread, standard);
        expect(standard_unread.calls == "nlro" && standard_unread.asked == NONE,
               "start, RX_VK_GPU_CLOCK=standard with the level unread: no state requested");
        Facts off = deck;
        off.env = "0";
        FakeStart deck_off;
        start(deck_off, off);
        expect(deck_off.calls.empty(), "start, RX_VK_GPU_CLOCK=0 on the Deck: nothing asked of the device");
        Facts desk_auto;
        desk_auto.amd = true;   // (Auto, unset, on an AMD GPU where the device policy does not hold Auto's rule)
        FakeStart desk_unset;
        start(desk_unset, desk_auto);
        expect(desk_unset.calls.empty(), "start, Auto on another AMD GPU: nothing asked of the device");
        // (asked by name on an AMD GPU that is not the Deck's, Auto's rule not held there: the state asked all the same)
        Facts desk;
        desk.amd = true;
        desk.env = "peak";
        FakeStart desk_peak;
        start(desk_peak, desk);
        expect(desk_peak.calls == "nlrfcsh" && desk_peak.asked == PEAK,
               "start, RX_VK_GPU_CLOCK=peak on another AMD GPU: the peak held");
        desk.env = "adaptive";
        FakeStart desk_adaptive;
        start(desk_adaptive, desk);
        expect(desk_adaptive.calls == "nplro" && desk_adaptive.own_level == "auto" && desk_adaptive.asked == NONE &&
                   desk_adaptive.adapted == NONE,
               "start, RX_VK_GPU_CLOCK=adaptive on another AMD GPU at auto, not a handheld-class APU: checked, the driver's "
               "own, said, nothing opened for a state");
        FakeStart handheld_apu;
        handheld_apu.hh = true;
        start(handheld_apu, desk);
        expect(handheld_apu.calls == "nplrfcsha" && handheld_apu.asked == STANDARD && handheld_apu.adapted == STANDARD,
               "start, RX_VK_GPU_CLOCK=adaptive on a handheld-class AMD APU: checked, then the Deck's start, the rule's thread");
        FakeStart handheld_no_node;
        handheld_no_node.known = false, handheld_no_node.hh = true;
        start(handheld_no_node, desk);
        expect(handheld_no_node.calls == "n", "start, adaptive, no render node known: not checked, nothing read");
        Facts deck_adaptive = deck;
        deck_adaptive.env = "adaptive";
        FakeStart on_deck;
        start(on_deck, deck_adaptive);
        expect(on_deck.calls == "nlrfcsha", "start, adaptive on the Deck: no APU check, the Deck's start as before");
        FakeStart deck_auto;
        start(deck_auto, deck);
        expect(deck_auto.calls == "nlrfcsha", "start, Auto on the Deck: no APU check");
        Facts desk_one = desk;
        desk_one.env = "1";
        FakeStart one_here;
        one_here.hh = true;
        start(one_here, desk_one);
        expect(one_here.calls == "nlro", "start, RX_VK_GPU_CLOCK=1 on another AMD GPU: no APU check, the driver's own");
    }
}
