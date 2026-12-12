// DLSS 5's forwarder's names agree: its file and four exports as vk_dlss.cpp loads them, the builder links it after the
// renderer (build-compile link_forwarder) and puts it beside the game (build-driver finished_files), never into
// longshot_vk.dll; its calls cannot compile to jumps; and DLSS 5's feature is made, used and let go through the back ends.
#include "check.h"
#include "source_text.h"
#include <regex>
static const std::string kName = "longshot_nvngx.dll_nr.dll";

TEST_CASE("the forwarder's name and exports agree everywhere") {
    const std::string vk = read_repo_file("gpu/vk/vk_dlss.cpp"), forwarder = read_repo_file("gpu/vk/dlss_nr_forwarder.c");
    const std::string compile_lib = read_repo_file("builder/crates/build-compile/src/lib.rs");
    const std::string plan = read_repo_file("builder/crates/build-compile/src/plan.rs");
    const std::string driver = read_repo_file("builder/crates/build-driver/src/build.rs");
    CHECK_MESSAGE(src_has(kName, "nvngx.dll"), "the forwarder's name lacks nvngx.dll: the model refuses its calls");
    CHECK(src_has(vk, "kNrForwarder = L\"" + kName + "\""));
    const std::string link = src_block(compile_lib, "fn link_forwarder(");
    CHECK(src_has(compile_lib, "pub const NR_FORWARDER: &str = \"" + kName + "\";"));
    CHECK(src_has(link, "gpu/vk/dlss_nr_forwarder.c"));
    CHECK(src_has(src_block(compile_lib, "fn link_renderer("), "link_forwarder(r, tc, l, p, cc_id)"));
    CHECK_MESSAGE(src_has(link, "!tc.windows || p.ngx.is_none()"), "linked only on Windows with the NGX SDK");
    CHECK_MESSAGE(src_has(link, "\"/Brepro\""), "linked with no time stamp in it");
    CHECK(src_has(src_block(driver, "fn finished_files("), "build_compile::NR_FORWARDER"));
    for (const char* name : {"longshot_nr_init", "longshot_nr_create", "longshot_nr_evaluate", "longshot_nr_release"}) {
        CAPTURE(name);
        CHECK(std::regex_search(forwarder, std::regex(std::string("\\bint NR_CALL ") + name + "\\(")));
        CHECK(src_has(vk, std::string("GetProcAddress(d.forwarder, \"") + name + "\")"));
    }
    CHECK_MESSAGE(src_count(forwarder, "volatile int result") == 4, "each result goes through a volatile");
    CHECK(src_has(forwarder, "disable_tail_calls"));
    CHECK_MESSAGE(src_has(plan, "sorted_files(&vk, |f| f.ends_with(\".cpp\") && f != NGX_MSVC_RT)"),
                  "build-compile's plan may take dlss_nr_forwarder.c into longshot_vk.dll");
}
