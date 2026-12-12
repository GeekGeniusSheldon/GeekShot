// DLSS 5 (NR)'s activation policy (dlss_nr_support.h), whatever the GPU and driver: what blocks it, in which order, its
// recovery, and what each issue tells the player.
#include "check.h"
#include "gpu/vk/dlss_nr_support.h"
#include <cstring>
using namespace mkwvk::dlss_nr;
static bool says(Issue i, const char* text) { return std::strstr(message(i), text) != nullptr; }

TEST_CASE("NR's prerequisites, in order, and recovery") {
    Requirements r;
    CHECK(prerequisite(r) == Issue::none);
    r.upscaler = false;
    CHECK(prerequisite(r) == Issue::needs_upscaler);   // (a saved NR=On cannot bypass the upstream dependency)
    r.runtime = false;
    CHECK(prerequisite(r) == Issue::missing_runtime);
    r.nvidia = false;
    CHECK(prerequisite(r) == Issue::unsupported_gpu);
    r.built = false;
    CHECK(prerequisite(r) == Issue::not_built);
    for (Issue up : {Issue::needs_driver, Issue::disabled, Issue::missing_dlss_runtime}) {
        r = {};
        r.upstream = up;
        CHECK(prerequisite(r) == up);
    }
    r = {};
    r.runtime = false;
    CHECK(prerequisite(r) != Issue::none);
    r.runtime = true;
    CHECK(prerequisite(r) == Issue::none);   // (no stale error kept)
}

TEST_CASE("the driver's answer, on Windows and Linux") {
    // (RTX and a working SR path, still rejected when the driver does not offer NR)
    CHECK(capability(true, false, true, false) == Issue::unsupported_gpu);
    CHECK(capability(true, false, false, true) == Issue::needs_driver);
    CHECK(capability(false, false, false, false) == Issue::unavailable);
    CHECK(capability(true, false, false, false) == Issue::unavailable);
    CHECK(capability(true, true, false, false) == Issue::none);
    CHECK((linux_gate(false) == Issue::linux_opt_in && blocking(linux_gate(false))));
    CHECK(linux_gate(true) == Issue::none);
    CHECK(linux_capability(false, false, false, false) == Issue::linux_runtime);
    CHECK(linux_capability(true, false, false, false) == Issue::linux_runtime);
    CHECK(linux_capability(true, false, false, true) == Issue::needs_driver);
    CHECK(linux_capability(true, false, true, false) == Issue::unsupported_gpu);
    CHECK(linux_capability(true, true, false, false) == Issue::none);
}

TEST_CASE("what blocks, and what each issue says") {
    CHECK(blocking(Issue::linux_runtime));
    CHECK((blocking(Issue::runtime_path) && !blocking(Issue::configuration_rejected)));
    CHECK((blocking(Issue::fp16_forwarder) && blocking(Issue::fp16_failed) && blocking(Issue::checking_files)));
    CHECK(kIssues == static_cast<int>(Issue::checking_files) + 1);
    for (int i = 1; i < kIssues; ++i) {   // (the DLSS 5 row's line lists them: settings/dlss5.cpp hn_dlss5)
        CAPTURE(i);
        CHECK(std::strlen(message(static_cast<Issue>(i))) > 30);
    }
    CHECK(std::strlen(message(Issue::none)) == 0);
    CHECK(says(Issue::linux_opt_in, "RX_VK_DLSS_NR_LINUX=1"));
    CHECK(says(Issue::linux_runtime, "cannot be used"));
    CHECK(says(Issue::checking_files, "FP16 file"));
    CHECK((says(Issue::fp16_forwarder, "longshot_nvngx.dll_nr.dll") && says(Issue::fp16_forwarder, "Build the game again")));
    CHECK((says(Issue::fp16_failed, "fp16 folder") && says(Issue::fp16_failed, "Restart")));
    CHECK((says(Issue::missing_runtime, "ngx folder") && says(Issue::missing_runtime, "Longshot/ngx")));
#ifdef _WIN32
    for (Issue i : {Issue::unavailable, Issue::unsupported_gpu})   // (NGX may answer either on an older RTX)
        CHECK((says(i, "RTX 50 only") && says(i, "fp16")));
#else
    CHECK(says(Issue::missing_dlss_runtime, "libnvidia-ngx-dlss.so"));
#endif
}
