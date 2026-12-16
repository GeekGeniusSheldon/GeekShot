//! What the build says when the game's shader preparation ends badly: each exit status the game gives its own reason
//! (gpu/vk/vk_main.cpp: 3 no usable Vulkan, 4 the watchdog's stuck driver), said in the build's warning.

use super::*;
use std::sync::{Arc, Mutex};

/// A Write the test reads back: what the Reporter said.
#[derive(Clone, Default)]
struct Said(Arc<Mutex<Vec<u8>>>);

impl std::io::Write for Said {
    fn write(&mut self, b: &[u8]) -> std::io::Result<usize> {
        self.0.lock().unwrap().extend_from_slice(b);
        Ok(b.len())
    }
    fn flush(&mut self) -> std::io::Result<()> {
        Ok(())
    }
}

/// A game folder and a stand-in game that prints a line and ends with `exit`.
fn game_that_exits(name: &str, exit: i32) -> (PathBuf, PathBuf) {
    use std::os::unix::fs::PermissionsExt;
    let d = crate::scratch(name);
    let folder = d.join("game");
    std::fs::create_dir_all(&folder).unwrap();
    let exe = d.join("longshot-game");
    std::fs::write(&exe, format!("#!/bin/sh\necho 'preparing'\nexit {exit}\n")).unwrap();
    std::fs::set_permissions(&exe, std::fs::Permissions::from_mode(0o755)).unwrap();
    (exe, folder)
}

#[test]
fn each_exit_status_of_the_preparation_says_why() {
    for (exit, why) in [(3, "no usable Vulkan here"), (4, "the GPU driver stopped responding")] {
        let (exe, folder) = game_that_exits(&format!("shaders-outcome-{exit}"), exit);
        let result = supervised(
            &exe,
            &folder,
            &folder.join("cache"),
            None,
            CompileShaders::Most,
            1,
            None,
            &|_, _| {},
            &|_| {},
            &|| false,
        );
        assert_eq!(result.map_err(|e| e.why), Err(why.to_string()), "exit {exit}");
    }
}

/// How a preparation ended, for the early one's choice (Early::start): a program that could not start or load is told
/// apart from one that ran and failed, and from the ends another try can't help (no Vulkan, a stuck driver).
#[test]
fn each_end_of_the_preparation_is_told_apart() {
    for (exit, end) in [(127, End::Unstarted), (3, End::NoVulkan), (4, End::Stuck), (1, End::Failed)] {
        let (exe, folder) = game_that_exits(&format!("shaders-end-{exit}"), exit);
        let result = supervised(
            &exe,
            &folder,
            &folder.join("cache"),
            None,
            CompileShaders::Most,
            1,
            None,
            &|_, _| {},
            &|_| {},
            &|| false,
        );
        assert_eq!(result.map_err(|e| e.end), Err(end), "exit {exit}");
    }
    let (exe, folder) = game_that_exits("shaders-end-none", 0);
    let missing = exe.with_file_name("not-there");
    let result = supervised(
        &missing,
        &folder,
        &folder.join("cache"),
        None,
        CompileShaders::Most,
        1,
        None,
        &|_, _| {},
        &|_| {},
        &|| false,
    );
    assert_eq!(result.map_err(|e| e.end), Err(End::Unstarted), "no program to start");
    let stopped = supervised(
        &exe,
        &folder,
        &folder.join("cache"),
        None,
        CompileShaders::Most,
        1,
        None,
        &|_, _| {},
        &|_| {},
        &|| true,
    );
    assert_eq!(stopped.map_err(|e| e.end), Err(End::Stopped));
}

#[test]
fn the_loader_s_statuses_are_known_on_each_system() {
    assert!(could_not_load(127, false) && !could_not_load(3, false) && !could_not_load(-11, false));
    for status in [0xC000_0135u32, 0xC000_0139, 0xC000_007B] {
        assert!(could_not_load(status as i32, true), "{status:#X}");
    }
    // (an access violation, a stack overflow: the program ran)
    assert!(!could_not_load(0xC000_0005u32 as i32, true) && !could_not_load(0xC000_00FDu32 as i32, true));
    assert!(!could_not_load(127, true) && !could_not_load(3, true));
}

