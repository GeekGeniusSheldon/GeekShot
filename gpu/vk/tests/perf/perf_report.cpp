// The performance summary (perf_report.h; docs/dev/reference/profiling.md): buckets, hitches, pacing, the JSON, what a frame costs
// to add; the biggest summaries fit the sender's MAX_BODY; each sample is one the relay takes and files where the exact place is.
#include "check.h"
#include "source_text.h"
#include "gpu/vk/perf_report.h"

#include <array>
#include "std_all.h"
#include <regex>


namespace pr = mkwvk::perf_report;
namespace fs = mkwvk::fps_stats;

static fs::Frame frame(float ms, float game, float render, float gpu_wait, float pace) {
    fs::Frame f;
    f.ms = ms;
    f.part[fs::kGame] = game, f.part[fs::kRender] = render, f.part[fs::kGpuWait] = gpu_wait, f.part[fs::kPace] = pace;
    return f;
}

static pr::PositionSample at(double x, double y, double z, double yaw = 0, double pitch = 0) {
    pr::PositionSample s;
    s.map = "Kokiri Forest (child)", s.x = x, s.y = y, s.z = z, s.yaw = yaw, s.pitch = pitch, s.frames = 1;
    return s;
}
static double sent(const pr::PositionSample& s, const char* key) {
    const std::string j = pr::sample_json(s), k = std::string("\"") + key + "\":";
    return std::strtod(j.c_str() + j.find(k) + k.size(), nullptr);
}
static double nearest_100(double v) { return std::round(v / 100) * 100; }

static std::map<std::string, pr::MapTotals> every_count_set(const std::vector<std::string>& names) {
    std::map<std::string, pr::MapTotals> full;
    for (size_t k = 0; k < names.size(); k++) {
        auto& t = full[names[k]];
        t.fresh = k % 2, t.seconds = 52.517 + (double)k;
        for (auto& v : t.frame) v = 123456;
        for (auto& v : t.gpu) v = 123456;
        for (auto& v : t.hitch) v = 12345;
        for (auto& v : t.event) v = 1234;
        for (auto& v : t.part) v = 123456.789;
        t.frame_sum = t.gpu_sum = 987654.321, t.pacing_misses = t.left_out = 123456;
        t.movie_shown = t.movie_dropped = t.movie_late = t.movie_fallbacks = 12345, t.movie_decode_ms = 12345.678;
    }
    return full;
}

static void size_cases() {
    pr::Machine mc;
    mc.version = "v1-189-g0123abc (source 99)", mc.release = true, mc.os = "Windows 11", mc.kernel = "10.0.26100";
    mc.gpu = "NVIDIA GeForce RTX 4070", mc.driver = "621.10", mc.cpu = "13th Gen Intel(R) Core(TM) i7-13700F";
    mc.upscaler = "DLSS", mc.preset = "Balanced", mc.vram_gb = 12, mc.ram_gb = 32, mc.fps_cap = 60;
    const pr::Memory mem{5.25, 15.5, 7.75};
    struct Case {
        const char* file;
        int bytes;   // (a name's bytes a character: 0 the ASCII dungeon names, -1 the one usual map)
        int maps, samples;
        bool widest;
    };
    const Case cases[] = {{"ascii16", 0, 16, pr::kPeriodMax, false}, {"two-byte16", 2, 16, pr::kPeriodMax, false},
                          {"three-byte16", 3, 16, pr::kPeriodMax, false}, {"four-byte16", 4, 16, pr::kPeriodMax, false},
                          {"long-names16", 1, 16, pr::kPeriodMax, false}, {"widest-numbers16", 0, 16, pr::kPeriodMax, true},
                          {"one-map-five-minutes", -1, 1, pr::kPeriodDefault, false}, {"one-map-longest", -1, 1, pr::kPeriodMax, false}};
    for (const Case& cs : cases) {
        std::vector<std::string> names;
        for (int k = 0; k < cs.maps; k++) {
            char b[160];
            std::string n;
            if (cs.bytes == -1) n = "Kokiri Forest (child)";
            else if (cs.bytes == 0) snprintf(b, sizeof b, "Dungeon_%02d_LowerFloor_BossRoom_Main (adult) X", k), n = b;
            else {
                snprintf(b, sizeof b, "%02d", k), n = b;
                const char* one[] = {"", "M", "\xc3\xa9", "\xe4\xb8\xad", "\xf0\x9f\x98\x80"};   // (1 to 4 bytes a character)
                while (n.size() + strlen(one[cs.bytes]) <= 120) n += one[cs.bytes];
            }
            names.push_back(n);
        }
        const auto maps = every_count_set(names);
        std::vector<pr::PositionSample> samples;
        for (int i = 0; i < cs.samples; i++) {
            pr::PositionSample s = {names[(size_t)i % names.size()], -12345.678 + i * 7.123, 1234.567, 9876.543 - i, -3.14159 + i * 0.007,
                                    -1.23456 + i * 0.002, 61, 60, 3, 1016.667, 823.456};
            if (cs.widest)
                s.x = -999999.5 + i, s.y = s.z = -999999.5, s.frames = s.gpu_frames = s.hitches = 99999, s.frame_ms = s.gpu_ms = 99999999.999;
            samples.push_back(s);
        }
        CHECK_MESSAGE(pr::sent_size(pr::summary_json(mc, false, 840.25, names[0], &mem, maps, samples)) <= pr::kMaxBody, cs.file);
    }
}

