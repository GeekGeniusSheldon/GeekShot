#!/bin/bash
# CI's shared build cache, ci-cache.magicbean.dev (docs/dev/reference/ci.md, The shared build cache): ccache's and
# sccache's remote storage, one for every runner, so a compile one runner did is a download on the others. The checks
# in .forgejo/workflows/ci.yml only: no release, nightly or deploy reads or writes it.
#
#   scripts/ci_cache.sh setup [ccache] [sccache]   the pinned tools downloaded into $RUNNER_TEMP/ci-cache and their
#                                                  settings appended to $GITHUB_ENV and $GITHUB_PATH: ccache 4.14 and its
#                                                  HTTPS storage helper (the image's ccache 4.9 has no HTTPS), with
#                                                  CCACHE_REMOTE_STORAGE; sccache as RUSTC_WRAPPER over WebDAV
#   scripts/ci_cache.sh stats                      sccache's statistics, when this job uses it
#
# One path, main/ (Longshot's pull requests all come from forks, and a fork's run gets no job token, so none writes):
# - a push to main (CI_CACHE_WRITE=true) asks Forgejo for its job's signed token (`enable-openid-connect: true`; audience
#   ci-cache.magicbean.dev, valid about an hour: this runs right before the compiles), which reads and writes main/;
# - every other run reads main/ with its runner's own LONGSHOT_CI_CACHE_TOKEN (its config.yml's runner.envs), read-only.
# Neither token, the cache unreachable or a download that fails: a notice, nothing set, and the job builds with its
# runner's own caches as before. This script never fails a job.
set -uo pipefail

HOST=ci-cache.magicbean.dev
# (static musl builds from the projects' GitHub releases, SHA-256 from each release's asset digest)
CCACHE_VERSION=4.14.4
CCACHE_SHA256=0bc8e7d2f7f23a9c31d824955d51e6b61eb4ffbe32ae2615696769d87c3a07a2
HELPER_VERSION=0.10.1
HELPER_SHA256=679a8337cdc32a8bc670a2a91a2c11624d174b41881f0fa14d3c6bd06addf3fe
SCCACHE_VERSION=0.21.0
SCCACHE_SHA256=178e37c0b0d48f8f95f72b6ea9e1f2c1327be93822dc98de36d25c851dc65c80

notice() { echo "::notice::shared build cache: $*"; }

fetch() {   # url sha256 file
  curl -fsSL --retry 2 --retry-delay 3 --max-time 30 --proto '=https' -o "$3" "$1" &&
    echo "$2  $3" | sha256sum --check --strict --quiet
}

