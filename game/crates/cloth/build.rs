//! The cloth kernels (`kernels/*.cpp`, C++ written from the specs in docs/dev/reference/native-cloth/) compiled into
//! this crate, so they reach the game inside `liblongshot_rs.a` with the Rust that calls them.
//!
//! C++ that needs nothing of the C++ runtime: no exceptions, no RTTI, no standard library linked (the game is linked by
//! the C driver). No contraction of products into sums (the kernels' pragmas say so too: `-ffp-contract=fast` would
//! override them). x86-64 at a level never above the rest of the game's ([`target_cpu`]: a checkout's game Rust's
//! `-Ctarget-cpu`, the C's; else `LONGSHOT_CLOTH_CPU`, x86-64-v3 for a release and this PC's level for a build from
//! source; else the target Rust's own features, Rust's x86-64 baseline for a plain `cargo test`), whose SSE4.1, FMA and
//! AVX2 forms they take where it has them. The compiler is the one the builder hands cargo for the game's target
//! (`CXX_<target>`, `build-compile`'s `cc_env`), else cc's default.

const KERNELS: [&str; 13] = [
    "cloth_aabb",
    "cloth_anchor",
    "cloth_bend",
    "cloth_bend_link",
    "cloth_bones",
    "cloth_capsule",
    "cloth_cull",
    "cloth_link",
    "cloth_matrices",
    "cloth_skin",
    "cloth_sphere",
    "cloth_tether",
    "cloth_verlet",
];

fn main() {
    refuse_msvc();
    let mut b = cc::Build::new();
    b.cpp(true)
        .cpp_link_stdlib(None)
        .std("c++17")
        .flag("-fno-exceptions")
        .flag("-fno-rtti")
        .flag("-ffp-contract=off")
        .opt_level(2)
        .warnings(false)
        // (GCC, where it is the C++ compiler: its note on the kernels' always_inline helpers)
        .flag_if_supported("-Wno-attributes");
    // (the level the kernels are compiled for, said in the game's log by lib.rs's `callbacks`)
    let level = if std::env::var("CARGO_CFG_TARGET_ARCH").as_deref() == Ok("x86_64") {
        let cpu = target_cpu();
        b.flag(format!("-march={cpu}"));
        cpu
    } else {
        "the compiler's default".to_string()
    };
    println!("cargo:rustc-env=CLOTH_KERNELS_CPU={level}");
    if std::env::var("CARGO_CFG_TARGET_ARCH").as_deref() == Ok("x86_64") {
        for k in KERNELS {
            b.file(format!("kernels/{k}.cpp"));
        }
    } else {
        // (macOS arm64: the kernels are x86-64 code; stand-ins nothing calls, the cloth left lifted: lib.rs read_mode)
        b.file("kernels/stubs_not_x86.cpp");
    }
    // (the interfaces' sizes and offsets, which the Rust side's structs are checked against: src/ffi.rs)
    b.file("kernels/layout.cpp");
    println!("cargo:rerun-if-changed=kernels");
    b.compile("cloth_kernels");
}

mod target_cpu {
    include!("target_cpu.rs");
}

/// The kernels' CPU level, so they run on every CPU the rest of the game does ([`target_cpu::level`]): the game
/// Rust's `-Ctarget-cpu` (a checkout's build: the C's `-march`, from build-compile's `cc_env`), else
/// [`target_cpu::LEVEL_VAR`]'s (a release's x86-64-v3; a build from source's `RX_MARCH` level, else its PC's), else
/// the level of the target Rust's own features (a plain `cargo test` or `cargo build`: Rust's x86-64 baseline unless
/// its flags say more). Nothing is probed on the PC compiling: every input is one cargo keys the build on.
fn target_cpu() -> String {
    println!("cargo:rerun-if-env-changed=CARGO_ENCODED_RUSTFLAGS");
    println!("cargo:rerun-if-env-changed={}", target_cpu::LEVEL_VAR);
    let flags = std::env::var("CARGO_ENCODED_RUSTFLAGS").unwrap_or_default();
    let named = std::env::var(target_cpu::LEVEL_VAR).ok();
    let features = std::env::var("CARGO_CFG_TARGET_FEATURE").unwrap_or_default();
    target_cpu::level(&flags, named.as_deref(), &features)
}

/// No build for MSVC: the builder and the game are built for `x86_64-pc-windows-gnullvm` with llvm-mingw, on Windows too.
fn refuse_msvc() {
    if std::env::var("CARGO_CFG_TARGET_ENV").as_deref() == Ok("msvc") {
        panic!(
            "the cloth's kernels need clang or GCC, not MSVC's compiler: Longshot is built for x86_64-pc-windows-gnullvm with tools.lock's \
             llvm-mingw, which `python -I scripts/dev.py cargo -- ...` gives cargo (docs/dev/setup.md, \"Windows\")"
        );
    }
}
