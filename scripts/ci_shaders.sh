#!/bin/bash
# CI's generated shaders: Longshot's own shaders compiled into gen/shaders/ with the pinned glslang 16.6.0 (mise.toml's
# test-deps pin, checked by its SHA-256, unpacked once in $RUNNER_TEMP), before anything builds the renderer, the game's
# Rust (the system mods' trust hash covers their compiled effects) or a release's pack. Nothing compiled is checked in:
# scripts/shaders.py. Linux x86_64 runners only (the Windows builds run there too).
set -euo pipefail
tool_dir="${RUNNER_TEMP:-${TMPDIR:-/tmp}}/glslang-16.6.0"
if [ ! -x "$tool_dir/bin/glslangValidator" ]; then
    mkdir -p "$tool_dir"
    curl -fL --retry 3 -o "$tool_dir/glslang.tar.gz" \
        https://github.com/KhronosGroup/glslang/releases/download/16.6.0/glslang-16.6.0-linux-x86_64-release.tar.gz
    echo '2c34071f56ecf39d16233294d3739cf43f981fd39080f2fd9dccb782101191ce  '"$tool_dir/glslang.tar.gz" | sha256sum -c --strict
    tar -xzf "$tool_dir/glslang.tar.gz" -C "$tool_dir"
fi
python3 -I -B scripts/shaders.py all --glslang "$tool_dir/bin/glslangValidator" "$@"
