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
if [ "$#" -gt 0 ]; then
  run_blood --db "$DB" --format=tty test "$@"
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
    run_blood --db "$DB" --format=tty test "${TESTS[@]:(group - 1) * GROUP_SIZE:GROUP_SIZE}" || FAILED_GROUPS+=("$group")
  done
  if [ "${#FAILED_GROUPS[@]}" -gt 0 ]; then
    echo "test.sh: failed groups: ${FAILED_GROUPS[*]} (of $GROUPS_TOTAL)" >&2
    exit 1
  fi
  echo "test.sh: all $GROUPS_TOTAL groups passed"
fi
