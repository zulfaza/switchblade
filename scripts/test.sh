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
if [ "$(uname -s)" = "Darwin" ]; then
  export MACOSX_DEPLOYMENT_TARGET="${MACOSX_DEPLOYMENT_TARGET:-15.0}"
  bash "$ROOT/scripts/build-translate-mac.sh"
fi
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
exec 8>&2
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
can_lock() { command -v lockf >/dev/null 2>&1 || command -v flock >/dev/null 2>&1; }
test_slots() {
  local slots=$(($(memory_gb) / TEST_SLOT_GB))
  echo $((slots > 1 ? slots : 1))
}
take_test_slot() {
  local slots slot state wait_start announced=0
  slots=$(test_slots)
  wait_start="$(date +%s)"
  while true; do
    for ((slot = 1; slot <= slots; slot++)); do
      state=error
      if { exec 9>>"/tmp/switchblade-test-$(id -u)-$slot.lock"; } 2>/dev/null; then state="$(lock_state)"; fi
      case "$state" in
        free) WAIT_MS=$((WAIT_MS + ($(date +%s) - wait_start) * 1000)); return 0 ;;
        error) echo "test.sh: cannot lock a test slot, running without one" >&8; return 0 ;;
      esac
    done
    if [ "$announced" -eq 0 ]; then echo "test.sh: waiting for one of $slots test slots" >&8; fi
    announced=1
    sleep 1
  done
}
blood_test() {
  local rc=0
  if can_lock; then take_test_slot; fi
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
  LANES=1
  if [ -z "${CI:-}" ] && can_lock && [ "$(test_slots)" -ge 2 ]; then LANES=2; fi
  LANE_YIELD_S=1.5
  LANE_DIR="$(mktemp -d)"
  run_lane() {
    local lane="$1" group out="$LANE_DIR/$1.log"
    if [ "$lane" -gt 1 ]; then DB="$DB-lane$lane"; fi
    for ((group = lane; group <= GROUPS_TOTAL; group += LANES)); do
      if [ "$LANES" -eq 1 ]; then
        echo "test.sh: group $group/$GROUPS_TOTAL"
        blood_test "${TESTS[@]:(group - 1) * GROUP_SIZE:GROUP_SIZE}" || echo "$group" >>"$LANE_DIR/failed"
      else
        kill -0 "$$" 2>/dev/null || exit 1
        echo "test.sh: group $group/$GROUPS_TOTAL" >"$out"
        blood_test "${TESTS[@]:(group - 1) * GROUP_SIZE:GROUP_SIZE}" >>"$out" 2>&1 || echo "$group" >>"$LANE_DIR/failed"
        cat "$out"
        rm "$out"
        if [ "$lane" -gt 1 ]; then sleep "$LANE_YIELD_S"; fi
      fi
    done
  }
  LANE_PID=""
  finish() {
    local rc="$1"
    if [ -n "$LANE_PID" ]; then kill -TERM -- "-$LANE_PID" 2>/dev/null || true; fi
    cat "$LANE_DIR"/*.log 2>/dev/null >&8 || true
    rm -rf "$LANE_DIR"
    log_run "$rc"
  }
  trap 'finish "$?"' EXIT
  trap 'exit 130' INT
  trap 'exit 143' TERM
  if [ "$LANES" -eq 2 ]; then
    set -m
    run_lane 2 </dev/null &
    LANE_PID=$!
    set +m
  fi
  run_lane 1
  if [ -n "$LANE_PID" ]; then
    wait "$LANE_PID" || echo "lane2" >>"$LANE_DIR/failed"
    LANE_PID=""
  fi
  FAILED_GROUPS=()
  if [ -f "$LANE_DIR/failed" ]; then
    while IFS= read -r group; do FAILED_GROUPS+=("$group"); done < <(sort -n "$LANE_DIR/failed")
  fi
  if [ "${#FAILED_GROUPS[@]}" -gt 0 ]; then
    echo "test.sh: failed groups: ${FAILED_GROUPS[*]} (of $GROUPS_TOTAL)" >&2
    exit 1
  fi
  echo "test.sh: all $GROUPS_TOTAL groups passed"
fi