setup() {
  local want_ccache=false want_sccache=false a
  for a in "$@"; do
    case $a in
      ccache) want_ccache=true ;;
      sccache) want_sccache=true ;;
      *) echo "ci_cache.sh: setup ccache|sccache, not '$a'" >&2; return 0 ;;
    esac
  done
  [[ -n ${RUNNER_TEMP:-} && -n ${GITHUB_ENV:-} && -n ${GITHUB_PATH:-} ]] || { notice "not in a CI job (no RUNNER_TEMP, GITHUB_ENV or GITHUB_PATH): not used"; return 0; }
  local user=ci token=${LONGSHOT_CI_CACHE_TOKEN:-} mode=ro reply
  if [[ ${CI_CACHE_WRITE:-} == true ]]; then
    if [[ -z ${ACTIONS_ID_TOKEN_REQUEST_URL:-} || -z ${ACTIONS_ID_TOKEN_REQUEST_TOKEN:-} ]]; then
      notice "no job token: Forgejo set no ACTIONS_ID_TOKEN_REQUEST_URL (is enable-openid-connect on for this job?)"
    elif reply=$(curl -fsS --max-time 20 -H "Authorization: bearer $ACTIONS_ID_TOKEN_REQUEST_TOKEN" \
                   "$ACTIONS_ID_TOKEN_REQUEST_URL&audience=$HOST") &&
         token=$(python3 -I -c 'import json, sys; print(json.load(sys.stdin)["value"])' <<< "$reply") && [[ -n $token ]]; then
      user=oidc mode=rw
    else
      notice "no job token: its request failed or had no value"; token=${LONGSHOT_CI_CACHE_TOKEN:-}
    fi
  fi
  if [[ -z $token ]]; then notice "no job token or runner token: not used"; return 0; fi
  echo "::add-mask::$token"
  # (the token checked and the cache up: a missing object is a 404, a token refused a 401)
  local code
  code=$(curl -sS -o /dev/null -w '%{http_code}' --max-time 10 -u "$user:$token" "https://$HOST/main/ci-cache-probe")
  if [[ $code != 404 && $code != 200 ]]; then notice "the cache answered '$code': not used"; return 0; fi
  echo "shared build cache: main/, $([[ $mode == rw ]] && echo "read and written (job token)" || echo "read only (runner token)")"

  local dir=$RUNNER_TEMP/ci-cache
  mkdir -p "$dir/bin" "$dir/dl" || return 0
  # (both tools take the credentials from here, not from a URL: nothing that logs a URL logs them)
  (umask 077 && printf 'machine %s login %s password %s\n' "$HOST" "$user" "$token" > "$dir/netrc") || return 0
  local env=() ok
  if $want_ccache; then
    ok=false
    if fetch "https://github.com/ccache/ccache/releases/download/v$CCACHE_VERSION/ccache-$CCACHE_VERSION-linux-x86_64-musl-static.tar.gz" \
         "$CCACHE_SHA256" "$dir/dl/ccache.tar.gz" &&
       tar -xzf "$dir/dl/ccache.tar.gz" -C "$dir/bin" --strip-components=1 --wildcards '*/ccache' &&
       fetch "https://github.com/ccache/ccache-storage-http-go/releases/download/v$HELPER_VERSION/ccache-storage-http-go-$HELPER_VERSION-linux-amd64.tar.gz" \
         "$HELPER_SHA256" "$dir/dl/helper.tar.gz" &&
       tar -xzf "$dir/dl/helper.tar.gz" -C "$dir/dl" &&
       install -m 755 "$(find "$dir/dl" -type f -name ccache-storage-http | head -1)" "$dir/bin/ccache-storage-https" &&
       "$dir/bin/ccache" --version > /dev/null; then
      ok=true
    fi
    if $ok; then
      # (the runner's own cache stays the first level; the remote one is asked on a local miss and written on a
      # compile. Short timeouts: a slow cache costs a compile a few seconds at most, an error is a miss)
      env+=("CCACHE_REMOTE_STORAGE=https://$HOST/main/ccache @netrc-file=$dir/netrc @layout=flat data-timeout=5s request-timeout=15s$([[ $mode == ro ]] && echo " read-only=true")")
      echo "$dir/bin" >> "$GITHUB_PATH"
      echo "shared build cache: ccache $CCACHE_VERSION, https://$HOST/main/ccache"
    else
      notice "ccache $CCACHE_VERSION or its storage helper not installed: ccache without it"
    fi
  fi
  if $want_sccache; then
    ok=false
    local s=(SCCACHE_WEBDAV_ENDPOINT="https://$HOST/main/sccache" SCCACHE_WEBDAV_USERNAME="$user"
             SCCACHE_WEBDAV_PASSWORD="$token" SCCACHE_IGNORE_SERVER_IO_ERROR=1 SCCACHE_IDLE_TIMEOUT=0
             SCCACHE_DIR="$dir/sccache" SCCACHE_WEBDAV_DISABLE_CREATE_DIR=true
             SCCACHE_WEBDAV_RW_MODE="$([[ $mode == rw ]] && echo READ_WRITE || echo READ_ONLY)")
    # (a server started and stopped here: a cache it can't use is found now, not in cargo's first compile)
    if fetch "https://github.com/mozilla/sccache/releases/download/v$SCCACHE_VERSION/sccache-v$SCCACHE_VERSION-x86_64-unknown-linux-musl.tar.gz" \
         "$SCCACHE_SHA256" "$dir/dl/sccache.tar.gz" &&
       tar -xzf "$dir/dl/sccache.tar.gz" -C "$dir/bin" --strip-components=1 --wildcards '*/sccache' &&
       env "${s[@]}" "$dir/bin/sccache" --start-server > /dev/null 2>&1; then
      ok=true
    fi
    env "${s[@]}" "$dir/bin/sccache" --stop-server > /dev/null 2>&1
    if $ok; then
      env+=("${s[@]}" "RUSTC_WRAPPER=$dir/bin/sccache")
      # (for the workflow's conditions: sccache set up and writing, a push to main's, which then compiles every crate)
      [[ $mode == rw ]] && env+=("CI_CACHE_SCCACHE_WRITES=true")
      echo "shared build cache: sccache $SCCACHE_VERSION, https://$HOST/main/sccache"
    else
      notice "sccache $SCCACHE_VERSION not installed or its server not started: cargo without it"
    fi
  fi
  ((${#env[@]})) && printf '%s\n' "${env[@]}" >> "$GITHUB_ENV"
  return 0
}

stats() {
  [[ ${RUSTC_WRAPPER:-} == */sccache ]] || return 0
  "$RUSTC_WRAPPER" --show-stats || true
}

case ${1:-} in
  setup) shift; setup "$@" ;;
  stats) stats ;;
  *) echo "usage: see the top of $0" >&2 ;;
esac
exit 0