struct Relay {
    double x, y, z, yaw, pitch;
    bool takes() const {
        const double pi = 3.14159265358979323846;
        return std::isfinite(x) && std::isfinite(y) && std::isfinite(z) && std::isfinite(yaw) && std::isfinite(pitch) && std::fabs(x) <= 1e9 &&
               std::fabs(y) <= 1e9 && std::fabs(z) <= 1e9 && std::fabs(yaw) <= pi && std::fabs(pitch) <= pi / 2;
    }
    std::array<double, 3> cell() const { return {nearest_100(x) + 0.0, nearest_100(y) + 0.0, nearest_100(z) + 0.0}; }
    std::array<double, 2> view() const {
        const double pi = 3.14159265358979323846, w = std::fmod(yaw * 180 / pi + 180, 360);
        return {std::floor(w / 45) * 45 - 180, std::floor((pitch * 180 / pi + 90) / 30) * 30 - 90};
    }
};
static void relay_pairs() {
    const double pi = 3.14159265358979323846;
    uint32_t seed = 12345;
    const auto random = [&seed](double low, double high) {
        seed = seed * 1664525u + 1013904223u;
        return low + (high - low) * ((seed >> 8) / 16777216.0);
    };
    std::vector<pr::PositionSample> all;
    for (int k = -80; k <= 80; k++)   // (every multiple of 25: the cells' middles, their edges and their ties)
        all.push_back(at((float)(k * 25.0), (float)(-k * 25.0 + 12.5), (float)(k * 25.0 - 12.5)));
    for (int i = 0; i < 20000; i++)
        all.push_back(at((float)random(-3000, 3000), (float)random(-3000, 3000), (float)random(-3000, 3000), (float)random(-pi, pi),
                         (float)random(-pi / 2, pi / 2)));
    for (int k = -32; k <= 32; k++)   // (every edge of the yaw bins and the pitch bins, and the floats beside each)
        for (int j = -1; j <= 1; j++) {
            const double yaw = k * pi / 32 + j * 1e-6, pitch = k * pi / 64 + j * 1e-6;
            all.push_back(at(0, 0, 0, std::clamp(yaw, -pi, pi), std::clamp(pitch, -pi / 2, pi / 2)));
        }
    for (const double yaw : {-pi, pi, (double)std::nextafterf((float)pi, 0.0f), -(double)std::nextafterf((float)pi, 0.0f)})
        all.push_back(at(0, 0, 0, yaw, 0));
    for (const double pitch : {-pi / 2, pi / 2, (double)std::nextafterf((float)(pi / 2), 0.0f)})
        all.push_back(at(0, 0, 0, 0, pitch));
    bool origin = false;
    int straight_up = 0;
    for (const auto& s : all) {
        const Relay exact{s.x, s.y, s.z, s.yaw, s.pitch}, got{sent(s, "x"), sent(s, "y"), sent(s, "z"), sent(s, "yaw"), sent(s, "pitch")};
        REQUIRE(exact.takes());
        CHECK(got.takes());   // (one sample out of range and the relay refuses the whole summary)
        CHECK(got.cell() == exact.cell());
        auto want = exact.view();
        if (s.pitch >= pi / 2) want[1] = 60, straight_up++;   // (the relay's 90-degree bin is straight up alone: the game's top bin)
        CHECK(got.view() == want);
        origin |= got.cell() == std::array<double, 3>{0, 0, 0};
    }
    CHECK((straight_up >= 1 && origin));
}

