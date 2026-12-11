// The CPU level the kernels are compiled for: read by build.rs (its `-march`) and by src/tests.rs.

/// The variable that names the kernels' level when the game's Rust names none (no `-Ctarget-cpu`): a release's game
/// Rust (scripts/longshot_builder.py game-rust: x86-64-v3) and a build from source's (longshot-builder from_source's
/// `cloth_cpu`: `RX_MARCH`'s level, else this PC's) are compiled at Rust's own baseline, and only the kernels take a
/// level. Cargo runs the build script again when it changes (`rerun-if-env-changed`), so the level is in the kernels'
/// fingerprint, never a fact of the PC that cargo cannot see.
pub const LEVEL_VAR: &str = "LONGSHOT_CLOTH_CPU";

/// The features of x86-64-v2 beyond the baseline, by Rust's names (`CARGO_CFG_TARGET_FEATURE`'s).
const V2: [&str; 6] = ["cmpxchg16b", "popcnt", "sse3", "sse4.1", "sse4.2", "ssse3"];
/// The features x86-64-v3 adds to x86-64-v2. `xsave` is apart: compilers emit no XSAVE.
const V3: [&str; 8] = ["avx", "avx2", "bmi1", "bmi2", "f16c", "fma", "lzcnt", "movbe"];

/// The `-march` of the kernels, from what cargo gives the build script: `rustflags` (`CARGO_ENCODED_RUSTFLAGS`, its
/// flags apart at `\x1f`), `named` ([`LEVEL_VAR`]) and `features` (`CARGO_CFG_TARGET_FEATURE`, comma-separated). The
/// Rust's `-Ctarget-cpu` when it has one (the last; a `-Ctarget-cpu=` with no value names none): a checkout's build,
/// whose Rust is at the C's level (build-compile's `cc_env`); else `named`'s level (a blank one names none); else the
/// highest level whose features the target Rust is built with all of (x86-64-v3, x86-64-v2, x86-64): never above that
/// Rust, and read from the target's configuration alone, which cargo keys the build on (no probe of the PC compiling).
pub fn level(rustflags: &str, named: Option<&str>, features: &str) -> String {
    let mut words = rustflags.split('\x1f');
    let mut cpu = None;
    while let Some(w) = words.next() {
        if let Some(v) = w.strip_prefix("-Ctarget-cpu=") {
            if !v.is_empty() {
                cpu = Some(v.to_string());
            }
        } else if w == "-C"
            && let Some(v) = words.next().and_then(|n| n.strip_prefix("target-cpu="))
            && !v.is_empty()
        {
            cpu = Some(v.to_string());
        }
    }
    if let Some(cpu) = cpu {
        return cpu;
    }
    if let Some(named) = named.map(str::trim).filter(|n| !n.is_empty()) {
        return named.to_string();
    }
    let has = |set: &[&str]| set.iter().all(|f| features.split(',').any(|g| g == *f));
    if !has(&V2) {
        "x86-64"
    } else if !has(&V3) {
        "x86-64-v2"
    } else {
        "x86-64-v3"
    }
    .to_string()
}
