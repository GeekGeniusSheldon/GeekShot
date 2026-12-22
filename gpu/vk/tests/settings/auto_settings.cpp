// The Quality preset Auto (this PC)'s choice and its measuring in play (gpu/vk/auto_settings.h), and the renderer's
// wiring of it: it reports facts (capabilities, status) and the game's engine_rules keeps the rules (#2434).
#include "check.h"
#include "gpu/vk/auto_settings.h"
#include "gpu/vk/upscaler_rows.h"
#include "gpu/vk/compat/longshot_env.h"   // (the switches' one rule, for the kill switch's read below)
namespace ur = mkwvk::upscaler_rows;

#include "std_all.h"

#define expect(ok, what) CHECK_MESSAGE((ok), (what))

TEST_CASE("Auto (this PC) chooses by the card") {
    using namespace auto_settings;
    // (the copies of the menu's indices agree with upscaler_rows.h)
    expect((int)GAME == (int)ur::GAME && (int)DLSS == (int)ur::DLSS && (int)FSR4 == (int)ur::FSR4 && (int)OFF == (int)ur::OFF, "upscaler indices as upscaler_rows.h's");
    // (RES_FULL, the row a Deck is given, is the menu's 100%: pinned through the same table the Insert menu's row shows, so
    // the Deck arms' "1" cannot drift into meaning something else if the table is ever re-ordered)
    expect(ur::percent(RES_FULL) == 100 && ur::percent(RES_QUALITY) == 67 && ur::percent(RES_BALANCED) == 58 &&
               ur::percent(RES_PERFORMANCE) == 50 && ur::percent(RES_ULTRA_PERFORMANCE) == 33,
           "render resolution indices: 100, Quality 67, Balanced 58, Performance 50, Ultra Performance 33");

    Hardware h;
    h.vendor = NVIDIA, h.rtx = true, h.dlss_built = true, h.vram_mb = 12282, h.ram_mb = 32000, h.screen_w = 2560, h.screen_h = 1440;
    Choice c = choose(h);
    expect(c.tier == 4 && c.upscaler == DLSS && c.resolution == RES_QUALITY,
           "RTX, 12 GB, 1440p: High, DLSS Quality");
    // (the Output resolution is not Auto's: the game's own or the player's, read at boot before the card is known)
    expect(std::strstr(c.why, "DLSS Quality") && !std::strstr(c.why, "output"), c.why);

    h.dlss_built = false;
    c = choose(h);
    expect(c.upscaler == GAME && c.resolution == 0 && std::strstr(c.why, "no DLSS"), "a build without DLSS: the game's own");

    Hardware amd;
    amd.vendor = AMD, amd.rdna4 = true, amd.fsr4_built = true, amd.vram_mb = 16368, amd.screen_w = 3840, amd.screen_h = 2160;
    c = choose(amd);
    expect(c.tier == 5 && c.upscaler == FSR4 && c.resolution == RES_QUALITY, "RX 9070 XT, 4K: Ultra, FSR 4");

    Hardware r6600;
    r6600.vendor = AMD, r6600.vram_mb = 8176, r6600.screen_w = 3840, r6600.screen_h = 2160;
    c = choose(r6600);
    expect(c.tier == 3 && c.upscaler == GAME, "8 GB on a 4K screen: Balanced, the game's upscaler");

    Hardware six;
    six.vendor = NVIDIA, six.rtx = true, six.dlss_built = true, six.vram_mb = 6144, six.screen_w = 1920, six.screen_h = 1080;
    c = choose(six);
    expect(c.tier == 2 && c.upscaler == DLSS && c.resolution == RES_PERFORMANCE,
           "RTX 6 GB, 1080p: Low, DLSS Performance");

    Hardware igpu;
    igpu.vendor = INTEL, igpu.integrated = true, igpu.vram_mb = 16000;
    c = choose(igpu);
    expect(c.tier == 1 && c.upscaler == GAME, "an integrated GPU: Minimum whatever memory it reports");
    expect(c.resolution == 0, "an integrated GPU, threads not known: Minimum's own Render resolution");
    igpu.threads = 8;
    c = choose(igpu);
    expect(c.resolution == 0, "an integrated GPU beside 8 threads: Minimum's own Render resolution");
    igpu.threads = 4, igpu.ram_mb = 16122;
    c = choose(igpu);
    expect(c.tier == 1 && c.upscaler == OFF && c.resolution == RES_ULTRA_PERFORMANCE && std::strstr(c.why, "33%"),
           "an integrated GPU beside 4 threads (i3-1115G4's UHD Graphics): Off at 33%");
    expect(!std::strstr(c.why, "game's own upscaler"), "the 4-thread choice logs one upscaler, not the game's own as well");
    // (#3714: the renderer snaps a share the upscaler has no step for, the game's own network's steps stop at 50%: the choice
    // must be a pair the Render resolution row holds as it is, or the log says 33% and the game runs 50%)
    expect(ur::snap_render(c.upscaler, c.resolution) == c.resolution,
           "the 33% choice is a step of the upscaler it comes with (not snapped to 50%)");

    // (a Steam Deck with SMT off reports 4 threads: its own rule, the game's own at 100%, not Off)
    Hardware deck4;
    deck4.vendor = AMD, deck4.integrated = true, deck4.handheld = true, deck4.deck = gpu_clock::kDeckLcd, deck4.threads = 4;
    deck4.vram_mb = 6144, deck4.screen_w = 1280, deck4.screen_h = 800;
    c = choose(deck4);
    expect(c.upscaler == GAME && c.resolution == RES_FULL && !std::strstr(c.why, "33%"),
           "a Steam Deck reporting 4 threads: the game's own at 100%, not Off at 33%");

    Hardware deck;
    deck.vendor = AMD, deck.handheld = true, deck.vram_mb = 1024, deck.screen_w = 1280, deck.screen_h = 800;
    c = choose(deck);
    expect(c.tier == 1 && c.deck == gpu_clock::kNotDeck && std::strstr(c.why, "handheld"),
           "a handheld PC, Steam's flag and no Deck answer: Minimum");

    // (the Steam Deck by the name it reports, as a Deck's own APU and not merely Steam's flag: the picture at the panel's
    // own size, with the game's own network. A Deck's facts as its log gives them: 6144 MB, 14798 MB of RAM, 8 threads, mesh
    // shaders the card has but RADV runs as compute, screen 1280x800 at 60 Hz). The rows are pinned as numbers, not as the
    // constants choose() assigns: 1 is the menu's 100%, 4 its 50%, 3 its 67%, 6 its 33%
    Hardware lcd;
    lcd.vendor = AMD, lcd.integrated = true, lcd.handheld = true, lcd.deck = gpu_clock::kDeckLcd, lcd.vram_mb = 6144, lcd.ram_mb = 14798,
    lcd.threads = 8, lcd.mesh_as_compute = true, lcd.screen_w = 1280, lcd.screen_h = 800, lcd.refresh_hz = 60;
    c = choose(lcd);
    expect(c.tier == 1 && c.upscaler == GAME && c.resolution == RES_FULL && c.deck == gpu_clock::kDeckLcd && std::strstr(c.why, "Steam Deck LCD"),
           "Steam Deck LCD (Custom GPU 0405) at its panel: the game's own at 100%, not Minimum's 50%, and held there");
    Hardware oled = lcd;
    oled.deck = gpu_clock::kDeckOled;
    c = choose(oled);
    expect(c.resolution == RES_FULL && c.deck == gpu_clock::kDeckOled && std::strstr(c.why, "Steam Deck OLED"), "Steam Deck OLED (Custom GPU 0932): the same picture");
    // (a handheld that is not a Deck keeps Minimum's own: the rule was measured on the Deck, not on every handheld PC)
    Hardware claw = lcd;
    claw.deck = gpu_clock::kNotDeck;
    c = choose(claw);
    expect(c.resolution == 0 && c.deck == gpu_clock::kNotDeck && !std::strstr(c.why, "Steam Deck"), "another handheld, no Deck name: Minimum's own Render resolution");
    // (which Deck the reported name is stays out of the fingerprint, and so does being a Deck at all: a Deck that already has
    // settings for its hardware is not made to choose again by this change. Checked against the same reported ids, so the
    // arms say what the hash does not hold rather than what real drivers happen to report)
    expect(fingerprint(lcd, 0x1002, 0x163f) == fingerprint(oled, 0x1002, 0x163f), "the same reported ids, LCD or OLED: the same fingerprint");
    expect(fingerprint(lcd, 0x1002, 0x163f) == fingerprint(claw, 0x1002, 0x163f), "a Deck or the same ids under another name: the same fingerprint");
    // (what the hash does hold: the reported ids, so a driver that names the same APU by other ids - an OLED reported as
    // 1002:1435 rather than 1002:163f, for one - moves it, and the game chooses again once for that player. Pinned so the
    // arms above are read as what the hash leaves out, not as a claim that every Deck hashes alike)
    expect(fingerprint(lcd, 0x1002, 0x163f) != fingerprint(lcd, 0x1002, 0x1435), "another reported device id: another fingerprint, and Auto chooses again");
    // (and the hash's own value, pinned: seed, parts and order exactly as main has them. This is the number a real LCD
    // Deck's saved settings carry - its settings.toml's auto_for=318ca2c8f040736f, read on the Deck on 2026-12-08, and the
    // facts above are that Deck's own: 1002:163f, 6144 MB, 1280x800. So a changed seed, a part added to the hash, or the
    // parts in another order fails here instead of quietly making every Deck already on Auto choose again on its next
    // start, clearing its tuning history with it)
    expect(fingerprint(lcd, 0x1002, 0x163f) == 0x318ca2c8f040736full,
           "the fingerprint a Deck's saved auto_for carries: main's hash over these facts, so an upgrade does not make it choose again");
    // (and the screen's size, which is main's rule, unchanged: a Deck docked before it launches chooses again for that
    // display. Harmless here because the row is 100% whatever the screen is, which the docked arms below hold)
    Hardware docked = lcd;
    docked.screen_w = 2560, docked.screen_h = 1440;
    expect(fingerprint(lcd, 0x1002, 0x163f) != fingerprint(docked, 0x1002, 0x163f), "a Deck docked to another display: another fingerprint, as on any PC");
    // (docked: the row is still the menu's 100% of the Output resolution that display gets, as on any other PC. The Deck's
    // own picture is the panel because its Output resolution is its screen (output.rs default_size), not because this row
    // shrinks with a monitor; these arms keep that honest if anyone tries to size the row to the display)
    c = choose(docked);
    expect(c.resolution == RES_FULL && std::strstr(c.why, "Steam Deck LCD"), "a Deck docked at 1440p: still the menu's 100%");
    docked.screen_w = 1920, docked.screen_h = 1080;
    expect(choose(docked).resolution == RES_FULL, "a Deck on a 1080p monitor: still the menu's 100%");
    docked.screen_w = 3840, docked.screen_h = 2160;
    // (the longest why of any arm: the Deck's rule is the last one added, so its words still being there says the buffer
    // was not cut - a strlen test cannot tell a cut string from a short one)
    c = choose(docked);
    expect(c.resolution == RES_FULL && std::strstr(c.why, "Steam Deck LCD: 100% of its Output resolution"),
           "a Deck on a 4K TV: still the menu's 100%, and its why is whole");
    docked.screen_w = 1280, docked.screen_h = 800;
    expect(choose(docked).resolution == RES_FULL, "a Deck at its own panel: 100%, which there is 1280x800");
    docked.screen_w = 0, docked.screen_h = 0;
    expect(choose(docked).resolution == RES_FULL, "a Deck whose screen was not read: its own panel's 100%");

    // (what a measured verdict is allowed to do: every PC's verdict that finished gathering is a fact the game's ladder can
    // step on, and a Deck's is not - its picture is the panel's own, and the ladder's only way from there is back to the
    // blur (auto_settings.h publish_load, vk_auto.cpp auto_tune_measure). The Deck still gets its measurement and its log
    // line; only the publish is withheld)
    expect(publish_load(gpu_clock::kNotDeck, LOAD_OVER) && publish_load(gpu_clock::kNotDeck, LOAD_CPU) &&
           publish_load(gpu_clock::kNotDeck, LOAD_ROOM) && publish_load(gpu_clock::kNotDeck, LOAD_HELD),
           "another PC's finished verdict: a fact for the game's tuning");
    expect(!publish_load(gpu_clock::kNotDeck, LOAD_NONE), "windows still gathering: no verdict anywhere");
    expect(!publish_load(gpu_clock::kDeckLcd, LOAD_OVER) && !publish_load(gpu_clock::kDeckLcd, LOAD_CPU) &&
           !publish_load(gpu_clock::kDeckLcd, LOAD_ROOM) && !publish_load(gpu_clock::kDeckLcd, LOAD_HELD) &&
           !publish_load(gpu_clock::kDeckOled, LOAD_OVER) && !publish_load(gpu_clock::kDeckOled, LOAD_CPU) &&
           !publish_load(gpu_clock::kDeckOled, LOAD_ROOM) && !publish_load(gpu_clock::kDeckOled, LOAD_HELD),
           "a Deck's verdict, every one of them, LCD or OLED: measured and logged, never stepped on");

    Hardware gtx;
    gtx.vendor = NVIDIA, gtx.mesh_native = false, gtx.vram_mb = 8192;
    c = choose(gtx);
    expect(c.tier == 1 && std::strstr(c.why, "fallback"), "no mesh shaders: Minimum");

    // (a card that has mesh shaders, run as compute: Linux AMD's Automatic (#2245) or the Mesh shaders row's Compute. Its
    // tier is its memory's, and the run's mode is not in the fingerprint: changing the row does not make Auto choose again)
    Hardware radv;
    radv.vendor = AMD, radv.vram_mb = 16368, radv.screen_w = 2560, radv.screen_h = 1440, radv.mesh_as_compute = true;
    c = choose(radv);
    expect(c.tier == 5, "RX 6800 on RADV, mesh shaders run as compute: Ultra, not Minimum");
    expect(std::strstr(c.why, "run as compute") && !std::strstr(c.why, "fallback"), c.why);
    Hardware radv_native = radv;
    radv_native.mesh_as_compute = false;
    expect(choose(radv_native).tier == c.tier, "the same card with mesh shaders native: the same tier");
    expect(fingerprint(radv, 0x1002, 0x73bf) == fingerprint(radv_native, 0x1002, 0x73bf),
           "the run's mesh mode: the same fingerprint");
    Hardware rx5700 = radv;
    rx5700.mesh_native = false, rx5700.mesh_as_compute = false;
    expect(choose(rx5700).tier == 1, "an RX 5700 (no mesh shaders, the same memory): Minimum");
    expect(fingerprint(rx5700, 0x1002, 0x73bf) != fingerprint(radv, 0x1002, 0x73bf), "mesh shaders or not: another fingerprint");

    // (High from 11.5 GB: 10 and 11 GB cards on Balanced, 12 GB cards (12,000-12,288 MB) on High)
    Hardware ten;
    ten.vendor = NVIDIA, ten.vram_mb = 10240;
    expect(choose(ten).tier == 3, "RTX 3080 10 GB: Balanced");
    ten.vram_mb = 11264;
    expect(choose(ten).tier == 3, "RTX 2080 Ti 11 GB: Balanced");
    ten.vram_mb = 11776;
    expect(choose(ten).tier == 3, "11.5 GB: Balanced");
    ten.vram_mb = 12000;
    expect(choose(ten).tier == 4, "a 12 GB card reporting 12,000 MB: High");
    ten.vram_mb = 9216;
    expect(choose(ten).tier == 3, "9 GB: Balanced");

    Hardware lowram;
    lowram.vendor = NVIDIA, lowram.vram_mb = 12282, lowram.ram_mb = 8192;
    c = choose(lowram);
    expect(c.tier == 2 && std::strstr(c.why, "12 GB of RAM"), "8 GB of RAM: held at Low");

    Hardware unknown;
    unknown.vram_mb = 24564;
    c = choose(unknown);
    expect(c.tier == 5, "no screen known: tier by memory");

    expect(fingerprint(h, 0x10de, 0x2782) != fingerprint(h, 0x10de, 0x2783), "another GPU: another fingerprint");
    Hardware moved = h;
    moved.screen_w = 3840, moved.screen_h = 2160;
    expect(fingerprint(h, 0x10de, 0x2782) != fingerprint(moved, 0x10de, 0x2782), "another screen: another fingerprint");
    moved = h;
    moved.vram_mb += 3;   // (the heap's size wobbles by a few MB between drivers)
    expect(fingerprint(h, 0x10de, 0x2782) == fingerprint(moved, 0x10de, 0x2782), "a few MB more memory: the same fingerprint");

    expect(kTierResolution[1] == 6 && kTierResolution[2] == 9 && kTierResolution[3] == 12 && ur::percent(kTierResolution[2]) == 75,
           "the tiers' own Render resolution: 50%, 75%, then 100%");
    // Every tier resolution and every dedicated/Deck choose() pair is supported by its upscaler spec.
    for (int t = 1; t <= 5; t++) {
        expect(mkwvk::upscaler_spec::has_twelfth(ur::spec_for(GAME).supported_twelfths, kTierResolution[t]),
               "kTierResolution is supported by Game's own");
    }
    for (uint32_t vram : {4096u, 6144u, 8192u, 12288u, 16384u}) {
        Hardware rtx_hw;
        rtx_hw.vendor = NVIDIA, rtx_hw.rtx = true, rtx_hw.dlss_built = true, rtx_hw.vram_mb = vram;
        const Choice rc = choose(rtx_hw);
        if (rc.resolution != 0)
            expect(mkwvk::upscaler_spec::has_twelfth(ur::spec_for(rc.upscaler).supported_twelfths, rc.resolution),
                   "RTX choose() resolution is supported by its upscaler spec");
        Hardware amd_hw;
        amd_hw.vendor = AMD, amd_hw.rdna4 = true, amd_hw.fsr4_built = true, amd_hw.vram_mb = vram;
        const Choice ac = choose(amd_hw);
        if (ac.resolution != 0)
            expect(mkwvk::upscaler_spec::has_twelfth(ur::spec_for(ac.upscaler).supported_twelfths, ac.resolution),
                   "RDNA 4 choose() resolution is supported by its upscaler spec");
    }

    // (measured in play: facts for the game's tuning, longshot-game engine_rules auto_tune, whose tests hold the steps, the
    // ceiling and the no-seesaw rule)
    // (two of the game's own steps down from 100%: 67%, 0.449 of the pixels)
    static constexpr float kTwoDown = 0.67f * 0.67f;
    const auto windows = [&](Tuning& t, float gpu, float draws, float fps, float cap = 60, float share = 0.67f * 0.67f) {
        Load l = LOAD_NONE;
        for (int i = 0; i < kWindows; i++) l = measure(t, gpu, draws, fps, cap, share);
        return l;
    };
    {
        Tuning t;
        for (int i = 0; i < kWindows - 1; i++) expect(measure(t, 17.5f, 900, 52, 60, kTwoDown) == LOAD_NONE, "gathering");
        expect(measure(t, 17.5f, 900, 52, 60, kTwoDown) == LOAD_OVER, "frames missed, the GPU over 90% of 16.7 ms: over");
        expect(t.gpu_mid == 17.5f && t.fps_mid == 52 && t.n == 0, "the middle values said on, for the log; gathered again");
    }
    {
        Tuning t;
        expect(windows(t, 15.8f, 900, 60) == LOAD_HELD, "the cap held with the GPU at 95%: held (no step down without missed frames)");
        expect(windows(t, 5.0f, 900, 60) == LOAD_ROOM, "the cap held, the GPU at 30%: room");
        expect(windows(t, 7.0f, 900, 45) == LOAD_CPU, "45 fps with the GPU at 7 ms: the CPU holds it");
        expect(windows(t, 5.0f, 900, 50) == LOAD_CPU, "frames missed with the GPU idle: the CPU, never room");
        expect(windows(t, 17.0f, 900, 40) == LOAD_OVER,
               "40 fps, the GPU at 17 ms of 16.7: over, the GPU's limit though under 75% of the 25 ms frame shown");
        expect(windows(t, 14.0f, 900, 50) == LOAD_CPU, "50 fps, the GPU at 14 ms (under 0.9 of 16.7 and 0.75 of 20): the CPU");
        // (a smaller picture only where it would reach the cap: the RTX 3060 laptop on a 165 Hz screen with no cap, 75 fps
        // with the GPU at 9.4 ms at 75%, two steps down 50% (0.444): 3.9 + 4.2 ms, over 6.4: it had gone to 50% for 88 fps)
        expect(windows(t, 9.4f, 900, 75, 165, (50.0f / 75) * (50.0f / 75)) == LOAD_CPU,
               "165 Hz uncapped, the GPU at 9.4 ms of a 13.3 ms frame: no smaller picture reaches 165, not over");
        expect(windows(t, 8.0f, 900, 54, 165, (50.0f / 75) * (50.0f / 75)) == LOAD_CPU, "54 fps of 165, the GPU at 8 ms: not over");
        // (... and where it would: 60 capped, 52 fps with the GPU at 17.5 ms: 1.7 + 7.9 ms)
        expect(windows(t, 17.5f, 900, 52) == LOAD_OVER, "the GPU the limit at 60: over");
        // (at the smallest step already (share 1): no step reaches the cap. The GPU is the limit all the same (17.5 ms of a
        // 19.2 ms frame): held, not the CPU (the review of #3370: the game's log said "the CPU holds the frame rate")
        expect(windows(t, 17.5f, 900, 52, 60, 1.0f) == LOAD_HELD, "the smallest picture already: not over, and not the CPU");
        // (the cap reached only at two steps down, not one: still over, the tuning makes both; derive from ur::tune_step so
        // manual 83% on Game's own cannot keep 100% from reaching 67% in two steps)
        int two_down = ur::tune_step(ur::GAME, ur::tune_step(ur::GAME, RES_FULL, 1), 1);
        const float two_down_share = (float)ur::percent(two_down) / (float)ur::percent(RES_FULL);
        expect(two_down == RES_QUALITY && ur::percent(two_down) == 67,
               "two Game's own tune steps down from 100% still reach 67% (manual 83% does not shorten Auto's reach)");
        expect(windows(t, 32.0f, 900, 30, 60, 0.75f * 0.75f) == LOAD_HELD &&
                   windows(t, 32.0f, 900, 30, 60, two_down_share * two_down_share) == LOAD_OVER,
               "a cap two steps away is over; 30 fps with the GPU at 32 ms: 1.3 + 18.0 ms at 75% of the side, 1.3 + 14.4 at 67%");
        // (144 Hz uncapped, 50 fps with the GPU at 19.5 ms of a 20 ms frame: 0.5 + 8.7 ms is over 7.3, so no step reaches 144;
        // the GPU is busy for the whole frame: held, never the CPU)
        expect(windows(t, 19.5f, 900, 50, 144, kTwoDown) == LOAD_HELD, "the GPU the limit, no step reaching the cap: the CPU");
    }
    {
        Tuning t;
        for (int i = 0; i < kWindows; i++) expect(measure(t, 20, 100, 30, 60, kTwoDown) == LOAD_NONE, "a menu: under 150 draws");
        expect(t.n == 0, "menus and loading screens do not count");
    }

    {
        // (RX_VK_AUTO_TUNE is a bool in gpu/vk/switches.def, so it is read through the switch rule in
        // gpu/vk/compat/longshot_env.h: unset takes the default, and "", "0", "false", "off" and "no", in any case and
        // with spaces around them, all say off. Read here under another name, so the values can be set freely: on a Deck
        // this value is what keeps the Render resolution where Auto put it, and on any other PC it is what lets the
        // ladder step at all. A number-only read takes "0" and ignores the words, which is the difference between the
        // switch doing what its own table says and not doing it)
        const struct { const char* value; bool on; } reads[] = {
            { nullptr, true }, { "1", true }, { "on", true }, { "true", true }, { " YES ", true },
            { "0", false }, { "off", false }, { "OFF", false }, { "false", false }, { "no", false }, { "", false },
        };
        for (const auto& r : reads) {
#ifdef _WIN32
            if (r.value && !*r.value) {   // (read in this process: Windows' C runtime removes a variable set to "")
                std::printf("NOTE: a bool switch set to \"\" is not read on Windows (no empty variable in the C runtime)\n");
                continue;
            }
#endif
            const ScopedEnv set("RX_AUTO_TUNE_READ_TEST", r.value);
            const bool got = env_on_or("RX_AUTO_TUNE_READ_TEST", 1);
            char what[120];
            std::snprintf(what, sizeof what, "a bool switch set to %s: expected %s, read %s",
                          r.value ? r.value : "(unset)", r.on ? "on" : "off", got ? "on" : "off");
            expect(got == r.on, what);
        }
    }

    std::printf("auto settings: all checks passed\n");
}