TEST_CASE("the relay takes every sample, filed where the exact place and view are") { relay_pairs(); }
TEST_CASE("the biggest summaries fit the sender's limit") { size_cases(); }

TEST_CASE("the summary: buckets, hitches, pacing, the JSON, a frame's cost") {

    CHECK_MESSAGE((pr::kFrameBucketCount == 13 && pr::kGpuBucketCount == 11 && pr::kFineBucketCount == 19), "counts");
    CHECK_MESSAGE((pr::json_text("ab\xc3\xa9", 3) == "\"ab\"" && pr::json_text("ab\xc3\xa9", 4) == "\"ab\xc3\xa9\""), "a cut never splits a character");
    CHECK_MESSAGE((pr::bucket_of(16.6, pr::kFrameBuckets) == 4), "a 60 fps frame");
    CHECK_MESSAGE((pr::bucket_of(16.7, pr::kFrameBuckets) == 4), "on the bound");
    CHECK_MESSAGE((pr::bucket_of(5000, pr::kFrameBuckets) == pr::kFrameBucketCount - 1), "past every bound");

    CHECK_MESSAGE((pr::summary_period(nullptr) == 300 && pr::summary_period("") == 300), "unset: 5 minutes");
    CHECK_MESSAGE((pr::summary_period("600") == 600), "10 minutes");
    CHECK_MESSAGE((pr::summary_period("10") == 60 && pr::summary_period("-5") == 60), "at least a minute");
    CHECK_MESSAGE((pr::summary_period("900") == 840 && pr::summary_period("99999999999") == 840), "at most 14 minutes");
    CHECK_MESSAGE((pr::summary_period("soon") == 300 && pr::summary_period("600s") == 300), "not a number: the default");

    CHECK_MESSAGE((pr::is_hitch(40, 16.7)), "60 fps, 40 ms");
    CHECK_MESSAGE((!pr::is_hitch(30, 16.7)), "60 fps, 30 ms");
    CHECK_MESSAGE((!pr::is_hitch(12, 4.17)), "240 fps, 12 ms is no stutter");
    CHECK_MESSAGE((pr::is_hitch(70, 33.3)), "30 fps, 70 ms");
    {   // (a 60 cap the GPU holds at 20 fps: its 50 ms frames are slow, not hitches; a 120 ms one among them is)
        pr::MapTotals m;
        for (int i = 0; i < 50; i++) pr::add_frame(m, frame(50, 10, 35, 3, 2), pr::Waits{}, 16.7, 50, 50);
        int64_t hitches = 0;
        for (int64_t h : m.hitch) hitches += h;
        CHECK_MESSAGE((hitches == 0), "held at 20 fps under a 60 cap: no hitch");
        pr::add_frame(m, frame(120, 10, 100, 3, 2), pr::Waits{}, 16.7, 50, 50);
        for (int64_t h : m.hitch) hitches += h;
        CHECK_MESSAGE((hitches == 1), "a 120 ms frame among them: one");
    }

    {
        pr::Waits w;
        w.pipeline = 30;
        CHECK_MESSAGE((pr::cause_of(frame(50, 10, 35, 2, 3), w) == pr::kPipelineWait), "pipelines");
        CHECK_MESSAGE((pr::cause_of(frame(50, 5, 5, 38, 2), pr::Waits{}) == pr::kGpuBound), "the GPU");
        CHECK_MESSAGE((pr::cause_of(frame(50, 40, 5, 3, 2), pr::Waits{}) == pr::kGameCpu), "the game");
        w = {};
        w.upload = 20;
        CHECK_MESSAGE((pr::cause_of(frame(60, 10, 25, 10, 5), w) == pr::kTextureUpload), "uploads");
        CHECK_MESSAGE((pr::cause_of(frame(100, 20, 20, 20, 20), pr::Waits{}) == pr::kOther), "nothing stands out");
        CHECK_MESSAGE((!std::strcmp(pr::cause_name(pr::kGpuBound), "gpu_bound") && !std::strcmp(pr::cause_name(pr::kPacing), "pace") &&
                           !std::strcmp(pr::event_name(pr::kDeviceLost), "device_lost")), "names");
    }

    CHECK_MESSAGE((!pr::is_pacing_miss(16.9, 16.5, 16.7)), "even");
    CHECK_MESSAGE((pr::is_pacing_miss(22, 16.5, 16.7)), "uneven");
    CHECK_MESSAGE((!pr::is_pacing_miss(22, 0, 16.7)), "first");

    {
        std::map<std::string, pr::MapTotals> maps;
        auto& m = maps["Kokiri Forest (child)"];
        double last = 0;
        for (int i = 0; i < 100; i++) pr::add_frame(m, frame(16.6f, 10, 4, 2, 0.6f), pr::Waits{}, 16.7, last), last = 16.6;
        pr::Waits w;
        w.pipeline = 40;
        CHECK_MESSAGE((pr::add_frame(m, frame(60, 10, 45, 3, 2), w, 16.7, last)), "add_frame says a hitch");
        {
            pr::MapTotals other;
            CHECK_MESSAGE((!pr::add_frame(other, frame(16.6f, 10, 4, 2, 0.6f), pr::Waits{}, 16.7, 16.6)), "nor an ordinary frame");
        }
        CHECK_MESSAGE((m.frame[4] == 100 && m.frame[9] == 1), "frames");
        CHECK_MESSAGE((m.seconds > 1.71 && m.seconds < 1.73), "seconds");
        CHECK_MESSAGE((m.hitch[pr::kPipelineWait] == 1 && m.pacing_misses == 0), "the hitch");
        CHECK_MESSAGE((!maps["Hyrule Field (adult)"].any()), "an empty map is left out");
        pr::Machine mc;
        mc.version = "2.4.1 (source 1234abcd)", mc.os = "Arch Linux", mc.kernel = "6.12.3-arch1-1", mc.gpu = "AMD \"Radeon\" RX 7800 XT";
        mc.driver = "radv Mesa 25.2.4", mc.cpu = "AMD Ryzen 7 7800X3D", mc.upscaler = "FSR 3.1", mc.preset = "High";
        mc.vram_gb = 16, mc.ram_gb = 32, mc.fps_cap = 60;
        pr::Memory mem{5.25, 15.5, 7.75};
        std::vector<pr::PositionSample> samples(1);
        samples[0] = {"Kokiri Forest (child)", -123.5, 4, 98.25, -1.2, 0.25, 60, 59, 2, 1000, 800};
        const std::string j = pr::summary_json(mc, true, 312.5, "Kokiri Forest (child)", &mem, maps, samples);
        CHECK_MESSAGE((j.rfind("{\"v\":2,", 0) == 0), "version 2");
        {   // the fine histogram is a separate field, so the relay's coarse frame_ms stays byte-for-byte for v1
            const size_t a = j.find("\"fine_ms\":["), b = j.find("]", a);
            const std::string list = j.substr(a, b - a);
            CHECK_MESSAGE((a != std::string::npos && std::count(list.begin(), list.end(), ',') == pr::kFineBucketCount - 1 &&
                                       j.find("\"frame_ms\":[") != std::string::npos), "fine histogram");
        }
        CHECK_MESSAGE((j.find("\"client\":\"Longshot\",\"version\":") != std::string::npos), "client identity before the game version");
        CHECK_MESSAGE((j.find("\"AMD \\\"Radeon\\\" RX 7800 XT\"") != std::string::npos), "quotes escaped");
        CHECK_MESSAGE((j.find("\"Kokiri Forest (child)\":{\"new\":true,") != std::string::npos), "the map");
        CHECK_MESSAGE((j.find("Hyrule Field") == std::string::npos), "not the empty one");
        CHECK_MESSAGE((j.find("\"frame_ms\":[0,0,0,0,100,0,0,0,0,1,0,0,0]") != std::string::npos), "buckets");
        CHECK_MESSAGE((j.find("\"hitches\":{\"pipeline_wait\":1,") != std::string::npos), "hitches");
        CHECK_MESSAGE((j.find("\"memory\":{\"vram_used_gb\":5.25,\"vram_allowed_gb\":15.5,\"ram_used_gb\":7.75}") != std::string::npos), "memory");
        CHECK_MESSAGE((j.find("\"session_s\":312.5,") != std::string::npos && j.find("\"fps_cap\":60,") != std::string::npos), "numbers");
        CHECK_MESSAGE((j.find("\"samples\":[{\"map\":\"Kokiri Forest (child)\",\"x\":-100,\"y\":0,\"z\":100,\"yaw\":-1.178,\"pitch\":0.262,\"frames\":60,\"frame_ms\":1000,\"gpu_frames\":59,\"gpu_ms\":800,\"hitches\":2}") != std::string::npos), "per-second position and view, as cells and bins");
        CHECK_MESSAGE((j.find("-123.5") == std::string::npos && j.find("98.25") == std::string::npos), "no exact place");
        CHECK_MESSAGE((j.back() == '}' && std::count(j.begin(), j.end(), '{') == std::count(j.begin(), j.end(), '}')), "closed");

        CHECK_MESSAGE((sent(at(40, 0, 0), "x") == 0 && sent(at(-40, 0, 0), "x") == 0 && sent(at(0, 0, 0), "x") == 0), "40 is in cell 0");
        CHECK_MESSAGE((sent(at(49.99, 0, 0), "x") == 0 && sent(at(50.01, 0, 0), "x") == 100), "49.99 is in cell 0, 50.01 in 100");
        CHECK_MESSAGE((sent(at(50, 0, 0), "x") == 100 && sent(at(-50, 0, 0), "x") == -100), "a half goes away from zero: 50 is 100, -50 is -100");
        CHECK_MESSAGE((sent(at(150, 0, 0), "x") == 200 && sent(at(-150, 0, 0), "x") == -200 &&
                                                              sent(at(149.99, 0, 0), "x") == 100), "150 is 200, -150 is -200, 149.99 is 100");
        CHECK_MESSAGE((sent(at(60, -140, 260), "x") == 100 && sent(at(60, -140, 260), "y") == -100 && sent(at(60, -140, 260), "z") == 300), "every axis");
        CHECK_MESSAGE((pr::sample_json(at(-0.4, -0.0, -49)).find("-0") == std::string::npos), "never a negative zero");
        CHECK_MESSAGE((sent(at(sent(at(-123.5, 0, 0), "x"), 0, 0), "x") == -100 && sent(at(0, 0, 0), "x") == 0), "a cell sent is its own cell");
        for (double v = -2000; v <= 2000; v += 12.5)   // (every multiple of 12.5: the cells' middles, their ties and their edges among them)
            CHECK_MESSAGE((sent(at(v, 0, 0), "x") == nearest_100(v)), "every cell sent is a multiple of 100 and the nearest");

        const double pi = 3.14159265358979323846;
        CHECK_MESSAGE((std::fabs(sent(at(0, 0, 0, 0.1), "yaw") - 0.393) < 1e-9 && std::fabs(sent(at(0, 0, 0, -0.1), "yaw") + 0.393) < 1e-9), "yaw 0 is in the bin from 0");
        CHECK_MESSAGE((std::fabs(sent(at(0, 0, 0, pi / 4 - 1e-4), "yaw") - 0.393) < 1e-9 && std::fabs(sent(at(0, 0, 0, pi / 4), "yaw") - 1.178) < 1e-9), "yaw edges");
        CHECK_MESSAGE((std::fabs(sent(at(0, 0, 0, pi), "yaw") + 2.749) < 1e-9 && std::fabs(sent(at(0, 0, 0, -pi), "yaw") + 2.749) < 1e-9), "yaw pi is the first bin: -7/8 pi");
        CHECK_MESSAGE((std::fabs(sent(at(0, 0, 0, pi - 1e-4), "yaw") - 2.749) < 1e-9), "yaw just under pi is the last bin: 7/8 pi");
        CHECK_MESSAGE((std::fabs(sent(at(0, 0, 0, 0, 0.1), "pitch") - 0.262) < 1e-9 && std::fabs(sent(at(0, 0, 0, 0, -0.1), "pitch") + 0.262) < 1e-9), "pitch 0 is in the bin from 0");
        CHECK_MESSAGE((std::fabs(sent(at(0, 0, 0, 0, pi / 2), "pitch") - 1.309) < 1e-9 &&
                                                              std::fabs(sent(at(0, 0, 0, 0, 1.2), "pitch") - 1.309) < 1e-9), "pitch up to straight up is the last bin");
        CHECK_MESSAGE((std::fabs(sent(at(0, 0, 0, 0, -pi / 2), "pitch") + 1.309) < 1e-9), "pitch straight down is the first bin");
        for (int i = 0; i <= 3600; i++) {
            const double yaw = -pi + i * (2 * pi / 3600), pitch = -pi / 2 + i * (pi / 3600);
            CHECK_MESSAGE((std::fabs(sent(at(0, 0, 0, yaw, pitch), "yaw")) <= pi), "every yaw sent is in the relay's range");
            CHECK_MESSAGE((std::fabs(sent(at(0, 0, 0, yaw, pitch), "pitch")) <= pi / 2), "every pitch sent is in the relay's range");
        }

        std::vector<pr::PositionSample> five_minutes(pr::kPeriodDefault, samples[0]);
        const std::string batch = pr::summary_json(mc, true, 312.5, "Kokiri Forest (child)", &mem, maps, five_minutes);
        const auto sample_count = [](const std::string& s) {
            size_t n = 0;
            for (size_t at = s.find("\"pitch\":"); at != std::string::npos; at = s.find("\"pitch\":", at + 1)) n++;
            return n;
        };
        CHECK_MESSAGE((sample_count(batch) == (size_t)pr::kPeriodDefault), "five minutes on one map: every sample");
        CHECK_MESSAGE((pr::sent_size(batch) <= pr::kMaxBody), "five minutes on one map fits");

        std::vector<std::string> names;
        for (int k = 0; k < pr::kMaxMaps; k++) {
            char name[96];
            snprintf(name, sizeof name, "Dungeon_%02d_LowerFloor_BossRoom_Main (adult) \xc3\xa9", k);   // ("é": escaped by the sender)
            names.push_back(name);
        }
        const auto full = every_count_set(names);
        std::vector<pr::PositionSample> longest;
        for (int i = 0; i < pr::kPeriodMax; i++)
            longest.push_back({names[i % names.size()], -12345.678 + i * 7.123, 1234.567, 9876.543 - i, -3.14159 + i * 0.007,
                               -1.23456 + i * 0.002, 61, 60, 3, 1016.667, 823.456});
        const std::string big = pr::summary_json(mc, false, 840.25, names[0], &mem, full, longest);
        CHECK_MESSAGE((pr::sent_size(big) <= pr::kMaxBody), "the biggest summary fits the sender's limit");
        bool every_map = true;
        for (const auto& n : names) every_map = every_map && big.find(pr::json_text(n) + ":{\"new\":") != std::string::npos;
        CHECK_MESSAGE((every_map), "every map's totals kept");
        const size_t kept = sample_count(big);
        CHECK_MESSAGE((kept > 100 && kept < (size_t)pr::kPeriodMax), "the samples thinned, not dropped");
        CHECK_MESSAGE((big.find("\"samples\":[{\"map\":" + pr::json_text(names[0]) +
                                                                          ",\"x\":-12300,") != std::string::npos), "an even spread, from the period's first second");
        CHECK_MESSAGE((big.find("\"x\":" + pr::json_signed_num(nearest_100(-12345.678 + 800 * 7.123)) + ",") !=
                                                     std::string::npos), "a spread over the whole period");
        CHECK_MESSAGE((big.substr(big.size() - 2) == "]}" &&
                                         std::count(big.begin(), big.end(), '{') == std::count(big.begin(), big.end(), '}')), "closed when thinned");
    }

    CHECK_MESSAGE((pr::kPhases == 13 && std::string(pr::phase_name(pr::kSubmit)) == "submit" &&
                        std::string(pr::phase_name(pr::kDesc)) == "descriptors" &&
                        std::string(pr::phase_name(pr::kSlotWait)) == "slot_wait" &&
                        std::string(pr::phase_name(pr::kPhases)).empty()), "phases");
    {
        pr::MapTotals m;
        m.seconds = 1;
        for (int p = 0; p < pr::kPhases; p++) m.phase[p] = p + 1;
        pr::Machine mc;
        mc.version = "v3.0.0";
        mc.present_mode = "mailbox", mc.vsync = "off", mc.framegen = "on";
        const std::string j = pr::summary_json(mc, false, 1, "Kokiri Forest (child)", nullptr, {{"Kokiri Forest (child)", m}});
        CHECK_MESSAGE((j.find("\"phases_ms\":{\"submit\":1,\"present\":2,\"draw\":3,\"descriptors\":4,") != std::string::npos &&
                               j.find("\"slot_wait\":13}") != std::string::npos), "phases_ms");
        CHECK_MESSAGE((j.find("\"fps_cap\":0,\"present_mode\":\"mailbox\",\"vsync\":\"off\",\"framegen\":\"on\"") !=
                                    std::string::npos), "present labels");
        CHECK_MESSAGE((j.find("\"shown_ms\":{\"sum\":0,\"count\":0}") != std::string::npos), "presentation clock");
        CHECK_MESSAGE((j.find("\"waits_ms\":{\"shader_translate\":") != std::string::npos &&
                                    j.find("\"readback\":") != std::string::npos), "renderer waits");
        CHECK_MESSAGE((j.find("\"causes\":{\"main_cpu_ms\":") != std::string::npos &&
                                      j.find("\"pipe_waits\":") != std::string::npos &&
                                      j.find("\"textures_gone\":") != std::string::npos), "per-cause detail");
    }

    CHECK_MESSAGE((pr::kernel_of("Arch Linux (Linux 6.12.3-arch1-1), KDE (wayland)") == "6.12.3-arch1-1"), "linux");
    CHECK_MESSAGE((pr::kernel_of("Windows 11 (build 26100)") == "10.0.26100"), "windows");
    CHECK_MESSAGE((pr::kernel_of("Linux").empty()), "unknown");

    {
        std::string url;
        const std::string stamp = "version=nightly-419-257c5491\nsource=5bd71d51\n"
                                  "crash_reports=https://data-services.magicbean.dev/telemetry/crash\n"
                                  "perf_reports=https://data-services.magicbean.dev/telemetry/perf\n";
        CHECK_MESSAGE((pr::stamp_address(stamp, "perf_reports", url) &&
                                  url == "https://data-services.magicbean.dev/telemetry/perf"), "perf address");
        CHECK_MESSAGE((pr::stamp_address(stamp, "crash_reports", url) &&
                                   url == "https://data-services.magicbean.dev/telemetry/crash"), "crash address");
        CHECK_MESSAGE((!pr::stamp_address(stamp, "build_reports", url)), "no key");
        CHECK_MESSAGE((!pr::stamp_address("perf_reports=http://local/telemetry/perf\n", "perf_reports", url)), "http refused");
        CHECK_MESSAGE((!pr::stamp_address("perf_reports=https://x/y more\n", "perf_reports", url)), "space refused");
        CHECK_MESSAGE((!pr::stamp_address("perf_reports=\n", "perf_reports", url)), "empty refused");
    }

    CHECK_MESSAGE((pr::is_release_version("v3.0.0") && pr::is_release_version("v3.0.0-rc.7")), "stable");
    CHECK_MESSAGE((pr::is_release_version("nightly-419-257c5491")), "nightly");
    CHECK_MESSAGE((!pr::is_release_version("v3.0.0-rc.7-2") && !pr::is_release_version("nightly-419-257c549") &&
                               !pr::is_release_version("")), "not a release");
    CHECK_MESSAGE((pr::is_release("v3.0.0", "5bd71d51", "5bd71d51")), "release");
    CHECK_MESSAGE((!pr::is_release("v3.0.0", "5bd71d51", "other")), "source mismatch");
    CHECK_MESSAGE((!pr::is_release("v3.0.0", "", "")), "no source");

    CHECK_MESSAGE((pr::http_status("HTTP/1.1 200 OK\r\nContent-Length: 15\r\n\r\n") == 200), "status");
    CHECK_MESSAGE((pr::http_status("HTTP/1.1 301 Moved\r\nHTTP/1.1 429 Too Many\r\n\r\n") == 429), "last status");
    CHECK_MESSAGE((pr::http_status("") == 0), "no status");
    CHECK_MESSAGE((pr::send_result(200) == pr::SendResult::Sent && pr::drop_after(pr::send_result(200))), "sent");
    CHECK_MESSAGE((pr::send_result(400) == pr::SendResult::Refused && pr::drop_after(pr::send_result(413))), "refused");
    CHECK_MESSAGE((pr::send_result(404) == pr::SendResult::Busy && pr::send_result(429) == pr::SendResult::Busy &&
                     pr::send_result(503) == pr::SendResult::Busy && pr::send_result(301) == pr::SendResult::Busy), "busy");
    CHECK_MESSAGE((!pr::drop_after(pr::send_result(0)) && !pr::drop_after(pr::send_result(404))), "kept");

    {
        pr::MapTotals m;
        const auto f = frame(16.6f, 10, 4, 2, 0.6f);
        const auto t0 = std::chrono::steady_clock::now();
        const int n = 1000000;
        for (int i = 0; i < n; i++) pr::add_frame(m, f, pr::Waits{}, 16.7, 16.5);
        const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count() / n;
        CHECK_MESSAGE((ns < 200 && m.frame[4] == n), "cheap");   // (a frame well under a microsecond to add)
    }
}

