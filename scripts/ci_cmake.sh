#!/bin/bash
# CI's CMake and Ninja, from the runner's apt when it lacks them: modtool's `mod shaders` has glslang inside, which
# shaderc-sys builds from source with them whenever longshot-builder is compiled (scripts/longshot_builder.py,
# scripts/ci_rust.sh's jobs).
set -euo pipefail
command -v cmake > /dev/null && command -v ninja > /dev/null && exit 0
sudo=""
[ "$(id -u)" = 0 ] || sudo=sudo
for try in 1 2 3; do
    $sudo apt-get update && $sudo apt-get install -y --no-install-recommends cmake ninja-build && exit 0
    [ "$try" = 3 ] && exit 1
    sleep 20
done