#include "source_text.h"

#include <filesystem>
#include <regex>

namespace {
// (the renderer's settings sources, as the menu checks read them: the shared files, settings/module.h, every other
// settings/*.cpp and the game's texts for the renderer's reason codes, #1633)
std::string menu_sources() {
    static const char* shared[] = {"settings/settings.cpp", "settings/caps.cpp", "settings/actions.cpp", "settings/tick.cpp",
                                   "settings/bug_report.cpp", "vk_stats.cpp", "vk_startup.cpp", "vk_drs.cpp", "vk_auto.cpp"};
    std::string out;
    for (const char* s : shared) out += read_repo_file(std::string("gpu/vk/") + s) + "\n";
    out += read_repo_file("gpu/vk/settings/module.h") + "\n" + read_repo_file("game/crates/api/src/services/renderer_reasons.rs") + "\n";
    std::vector<std::string> others;
    for (const auto& e : std::filesystem::directory_iterator(repo_path("gpu/vk/settings")))
        if (e.path().extension() == ".cpp") others.push_back(e.path().filename().string());
    std::sort(others.begin(), others.end());
    for (const auto& name : others)
        if (std::find(std::begin(shared), std::end(shared), "settings/" + name) == std::end(shared))
            out += read_repo_file("gpu/vk/settings/" + name) + "\n";
    return out;
}
// (a function's text without its comments: a promise written as prose must not pass a check about code)
std::string comments_out(const std::string& text) {
    std::string out;
    for (size_t i = 0; i < text.size();) {
        if (text.compare(i, 2, "//") == 0) {
            const size_t j = text.find('\n', i);
            i = j == std::string::npos ? text.size() : j;
        } else if (text.compare(i, 2, "/*") == 0) {
            const size_t j = text.find("*/", i);
            i = j == std::string::npos ? text.size() : j + 2;
        } else {
            out += text[i++];
        }
    }
    return out;
}
}  // namespace

