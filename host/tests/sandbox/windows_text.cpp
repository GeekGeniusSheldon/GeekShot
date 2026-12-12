// The Windows sandbox in the sources (docs/dev/reference/sandbox.md#windows): the builder starts the game suspended in an
// AppContainer with no capability, in its job, its own pipes served, its own plan; the game starts nothing confined, makes
// no pipe and serves nothing; main() calls the sandbox after the settings file and before the log. The plan's rules are
// build-core's own tests.
#include "sandbox_text.h"

TEST_CASE("the builder confines the game; the game only connects") {
    const std::string sbx = read_repo_file("host/sandbox_windows.c"), rs = read_repo_file("builder/crates/build-core/src/sandbox_windows.rs");
    const std::string link = "game/crates/longshot-game/src/builder_link/";
    const std::string slots = read_repo_file(link + "slots.rs");
    const std::string client = slots + read_repo_file(link + "files.rs") + read_repo_file(link + "pads.rs") +
                               read_repo_file("game/crates/longshot-game/src/builder_link.rs");
    const std::string start = span(rs, "fn start(s: Start<'_>)", "use windows_sys::Win32::System::Threading::UpdateProcThreadAttribute;");
    src_has_all(start, {"caps.AppContainerSid = sid.0", "PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES", "CREATE_SUSPENDED",
                        "PROC_THREAD_ATTRIBUTE_HANDLE_LIST", "STARTF_USESTDHANDLES", "EXTENSION_POINT_DISABLE", "if s.no_extensions"});
    src_lacks(start, {"CapabilityCount", "Capabilities ="});
    const std::string code = no_comments(sbx + client + rs);
    src_lacks(code, {"S-1-15-3-", "WinCapability", "DeriveCapabilitySids", "JOB_OBJECT_LIMIT_BREAKAWAY_OK"});
    const std::string confined = span(rs, "    fn confined(", "    /// The connections the builder serves the game");
    src_in_order(confined, {"adopt(game.as_raw_handle())", "serving.serve(slot, server)", "ResumeThread(thread.as_raw_handle()"});
    src_in_order(confined, {"gather::plan_for(cmd, settings.as_deref())", "files.root(p, *a)", "grant(p, *a, &sid)", "sid: Some(&sid)"});
    CHECK(src_count(confined, "start(Start {") == 1);
    src_lacks(rs, {"plan_only", "LONGSHOT_SANDBOX_PLAN"});
    const std::string gather = read_repo_file("builder/crates/build-core/src/sandbox_windows/gather.rs");
    src_has_all(gather, {"plan::plan(&input)", "never: never_of(&env)", "record_dir: record", "crate::user_folder::user_of(", ", false, &mut notes)"});
    src_lacks(gather, {"CreateProcess", "Command::new"});
    src_in_order(span(read_repo_file("builder/crates/build-core/src/sandbox_windows/plan.rs"), "    pub fn add(&mut self", "    /// `dir\\leaf` added"),
                 {"norm.len() <= 3", "input.never", "input.record_dir", "self.g.push("});
    src_has_all(read_repo_file("builder/crates/build-core/src/files_windows.rs"),
                {"FILE_OPEN_REPARSE_POINT", "DUPLICATE_CLOSE_SOURCE", "fn open_parent(", "is_reparse(&next)", "opened_ok(r, &h, link_ok)"});
    src_lacks(no_comments(sbx), {"CreateProcessW"});
    src_lacks(sbx, {"start_confined", "relaunch(", "SBXW_PLAN_ENV", "sbxw_plan", "@@plan"});
    src_has_all(span(rs, "    pub fn pipe_pair()", "    /// The environment block"),
                {"FILE_FLAG_FIRST_PIPE_INSTANCE", "PIPE_REJECT_REMOTE_CLIENTS", "\"D:P(A;;GA;;;OW)\"", "GetNamedPipeClientProcessId", "SECURITY_IDENTIFICATION"});
    src_lacks(client, {"CreateNamedPipe", "ConnectNamedPipe", "CreateThread(", "ImpersonateLoggedOnUser(", "ImpersonateNamedPipeClient(",
                       "game_builder_connect", "side_request"});
    src_lacks(client + sbx, {"LONGSHOT_BROKER_PIPE", "hos_broker_win_main", "BROKER_WIN_SERVE_ENV"});
    src_has_all(confined, {"LONGSHOT_NUP_HANDLE", "code == 72"});
    src_has_all(span(confined, "// (what the builder decided, said in the game's hello", "let env = env_block(cmd, &set);"),
                {"s.needs = needs.split('|')", "s.note = note_lines(&said);"});
    src_in_order(confined, {"start_said.lock()", "start(Start {"});
    const std::string plan_h = read_repo_file("host/sandbox_win_plan.h"), main = read_repo_file("host/hos_main.c");
    std::smatch m;
    REQUIRE(std::regex_search(plan_h, m, std::regex(R"(#define SBXW_NOTE_MAX (\d+)u)")));
    CHECK(src_has(rs, "const NOTE_MAX: usize = " + m[1].str() + ";"));
    src_lacks(rs + sbx + plan_h + main, {"LONGSHOT_SANDBOX_NEEDS", "LONGSHOT_SANDBOX_NOTE", "LONGSHOT_SANDBOX_USER"});
    const std::string inner = src_block(sbx, "static void inside(void) {");
    src_has_all(inner, {"game_builder_said(\"note\"", "TerminateProcess(GetCurrentProcess(), SBXW_NEED_EXIT)"});
    src_in_order(inner, {"hos_file_hooks_install()", "game_builder_said(\"needs\"", "bnet_use_builder"});
    src_has_all(read_repo_file("host/romfs_index.c"), {"SBXW_NUP_HANDLE_ENV", "FILE_TYPE_DISK", "nup_denied:", "ERROR_ACCESS_DENIED"});
    src_has_all(span(rs, "    pub fn run(", "    /// One confined start:"),
                {"confined(cmd, started, adopt, true, block, start)", "report(cmd, code, what, &second)", "longshot_sandbox.txt"});
    src_has_all(src_block(sbx, "int hos_sandbox_start(int argc, char **argv) {"), {"SBXW_REFUSE", "return -1;", "getenv(\"HOS_SANDBOX\")"});
    src_has_all(slots, {"pub const SLOTS: usize = 2;", "PIPES_ENV", "SetHandleInformation(raw, HANDLE_FLAG_INHERIT, 0)"});
    src_lacks(slots, {"MAIN"});
    CHECK(src_has(rs, "const SLOTS: usize = 2;"));
    src_has_all(span(slots, "pub fn slot_end(slot: usize)", "#[cfg(unix)]"), {"TAKEN", "swap(true", "game_builder_reconnect("});
    src_has_all(span(rs, "    pub(crate) mod serve {", "    /// The grants added this start written to the record"),
                {"RECONNECTS_MAX", "slot != PADS", "T_FILE if slot == FILES"});
    src_has_all(span(slots, "pub struct Conn {", "impl Default for Conn"), {"out: [u8;", "back: [u8;"});
    const std::string revoke = span(rs, "    pub fn revoke_all()", "    /// A handle made inheritable");
    src_has_all(revoke, {"container_sid(false)", "r.keep(&never("});
    src_lacks(revoke, {"r.sid"});
    CHECK(src_has(client, "l.call_for(\"perf_send\""));
}

