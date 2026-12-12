// A stage's code read and lowered at its first use (vk_shader.cpp codes_of and its readers, cut) over synthetic guest pages
// and a counting lowerer: identical bytes lowered once across serials and addresses, again when they change, nothing for
// unreadable or bad code, the slot replaced before a deferred translation reads it; RX_VK_DUMP_NATIVE too.
#include "self_run.h"
#include "source_text.h"
#include "std_all.h"
#include <array>

constexpr uint32_t kControlSize = 216;
struct Code { bool ok = false; uint64_t key = 0; uint8_t source_byte = 0; std::array<uint8_t, kControlSize> control{}; };
struct nvn_stage_data { uint64_t control, data; };
struct GuestProgram { uint64_t serial; uint32_t nstage; nvn_stage_data sd[6]; };
struct NvnState { GuestProgram prog; };
struct Program { bool failed = false; std::atomic<bool> ready{false}; };
struct { bool native_mma = false; } dev;
int guest_read(uint64_t p, void* out, uint64_t n);
struct Guest {
    std::vector<uint8_t> ctl = std::vector<uint8_t>(kControlSize);
    std::vector<uint8_t> data = std::vector<uint8_t>(128);
    bool readable = true;
    int (*gpu_read)(uint64_t p, void* out, uint64_t n) = guest_read;   // (MkwVkHost's, which read_stage_bytes takes)
} guest;
int guest_read(uint64_t p, void* out, uint64_t n) {
    const auto& bytes = (p & 1) ? guest.ctl : guest.data;
    if (!guest.readable || !p || n > bytes.size()) return 0;
    std::memcpy(out, bytes.data(), n);
    return 1;
}
auto* host = &guest;
bool control_end(const uint8_t* ctl, uint32_t* end) {
    *end = uint32_t(guest.data.size());
    return ctl[0] != 0 && *end != 0;
}
// Force different packages into the same key and lookup slot.
uint64_t code_key(const uint8_t*, const uint8_t*, uint32_t) { return 17; }
static unsigned calls;
Code fake_parse(const uint8_t* ctl, const std::vector<uint8_t>& area) {
    ++calls;
    return {ctl[1] != 255 && area.back() != 255, 17, area.back()};
}

#include "cut/live_readers.inc"

Code parse_code(const uint8_t* ctl, const std::vector<uint8_t>& area, uint64_t) {return fake_parse(ctl,area);}

#include "cut/live_codes.inc"

bool kept_codes(uint64_t, std::vector<SharedCode>&) { return false; }   // (HOS_NVN_PROG_KEEP's released programs: none here)

#include "cut/live_codes_of.inc"

std::function<void()> pending;
void jobs_push(std::function<void()> work, bool, std::atomic<bool>*, std::function<void()>) {
    pending = std::move(work);
}
int translated = -1;
void translate_into(Program&, const NvnState&, const Code* vertex, const Code*, const Code*, const uint8_t*) {
    translated = vertex->source_byte;
}
void defer_graphics(const NvnState& s, Program* raw) {
    uint8_t color_types[8]{};

#include "cut/live_stage_array.inc"

    stage_code[0] = codes_of(s).front();

#include "cut/live_job.inc"

}
#define NEED(c) do { if (!(c)) { std::fprintf(stderr,"line %d: %s (lowerings %u)\n",__LINE__,#c,calls); return 1; } } while(0)
static int fixture_main(int argc, char** argv) {
    (void)argv;
    guest.ctl[0]=1;
    auto draw=[](uint64_t serial) {
        NvnState s{}; s.prog={serial,1,{{serial*2+1,serial*2+2}}};
        return codes_of(s).size();
    };
    if (argc==2) {
        NEED(draw(1)==1 && draw(2)==1 && calls==2);
        return 0;
    }
    NEED(draw(1)==1 && calls==1);
    NEED(draw(2)==1 && calls==1); // new serial and different GPU addresses, identical bytes
    codes.erase(1);
    NEED(draw(3)==1 && calls==1); // second serial still owns the lowered stage
    guest.data.back()=1;
    NEED(draw(4)==1 && calls==2);
    guest.ctl.back()=2;
    NEED(draw(5)==1 && calls==3);
    dev.native_mma=true;
    NEED(draw(6)==1 && calls==4);
    guest.readable=false;
    NEED(draw(7)==0 && calls==4);
    guest.readable=true;
    NEED(draw(7)==1 && calls==4);
    guest.data.back()=255;
    NEED(draw(8)==0 && draw(8)==0 && calls==6);
    guest.data.back()=7;
    NEED(draw(8)==1 && calls==7);
    codes.clear();
    NEED(draw(9)==1 && calls==8); // all owners released
    guest.data.resize(128*1024);
    NEED(draw(10)==1 && draw(11)==1 && calls==10);
    guest.data.resize(128);
    guest.data.back()=42;
    NvnState first{}; first.prog={12,1,{{25,26}}};
    Program result;
    defer_graphics(first, &result);
    codes.erase(12);
    guest.data.back()=99;
    NEED(draw(13)==1 && translated==-1); // replace the colliding slot before translation
    pending();
    NEED(translated==42);
    pending = {};
    return 0;
}

static int run_case(const char* name) {
    char exe[] = "x";
    std::string n = name;
    char* argv[] = {exe, n.data(), nullptr};
    return fixture_main(n == "-" ? 1 : 2, argv);
}

TEST_CASE("a stage lowered once per its bytes, with and without the native dump") {
    ScopedEnv c_RX_VK_DUMP_NATIVE("RX_VK_DUMP_NATIVE", nullptr);
    struct Case { const char* name; std::vector<std::pair<const char*, const char*>> env; };
    const Case cases[] = {
        {"-", {}},
        {"native-dump", {{"RX_VK_DUMP_NATIVE", "11"}}},
    };
    for (const Case& c : cases) {
        CAPTURE(c.name);
        std::vector<std::unique_ptr<ScopedEnv>> env;
        for (auto& [k, v] : c.env) {
            CAPTURE(k);
            env.push_back(std::make_unique<ScopedEnv>(k, v));
        }
        const SelfRun r = run_self(c.name);
        CHECK_MESSAGE(r.status == 0, r.out);
    }
}

LS_SELF_MAIN(run_case)
