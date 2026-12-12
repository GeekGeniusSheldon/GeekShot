// NVIDIA DLSS's small checks (gpu/vk/dlss_checks.h): scene sizes DLSS takes for an output, which mode takes a render
// size, and Linux paths for NGX (ASCII, UTF-8 decoded). Also vk_dlss.cpp's and vk_draw.cpp's use of them.
#include "check.h"
#include "gpu/vk/dlss_checks.h"
#include <clocale>
#include "std_all.h"
namespace dc = mkwvk::dlss_checks;

/// The menu's size for a share of the output in twelfths (gpu/vk/settings/output.cpp game_size): what the game draws the 3D at
static void game_size(unsigned ow, unsigned oh, int k, unsigned& w, unsigned& h) { w = (ow * k + 11) / 12, h = oh * k / 12; }
static std::wstring decode(const std::string& s, bool& bad) {
    bad = false;
    return dc::utf8_to_wide(s, &bad);
}

TEST_CASE("DLSS's scene sizes, modes and NGX paths") {
    // (the validation report's case: the handheld profile's 1536x864 at Ultra Performance draws its scene at 512x288,
    // which the old 640x360 floor turned away)
    CHECK_MESSAGE((dc::scene_size_fits(512, 288, 1536, 864)), "handheld Ultra Performance");
    CHECK_MESSAGE((dc::scene_size_fits(683, 384, 2048, 1152)), "docked Ultra Performance");
    CHECK_MESSAGE((dc::scene_size_fits(1152, 648, 1536, 864)), "handheld at the game's 3/4");
    CHECK_MESSAGE((dc::scene_size_fits(1536, 864, 1536, 864)), "DLAA, the scene at full size");
    CHECK_MESSAGE((dc::scene_size_fits(640, 360, 1920, 1080)), "1080p Ultra Performance");
    // Rounding the render size may put either axis up to two input pixels below one third.
    CHECK_MESSAGE((dc::scene_size_fits(511, 288, 1536, 864)), "one pixel under a third wide");
    CHECK_MESSAGE((dc::scene_size_fits(510, 288, 1536, 864)), "two pixels under a third wide");
    CHECK_MESSAGE((dc::scene_size_fits(512, 287, 1536, 864)), "one pixel under a third high");
    CHECK_MESSAGE((dc::scene_size_fits(512, 286, 1536, 864)), "two pixels under a third high");
    CHECK_MESSAGE((dc::scene_size_fits(510, 286, 1536, 864)), "two pixels under a third on both axes");
    CHECK_MESSAGE((dc::scene_size_fits(853, 480, 2560, 1440)), "rounded 1440p Ultra Performance");
    // every output the menu has, with every DLSS share (8, 7, 6, 4 twelfths) and DLAA's (12)
    const unsigned outputs[][2] = {{1536, 864}, {1920, 1080}, {2048, 1152}, {2560, 1440}, {3840, 2160}};
    for (const auto& o : outputs)
        for (int k : {12, 8, 7, 6, 4}) {
            unsigned w, h;
            game_size(o[0], o[1], k, w, h);
            CHECK_MESSAGE((dc::scene_size_fits(w, h, o[0], o[1])), "each mode at each output");
        }
    // what is still turned away
    CHECK_MESSAGE((!dc::scene_size_fits(512, 288, 0, 0)), "output not known yet");
    CHECK_MESSAGE((!dc::scene_size_fits(1536, 864, 0, 0)), "output not known yet (1080p scene)");
    CHECK_MESSAGE((!dc::scene_size_fits(0, 0, 1536, 864)), "no size");
    CHECK_MESSAGE((!dc::scene_size_fits(509, 288, 1536, 864)), "beyond two pixels under a third wide");
    CHECK_MESSAGE((!dc::scene_size_fits(512, 285, 1536, 864)), "beyond two pixels under a third high");
    CHECK_MESSAGE((!dc::scene_size_fits(384, 384, 1536, 864)), "a square shadow-map-like target");
    CHECK_MESSAGE((!dc::scene_size_fits(256, 144, 1536, 864)), "a half-size pass of the handheld scene");
    CHECK_MESSAGE((!dc::scene_size_fits(640, 360, 2048, 1152)), "the old floor is under a third of 2048x1152");
    CHECK_MESSAGE((!dc::scene_size_fits(2048, 1152, 1536, 864)), "larger than the output");
    CHECK_MESSAGE((!dc::scene_size_fits(1537, 864, 1536, 864)), "wider than the output");
    CHECK_MESSAGE((dc::scene_size_fits(0x60000000u, 1, 0xFFFFFFFFu, 3)), "no 32-bit overflow in the third");
    std::setlocale(LC_ALL, "C");
    // (which paths NGX's Linux library takes as they are: ASCII only. The others go to it as /proc/self/fd/<n>)
    CHECK_MESSAGE((dc::ascii("/home/u/Games/Longshot/ngx") && dc::ascii("")), "ASCII path");
    CHECK_MESSAGE((!dc::ascii("/home/u/Games/Longshot-Caf\xC3\xA9/ngx")), "accented path");
    CHECK_MESSAGE((!dc::ascii("/g/\xE3\x82\xBC")), "CJK path");
    CHECK_MESSAGE((!dc::ascii("/g/\xFF")), "a byte that is not UTF-8");
    bool bad = false;
    CHECK_MESSAGE((decode("/home/u/Games/Longshot/ngx", bad) == L"/home/u/Games/Longshot/ngx" && !bad), "ASCII");
    CHECK_MESSAGE((decode("/home/u/Games/Longshot-Caf\xC3\xA9/ngx", bad) == L"/home/u/Games/Longshot-Café/ngx" && !bad), "accented");
    CHECK_MESSAGE((decode("/g/\xE3\x82\xBC\xE3\x83\xAB\xE3\x83\x80/ngx", bad) == L"/g/ゼルダ/ngx" && !bad), "CJK");
    // (U+1F3AE: one wchar_t where it has 32 bits, a surrogate pair where it has 16, as on Windows)
    const std::wstring gamepad = sizeof(wchar_t) == 2 ? std::wstring{(wchar_t)0xD83C, (wchar_t)0xDFAE}
                                                      : std::wstring(1, (wchar_t)0x1F3AE);
    CHECK_MESSAGE((decode("/g/\xF0\x9F\x8E\xAE", bad) == L"/g/" + gamepad && !bad), "four bytes");
    CHECK_MESSAGE((decode("/home/u/Games/Longshot-dlss-utf8-Caf\xC3\xA9-\xE3\x82\xBC\xE3\x83\xAB\xE3\x83\x80/ngx", bad) ==
              L"/home/u/Games/Longshot-dlss-utf8-Café-ゼルダ/ngx" && !bad), "all together");
    // (the bug this replaces: each byte widened alone)
    const std::string cafe = "Caf\xC3\xA9";
    CHECK_MESSAGE((std::wstring(cafe.begin(), cafe.end()) != decode(cafe, bad)), "the old widening was wrong");
    // bytes that are not UTF-8: U+FFFD, one for each maximal ill-formed part, and *bad set
    CHECK_MESSAGE((decode("a\xE9" "b", bad) == L"a�b" && bad), "a Latin-1 byte");
    CHECK_MESSAGE((decode("\x80x", bad) == L"�x" && bad), "a lone continuation");
    CHECK_MESSAGE((decode("x\xC3", bad) == L"x�" && bad), "cut at the end");
    CHECK_MESSAGE((decode("\xE3\x82x", bad) == L"�x" && bad), "cut in the middle");
    CHECK_MESSAGE((decode("\xC0\xAF", bad) == L"��" && bad), "overlong");
    CHECK_MESSAGE((decode("\xE0\x80\xAF", bad) == L"���" && bad), "overlong three");
    CHECK_MESSAGE((decode("\xED\xA0\x80", bad) == L"���" && bad), "surrogate");
    CHECK_MESSAGE((decode("\xF4\x90\x80\x80", bad) == L"����" && bad), "past U+10FFFF");
    CHECK_MESSAGE((decode("\xF5\xFF", bad) == L"��" && bad), "F5 and up");
    CHECK_MESSAGE((decode("\xFF\xC3\xA9", bad) == L"�é" && bad), "good after bad");
    CHECK_MESSAGE((dc::utf8_to_wide("\xFF") == L"�"), "no flag asked");
    CHECK_MESSAGE((decode("", bad).empty() && !bad), "empty");
    {
        // (a 4416x1864 output, the 3840x2160-pixel widescreen picture on a 21:9 screen: NGX's ranges there. Quality,
        // Balanced and Performance share 50-100 %; Ultra Performance takes its third alone)
        const dc::ModeRange r[] = {{2208, 932, 4416, 1864}, {1472, 621, 1472, 621}};
        dc::ModeRange took;
        CHECK_MESSAGE((dc::mode_for(2208, 932, 4416, 1864, r, 2, &took) == 0 && took.max_w == 4416), "Performance's half");
        CHECK_MESSAGE((dc::mode_for(1472, 621, 4416, 1864, r, 2, &took) == 1 && took.max_h == 621), "Ultra Performance's exact third");
        // (the game's third of 1864 came out 622: no mode took it, and the game's own network upscaled in DLSS's place)
        CHECK_MESSAGE((dc::mode_for(1472, 622, 4416, 1864, r, 2, &took) == 1 && took.min_h == 621 && took.max_h == 622 &&
              took.min_w == 1472 && took.max_w == 1472), "Ultra Performance's third rounded up");
        // (a size between the two ranges is no mode's: 42 % between a third and a half)
        CHECK_MESSAGE((dc::mode_for(1856, 784, 4416, 1864, r, 2, &took) == -1), "between the modes");
        // (rounding below a third is also allowed within the scene-size tolerance, widening both axes)
        CHECK_MESSAGE((dc::mode_for(1471, 620, 4416, 1864, r, 2, &took) == 1 && took.min_w == 1471 && took.max_w == 1472 &&
              took.min_h == 620 && took.max_h == 621), "Ultra Performance's third rounded down");
        // (past the two-input-pixel allowance on either axis: never widened into Ultra Performance)
        CHECK_MESSAGE((dc::mode_for(1469, 620, 4416, 1864, r, 2, &took) == -1), "below a third beyond width tolerance");
        CHECK_MESSAGE((dc::mode_for(1471, 619, 4416, 1864, r, 2, &took) == -1), "below a third beyond height tolerance");
        // (a 2560x1440 output's Ultra Performance, 853x480: the game's twelfths make 854 (game_size above))
        const dc::ModeRange q[] = {{1280, 720, 2560, 1440}, {853, 480, 853, 480}};
        unsigned w = 0, h = 0;
        game_size(2560, 1440, 4, w, h);
        CHECK_MESSAGE((dc::mode_for(w, h, 2560, 1440, q, 2, &took) == 1), "1440p Ultra Performance, the menu's size");
        // (a range NGX did not give (zeros) is never widened into)
        const dc::ModeRange z[] = {{0, 0, 0, 0}};
        CHECK_MESSAGE((dc::mode_for(1472, 622, 4416, 1864, z, 1, &took) == -1), "no range");
    }
    {
        const unsigned K = 11, L = 12, M = 13;
        dc::PresetSettle p;
        // (the first feature takes the row's preset at once)
        CHECK_MESSAGE((p.pick(K, ~0u, false, 100, 30) == K), "first feature");
        CHECK_MESSAGE((p.pick(K, K, true, 101, 30) == K), "held");
        // (Right twice, 11 frames apart as in the report's log: neither press makes a feature until the row holds L)
        CHECK_MESSAGE((p.pick(M, K, true, 200, 30) == K), "M stepped past");
        CHECK_MESSAGE((p.pick(M, K, true, 205, 30) == K), "M still stepped past");
        CHECK_MESSAGE((p.pick(L, K, true, 211, 30) == K), "L just picked");
        CHECK_MESSAGE((p.pick(L, K, true, 240, 30) == K), "L not yet held");
        CHECK_MESSAGE((p.pick(L, K, true, 241, 30) == L), "L held half a second");
        CHECK_MESSAGE((p.pick(L, L, true, 242, 30) == L), "L made");
        // (back to the feature's own preset before the wait ended: nothing to make)
        CHECK_MESSAGE((p.pick(M, L, true, 300, 30) == L), "away");
        CHECK_MESSAGE((p.pick(L, L, true, 305, 30) == L), "and back");
        CHECK_MESSAGE((p.pick(L, L, true, 400, 30) == L), "and back, later");
        // (no feature (let go, or not made): the row's preset at once, held or not)
        CHECK_MESSAGE((p.pick(M, L, false, 401, 30) == M), "no feature");
        // (NVIDIA's default (0) is a preset like the others)
        CHECK_MESSAGE((p.pick(0, M, true, 500, 30) == M), "default stepped to");
        CHECK_MESSAGE((p.pick(0, M, true, 530, 30) == 0), "default held");
    }
    {
        namespace rt = mkwvk::dlss_checks::retry;
        rt::Refusal r;
        CHECK_MESSAGE((rt::verdict(r, 7, 0) == rt::Verdict::None), "nothing refused");
        CHECK_MESSAGE((!rt::failed(r, 7, true, 100)), "out of video memory waits");
        CHECK_MESSAGE((rt::verdict(r, 7, 699) == rt::Verdict::Wait), "before the interval");
        CHECK_MESSAGE((rt::verdict(r, 7, 700) == rt::Verdict::Try), "at the interval");
        CHECK_MESSAGE((rt::verdict(r, 8, 700) == rt::Verdict::None), "another key at once");
        CHECK_MESSAGE((!rt::failed(r, 7, true, 700)), "second failure");
        CHECK_MESSAGE((rt::verdict(r, 7, 1299) == rt::Verdict::Wait), "second wait");
        CHECK_MESSAGE((rt::failed(r, 7, true, 1300)), "third failure is final");
        CHECK_MESSAGE((rt::verdict(r, 7, 100000) == rt::Verdict::Ended), "ended");
        rt::made(r);
        CHECK_MESSAGE((rt::verdict(r, 7, 2000) == rt::Verdict::None && r.tries == 0), "made clears");
        CHECK_MESSAGE((rt::failed(r, 9, false, 2000) && rt::verdict(r, 9, 100000) == rt::Verdict::Ended), "another result is final");
        rt::made(r);
        CHECK_MESSAGE((!rt::failed(r, 10, true, 3000) && r.tries == 1), "a different key starts its count");
    }
}
#include <sstream>
