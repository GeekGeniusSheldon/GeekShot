#!/usr/bin/env bash
# The checkout's merge base with a pull request's base (.forgejo/workflows/ci.yml: quick's changed checks, build's pick of
# the checks to run, rust's affected packages): the base fetched alone, then both commits' history deepened until they
# meet. Prints the merge base; exits 1, saying so, when it is not found in 2000 commits (the caller then runs everything).
#
#   scripts/ci_merge_base.sh <origin URL> <base commit>
set -euo pipefail
origin=${1:?the origin URL}
base=${2:?the base commit}
git config --global --add safe.directory "$PWD"
git fetch -q --depth=1 "$origin" "$base"
# (the checked-out commit by its hash: in a fetch, HEAD would be the origin's default branch, not this checkout)
head=$(git rev-parse HEAD)
for depth in 20 100 500 2000; do
  git merge-base HEAD "$base" > /dev/null 2>&1 && break
  git fetch -q --deepen="$depth" "$origin" "$base" "$head"
done
if ! git merge-base HEAD "$base" 2> /dev/null; then
  echo "::warning::no merge base with ${base:0:12} in 2000 commits: everything runs" >&2
  exit 1
fi