#[test]
fn an_early_preparation_gives_way_only_where_another_try_can_help() {
    for windows in [false, true] {
        assert!(early_gives_way(End::Unstarted, windows));
        for end in [End::Stopped, End::NoVulkan, End::Stuck] {
            assert!(!early_gives_way(end, windows), "{end:?}");
        }
    }
    assert!(!early_gives_way(End::Failed, false), "Linux: as the preparation after the build would");
    assert!(early_gives_way(End::Failed, true), "Windows: its driver never ran on a Windows PC before");
}

/// The programs an early run added to its own driver faults list, against the list it began with: the comments and
/// what was there before are none of them.
#[test]
fn an_early_run_s_new_driver_faults_are_counted() {
    let d = crate::scratch("shaders-faults-new");
    let path = d.join(crate::supervisor::FAULTS);
    let before = "# Longshot: head\n1002 800161 6eaa646d07ea4e43\n";
    assert_eq!(new_faults(&path, before), 0, "no list");
    std::fs::write(&path, before).unwrap();
    assert_eq!(new_faults(&path, before), 0);
    std::fs::write(&path, format!("{before}10de 1 5fa56485a6b07619\n# a note\n10de 1 0123456789abcdef\n")).unwrap();
    assert_eq!(new_faults(&path, before), 2);
    assert_eq!(new_faults(&path, ""), 3);
}

#[test]
fn the_build_warns_that_the_gpu_driver_stopped_responding_at_exit_status_4() {
    let (exe, folder) = game_that_exits("shaders-outcome-warn", 4);
    let said = Said::default();
    let r = Reporter::to(build_core::report::Format::Text, Box::new(said.clone()));
    assert!(!prepare(&exe, &folder, CompileShaders::Most, 1, &r));
    let text = String::from_utf8(said.0.lock().unwrap().clone()).unwrap();
    assert!(
        text.contains("The shaders were not prepared now (the GPU driver stopped responding)"),
        "the warning: {text}"
    );
}

#[test]
fn each_run_s_game_is_given_to_the_memory_gate_s_ticket() {
    let (exe, folder) = game_that_exits("shaders-outcome-pid", 0);
    let pids = Mutex::new(Vec::new());
    let ok = supervised(
        &exe,
        &folder,
        &folder.join("cache"),
        None,
        CompileShaders::Most,
        1,
        None,
        &|_, _| {},
        &|pid| pids.lock().unwrap().push(pid),
        &|| false,
    );
    assert_eq!(ok, Ok(()));
    let pids = pids.into_inner().unwrap();
    assert_eq!(pids.len(), 1, "one run, its game's pid");
    assert!(pids[0] != 0 && pids[0] != std::process::id());
}

/// The game is told the room the memory gate holds for it (an early preparation, beside the compile), and nothing
/// otherwise: gpu/vk/prepare_workers.h sizes its pools to it.
#[test]
fn the_game_is_told_the_room_the_gate_holds_for_it() {
    use std::os::unix::fs::PermissionsExt;
    let d = crate::scratch("shaders-outcome-room");
    let folder = d.join("game");
    std::fs::create_dir_all(&folder).unwrap();
    let exe = d.join("longshot-game");
    std::fs::write(&exe, format!("#!/bin/sh\necho \"room=${{{ROOM_VAR}:-none}} jobs=$LONGSHOT_JOBS\"\nexit 0\n"))
        .unwrap();
    std::fs::set_permissions(&exe, std::fs::Permissions::from_mode(0o755)).unwrap();
    for (room, want) in
        [(Some(PREPARE_MB), format!("room={PREPARE_MB} jobs=3")), (None, "room=none jobs=3".to_string())]
    {
        let lines = Mutex::new(Vec::new());
        let ok = supervised(
            &exe,
            &folder,
            &folder.join("cache"),
            None,
            CompileShaders::Most,
            3,
            room,
            &|_, l| lines.lock().unwrap().push(l.to_string()),
            &|_| {},
            &|| false,
        );
        assert_eq!(ok, Ok(()));
        let lines = lines.into_inner().unwrap();
        assert!(lines.iter().any(|l| l == &want), "{room:?}: {lines:?}");
    }
}
