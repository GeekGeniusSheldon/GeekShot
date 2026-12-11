#!/usr/bin/env bash
# The build job's artifact (.forgejo/workflows/ci.yml, build-<commit>; docs/dev/reference/ci.md, The build artifact):
# what a run builds once, for its renderer and tests jobs, which take it instead of building it again. One tar file, so
# the programs keep their modes (the artifact action's zip does not):
#
#   $RUNNER_TEMP/ci-build/bin/longshot-builder          cargo's dev build          LONGSHOT_BUILDER
#   $RUNNER_TEMP/ci-build/bin/longshot-builder-release  its release build          LONGSHOT_BUILDER_RELEASE (when
#                                                       built: main, or a pull request whose picked checks run it)
#   $RUNNER_TEMP/ci-build/bin/record_child              crash's example            LONGSHOT_RECORD_CHILD
#   $RUNNER_TEMP/ci-build/libs/                         tests/run_all.py --build-libs's libraries: LONGSHOT_TEST_LIBS
#   $RUNNER_TEMP/ci-build/run-all-times.json            the newest timings main's runs left, when there are some
#   $RUNNER_TEMP/ci-build/tree.tar                      the checkout's generated files: gen/shaders/ and the outputs
#                                                       its STAMP names, toolchain/ (tools.lock's glslang and shaderc)
#
#   scripts/ci_build_artifact.sh pack <file.tar>      in the build job's checkout, after its builds (libs/ and the
#                                                     timings already in $RUNNER_TEMP/ci-build)
#   scripts/ci_build_artifact.sh unpack <file.tar>    in another job's checkout: the files back where they were made,
#                                                     the variables above in $GITHUB_ENV, glslang in $GITHUB_PATH
set -euo pipefail
cd "$(dirname "$0")/.."
dir=${RUNNER_TEMP:?}/ci-build

case ${1:-} in
  pack)
    out=${2:?a file to write}
    mkdir -p "$dir/bin" "$dir/libs"
    cp target/debug/longshot-builder "$dir/bin/longshot-builder"
    # (the release builder only where the job built it: a pull request's Full builds it only for the checks that run
    # it (scripts/ci_test_parts.py's RELEASE); without it, those checks build their own, which none of them is asked to)
    if [ "${CI_BUILD_RELEASE:-true}" = true ]; then
      cp target/release/longshot-builder "$dir/bin/longshot-builder-release"
    fi
    cp target/debug/examples/record_child "$dir/bin/record_child"
    # (the outputs gen-shaders writes outside gen/shaders, gpu/vk/shaders/*_spv.h and the like)
    mapfile -t outs < <(sed -n 's/^out  //p' gen/shaders/STAMP | grep -v '^gen/shaders/' || true)
    tar -cf "$dir/tree.tar" gen/shaders toolchain "${outs[@]}"
    tar -cf "$out" -C "$RUNNER_TEMP" ci-build
    size=$(du -sh "$out" | cut -f1)
    echo "ci_build_artifact: $out, $size"
    ls -lR "$dir/bin" "$dir/libs"
    ;;
  unpack)
    tar -xf "${2:?the artifact file}" -C "$RUNNER_TEMP"
    tar -xf "$dir/tree.tar"
    {
      echo "LONGSHOT_BUILDER=$dir/bin/longshot-builder"
      if [ -x "$dir/bin/longshot-builder-release" ]; then echo "LONGSHOT_BUILDER_RELEASE=$dir/bin/longshot-builder-release"; fi
      echo "LONGSHOT_RECORD_CHILD=$dir/bin/record_child"
      echo "LONGSHOT_TEST_LIBS=$dir/libs"
    } >> "${GITHUB_ENV:?}"
    echo "$PWD/toolchain/glslang/bin" >> "${GITHUB_PATH:?}"
    echo "ci_build_artifact: the build's programs, libraries and generated files unpacked"
    ;;
  *)
    sed -n '2,/^set /{/^set /d;s/^# \{0,1\}//;p}' "$0" >&2
    exit 2
    ;;
esac
