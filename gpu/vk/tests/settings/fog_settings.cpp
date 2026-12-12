// The Fog page's global Ground/Sky environment-fog edits (settings/fog_settings.h) over a sparse guest window, with no
// Vulkan or game: the master switch, presets, overrides relative to the game's values, restoring, stale and aliased targets.
#define NOMINMAX
#define FOG_SETTINGS_TEST_HOOKS
#include "check.h"
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#endif
#include <array>
#include <string>
#include <utility>
#include "vk_api.h"

namespace mkwvk {
static uint8_t* memory;
static int64_t clock_ns;
static std::string test_area = "KokiriForest_Adult";
static unsigned writes;
static uint64_t loaded_palette;
static MkwVkHost mock;
const MkwVkHost* host = &mock;
} // namespace mkwvk

#include "settings/fog_settings.h"

using namespace mkwvk;
using namespace mkwvk::fog_settings;

constexpr uint64_t kWindow = 0x8000000000ull;
constexpr uint64_t root = resource_start + 0x10000, ground_child = resource_start + 0x20000, sky_child = resource_start + 0x30000;

template <class T> static void put(uint64_t at, T value) { std::memcpy(memory + at, &value, sizeof value); }
template <class T> static T get(uint64_t at) {
    T value{};
    CHECK(read(at, value));
    return value;
}
static float val(uint64_t child, Field f) { return get<float>(child + fields[f].offset); }
static uint8_t u8(uint64_t at) { return get<uint8_t>(at); }
static bool approx(float a, float b) { return std::abs(a - b) < 0.0001f; }

static void commit(uint64_t at, uint64_t size) {
#ifdef _WIN32
    REQUIRE(VirtualAlloc(memory + at, size, MEM_COMMIT, PAGE_READWRITE));
#else
    REQUIRE(mprotect(memory + at, size, PROT_READ | PROT_WRITE) == 0);
#endif
}
static void child_data(uint64_t at, float density) {
    put(at, layer_type);
    put(at + fields[near_density].offset, density);
    put(at + fields[far_density].offset, density * 2);
    for (auto [f, v] : {std::pair{noise, 0.75f}, {mie, 0.7f}, {rayleigh, 1.0f}, {emission, 1.6f}}) put(at + fields[f].offset, v);
    for (const auto& field : fields)
        if (field.presence) put(at + field.presence, uint8_t{1});
}
static void palette_data(uint64_t root, uint64_t ground, uint64_t sky) {
    put(root, palette_type);
    put(root + 0x30, root + 0x2a8);
    put(root + 0x40, ground);
    put(root + 0x48, sky);
    for (auto [off, v] : {std::pair{0x24c, 1}, {0x264, 0}, {0x24a, 1}, {0x24b, 1}, {0x26c, 0}, {0x26e, 0}}) put(root + off, uint8_t(v));
}
static void rescan(uint64_t r) {   // (one root's targets, as a finished scan installs them)
    targets.clear();
    discovered.clear();
    capture_root(r);
    targets = discovered;
    discovered.clear();
}
static void scan_on_tick(int64_t now) {
    clock_ns = now;
    tick(now);
    while (scan_cursor) tick(now);
}

TEST_CASE("the fields' ranges") {
    for (const Field f : {mie, rayleigh, emission}) CHECK((fields[f].minimum == percent_loaded && fields[f].maximum == 500));
    CHECK((fields[absorption].minimum == absorption_loaded && fields[absorption].maximum == 30));
    CHECK((fields[noise].offset == 0x98 && fields[noise].presence == 0xb1));
    CHECK((fields[noise].minimum == optical_loaded && fields[noise].maximum == 300));
    for (const Field f : {near_density, far_density}) CHECK((fields[f].minimum == density_loaded && fields[f].maximum == 2000));
}