TEST_CASE("Windows' main calls the sandbox after the settings and before the log") {
    const std::string main = read_repo_file("host/hos_main.c");
    const std::string win = span(main, "int main(int argc, char **argv) {\n#else\nstatic int game_main(int argc, char **argv) {", "longshot_log.txt");
    src_in_order(win, {"hos_options_choose();", "hos_sandbox_start(argc, argv)"});
    src_in_order(win, {"user_dir_early();", "hos_sandbox_start(argc, argv)"});
    src_lacks(win, {"sandbox > 0"});
    src_lacks(main, {"hos_sandbox_exit_code", "hos_sandbox_probe"});
    src_in_order(main.substr(at(main, "hos_sandbox_start(argc, argv);\n        if (sandbox < 0)")), {"longshot_log.txt", "    game_init();"});
    src_has_all(src_block(main, "static void user_dir_early(void) {"), {"game_builder_said(\"user\", said, sizeof said)"});
    const std::string own = read_repo_file("builder/crates/build-core/src/env_own.rs"), table = read_repo_file("gpu/vk/switches.def");
    src_has_all(own, {"\"LONGSHOT_NUP_HANDLE\"", "\"LONGSHOT_BUILDER_PIPES\""});
    src_has_all(table, {"SW(LONGSHOT_NUP_HANDLE,", "SW(LONGSHOT_BUILDER_PIPES,", "GONE(LONGSHOT_SANDBOX_NEEDS,", "GONE(LONGSHOT_SANDBOX_NOTE,",
                        "GONE(LONGSHOT_SANDBOX_USER,"});
    src_lacks(table, {"SW(LONGSHOT_SANDBOX_NEEDS,", "SW(LONGSHOT_SANDBOX_NOTE,", "SW(LONGSHOT_SANDBOX_USER,"});
    src_lacks(own + table, {"LONGSHOT_BROKER_PIPE", "LONGSHOT_SANDBOX_PROBE", "LONGSHOT_SANDBOX_PLAN"});
    src_in_order(src_block(read_repo_file("host/net_engine.c"), "BNetLink *bnet_link_open(void) {"),
                 {"routed()", "bnet_link_from_handle", "engine_new("});
}
