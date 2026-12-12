#!/usr/bin/env bash
# The checkout at /ci/Longshot on every runner, a link left at $GITHUB_WORKSPACE: the job's later steps start in the
# link, so their working folder (what cargo, CMake and ccache see) is /ci/Longshot whichever runner took the job.
# A checkout that can't be moved (its folder a mount) stays where it is.
set -euo pipefail
here=${GITHUB_WORKSPACE:?}
want=/ci/Longshot
if [ "$(cd "$here" && pwd -P)" = "$want" ]; then echo "ci_fixed_path: already at $want"; exit 0; fi
cd /
# (a folder there already (a host runner, a reused container) or none makeable: the checkout stays, never a job failed)
if [ -e "$want" ] || [ -L "$want" ] || ! mkdir -p "$(dirname "$want")" 2>/dev/null; then
    echo "::notice::ci_fixed_path: $want is taken or can't be made: $here stays, and the cargo cache fits only this runner's path"
    exit 0
fi
if mv "$here" "$want" 2>/dev/null; then
    ln -s "$want" "$here"
    echo "ci_fixed_path: $here -> $want"
else
    echo "::notice::ci_fixed_path: $here can't be moved (a mount?): it stays, and the cargo cache fits only this runner's path"
fi
