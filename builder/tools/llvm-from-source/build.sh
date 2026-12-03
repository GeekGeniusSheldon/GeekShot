#!/usr/bin/env bash
# A smaller Linux compiler for longshot-builder: clang and lld (as ld.lld) from LLVM 23.1.5, the X86 target only, in
# the layout and file list of tools.lock's llvm (linux-x64) package (builder/tools/linux-x64/llvm.sh).
#
#   build-llvm-x86.sh <work folder> [stage ...]     stages, in order (default: all of them)
#       fetch sysroot instrumented train pgo bolt package
#
# Needs no root and installs nothing: x86-64 Linux with bash, curl, tar, xz, zstd, ar, unzip or python3, and the
# libstdc++ and zlib upstream's own clang needs. Every input is pinned by SHA-256 and unpacked into the work folder.
# About 30 GB of disk. JOBS (default: nproc), LTO_JOBS (default: 4) cap the parallelism; links run one at a time.
#
# Built as upstream's release is (clang/cmake/caches/Release.cmake): ThinLTO, IR PGO, BOLT (instrumentation), against
# Ubuntu 22.04's glibc 2.35 and zlib, zstd linked in, libstdc++ dynamic. The compiler that builds it is upstream's own
# 23.1.5 release. The training runs compile LLVM's own sources only: no game files.
#
# Not byte-reproducible: parallel training runs give slightly different profiles each time. So it is not one of make.sh's
# recipes and Release's Longshot tools workflow does not make it: its archive is uploaded by hand
# (docs/dev/reference/releases.md, "Bumping a tool").
set -euo pipefail