TEST_CASE("the renderer reports Auto's facts and makes no rule of its own") {
    const std::string menu = menu_sources();
    for (const char* n : {"::auto_settings::choose(hw)", "auto_fp = ::auto_settings::fingerprint(hw, props.vendorID, props.deviceID);",
                          "out->auto_fingerprint = auto_fp;", "::auto_settings::measure(auto_tuning,",
                          "out->auto_load = auto_load.load(std::memory_order_relaxed);"})
        CHECK_MESSAGE(src_has(menu, n), "the renderer's settings no longer have: ", n);
    for (const char* gone : {"hand_line(", "auto_chosen", "apply_auto", "apply_preset", "game_options_load", "constexpr int kAutoPreset",
                             "auto_output"})
        CHECK_MESSAGE(!src_has(menu, gone), gone, " is back: the game makes Auto (this PC)'s rules and keeps its lines");
    // (Auto never sets the Output resolution: hos_main.c reads it at boot, before the card is known)
    const std::string header = read_repo_file("gpu/vk/auto_settings.h");
    CHECK_MESSAGE(!src_has(header, "output_w"), "Auto sets the Output resolution (a new install's first menu close asks to restart)");
    CHECK(src_has(src_block(header, "inline Choice choose(const Hardware& h) {"), "c.resolution = RES_FULL;"));
    // (the tiers' own Render resolution is the game's presets': engine_rules PRESETS' first column)
    const std::string rules = read_repo_file("game/crates/longshot-game/src/engine_rules.rs");
    std::string table = rules.substr(src_at(rules, "pub const PRESETS"));
    table = table.substr(0, src_at(table, "\n];"));
    std::string tiers;
    const std::regex row(R"(\n\s*\[(-?\d+),)");
    int rows = 0;
    for (auto it = std::sregex_iterator(table.begin(), table.end(), row); it != std::sregex_iterator() && rows < 5; ++it, ++rows)
        tiers += ", " + (*it)[1].str();
    CHECK_MESSAGE(src_has(header, "constexpr int kTierResolution[] = {0" + tiers + "};"),
                  "auto_settings.h kTierResolution is not engine_rules PRESETS' Render resolutions:", tiers);
    // (auto_tune_measure: measured only under Auto with Frame generation off; RX_VK_AUTO_TUNE read with the switches' bool
    // rule; a Steam Deck's verdict measured and said, never published: one gate, in this order, one publish)
    const std::string tune = comments_out(src_block(menu, "void auto_tune_measure(double gpu_ms, double draws, double fps) {"));
    for (const char* n : {"s.quality_preset != kAutoPreset || framegen_running()", "auto_tuning = {}", "env_on_or(\"RX_VK_AUTO_TUNE\", 1)",
                          "const bool publish = ::auto_settings::publish_load(auto_choice.deck, load);",
                          "if (last_said != (int)load) last_said = (int)load, logf(", "if (!publish) return;",
                          "auto_load.store((uint8_t)load", "auto_load_serial.fetch_add(1"})
        CHECK_MESSAGE(src_has(tune, n), "auto_tune_measure no longer has: ", n);
    CHECK_MESSAGE(!src_has(tune, "env_int(\"RX_VK_AUTO_TUNE\""), "RX_VK_AUTO_TUNE is read as a number again: env_int ignores off, false and no");
    const size_t said = tune.find("last_said = (int)load"), gate = tune.find("publish_load(auto_choice.deck, load)"),
                 ret = tune.find("if (!publish) return;"), store = tune.find("auto_load.store((uint8_t)load"),
                 serial = tune.find("auto_load_serial.fetch_add(1");
    CHECK_MESSAGE((gate < said && said < ret && ret < store && store < serial), "the order through the Deck's gate is gone");
    CHECK_MESSAGE((src_count(tune, "auto_load.store(") == 1 && src_count(tune, "auto_load_serial.fetch_add(") == 1),
                  "the verdict is published more than once: a Deck's ladder could be stepped around the gate");
    CHECK_MESSAGE(std::regex_search(tune, std::regex(R"(if \(!publish\) return;\s*auto_load\.store\(\(uint8_t\)load[^;]*;\s*)"
                                                     R"(auto_load_serial\.fetch_add\(1[^;]*;)")),
                  "the guard's return and the publish are no longer one run of statements");
    CHECK_MESSAGE(!src_has(src_block(tune, "if (auto_choice.deck != ::gpu_clock::kNotDeck) {"), "return"),
                  "the Deck's block returns instead of going on to measure and say the verdict");
    const size_t measured = src_at(tune, "::auto_settings::measure(auto_tuning,");
    CHECK_MESSAGE((src_at(tune, "if (auto_choice.deck != ::gpu_clock::kNotDeck) {") < measured && measured < gate),
                  "the measurement is no longer between the Deck's block and the publish gate");
    CHECK_MESSAGE(!std::regex_search(tune.substr(ret), std::regex("(handheld|integrated|deck_variant|kNotDeck)")),
                  "the publish is guarded by something besides the Deck's own answer");
    // (the row the game is handed is the row Auto chose: caps.cpp is the one place it crosses into the game)
    const std::string caps = read_repo_file("gpu/vk/settings/caps.cpp");
    CHECK(src_has(caps, "out->auto_resolution = scale_twelfth::is_valid_twelfth(auto_choice.resolution) ? (uint8_t)auto_choice.resolution : 0u;"));
    CHECK_MESSAGE((!src_has(caps, "auto_resolution = 0") && !std::regex_search(caps, std::regex(R"(auto_resolution = [^;(]*deck)"))),
                  "the Render resolution the game is given is no longer the row Auto chose");
    // (the card's mesh shaders from its feature query, before the Mesh shaders mode turns them off for this run)
    const std::string main = read_repo_file("gpu/vk/vk_main.cpp");
    CHECK(src_at(main, "dev.mesh_capable = m.meshShader && m.taskShader;") < src_at(main, "if (mesh_mode_used == 2) dev.mesh_shader = false;"));
}
