#!/bin/bash
# tests/test.py in a container with CI's tools (scripts/linux/checks.Dockerfile: the CI image, Ubuntu 24.04),
# on any Linux distribution, in a build folder of its own (build/tests-container). `mise run test -- --container` runs
# this with its other arguments:
#
#   scripts/linux/checks.sh --strict            every check
#   scripts/linux/checks.sh --strict -R ub_     any other argument of tests/test.py's
#
# The first run builds the image (a few minutes, ~5 GB; it needs the network), and each run fetches the crates Cargo.lock
# names into build/tests-container/cargo-registry (the network again; nothing when they are there). The checks then run as
# your user, with no network:
# the checkout is mounted at its own path, and, for a git worktree, the repository it belongs to, read-only. Podman, else
# Docker; DOCKER=<program> names one. CC, CXX and LONGSHOT_BUILDER, LONGSHOT_BUILDER_RELEASE, LONGSHOT_RECORD_CHILD
# are passed through when set (a path in them must be inside the checkout, the one folder mounted).
set -euo pipefail
CALLER_DIR=$(pwd -P)
cd "$(dirname "$0")/../.."
ROOT=$(pwd -P)
# Resolve report paths before changing the working directory seen by the runner. Only the checkout is writable in the
# container; reject other destinations before building the image or starting the checks.
ARGS=("$@")
for ((i=0; i<${#ARGS[@]}; i++)); do
    case ${ARGS[i]} in
        --) break ;;
        --ju|--jun|--juni|--junit)
            ((i+=1))
            [ "$i" -lt "${#ARGS[@]}" ] || break
            [[ ${ARGS[i]} != -* ]] || continue
            prefix= ;;
        --ju=*|--jun=*|--juni=*|--junit=*)
            prefix=${ARGS[i]%%=*}=
            ARGS[i]=${ARGS[i]#*=} ;;
        *) continue ;;
    esac
    if [ -z "${ARGS[i]}" ]; then ARGS[i]=$prefix; continue; fi
    path=$(realpath -m -- "$CALLER_DIR/${ARGS[i]}")
    if [[ ${ARGS[i]} = /* ]]; then path=$(realpath -m -- "${ARGS[i]}"); fi
    if [[ $path != "$ROOT"/* ]]; then
        echo "checks.sh: --junit destination must be inside the checkout when using --container" >&2
        exit 2
    fi
    ARGS[i]=$prefix$path
done
IMAGE=${LONGSHOT_CHECKS_IMAGE:-longshot-checks}
DOCKER=${DOCKER:-}
for engine in podman docker; do
    if [ -z "$DOCKER" ] && command -v "$engine" >/dev/null; then DOCKER=$engine; fi
done
[ -n "$DOCKER" ] || { echo "checks.sh: neither podman nor docker is installed (DOCKER=<program> names another)" >&2; exit 2; }

# (the context is the image's inputs alone: scripts/linux/ci_image.sh)
context=$(mktemp -d)
trap 'rm -rf "$context"' EXIT
scripts/linux/ci_image.sh context "$context"
"$DOCKER" build --target checks -t "$IMAGE" -f scripts/linux/checks.Dockerfile "$context" >&2
rm -rf "$context"

# (cargo offline: with no network a cargo that needs a crate it lacks fails at once instead of retrying for minutes. The
# image keeps no registry (/opt/cargo/registry), so the workspace's crates are fetched first, with the network, into a
# cache of the container's own in the build folder (build/tests-container/cargo-registry, kept between runs: a run whose
# Cargo.lock is unchanged downloads nothing), mounted as the registry for both runs)
REGISTRY=$ROOT/build/tests-container/cargo-registry
mkdir -p "$REGISTRY"
BASE=(run --rm --init -v "$ROOT:$ROOT" -v "$REGISTRY:/opt/cargo/registry" -w "$ROOT")
RUN=("${BASE[@]}" --network none -e CARGO_NET_OFFLINE=true)
FETCH=("${BASE[@]}")
# (a git worktree's .git is a file that names the repository's, outside it: the checks that ask git need it)
if git=$(git rev-parse --path-format=absolute --git-common-dir 2>/dev/null) && [[ $git/ != "$ROOT"/* ]]; then
    RUN+=(-v "$git:$git:ro")
fi
# (the user: as builder/tools/docker.sh says)
USER_ARGS=()
if "$DOCKER" --version 2>/dev/null | grep -qi podman; then
    USER_ARGS=(--userns=keep-id)
elif "$DOCKER" info --format '{{.SecurityOptions}}' 2>/dev/null | grep -q rootless; then
    :
else
    USER_ARGS=(--user "$(id -u):$(id -g)")
fi
if [ "$(cat /sys/fs/selinux/enforce 2>/dev/null)" = 1 ]; then
    USER_ARGS+=(--security-opt label=disable)
fi
RUN+=("${USER_ARGS[@]}")
FETCH+=("${USER_ARGS[@]}")
# (and the prebuilt programs the checks take, when set)
for v in CC CXX LONGSHOT_BUILDER LONGSHOT_BUILDER_RELEASE LONGSHOT_RECORD_CHILD; do
    if [ -n "${!v:-}" ]; then RUN+=(-e "$v"); fi
done

# (every crate of the lock, for any platform: what the checks' cargo runs and the builder's builds need)
"$DOCKER" "${FETCH[@]}" "$IMAGE" cargo fetch --locked >&2

exec "$DOCKER" "${RUN[@]}" "$IMAGE" python3 -I -B tests/test.py --build build/tests-container "${ARGS[@]}"