[ $# -ge 1 ] || { sed -n 2,16p "$0"; exit 2; }
mkdir -p "$1"
W=$(cd "$1" && pwd)
shift
STAGES=("$@")
[ ${#STAGES[@]} -gt 0 ] || STAGES=(fetch sysroot instrumented train pgo bolt package)
JOBS=${JOBS:-$(nproc)}
LTO_JOBS=${LTO_JOBS:-4}
PYTHON=${PYTHON:-python3}

VER=23.1.5
MAJOR=23
REVISION=392dfff97d29b59d77e5cac6d4b6ef2585fe7117   # (what upstream's clang --version names)
SRC_SHA256=fb50b1eac93ddeb3aa8dab4cfe324dff74f4a9c2bdee6160c9e36188f8d06a6e
BIN_SHA256=f72edb0b36580ece7f52e23858f00c18fad4e87395ea7ad05d7e55c39f8fc78a   # (pins.sh's LLVM_SHA256)
LICENSE_SHA256=8d85c1057d742e597985c7d4e6320b015a9139385cff4cbae06ffc0ebe89afee
CMAKE_VER=4.5.1
CMAKE_SHA256=83b71181fb62b4fe8f26067a9321448572e7a43bd04ff6c7f54a24c33698f16d
NINJA_VER=1.13.2
NINJA_SHA256=5749cbc4e668273514150a80e387a957f933c6ed3f5f11e03fb30955e2bbead6

# Ubuntu 22.04's pieces the compiler is built against (amd64): sha256 and pool path
DEBS="
cbed4dfa159019c759edae73ece1af67817e163686ad8925a26c90849ba1660a pool/main/g/glibc/libc6_2.35-0ubuntu3.18_amd64.deb
4f1ca098ff488496629324ffcd8a5ad2b4dc5763078f3a511a2918fca0119d74 pool/main/g/glibc/libc6-dev_2.35-0ubuntu3.18_amd64.deb
c0a5e8f8714df4956ad4b90d4a611ed5fb0ff5493d23469a4628c09b9740214f pool/main/l/linux/linux-libc-dev_5.15.0-204.214_amd64.deb
a79be2f6e45823dcc09e04d5e98c88ec88d07d5b8895d05b875a8ade8b345efa pool/main/libx/libxcrypt/libcrypt-dev_4.4.27-1_amd64.deb
3fa566e9f861a08736cbc5a97562d9d6e4f0c00450fbeafcb6d7583423b04a98 pool/main/libx/libxcrypt/libcrypt1_4.4.27-1_amd64.deb
35ed68622daf796ac010f63c73abd8aff851fc6d862038461b053b55dbec93a6 pool/main/g/gcc-11/libgcc-11-dev_11.4.0-1ubuntu1~22.04.3_amd64.deb
d383e642d83263147f7b4b69fb92cf1036e5246c6be3accf10b77f986684589a pool/main/g/gcc-12/libgcc-s1_12.3.0-1ubuntu1~22.04.3_amd64.deb
58e0cd2d1f758e75426eaa47a5e7228d1c86180500ed68d162bcbf7b0a1c5dd0 pool/main/g/gcc-11/libstdc++-11-dev_11.4.0-1ubuntu1~22.04.3_amd64.deb
29ef3d289b272704b75141906c8f683db0f2bdb0942061366691333bfb289bdc pool/main/g/gcc-12/libstdc++6_12.3.0-1ubuntu1~22.04.3_amd64.deb
9dc17e51a1be2d9ed63b7b84ef0e4e29c5abe6f1bc62cb03e7181483cce8a2f2 pool/main/z/zlib/zlib1g_1.2.11.dfsg-2ubuntu9.2_amd64.deb
679f94589586a433c31fa9f705a6fd2e3bfa2407542ba06227ce14f821647764 pool/main/z/zlib/zlib1g-dev_1.2.11.dfsg-2ubuntu9.2_amd64.deb
971297916405f1f184ec0ee5f18734b448a80b45813fe40ff2e00b77609689e7 pool/main/libz/libzstd/libzstd-dev_1.4.8+dfsg-3build1_amd64.deb
ae7db00ce8b093e50c994518b90203544e063b4bc574836a048bb142b950b2c9 pool/main/libz/libzstd/libzstd1_1.4.8+dfsg-3build1_amd64.deb
"

DL=$W/dl SRC=$W/src HOST=$W/upstream ROOT=$W/sysroot TOOLS=$W/tools
CMAKE=$TOOLS/cmake/bin/cmake NINJA=$TOOLS/ninja/ninja
INSTR=$W/build-instr PGO=$W/build-pgo BOLT=$W/bolt TRAIN=$W/train OUT=$W/out
PROFDATA=$W/clang.profdata
say() { echo "---- $(date '+%F %T') $*"; }

fetch_one() {   # url file sha256
    [ -f "$DL/$2" ] || { curl -fsSL --retry 5 --proto '=https,http' -o "$DL/$2.part" "$1" && mv "$DL/$2.part" "$DL/$2"; }
    echo "$3  $DL/$2" | sha256sum -c --quiet - || { echo "$2: SHA-256 differs"; exit 1; }
}

stage_fetch() {
    mkdir -p "$DL" "$TOOLS"
    local gh=https://github.com
    fetch_one "$gh/llvm/llvm-project/releases/download/llvmorg-$VER/llvm-project-$VER.src.tar.xz" llvm-src.tar.xz $SRC_SHA256
    fetch_one "$gh/llvm/llvm-project/releases/download/llvmorg-$VER/LLVM-$VER-Linux-X64.tar.xz" llvm-bin.tar.xz $BIN_SHA256
    fetch_one "$gh/Kitware/CMake/releases/download/v$CMAKE_VER/cmake-$CMAKE_VER-linux-x86_64.tar.gz" cmake.tar.gz $CMAKE_SHA256
    fetch_one "$gh/ninja-build/ninja/releases/download/v$NINJA_VER/ninja-linux.zip" ninja.zip $NINJA_SHA256

    rm -rf "$SRC" "$HOST" "$TOOLS" && mkdir -p "$SRC" "$HOST" "$TOOLS/cmake" "$TOOLS/ninja"
    tar -xJf "$DL/llvm-src.tar.xz" -C "$SRC" --strip-components=1
    tar -xzf "$DL/cmake.tar.gz" -C "$TOOLS/cmake" --strip-components=1
    "$PYTHON" -I -c 'import sys,zipfile; zipfile.ZipFile(sys.argv[1]).extract("ninja", sys.argv[2])' "$DL/ninja.zip" "$TOOLS/ninja"
    chmod +x "$NINJA"
    local p="LLVM-$VER-Linux-X64"
    tar -xJf "$DL/llvm-bin.tar.xz" -C "$HOST" --strip-components=1 \
        $p/bin/clang-$MAJOR $p/bin/lld $p/bin/llvm-bolt $p/bin/merge-fdata $p/bin/llvm-profdata $p/bin/llvm-ar \
        $p/bin/llvm-objcopy $p/bin/llvm-nm $p/lib/libbolt_rt_instr.a $p/lib/clang
    ln -sf clang-$MAJOR "$HOST/bin/clang"
    ln -sf clang-$MAJOR "$HOST/bin/clang++"
    ln -sf lld "$HOST/bin/ld.lld"
    ln -sf llvm-ar "$HOST/bin/llvm-ranlib"
}

stage_sysroot() {
    rm -rf "$ROOT" && mkdir -p "$ROOT" "$DL/deb"
    local sha path name
    while read -r sha path; do
        [ -n "$sha" ] || continue
        name=${path##*/}
        # (the archive drops superseded versions; Launchpad keeps every one)
        [ -f "$DL/deb/$name" ] ||
            curl -fsSL --retry 3 -o "$DL/deb/$name" "http://archive.ubuntu.com/ubuntu/$path" ||
            curl -fsSL --retry 5 -o "$DL/deb/$name" "https://launchpad.net/ubuntu/+archive/primary/+files/$name"
        echo "$sha  $DL/deb/$name" | sha256sum -c --quiet - || { echo "$name: SHA-256 differs"; exit 1; }
        ar p "$DL/deb/$name" data.tar.zst | tar --zstd -x -C "$ROOT"
    done <<< "$DEBS"
    # (absolute links would leave the sysroot)
    find "$ROOT" -type l | while read -r l; do
        t=$(readlink "$l")
        case $t in /*) ln -sfn "$(realpath -m --relative-to="$(dirname "$l")" "$ROOT$t")" "$l" ;; esac
    done
}

# cmake's arguments both stages share
common_args() {
    local gcc=$ROOT/usr/lib/gcc/x86_64-linux-gnu/11
    # (no path of this PC in the binaries)
    local flags="--gcc-install-dir=$gcc -ffile-prefix-map=$W=/llvm-build"
    ARGS=(
        -G Ninja -DCMAKE_MAKE_PROGRAM="$NINJA" -S "$SRC/llvm"
        -DCMAKE_BUILD_TYPE=Release
        -DCMAKE_C_COMPILER="$HOST/bin/clang" -DCMAKE_CXX_COMPILER="$HOST/bin/clang++"
        -DCMAKE_AR="$HOST/bin/llvm-ar" -DCMAKE_RANLIB="$HOST/bin/llvm-ranlib" -DCMAKE_NM="$HOST/bin/llvm-nm"
        -DCMAKE_SYSROOT="$ROOT" -DCMAKE_FIND_ROOT_PATH="$ROOT"
        -DCMAKE_FIND_ROOT_PATH_MODE_PROGRAM=NEVER -DCMAKE_FIND_ROOT_PATH_MODE_LIBRARY=ONLY
        -DCMAKE_FIND_ROOT_PATH_MODE_INCLUDE=ONLY -DCMAKE_FIND_ROOT_PATH_MODE_PACKAGE=ONLY
        -DCMAKE_C_FLAGS="$flags" -DCMAKE_CXX_FLAGS="$flags" -DCMAKE_ASM_FLAGS="--gcc-install-dir=$gcc"
        -DCMAKE_EXE_LINKER_FLAGS="-fuse-ld=lld -Wl,--emit-relocs,-znow"
        -DCMAKE_SHARED_LINKER_FLAGS="-fuse-ld=lld -Wl,--emit-relocs,-znow"
        -DCMAKE_POSITION_INDEPENDENT_CODE=ON
        -DLLVM_ENABLE_LLD=ON -DLLVM_ENABLE_LTO=Thin
        -DLLVM_PARALLEL_LINK_JOBS=1
        -DPython3_EXECUTABLE="$(command -v "$PYTHON")"
        -DLLVM_ENABLE_PROJECTS="clang;lld"
        -DLLVM_TARGETS_TO_BUILD=X86
        -DLLVM_DEFAULT_TARGET_TRIPLE=x86_64-unknown-linux-gnu
        -DLLVM_HOST_TRIPLE=x86_64-unknown-linux-gnu
        -DLLVM_FORCE_VC_REPOSITORY=https://github.com/llvm/llvm-project -DLLVM_FORCE_VC_REVISION=$REVISION
        -DLLVM_APPEND_VC_REV=ON
        -DLLVM_ENABLE_ASSERTIONS=OFF
        -DLLVM_ENABLE_ZLIB=FORCE_ON -DLLVM_ENABLE_ZSTD=FORCE_ON -DLLVM_USE_STATIC_ZSTD=ON
        -DLLVM_ENABLE_LIBXML2=OFF -DLLVM_ENABLE_LIBEDIT=OFF -DLLVM_ENABLE_LIBPFM=OFF -DLLVM_ENABLE_FFI=OFF
        -DLLVM_ENABLE_CURL=OFF -DLLVM_ENABLE_HTTPLIB=OFF -DLLVM_ENABLE_Z3_SOLVER=OFF
        -DLLVM_INCLUDE_TESTS=OFF -DLLVM_INCLUDE_EXAMPLES=OFF -DLLVM_INCLUDE_BENCHMARKS=OFF -DLLVM_INCLUDE_DOCS=OFF
        -DCLANG_INCLUDE_TESTS=OFF -DCLANG_INCLUDE_DOCS=OFF -DLLVM_ENABLE_BINDINGS=OFF
        # what the game compile never uses
        -DCLANG_ENABLE_STATIC_ANALYZER=OFF -DCLANG_PLUGIN_SUPPORT=OFF -DLLVM_ENABLE_PLUGINS=OFF
    )
}

stage_instrumented() {
    common_args
    "$CMAKE" "${ARGS[@]}" -B "$INSTR" -DLLVM_BUILD_INSTRUMENTED=IR -DLLVM_PROFILE_DATA_DIR="$W/profraw" \
        -DCMAKE_EXPORT_COMPILE_COMMANDS=ON \
        -DCMAKE_EXE_LINKER_FLAGS="-fuse-ld=lld -Wl,--emit-relocs,-znow -Wl,--thinlto-jobs=$LTO_JOBS" \
        -DCMAKE_SHARED_LINKER_FLAGS="-fuse-ld=lld -Wl,--emit-relocs,-znow -Wl,--thinlto-jobs=$LTO_JOBS"
    "$NINJA" -C "$INSTR" -j "$JOBS" clang lld
}

# The training workload, shared by both profiles: <compiler> <linker> <work folder> <every nth unit>. LLVM's own
# sources, with the kinds of flags build-compile gives (plan.rs, ir_unit_flags, hotsplit.rs): C++ and C at -O2 and -O1,
# textual LLVM IR on stdin (the lifted game is that), several -march levels, a profile made and used, and links as the
# game's modules are linked. The inputs are generated with upstream's clang, so only the trained binary is counted.
write_workload() {
    mkdir -p "$TRAIN"
    cat > "$TRAIN/workload.py" <<'PY'
import glob, json, os, shlex, subprocess, sys
from concurrent.futures import ThreadPoolExecutor

clang, lld, work, nth, host, root, src, instr, jobs = sys.argv[1:10]
nth, jobs = int(nth), int(jobs)
obj, ll = os.path.join(work, "obj"), os.path.join(work, "ll")
os.makedirs(obj, exist_ok=True)
os.makedirs(ll, exist_ok=True)
gcc = f"--gcc-install-dir={root}/usr/lib/gcc/x86_64-linux-gnu/11"
base = [f"--sysroot={root}", gcc, f"-resource-dir={host}/lib/clang/23"]   # (the profile runtime is upstream's)
marches = ["x86-64-v3", "skylake", "znver4", "raptorlake", "x86-64-v3", "znver3", "skylake-avx512", "x86-64-v3"]
failed = []

# lld leaves with _Exit unless it believes it is in LLVM's tests: neither profile (PGO's counters, BOLT's) would be written
env = dict(os.environ, LLD_IN_TEST="1")

def run(cmd, cwd=None, data=None):
    r = subprocess.run(cmd, cwd=cwd, input=data, env=env, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
    if r.returncode:
        failed.append((cmd, r.stderr[-1500:].decode(errors="replace")))
    return r.returncode == 0

# the units of the LLVM build itself: every nth, its own includes and defines, the build's optimisation and output taken out
db = sorted(json.load(open(os.path.join(instr, "compile_commands.json"))), key=lambda e: e["file"])
# (only what this build compiled: other tools' generated headers are not there)
db = [e for e in db if e["file"].endswith(".cpp") and os.path.exists(os.path.join(e["directory"], e["output"]))]

def own_flags(e):
    words = shlex.split(e["command"])[1:]
    # (the build's precompiled header fits its own optimisation and CPU only: the header it holds is included as text)
    for i in range(len(words) - 4, -1, -1):
        if words[i:i + 3] == ["-Xclang", "-include-pch", "-Xclang"]:
            del words[i:i + 4]
    out, skip = [], False
    for w in words:
        if skip:
            skip = False
        elif w in ("-o", "-c"):
            skip = True
        elif w.startswith(("-O", "-flto", "-fprofile", "-march", "-g", "-ffile-prefix-map", "-W", "-fdiagnostics")):
            pass
        elif w != e["file"]:
            out.append(w)
    return out

def mllvm(*a):
    return [x for v in a for x in ("-mllvm", v)]

ir_caps = mllvm("-rotation-max-header-size=0", "-capture-tracking-max-uses-to-explore=5000",
                "-cgpp-huge-func=1000", "-grow-region-complexity-budget=1000")

def cxx(i_e):
    i, e = i_e
    run([clang, "--driver-mode=g++", *own_flags(e), f"-march={marches[i % 8]}", "-ffp-contract=off",
         "-O2" if i % 4 else "-O1", "-g0", "-w", "-ffunction-sections", "-fPIC",
         "-MD", "-MF", f"{obj}/cxx{i}.d", "-c", e["file"], "-o", f"{obj}/cxx{i}.o"], cwd=e["directory"])

def cxx_dbg(i_e):   # a few with line tables, as the game's Rust and a developer's builds carry them
    i, e = i_e
    run([clang, "--driver-mode=g++", *own_flags(e), "-O2", "-gline-tables-only", "-w", "-c", e["file"],
         "-o", f"{obj}/dbg{i}.o"], cwd=e["directory"])

def make_ir(i_e):   # (upstream's clang: unoptimised textual IR, what the trained compiler then optimises)
    i, e = i_e
    run([f"{host}/bin/clang++", *own_flags(e), "-O1", "-Xclang", "-disable-llvm-passes", "-g0", "-w", "-fPIC",
         "-S", "-emit-llvm", e["file"], "-o", f"{ll}/{i}.ll"], cwd=e["directory"])

def ir(i_path):
    i, path = i_path
    level = "-O2" if i % 5 == 0 else "-O1"
    split = mllvm("-hot-cold-split=true", "-hotcoldsplit-cold-probability-denom=2147483647") if i % 7 == 0 else []
    with open(path, "rb") as f:
        data = f.read()
    run([clang, *base, f"-march={marches[i % 8]}", "-ffp-contract=off", "-fPIC", "-Wno-everything", "-mcx16", level,
         "-g0", "-ffunction-sections", *ir_caps, *split, "-x", "ir", "-c", "-", "-o", f"{obj}/ir{i}.o"], data=data)

c_sources = sorted(glob.glob(f"{src}/compiler-rt/lib/builtins/*.c")) + sorted(glob.glob(f"{src}/llvm/lib/Support/*.c")) \
    + sorted(glob.glob(f"{src}/llvm/lib/Support/BLAKE3/blake3*.c"))
c_sources = [p for p in c_sources if not any(x in os.path.basename(p) for x in ("aarch64", "arm", "ppc", "riscv", "emutls", "atomic",
             "apple", "os_version", "clear_cache", "enable_execute", "cpu_model", "fp_mode", "hf", "bf", "tf", "xf"))]

def c(i_path):
    i, path = i_path
    cmd = [clang, *base, f"-march={marches[i % 8]}", "-ffp-contract=off", "-O2" if i % 3 else "-O1", "-g0", "-w",
           "-mcx16", "-fno-strict-aliasing", "-ffunction-sections", "-fPIC", "-std=gnu11", "-D_GNU_SOURCE",
           f"-I{src}/llvm/include", f"-I{instr}/include", f"-I{src}/compiler-rt/lib/builtins",
           f"-I{src}/llvm/lib/Support/BLAKE3", "-DBLAKE3_NO_AVX512", "-c", path, "-o", f"{obj}/c{i}.o"]
    r = subprocess.run(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    if r.returncode and os.path.exists(f"{obj}/c{i}.o"):
        os.remove(f"{obj}/c{i}.o")

picked = list(enumerate(db[::nth]))
ir_units = list(enumerate(db[2::nth * 2]))   # (other units than the C++ ones above)
with ThreadPoolExecutor(jobs) as pool:
    list(pool.map(cxx, picked))
    list(pool.map(cxx_dbg, list(enumerate(db[1::nth * 12]))))
    list(pool.map(make_ir, ir_units))
    # (the IR twice, at other levels and CPUs: it is the biggest part of a player's compile)
    lls = sorted(glob.glob(f"{ll}/*.ll"))
    list(pool.map(ir, list(enumerate(lls))))
    list(pool.map(ir, [(i + len(lls), p) for i, p in enumerate(lls)]))
    list(pool.map(c, list(enumerate(c_sources))))
    list(pool.map(c, [(i + len(c_sources), p) for i, p in enumerate(c_sources)]))

# a profile counted, then used (the renderer is built with -fprofile-instr-use)
hello = os.path.join(work, "pgo.c")
with open(hello, "w") as f:
    f.write("#include <stdio.h>\nstatic int f(int x){return x&1?3*x+1:x/2;}\n"
            "int main(void){int x=27,n=0;while(x!=1){x=f(x);n++;}printf(\"%d\\n\",n);return 0;}\n")
run([clang, *base, "-fuse-ld=lld", "-O2", "-fprofile-instr-generate", "-mllvm", "-disable-vp=true", hello,
     "-o", f"{work}/pgo"])
subprocess.run([f"{work}/pgo"], env=dict(os.environ, LLVM_PROFILE_FILE=f"{work}/pgo.profraw"), stdout=subprocess.DEVNULL)
run([f"{host}/bin/llvm-profdata", "merge", "-o", f"{work}/pgo.profdata", f"{work}/pgo.profraw"])
run([clang, *base, "-O2", f"-fprofile-instr-use={work}/pgo.profdata", "-w", "-c", hello, "-o", f"{work}/pgo.o"])

# links, as the game's modules and executable are linked (lib.rs): a shared module of the objects compiled above (each
# source's first object: the second would define its names again), one with the C++ runtime linked in, an executable
def firsts(prefix, count):
    return [p for i in range(count) if os.path.exists(p := f"{obj}/{prefix}{i}.o")]

cxxobjs = firsts("cxx", len(picked))
objs = cxxobjs + firsts("ir", len(lls)) + firsts("c", len(c_sources))
dbgobjs = sorted(glob.glob(f"{obj}/dbg*.o"))
rsp = os.path.join(work, "objs.rsp")
with open(rsp, "w") as f:
    f.write("\n".join(objs))
ver = os.path.join(work, "game.ver")
with open(ver, "w") as f:
    f.write("{ global: ls_game_module; local: *; };\n")
# (the version script's one global symbol, defined; the objects are a part of LLVM, so some names are undefined: the
# output is written all the same, --noinhibit-exec)
modc = os.path.join(work, "module.c")
with open(modc, "w") as f:
    f.write("int ls_game_module;\n")
run([clang, *base, "-fPIC", "-c", modc, "-o", f"{work}/module.o"])
common = [clang, "--driver-mode=g++", *base, f"--ld-path={lld}", "-shared", f"{work}/module.o", "-Wl,--noinhibit-exec", "-Wl,-Bsymbolic", "-Wl,--gc-sections",
          "-Wl,--call-graph-profile-sort=hfsort", f"-Wl,--threads={jobs}", "-Wl,--allow-multiple-definition"]
for n in range(4):
    run([*common, f"-Wl,--version-script={ver}", f"-Wl,-Map={work}/so.map", f"@{rsp}", "-lm", "-o", f"{work}/game.so"])
    run([*common, "-static-libstdc++", "-static-libgcc", f"-Wl,-Map={work}/vk.map", f"@{rsp}", *dbgobjs,
         "-ldl", "-lpthread", "-lm", "-o", f"{work}/vk.so"])
    run([clang, *base, f"--ld-path={lld}", "-fprofile-instr-generate", "-Wl,--gc-sections",
         "-Wl,--export-dynamic-symbol=hos_posix_*", "-Wl,--error-limit=0", f"{work}/pgo.o", "-lpthread", "-lm",
         "-Wl,--push-state,-Bstatic", "-lstdc++", "-Wl,--pop-state", "-o", f"{work}/exe"])

for out in ("game.so", "vk.so", "exe"):
    if not os.path.isfile(f"{work}/{out}"):
        print(f"the link of {out} made nothing: the linker is not trained")
        for cmd, err in failed[-6:]:
            print(" ".join(cmd)[:600], "\n", err)
        sys.exit(1)
    print(f"linked {out}: {os.path.getsize(f'{work}/{out}') >> 20} MiB")
total = len(picked) + len(lls) * 2 + len(c_sources) * 2
print(f"workload: {len(picked)} C++ units, {len(lls)} IR units twice, {len(cxxobjs)} objects linked, "
      f"{len(failed)} commands failed")
for cmd, err in failed[:8]:
    print(" ".join(cmd)[:600], "\n", err)
sys.exit(1 if len(failed) > total // 20 else 0)
PY
}

workload() {   # compiler linker work nth
    rm -rf "$3"
    "$PYTHON" -I "$TRAIN/workload.py" "$1" "$2" "$3" "$4" "$HOST" "$ROOT" "$SRC" "$INSTR" "$JOBS"
}

stage_train() {
    write_workload
    # (what the build's own tools counted while it ran is not the workload)
    rm -rf "$W/profraw" && mkdir -p "$W/profraw"
    ln -sf lld "$INSTR/bin/ld.lld"
    workload "$INSTR/bin/clang" "$INSTR/bin/ld.lld" "$TRAIN/pgo-run" 6
    "$HOST/bin/llvm-profdata" merge -sparse -o "$PROFDATA" "$W"/profraw/*.profraw
    "$HOST/bin/llvm-profdata" show "$PROFDATA" | tail -4
    rm -rf "$W/profraw" "$TRAIN/pgo-run"
}

stage_pgo() {
    common_args
    rm -rf "$PGO"   # (ninja does not see a profile's new contents)
    "$CMAKE" "${ARGS[@]}" -B "$PGO" -DLLVM_PROFDATA_FILE="$PROFDATA" \
        -DCMAKE_EXE_LINKER_FLAGS="-fuse-ld=lld -Wl,--emit-relocs,-znow -Wl,--thinlto-jobs=$LTO_JOBS" \
        -DCMAKE_SHARED_LINKER_FLAGS="-fuse-ld=lld -Wl,--emit-relocs,-znow -Wl,--thinlto-jobs=$LTO_JOBS"
    "$NINJA" -C "$PGO" -j "$JOBS" clang lld
}

stage_bolt() {
    write_workload
    rm -rf "$BOLT" && mkdir -p "$BOLT/bin" "$BOLT/lib" "$BOLT/fdata" "$BOLT/orig"
    cp -a "$HOST/lib/clang" "$BOLT/lib/"
    cp "$PGO/bin/clang-$MAJOR" "$BOLT/orig/clang"
    cp "$PGO/bin/lld" "$BOLT/orig/ld.lld"
    for p in clang ld.lld; do
        "$HOST/bin/llvm-bolt" "$BOLT/orig/$p" -o "$BOLT/bin/$p" -instrument --instrumentation-file-append-pid \
            --instrumentation-file="$BOLT/fdata/$p" > "$BOLT/instrument-$p.log" 2>&1
    done
    workload "$BOLT/bin/clang" "$BOLT/bin/ld.lld" "$TRAIN/bolt-run" 8
    for p in clang ld.lld; do
        say "bolt $p"
        "$HOST/bin/merge-fdata" "$BOLT"/fdata/"$p".*.fdata > "$BOLT/$p.fdata"
        # (upstream's flags, clang/utils/perf-training/perf-helper.py, and --use-old-text: the new code takes the old
        # code's place instead of being added beside it, which upstream's binaries carry dead)
        "$HOST/bin/llvm-bolt" "$BOLT/orig/$p" -o "$BOLT/bin/$p" -data "$BOLT/$p.fdata" \
            -reorder-blocks=ext-tsp -reorder-functions=cdsort -split-functions -split-all-cold -split-eh \
            -icf=1 -use-gnu-stack -use-old-text -dyno-stats > "$BOLT/optimize-$p.log" 2>&1
        grep -E 'BOLT-(WARNING|ERROR)|old text|\.text' "$BOLT/optimize-$p.log" | head -12 || true
        "$BOLT/bin/$p" --version > /dev/null 2>&1 || [ "$p" = ld.lld ]
    done
    rm -rf "$BOLT/fdata" "$TRAIN/bolt-run"
}

stage_package() {
    local o=$OUT/llvm res=lib/clang/$MAJOR rt=lib/clang/$MAJOR/lib/x86_64-unknown-linux-gnu
    rm -rf "$OUT" && mkdir -p "$o/bin" "$o/$rt"
    "$HOST/bin/llvm-objcopy" --strip-all "$BOLT/bin/clang" "$o/bin/clang"
    "$HOST/bin/llvm-objcopy" --strip-all "$BOLT/bin/ld.lld" "$o/bin/ld.lld"
    # (clang's headers and the four runtime files: upstream's own, what the current package carries)
    cp -a "$HOST/$res/include" "$o/$res/"
    for f in libclang_rt.builtins.a libclang_rt.profile.a clang_rt.crtbegin.o clang_rt.crtend.o; do
        cp "$HOST/$rt/$f" "$o/$rt/"
    done
    cp "$SRC/llvm/LICENSE.TXT" "$o/LICENSE.TXT"
    echo "$LICENSE_SHA256  $o/LICENSE.TXT" | sha256sum -c --quiet -
    "$o/bin/clang" --version | head -1
    "$o/bin/ld.lld" --version
    (cd "$o" && tar --sort=name --mtime=@0 --owner=0 --group=0 --numeric-owner -cf - bin lib LICENSE.TXT) |
        zstd -19 --long=27 -T0 -q -o "$OUT/llvm.tar.zst"
    sha256sum "$OUT/llvm.tar.zst"
    stat -c '%s %n' "$OUT/llvm.tar.zst" "$o/bin/clang" "$o/bin/ld.lld"
}

for s in "${STAGES[@]}"; do
    say "stage $s"
    "stage_$s"
    say "stage $s done"
done