TEST_CASE("the wiring: on with the tick, a frame at each present, the events where they happen") {
    const std::string cpp = read_repo_file("gpu/vk/perf_report.cpp"), header = read_repo_file("gpu/vk/perf_report.h");
    for (const char* f : {"perf_curl.cpp", "perf_curl.h", "perf_os.h", "perf_os_posix.cpp", "perf_os_win.cpp"})
        CHECK_MESSAGE(!std::filesystem::exists(repo_path(std::string("gpu/vk/") + f)), f);   // (the builder posts the summaries)
    CHECK(src_has(src_block(read_repo_file("gpu/vk/vk_main.cpp"), "void mkwvk_close_asked(void) {"), "perf_report_final(-1)"));
    CHECK(src_has(src_block(cpp, "void summarize("), "if (!ticked(folder))"));   // (unticked while the game runs: it stops)
    CHECK(src_has(src_block(cpp, "void summarize("), "if (now) finish_sample();"));   // (a summary mid-second keeps sampling)
    CHECK(src_has(src_block(cpp, "void perf_frame("), "if (!current || since_map >= kMapEvery) {"));
    std::smatch m;   // (the game fits its summaries to the sender's MAX_BODY: a bigger one is refused and deleted)
    const std::string sender = read_repo_file("builder/crates/build-driver/src/perf.rs");
    REQUIRE(std::regex_search(sender, m, std::regex(R"(pub const MAX_BODY: usize = (\d+) \* (\d+);)")));
    CHECK(std::stoul(m[1]) * std::stoul(m[2]) == pr::kMaxBody);
    const std::string travel = read_repo_file("game/crates/game-core/src/travel.rs");   // (the pose and the place: game-core)
    const std::string pose = src_block(travel, "    pub fn perf_pose(&mut self, actor: u64) {");
    CHECK(src_at(pose, "if now - self.pose_last < PERF_POSE_EVERY_NS {") < src_at(pose, "crate::debug::gameplay_view"));
    for (const char* want : {"crate::debug::is_gameplay_view(view)", "(!event_playing())", "read_pos(actor)"}) CHECK_MESSAGE(src_has(pose, want), want);
    CHECK(src_has(src_block(travel, "fn read_pos("), "v.is_finite() && v.abs() <= 1e6"));
    CHECK(src_has(src_block(travel, "pub fn perf_place() -> PerfPlace {"), "now - when < PERF_POSE_STALE_NS"));
    CHECK(src_has(src_block(travel, "if !loaded && !self.logged.is_empty() {"), "p.pose = None;"));   // (back at the title: no pose)
}
