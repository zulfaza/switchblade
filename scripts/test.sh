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
WAIT_MS=0
log_run() {
  local rc="$1"
  local end_ms elapsed kind
  end_ms="$(($(date +%s) * 1000))"
  elapsed=$((end_ms - START_MS - WAIT_MS))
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
    echo $((($(sysctl -n hw.memsize) + (1 << 29)) >> 30))
  else
    echo $((($(getconf _PHYS_PAGES) * $(getconf PAGE_SIZE) + (1 << 29)) >> 30))
  fi
}
lock_state() {
  local rc=0 busy=1
  if command -v lockf >/dev/null 2>&1; then
    busy=75
    lockf -s -t 0 9 || rc=$?
  else
    flock -n 9 || rc=$?
  fi
  case "$rc" in
    0) echo free ;;
    "$busy") echo busy ;;
    *) echo error ;;
  esac
}
take_test_slot() {
  local slots slot state wait_start announced=0
  slots=$(($(memory_gb) / TEST_SLOT_GB))
  [ "$slots" -ge 1 ] || slots=1
  wait_start="$(date +%s)"
  while true; do
    for ((slot = 1; slot <= slots; slot++)); do
      state=error
      if { exec 9>>"/tmp/switchblade-test-$(id -u)-$slot.lock"; } 2>/dev/null; then state="$(lock_state)"; fi
      case "$state" in
        free) WAIT_MS=$((WAIT_MS + ($(date +%s) - wait_start) * 1000)); return 0 ;;
        error) echo "test.sh: cannot lock a test slot, running without one" >&2; return 0 ;;
      esac
    done
    if [ "$announced" -eq 0 ]; then echo "test.sh: waiting for one of $slots test slots" >&2; fi
    announced=1
    sleep 1
  done
}
blood_test() {
  local rc=0
  if command -v lockf >/dev/null 2>&1 || command -v flock >/dev/null 2>&1; then take_test_slot; fi
  run_blood --db "$DB" --format=tty test "$@" || rc=$?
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
