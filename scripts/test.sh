#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

. "$ROOT/scripts/toolchain.sh"
if [ ! -x "$BLOOD" ]; then
  echo "test.sh: missing compiler ($BLOOD). Run ./scripts/bootstrap.sh first." >&2
  exit 1
fi
ensure_std_store
DB="${BLOOD_DB:-$ROOT/.blood/store}"

START_MS="$(($(date +%s) * 1000))"
log_run() {
  local rc="$1"
  local end_ms elapsed kind
  end_ms="$(($(date +%s) * 1000))"
  elapsed=$((end_ms - START_MS))
  if [ "$rc" -ne 0 ]; then
    kind="refusal"
  elif [ "$elapsed" -ge 5000 ]; then
    kind="slow"
  else
    kind="run"
  fi
  "$ROOT/scripts/blood-feedback.sh" log "$kind" "$elapsed" "test.sh (exit=$rc)" >/dev/null 2>&1 || true
}
trap 'rc=$?; log_run "$rc"' EXIT
TEST_SLOT_GB=8
memory_gb() {
  if [ "$(uname -s)" = "Darwin" ]; then
    echo $(($(sysctl -n hw.memsize) >> 30))
  else
    echo $(($(getconf _PHYS_PAGES) * $(getconf PAGE_SIZE) >> 30))
  fi
}
try_lock() {
  if command -v lockf >/dev/null 2>&1; then
    lockf -s -t 0 9
  else
    flock -n 9
  fi
}
take_test_slot() {
  local slots slot waited=0
  slots=$(($(memory_gb) / TEST_SLOT_GB))
  [ "$slots" -ge 1 ] || slots=1
  while true; do
    for ((slot = 1; slot <= slots; slot++)); do
      exec 9>>"/tmp/switchblade-test-$(id -u)-$slot.lock"
      if try_lock; then return 0; fi
    done
    if [ "$waited" -eq 0 ]; then echo "test.sh: waiting for one of $slots test slots" >&2; fi
    waited=1
    sleep 1 9>&-
  done
}
blood_test() {
  local rc=0
  if command -v lockf >/dev/null 2>&1 || command -v flock >/dev/null 2>&1; then take_test_slot; fi
  "$BLOOD" --db "$DB" --format=tty test "$@" 9>&- || rc=$?
  exec 9>&-
  return "$rc"
}
if [ "$#" -gt 0 ]; then
  blood_test "$@"
else
  # Every test file the workspace owns: the app's and the shared ui toolkit's.
  TESTS=()
  while IFS= read -r f; do
    TESTS+=("$f")
  done < <(find src -name '*_tests.blood' -type f | sort)
  TESTS+=(libs/ui{,_*}/*_tests.blood libs/plugin{,-*}/*_tests.blood)
  GROUP_SIZE=16
  GROUPS_TOTAL=$(((${#TESTS[@]} + GROUP_SIZE - 1) / GROUP_SIZE))
  FAILED_GROUPS=()
  trap 'exit 130' INT
  trap 'exit 143' TERM
  for ((group = 1; group <= GROUPS_TOTAL; group++)); do
    echo "test.sh: group $group/$GROUPS_TOTAL"
    blood_test "${TESTS[@]:(group - 1) * GROUP_SIZE:GROUP_SIZE}" || FAILED_GROUPS+=("$group")
  done
  if [ "${#FAILED_GROUPS[@]}" -gt 0 ]; then
    echo "test.sh: failed groups: ${FAILED_GROUPS[*]} (of $GROUPS_TOTAL)" >&2
    exit 1
  fi
  echo "test.sh: all $GROUPS_TOTAL groups passed"
fi
