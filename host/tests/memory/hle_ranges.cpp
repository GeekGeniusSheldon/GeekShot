// HLE functions that read or write a span the game names take only spans in guest memory (host/hos.h hos_guest_range):
// wave buffers and NVN proc names run here; the rest in their functions' text. GP() alone let a save's odd pointer walk
// a copy into the host's own memory.
#include "src_rules.h"
#include <cstring>
static uint8_t window[0x10000];
#define GP(a) ((void*)(window + (a)))
static inline void* hos_guest_range(uint64_t a, uint64_t n, uint64_t space) { return a < space && n <= space - a ? GP(a) : nullptr; }
namespace audio {
#define hos_guest_range(a, n) hos_guest_range(a, n, 0x10000ull)
typedef struct { uint64_t buffer, size; int32_t start, end; int loop; uint64_t context; } WB;
#include "cut/hle_wb_in_guest.inc"
#undef hos_guest_range
}
namespace nvn {
#define HOS_SPACE_END 0x1000ull
#define hos_guest_range(a, n) hos_guest_range(a, n, 0x1000ull)
#include "cut/hle_guest_name.inc"
#undef hos_guest_range
}

TEST_CASE("a wave buffer is taken only when its data and context lie in guest memory") {
    using audio::WB;
    const WB in[] = {{0x1000, 0x800, 0, 0, 0, 0}, {0x1000, 0x800, 0, 0, 0, 0x2000}};
    const WB out[] = {{0xF000, 0x2000, 0, 0, 0, 0}, {0x1000, ~0ull - 0x800, 0, 0, 0, 0}, {0x100000000ull, 0x10, 0, 0, 0, 0},
                      {0x1000, 0x10, 0, 0, 0, 0xFFFE}};
    for (const WB& w : in) CHECK(audio::wb_in_guest(&w));
    for (const WB& w : out) CHECK(!audio::wb_in_guest(&w));
}

TEST_CASE("a proc name is read only inside guest memory and up to its 255 characters") {
    char out[256];
    strcpy((char*)window + 0x10, "nvnDeviceInitialize");
    memset(window + 0x800, 'x', 0x800);   // (no end before the window's)
    memset(window + 0x100, 'y', 300), window[0x100 + 300] = 0;
    CHECK(std::string(nvn::guest_name(0x10, out, sizeof out)) == "nvnDeviceInitialize");
    for (uint64_t at : {0x800, 0x100, 0x5000, 0, 0xFF0}) CHECK(!*nvn::guest_name(at, out, sizeof out));
}

TEST_CASE("the other spans are checked whole") {
    const char* rules[][4] = {
        {"host/nn_os_sync.c", "HLE(_ZN2nn2os19GenerateRandomBytesEPvm)", "hos_guest_range(ARG(0), ARG(1))", "GP(ARG(0))"},
        {"host/nn_hid.c", "static void npad_states(Ctx *c)", "hos_guest_range(out, (uint64_t)count * STATE_SIZE)", "int count = (int)ARG(1);"},
        {"host/nn_hid.c", "HLE(_ZN2nn3hid22GetSixAxisSensorStatesEPNS0_18SixAxisSensorStateEiRKNS0_19SixAxisSensorHandleE)",
         "hos_guest_range(out, (uint64_t)count * 0x60)", nullptr},
        {"host/nn_applet.c", "static void socket_poll(Ctx *c)", "hos_guest_range(fds, 8 * m)", nullptr},
        {"host/nn_diag.c", "HLE(_ZN2nn4diag6detail7PutImplERKNS0_11LogMetaDataEPKcm)", "hos_guest_range(ARG(1), n)", "GP(ARG(1))"},
        {"host/nn_audio.c", "HLE(_ZN2nn5audio16AppendWaveBufferEPNS0_9VoiceTypeEPKNS0_10WaveBufferE)", "wb_in_guest(&checked)", nullptr},
        {"host/nvn_native.c", "NV(nvnDeviceGetProcAddress)", "guest_name(U64(1), name, sizeof name)", "GP(U64(1))"},
        {"host/nvn_native.c", "HLE(nvnBootstrapLoader)", "guest_name(ARG(0), name, sizeof name)", "GP(ARG(0))"}};
    for (auto& r : rules) {
        CAPTURE(r[1]);
        const std::string fn = repo_block(r[0], r[1]);
        CHECK(src_has(fn, r[2]));
        if (r[3]) CHECK(!src_has(fn, r[3]));
    }
    const std::string svc = read_repo_file("host/hos_svc.c");
    const size_t debug = src_at(svc, "case 0x27: { /* OutputDebugString(str, size) */");
    CHECK(src_has(svc.substr(debug, svc.find("return;", debug) - debug), "hos_guest_range(c->x[0], n)"));
    const std::string audio_c = read_repo_file("host/nn_audio.c");
    const size_t acquire = src_at(audio_c, "v->param = ARG(6);");   // (AcquireVoiceSlot's coefficients)
    CHECK(src_has(audio_c.substr(acquire, audio_c.find('\n', audio_c.find("v->coefs", acquire)) - acquire), "hos_guest_range(v->param, 32)"));
}
