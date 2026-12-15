//! The Windows game builds the Vulkan back end only, as the Linux one does: no WebGPU renderer (gpu/render's), no
//! wgpu-native. The build compiles nothing of gpu/render and names no wgpu-native, tools.lock has none, host/rx_backend.c
//! starts the Vulkan back end without RX_BACKEND, and every renderer function the host names is defined by the stand-ins
//! (host/rx_nowgpu.c, Linux's host/posix/linux_stubs.c): the link.
use regex::Regex;
use repo_checks::{read, root, walk};
use std::collections::BTreeSet;

/// The C functions a file defines (a name, its parameters, then its body).
fn defined(source: &str) -> BTreeSet<String> {
    Regex::new(r"(?m)^[A-Za-z_][\w \*]*?\b(\w+)\([^;{]*\)\s*\{")
        .unwrap()
        .captures_iter(source)
        .map(|m| m[1].to_owned())
        .collect()
}

fn function<'a>(text: &'a str, head: &str) -> &'a str {
    let start = text.find(head).unwrap_or_else(|| panic!("no {head:?}"));
    let body = &text[start..];
    &body[..body.find("\n}\n").expect("the function's end")]
}

#[test]
fn no_webgpu_renderer_and_no_wgpu_native() {
    // (the builder: build-compile and build-driver name no wgpu-native and compile nothing of gpu/render; the Linux host
    // and the macOS ones leave rx_nowgpu.c out for linux_stubs.c, the Windows one compiles it)
    let mut build = String::new();
    for krate in ["build-compile", "build-driver"] {
        for p in walk(&format!("builder/crates/{krate}/src"), &[".rs"], &[]) {
            build += &read(&p);
            build.push('\n');
        }
    }
    assert!(
        !Regex::new(r"(?i)wgpu[_-]native|webgpu").unwrap().is_match(&build),
        "the builder still names WGPU_NATIVE, wgpu-native or WebGPU"
    );
    assert!(!build.contains("gpu/render") && !build.contains("join(\"render\")"), "the builder compiles gpu/render");
    let plan = read("builder/crates/build-compile/src/plan.rs");
    assert!(
        plan.contains(r#"&& !((linux || macos) && matches!(f, "display.c" | "mf_av1.c" | "rx_nowgpu.c"))"#)
            && plan.contains("\"linux_stubs.c\""),
        "the builder leaves host/rx_nowgpu.c out of the Windows build, or compiles it on Linux or macOS"
    );
    let sources: Vec<String> = std::fs::read_dir(root().join("gpu/render"))
        .map(|d| {
            d.flatten()
                .map(|e| e.file_name().to_string_lossy().into_owned())
                .filter(|n| n.ends_with(".c") || n.ends_with(".cpp"))
                .collect()
        })
        .unwrap_or_default();
    assert!(sources.is_empty(), "gpu/render still has sources: {sources:?}");
    for header in ["rx.h", "rx_nvn.h", "nvn_api.h"] {
        // (host/display.c, host/nvn_native.c, gpu/vk/vk_api.h include them)
        assert!(
            root().join("gpu/render").join(header).is_file(),
            "gpu/render/{header} is gone: the host or the Vulkan back end includes it"
        );
    }
    assert!(
        !Regex::new(r"(?m)^tool wgpu-native ").unwrap().is_match(&read("tools.lock")),
        "tools.lock still has wgpu-native"
    );
}

#[test]
fn the_vulkan_back_end_starts_first() {
    let backend = read("host/rx_backend.c");
    let start = function(&backend, "int rx_start(void *hwnd) {");
    assert!(!backend.contains("getenv(\"RX_BACKEND\")"), "host/rx_backend.c still reads RX_BACKEND");
    let (load, wgr) = (
        start.find("load_vulkan(dll)").expect("load_vulkan(dll)"),
        start.find("wgr_start(hwnd)").expect("wgr_start(hwnd)"),
    );
    assert!(
        load < wgr && !start.contains("if (!b"),
        "rx_start does not start the Vulkan back end first, unconditionally"
    );
    let load = function(&backend, "static const MkwVkRenderer *load_vulkan(const char *dll) {");
    assert!(
        !load.contains("WebGPU") && !load.contains("RX_BACKEND"),
        "load_vulkan still names a WebGPU renderer to fall back to"
    );
}

#[test]
fn the_stand_ins_define_what_the_host_calls() {
    // (the link: every wgr_* the host declares, and the live input's commands, defined by each platform's stand-ins)
    let backend = read("host/rx_backend.c");
    let mut wanted: BTreeSet<String> =
        Regex::new(r"(?m)^[\w \*]*?\b(wgr_\w+)\(").unwrap().captures_iter(&backend).map(|m| m[1].to_owned()).collect();
    wanted.insert("rx_collect_written".into());
    let hid = read("host/nn_hid.c");
    for n in ["rx_request_frame_dump", "rx_set_screenshot_ms", "rx_request_rdoc_capture", "rx_flash_dark_arm"] {
        if hid.contains(&format!("{n}(")) {
            wanted.insert(n.into());
        }
    }
    assert!(wanted.len() > 10, "host/rx_backend.c declares no wgr_* stand-ins (the check reads the wrong file)");
    for path in ["host/rx_nowgpu.c", "host/posix/linux_stubs.c"] {
        let have = defined(&read(path));
        let missing: Vec<&String> = wanted.difference(&have).collect();
        assert!(missing.is_empty(), "{path} does not define {missing:?}: the game does not link");
    }
}
