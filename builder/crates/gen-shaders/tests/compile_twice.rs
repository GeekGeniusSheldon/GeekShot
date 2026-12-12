//! The FSR 3.1 passes (from third_party/fidelityfx-sdk) and the host shaders (gpu/vk/host_shaders/*.comp) compile with
//! glslang, twice to the same bytes, each FSR module valid SPIR-V (spirv-val, where the PATH has it): nothing compiled
//! is checked in, so a pass that no longer compiles, or compiles differently from one run to the next, is caught here
//! rather than on a device. Compiled into a scratch folder (gen_shaders::check); skipped where no glslang is found, and
//! on Windows (glslang is a Linux runner package; the headers are SPIR-V, the same on every platform).
use gen_shaders::Set;
use std::path::{Path, PathBuf};

fn root() -> PathBuf {
    Path::new(env!("CARGO_MANIFEST_DIR")).join("../../..").canonicalize().unwrap()
}

fn check(set: Set) {
    if cfg!(windows) {
        eprintln!("skipped: needs glslang: checked on Linux");
        return;
    }
    let Some(glslang) = gen_shaders::any_glslang() else {
        eprintln!("skipped: no glslang on the PATH");
        return;
    };
    let spirv_val = gen_shaders::on_path("spirv-val");
    let n = gen_shaders::check(&root(), &glslang, &[set], spirv_val.as_deref())
        .unwrap_or_else(|e| panic!("{}: {e}", set.name()));
    println!("{}: {n} shaders compile, the same bytes twice", set.name());
}

#[test]
fn the_fsr3_passes_compile_twice_to_the_same_bytes() {
    check(Set::Fsr3);
}

#[test]
fn the_host_shaders_compile_twice_to_the_same_bytes() {
    check(Set::Host);
}