TEST_CASE("fog edits over a guest window") {
    mock.guest_base = [] { return memory; };
    mock.guest_size = [] { return kWindow; };
    mock.now_ns = [] { return clock_ns; };
    mock.perf_info = [](char* out, int size, int64_t[5], float[5], int* has_pose) -> const char* {
        std::snprintf(out, size, "%s", test_area.c_str());
        *has_pose = 0;
        return "fixture";
    };
    mock.mark_written = [](const void*, uint64_t) { writes++; };
    mock.game_fog_palette_next = [] { return std::exchange(loaded_palette, 0); };
#ifdef _WIN32
    memory = static_cast<uint8_t*>(VirtualAlloc(nullptr, kWindow, MEM_RESERVE, PAGE_READWRITE));
    REQUIRE(memory);
#else
    void* reserved = mmap(nullptr, kWindow, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    REQUIRE(reserved != MAP_FAILED);
    memory = static_cast<uint8_t*>(reserved);
#endif
    commit(root, 0x40000);
    child_data(ground_child, 0.25f);
    child_data(sky_child, 1.0f);
    palette_data(root, ground_child, sky_child);
    rescan(root);
    CHECK(targets.size() == 3);

    // The master switch edits only the palette's own switch, then restores it and its non-explicit presence bit.
    master = 1;
    apply();
    CHECK((u8(root + 0x24c) == 0 && (u8(root + 0x264) & 1)));
    CHECK(val(ground_child, near_density) == 0.25f);
    master = 0;
    apply();
    CHECK((u8(root + 0x24c) == 1 && !(u8(root + 0x264) & 1)));

    // Named presets are global and leave the stored Custom values untouched.
    Profiles stored_custom{defaults, defaults}, less_close{defaults, defaults};
    stored_custom[sky][near_density] = 175;
    less_close[ground][mie] = 300;
    CHECK(named_preset(less_close_fog_preset) == less_close);
    set_options(0, less_close_fog_preset, stored_custom);
    CHECK(apply_requested);
    apply();
    CHECK(approx(val(ground_child, mie), 2.1f));
    CHECK(val(ground_child, rayleigh) == 3.0f);
    CHECK(val(sky_child, mie) == 0.7f);
    for (const auto& c : {std::array<int, 3>{clear_ground_preset, 0, 1}, {clear_sky_preset, 1, 0}, {fully_clear_preset, 0, 0},
                          {games_preset, 1, 1}}) {
        selected_preset = Preset(c[0]);
        apply();
        CHECK_MESSAGE((u8(root + 0x24a) == c[1] && u8(root + 0x24b) == c[2]), "preset ", c[0]);
    }
    set_options(0, custom_preset, stored_custom);
    CHECK(profiles == stored_custom);
    profiles = Profiles{defaults, defaults};

    // Layer Off is distinct from zero distance density; both publish their presence bits. Reset restores them.
    profiles[ground][enabled] = 0;
    profiles[ground][near_density] = 0;
    apply();
    CHECK((u8(root + 0x24a) == 0 && (u8(root + 0x26c) & 1)));
    CHECK(val(ground_child, near_density) == 0.0f);
    CHECK(val(sky_child, near_density) == 1.0f);
    profiles[ground] = defaults;
    apply();
    CHECK(val(ground_child, near_density) == 0.25f);
    CHECK(!(u8(root + 0x26c) & 1));

    // Densities and noise are relative to the game's effective value, inheritance included, and never compound.
    constexpr uint64_t ground_parent = resource_start + 0x38000, parent_link = resource_start + 0x3f000;
    child_data(ground_parent, 0.5f);
    put(ground_parent + fields[noise].offset, 1.5f);
    for (Field f : {near_density, far_density, noise}) put(ground_child + fields[f].presence, uint8_t{0});
    put(ground_child + 0x10, uint64_t{1});
    put(ground_child + 0x18, parent_link);
    put(ground_child + 0x20, uint32_t{7});
    put(parent_link, ground_parent);
    put(parent_link + 0xc, uint32_t{7});
    rescan(root);
    const auto ground3 = [](int d, int n, float nd, float fd, float no) {
        profiles[ground][near_density] = profiles[ground][far_density] = d;
        profiles[ground][noise] = n;
        apply();
        CAPTURE(d);
        CAPTURE(n);
        CHECK(val(ground_child, near_density) == nd);
        CHECK(val(ground_child, far_density) == fd);
        CHECK(val(ground_child, noise) == no);
    };
    ground3(200, 50, 1.0f, 2.0f, 0.75f);
    ground3(0, 0, 0, 0, 0);
    ground3(0, 300, 0, 0, 4.5f);
    profiles[ground] = defaults;
    apply();
    CHECK(val(ground_child, near_density) == 0.25f);
    CHECK(val(ground_child, far_density) == 0.5f);
    CHECK(val(ground_child, noise) == 0.75f);
    for (Field f : {near_density, far_density, noise}) CHECK(!(u8(ground_child + fields[f].presence) & 1));

    // Scattering and emission scale this palette's originals; absorption stays absolute. Previous absolute values render
    // as before the update.
    put(sky_child + fields[absorption].offset, 1.5f);
    const auto sky4 = [](std::array<int, 3> mae, float m, float r, float a, float e) {
        profiles[sky][mie] = mae[0], profiles[sky][absorption] = mae[1], profiles[sky][emission] = mae[2];
        apply();
        CAPTURE(mae[0]);
        CHECK(approx(val(sky_child, mie), m));
        CHECK(approx(val(sky_child, rayleigh), r));
        CHECK(val(sky_child, absorption) == a);
        CHECK(val(sky_child, emission) == e);
    };
    sky4({50, 30, 50}, 0.35f, 0.5f, -1.0f, 0.8f);
    sky4({500, 30, 500}, 3.5f, 5.0f, -1.0f, 8.0f);
    sky4({0, 0, 0}, 0, 0, 2.0f, 0);
    sky4({100, absorption_loaded, 100}, 0.7f, 1.0f, 1.5f, 1.6f);
    profiles[sky] = defaults;
    profiles[sky][previous_scattering] = 30;
    profiles[sky][previous_emission] = 25;
    sky4({profiles[sky][mie], absorption_loaded, profiles[sky][emission]}, 1.85f, 2.15f, 1.5f, 2.5f);
    sky4({300, absorption_loaded, profiles[sky][emission]}, 2.1f, 3.0f, 1.5f, 2.5f);
    sky4({100, absorption_loaded, 100}, 0.7f, 1.0f, 1.5f, 1.6f);

    // A target whose identity changes after a value read is neither edited nor restored through that stale identity.
    written.clear();
    put(root + 8, uint64_t{0});
    palette_data(root, ground_child, sky_child);
    rescan(root);
    profiles = {defaults, defaults};
    profiles[sky][enabled] = 0;
    write_revalidate_hook = +[](uint64_t) { write_revalidate_hook = nullptr, put(root + 8, uint64_t{0x1234}); };
    apply();
    CHECK((u8(root + 0x24b) == 1 && written.empty()));
    put(root + 8, uint64_t{0});
    rescan(root);
    apply();
    CHECK(u8(root + 0x24b) == 0);
    profiles[sky] = defaults;
    write_revalidate_hook = +[](uint64_t) { write_revalidate_hook = nullptr, put(root + 8, uint64_t{0x5678}); };
    apply();
    CHECK(u8(root + 0x24b) == 0);
    CHECK(write_revalidate_hook == nullptr);
    CHECK(writes > 0);

    Profiles custom{defaults, defaults};
    custom[ground][enabled] = 0;
    custom[ground][near_density] = 200;
    set_options(0, custom_preset, custom);
    scan_on_tick(1'000'000'000);
    scan_on_tick(1'000'000'001);
    CHECK(u8(root + 0x24a) == 0);

    // A finished scan stays idle while the area and settings agree; a late palette load picks up the override.
    constexpr uint64_t late_root = resource_start + 0x50000, late_child = resource_start + 0x60000;
    commit(late_root, 0x20000);
    child_data(late_child, 0.5f);
    palette_data(late_root, late_child, 0);
    scan_on_tick(5'000'000'000);
    CHECK(u8(late_root + 0x24a) == 1);
    loaded_palette = late_root;
    tick(5'000'000'001);
    CHECK(u8(late_root + 0x24a) == 0);
    CHECK(val(late_child, near_density) == 1.0f);   // (Custom density for the newly linked Ground Fog)
    CHECK(!scan_cursor);   // (a palette load launches no resource scan)
    const unsigned writes_after_load = writes;
    loaded_palette = late_child;   // (only an environment fog palette is a discovery target)
    tick(5'000'000'002);
    CHECK((writes == writes_after_load && !scan_cursor));

    custom = {defaults, defaults};
    custom[ground][near_density] = 200;
    set_options(0, custom_preset, custom);
    scan_on_tick(6'000'000'000);
    scan_on_tick(6'000'000'001);
    CHECK(targets.size() == 5);
    CHECK(val(late_child, near_density) == 1.0f);
    constexpr uint64_t next_root = resource_start + 0x80000, next_child = resource_start + 0x90000;
    commit(next_root, 0x20000);
    child_data(next_child, 0.75f);
    palette_data(next_root, next_child, 0);
    test_area = "Market_Child";
    scan_on_tick(6'300'000'000);
    scan_on_tick(6'300'000'001);
    CHECK(val(next_child, near_density) == 1.5f);

    // A finished scan that missed a live palette keeps its still-matching targets, but drops a child whose link is gone.
    const auto complete_targets = targets;
    discovered.clear();
    finish_scan();
    CHECK(targets == complete_targets);
    apply();
    CHECK(val(late_child, near_density) == 1.0f);
    put(late_root + 0x40, uint64_t{0});
    discovered.clear();
    finish_scan();
    CHECK(targets.size() == complete_targets.size() - 1);
    CHECK(std::ranges::none_of(targets, [](const Target& t) { return t.child == late_child; }));
    put(late_root + 0x40, late_child);

    // Two palettes can keep one Ground layer alive over a transition: losing the first link must not change its original.
    constexpr uint64_t alias_root = resource_start + 0x70000;
    commit(alias_root, 0x10000);
    enum class Alias { after_rescan, known_alias, partial_scan, reused_address, area_change };
    for (const auto scenario : {Alias::after_rescan, Alias::known_alias, Alias::partial_scan, Alias::reused_address, Alias::area_change}) {
        CAPTURE(int(scenario));
        const bool partial = scenario == Alias::partial_scan || scenario == Alias::area_change;
        targets.clear();
        discovered.clear();
        written.clear();
        put(late_child + 8, uint64_t{0});
        child_data(late_child, 0.5f);
        palette_data(late_root, late_child, 0);
        palette_data(alias_root, late_child, 0);
        capture_root(late_root);
        if (!partial) capture_root(alias_root);
        finish_scan();
        selected_preset = custom_preset;
        profiles[ground][near_density] = 200;
        apply();
        REQUIRE(val(late_child, near_density) == 1.0f);
        const int64_t scan_tick = scenario == Alias::area_change ? 12'000'000'000 : 9'000'000'000;
        if (partial) {
            tick(scan_tick);
            std::erase_if(targets, [&](const Target& t) { return t.root == alias_root; });
            discovered.clear();
            capture_root(alias_root);
            scan_cursor = resource_start + 0x80000;
        }
        put(late_root + 0x40, uint64_t{0});
        if (scenario == Alias::reused_address) {
            child_data(late_child, 0.75f);
            put(late_child + 8, uint64_t{1});
        }
        if (scenario == Alias::area_change) {
            test_area = "HyruleField_Child";
            tick(scan_tick + 250'000'000);
        }
        if (scenario == Alias::after_rescan || scenario == Alias::reused_address || scenario == Alias::area_change) {
            capture_root(alias_root);
            finish_scan();
        }
        if (scenario == Alias::after_rescan || scenario == Alias::area_change) {
            apply();
            CHECK_MESSAGE(val(late_child, near_density) == 1.0f, "a surviving palette or a restarted scan compounds the override");
        }
        selected_preset = games_preset;
        if (scenario == Alias::partial_scan) tick(scan_tick + 250'000'000);
        else apply();
        if (scenario == Alias::reused_address)
            CHECK_MESSAGE(val(late_child, near_density) == 0.75f, "an alias restores into a replacement at the same address");
        else
            CHECK_MESSAGE(val(late_child, near_density) == 0.5f, "Game's must restore the original through a surviving palette");
    }
#ifdef _WIN32
    CHECK(VirtualFree(memory, 0, MEM_RELEASE));
#else
    CHECK(munmap(memory, kWindow) == 0);
#endif
}
