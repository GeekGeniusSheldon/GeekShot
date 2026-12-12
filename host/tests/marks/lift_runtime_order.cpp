// The lift writes its runtime files after units.txt, rt/a64.h last of them, and takes rt/a64.h out at its start
// (builder/crates/lift/src/whole): an interrupted lift leaves the last lift's a64.h, whose module ABI (the marks' summary
// among it) the compile checks, never this lift's header over units of another ABI.
#include "source_text.h"

#include <algorithm>
#include <regex>
#include <vector>

TEST_CASE("the lift's runtime files: after units.txt, a64.h last, a64.h taken out at the start") {
    const std::string lift = read_repo_file("builder/crates/lift/src/whole/mod.rs");
    const std::string runtime_out = "out.extend(files::RUNTIME.iter().map(|(n, t)| (format!(\"rt/{n}\"), (*t).to_string())));";
    CHECK_MESSAGE(src_count(lift, runtime_out) == 1, "the lift: its runtime files written once");
    const size_t units_at = src_at(lift, "out.push((UNITS_FILE.into(), units::list_text(&all)));");
    const size_t rt_at = src_at(lift, "out.extend(files::RUNTIME.iter()");
    CHECK_MESSAGE(rt_at > units_at, "the lift: its runtime files after units.txt");
    CHECK_MESSAGE(src_at(lift, "for (name, text) in &out {", units_at) > rt_at, "the lift: its files written in the order out has them");

    const std::string files_rs = read_repo_file("builder/crates/lift/src/whole/files.rs");
    std::string runtime = files_rs.substr(src_at(files_rs, "pub const RUNTIME: &[(&str, &str)] = &["));
    runtime = runtime.substr(0, src_at(runtime, "];"));
    std::vector<std::string> names;
    const std::regex name(R"re(\("([^"]+)", include_str!)re");
    for (std::sregex_iterator i(runtime.begin(), runtime.end(), name), e; i != e; ++i) names.push_back((*i)[1]);
    REQUIRE(!names.empty());
    CHECK_MESSAGE(names.back() == "a64.h", "the lift: its runtime header written last of rt/");
    CHECK(std::count(names.begin(), names.end(), "a64.h") == 1);

    const size_t started = src_at(lift, "fsx::remove_file(&o.gen_dir.join(KEY_FILE))?;");
    CHECK_MESSAGE(src_at(lift, "fsx::remove_file(&o.gen_dir.join(\"rt\").join(\"a64.h\"))?;", started) <
                      src_at(lift, "let session = Session::new(", started),
                  "the lift: its runtime header taken out at its start");
}
