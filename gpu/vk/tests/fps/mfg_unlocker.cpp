// MFG Unlocker in the FPS counter: the rules (gpu/vk/mfg_unlocker_rules.h) that know it by its version resource and its
// place beside the game's program, and when the counter says the DLSS FG it shows runs with it; the renderer fills
// framegen_with through them, on Windows only; the menu's Frame gen. multiplier help tags the
// multipliers only the mod makes (experimental_from); the field is the C header's and host-sys's mirror's.
#include "check.h"
#include "gpu/vk/mfg_unlocker_rules.h"
using namespace mkwvk::mfg_unlocker_rules;

TEST_CASE("MFG Unlocker's rules") {
    CHECK(is_product(L"MFG Unlocker"));
    CHECK(is_product(L"mfg unlocker"));
    CHECK(is_product(L"  MFG Unlocker \t"));
    CHECK(is_product(std::wstring_view(L"MFG Unlocker\0", 13)));   // (a value's length may count its NUL)
    CHECK(!is_product(L"MFG Unlocker Pro"));
    CHECK(!is_product(L"Microsoft\u00ae Windows\u00ae Operating System"));   // (System32's winmm.dll)
    CHECK(!is_product(L""));
    const std::wstring_view program = L"C:\\Games\\Longshot\\builds\\default\\longshot-game.exe";
    CHECK(beside_program(L"C:\\Games\\Longshot\\builds\\default\\winmm.dll", program));
    CHECK(beside_program(L"c:/games/longshot/BUILDS/default/version.dll", program));   // (either slash, any case)
    CHECK(beside_program(L"\\\\?\\C:\\Games\\Longshot\\builds\\default\\winmm.dll", program));   // (a long path's prefix)
    CHECK(!beside_program(L"C:\\Windows\\System32\\winmm.dll", program));
    CHECK(!beside_program(L"C:\\Games\\Longshot\\builds\\default\\ngx\\nvngx_dlssg.dll", program));   // (a folder below)
    CHECK(!beside_program(L"C:\\Games\\Longshot\\builds\\default2\\winmm.dll", program));
    CHECK(!beside_program(L"winmm.dll", program));
    CHECK(!beside_program(L"C:\\Games\\Longshot\\builds\\default\\winmm.dll", L"longshot-game.exe"));
    // (a network path in either spelling, each way round: \\?\UNC\server\share is \\server\share)
    const std::wstring_view shared = L"\\\\server\\share\\Longshot\\longshot-game.exe";
    CHECK(beside_program(L"\\\\?\\UNC\\server\\share\\Longshot\\winmm.dll", shared));
    CHECK(beside_program(L"\\\\?\\unc\\server\\share\\Longshot\\winmm.dll", shared));
    CHECK(beside_program(L"\\\\server\\share\\Longshot\\winmm.dll", L"\\\\?\\UNC\\server\\share\\Longshot\\longshot-game.exe"));
    CHECK(beside_program(L"//server/share/Longshot/winmm.dll", shared));
    CHECK(!beside_program(L"\\\\?\\UNC\\server\\other\\Longshot\\winmm.dll", shared));
    CHECK(!beside_program(L"\\\\?\\UNC\\server\\share\\Longshot\\winmm.dll", program));
    CHECK(plain_path(L"\\\\?\\UNC\\server\\share\\a.dll") == L"\\\\server\\share\\a.dll");
    CHECK(plain_path(L"\\\\?\\C:\\a.dll") == L"C:\\a.dll");
#ifdef _WIN32
    // (a folder named with a letter beyond ASCII, in either case: the same folder to Windows)
    CHECK(beside_program(L"C:\\Jeux\\\u00c9t\u00c9\\winmm.dll", L"C:\\Jeux\\\u00e9t\u00e9\\longshot-game.exe"));
    CHECK(!beside_program(L"C:\\Jeux\\\u00c9t\u00c9\\winmm.dll", L"C:\\Jeux\\Ete\\longshot-game.exe"));
#endif
    CHECK(framegen_with(true, true, true) == kMfgUnlocker);
    CHECK(framegen_with(true, true, false) == kNothing);   // (DLSS FG on its own: an RTX 40 or 50)
    CHECK(framegen_with(true, false, true) == kNothing);   // (FSR 3.1 FG or the built-in one: not NVIDIA's code)
    CHECK(framegen_with(false, true, true) == kNothing);   // (frame generation off)
}

TEST_CASE("the Frame gen. multiplier's values the menu tags experimental, by GPU") {
    using mkwvk::GpuArch;
    CHECK(experimental_from(GpuArch::NvidiaTuring) == 2);    // (an RTX 20: no DLSS FG of its own, every multiplier the mod's)
    CHECK(experimental_from(GpuArch::NvidiaAmpere) == 2);    // (an RTX 30)
    CHECK(experimental_from(GpuArch::NvidiaAda) == 3);       // (an RTX 40: 2x its own, 3x and up the mod's)
    CHECK(experimental_from(GpuArch::NvidiaBlackwell) == 0); // (an RTX 50: all its own)
    CHECK(experimental_from(GpuArch::NvidiaPascal) == 0);    // (no DLSS)
    CHECK(experimental_from(GpuArch::Unknown) == 0);
    CHECK(experimental_from(GpuArch::AmdRdna4) == 0);
    // (the PCI device IDs gpu_arch.h classifies by: an RTX 2080, 3080, 4090, 5090)
    CHECK(experimental_from(mkwvk::classify_gpu_arch(0x10DE, 0x1E87)) == 2);
    CHECK(experimental_from(mkwvk::classify_gpu_arch(0x10DE, 0x2206)) == 2);
    CHECK(experimental_from(mkwvk::classify_gpu_arch(0x10DE, 0x2684)) == 3);
    CHECK(experimental_from(mkwvk::classify_gpu_arch(0x10DE, 0x2B85)) == 0);
    // (RX_VK_MFG_UNLOCKER_AS: an RTX series' GPU, a test)
    CHECK(experimental_from(arch_of_series(20)) == 2);
    CHECK(experimental_from(arch_of_series(30)) == 2);
    CHECK(experimental_from(arch_of_series(40)) == 3);
    CHECK(experimental_from(arch_of_series(50)) == 0);
    CHECK(arch_of_series(10) == GpuArch::Unknown);
    CHECK(arch_of_series(0) == GpuArch::Unknown);
    // (the switch's text: the four series exactly, anything else the GPU's own, 0)
    CHECK((series_of("20") == 20 && series_of("30") == 30 && series_of("40") == 40 && series_of("50") == 50));
    CHECK((series_of(nullptr) == 0 && series_of("") == 0));
    CHECK((series_of("40typo") == 0 && series_of("41") == 0 && series_of("4") == 0 && series_of("040") == 0));
    CHECK((series_of(" 40") == 0 && series_of("99999999999999999999") == 0 && series_of("60") == 0));
}
