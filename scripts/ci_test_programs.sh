#!/usr/bin/env bash
# The programs CI's game-free checks run, built once from this checkout before them (.forgejo/workflows/ci.yml, the
# tests-cpp and tests-py jobs; docs/dev/reference/ci.md, The checks' programs), so no check builds its own with cargo while the others
# wait on cargo's lock. Each is named to its checks by a variable; a check with its variable unset builds it as before:
#
#   target/debug/longshot-builder                   cargo's dev build          LONGSHOT_BUILDER (the lifter semantics check)
#   target/debug/examples/record_child              crash's example            LONGSHOT_RECORD_CHILD (the crash check)
#   target/{debug,game}/examples/                   build-core's file service  LONGSHOT_BUILD_CORE_EXAMPLES=target (the
#                                                   examples: files_serve_linux  builder integration check)
#                                                   (dev), files_client_linux
#                                                   (dev and the game profile)
#   target/checks/release/examples/                 build-compile's example,   LONGSHOT_RESHADE_PREPROCESSOR (the ReShade
#     reshade_preprocessor                          release, as check_fx.py's  FX check, scripts/reshade/check_fx.py)
#
# The release example has a target folder of its own, target/checks, so it never mixes with the release builder's
# cache (target/release, the build job's). The rust job runs this on main for the cargo cache (cargo-dev), so a run's
# builds here are only what changed since.
#
#   scripts/ci_test_programs.sh [--github-env] [cpp|py]
#
#   --github-env   the variables appended to $GITHUB_ENV
#   cpp            only what the C/C++ checks run (record_child): the tests-cpp job's
#   py             only what the Python checks run (longshot-builder, build-core's examples, the ReShade preprocessor):
#                  the tests-py job's
#   (neither: all of them, as the rust job builds them for the cargo cache)
set -euo pipefail
cd "$(dirname "$0")/.."
env_out=false part=all
for arg in "$@"; do
  case $arg in
    --github-env) env_out=true ;;
    cpp|py) part=$arg ;;
    *) echo "ci_test_programs.sh: unknown argument $arg (--github-env, cpp, py)" >&2; exit 2 ;;
  esac
done
vars=()
if [ "$part" != cpp ]; then
  cargo build --locked -q -p longshot-builder
  cargo build --locked -q -p build-core --example files_serve_linux --example files_client_linux
  cargo build --locked -q -p build-core --profile game --example files_client_linux
  cargo build --locked -q -p build-compile --release --example reshade_preprocessor --target-dir target/checks
  vars+=("LONGSHOT_BUILDER=$PWD/target/debug/longshot-builder"
         "LONGSHOT_BUILD_CORE_EXAMPLES=$PWD/target"
         "LONGSHOT_RESHADE_PREPROCESSOR=$PWD/target/checks/release/examples/reshade_preprocessor")
fi
if [ "$part" != py ]; then
  cargo build --locked -q -p crash --example record_child
  vars+=("LONGSHOT_RECORD_CHILD=$PWD/target/debug/examples/record_child")
fi
if [ "$env_out" = true ]; then
  printf '%s\n' "${vars[@]}" | tee -a "${GITHUB_ENV:?}"
fi
