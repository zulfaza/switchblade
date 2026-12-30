#!/usr/bin/env bash
# Compile and run standalone headless C23 unit tests for libs/switchblade_host/win/.
# Zero visible windows, zero audio/webcam/clipboard, zero registry writes, zero external network.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

CC="${BLOOD_CC:-}"
if [ -z "$CC" ]; then
  if command -v clang >/dev/null 2>&1; then
    CC="$(command -v clang)"
  elif [ -f "/c/Program Files/LLVM/bin/clang.exe" ]; then
    CC="C:\\Program Files\\LLVM\\bin\\clang.exe"
  else
    echo "test-win-host.sh: clang not found; set BLOOD_CC." >&2
    exit 1
  fi
fi

TMP_BASE="${RUNNER_TEMP:-${TEMP:-${TMP:-/tmp}}}"
WORK="$(mktemp -d "$TMP_BASE/sb-win-host-test.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT

CFLAGS=(-std=c23 -O2 -Wall -Wextra -Werror -fms-runtime-lib=dll -fuse-ld=lld
  -D_CRT_SECURE_NO_WARNINGS -DWIN32_LEAN_AND_MEAN -DNOMINMAX -DUNICODE -D_UNICODE
  -Ilibs/switchblade_host/win -Ilibs/switchblade_host/mac)

echo "=== host_win_test (http_win + host_win + stubs_win + apps_win + scripts_win) ==="
"$CC" "${CFLAGS[@]}" -DHTTP_WIN_TEST_HOOKS -DAPPS_WIN_TEST_HOOKS -DSCRIPTS_WIN_TEST_HOOKS -DSB_APPS_OWNS_LAUNCHERS \
  tests/host_win_test.c \
  libs/switchblade_host/win/http_win.c \
  libs/switchblade_host/win/host_win.c \
  libs/switchblade_host/win/stubs_win.c \
  libs/switchblade_host/win/apps_win.c \
  libs/switchblade_host/win/scripts_win.c \
  -o "$WORK/host_win_test.exe" \
  -lwinhttp -lws2_32 -lole32 -loleaut32 -lwindowscodecs -luuid -lshell32 -lshlwapi -luser32 -lgdi32 -ladvapi32 -liphlpapi -ldwmapi -lversion
"$WORK/host_win_test.exe"

echo "=== contacts_win_core_test ==="
"$CC" "${CFLAGS[@]}" tests/contacts_win_core_test.c -o "$WORK/contacts_win_core_test.exe"
"$WORK/contacts_win_core_test.exe"

echo "=== snippets_win_core_test ==="
"$CC" "${CFLAGS[@]}" tests/snippets_win_core_test.c -o "$WORK/snippets_win_core_test.exe"
"$WORK/snippets_win_core_test.exe"

echo "=== frame_pacing_win_test ==="
"$CC" "${CFLAGS[@]}" -Ilibs/ui/win tests/frame_pacing_win_test.c -o "$WORK/frame_pacing_win_test.exe"
"$WORK/frame_pacing_win_test.exe"

echo "=== sysmon_win_core_test ==="
"$CC" "${CFLAGS[@]}" tests/sysmon_win_core_test.c -o "$WORK/sysmon_win_core_test.exe"
"$WORK/sysmon_win_core_test.exe"

echo "=== media_win_core_test ==="
"$CC" "${CFLAGS[@]}" tests/media_win_core_test.c -o "$WORK/media_win_core_test.exe"
"$WORK/media_win_core_test.exe"

echo "=== windows_win_core_test ==="
"$CC" "${CFLAGS[@]}" tests/windows_win_core_test.c -o "$WORK/windows_win_core_test.exe"
"$WORK/windows_win_core_test.exe"

echo "=== keys_win_core_test ==="
"$CC" "${CFLAGS[@]}" tests/keys_win_core_test.c -o "$WORK/keys_win_core_test.exe"
"$WORK/keys_win_core_test.exe"

echo "=== keys_win_test ==="
"$CC" "${CFLAGS[@]}" tests/keys_win.c -o "$WORK/keys_win_test.exe" -luser32
"$WORK/keys_win_test.exe"

echo "=== d3d12_adapter_win_test ==="
"$CC" "${CFLAGS[@]}" -Ilibs/ui/win tests/d3d12_adapter_win_test.c -o "$WORK/d3d12_adapter_win_test.exe"
"$WORK/d3d12_adapter_win_test.exe"

echo "=== preview_win_test ==="
"$CC" "${CFLAGS[@]}" tests/preview_win_test.c libs/switchblade_host/win/preview_win.c \
  -o "$WORK/preview_win_test.exe" \
  -lole32 -lwindowscodecs -luuid -lgdi32 -luser32 -ldwmapi -lshell32 -ladvapi32
"$WORK/preview_win_test.exe"

echo "=== icons_win_core_test ==="
"$CC" "${CFLAGS[@]}" tests/icons_win_core_test.c -o "$WORK/icons_win_core_test.exe"
"$WORK/icons_win_core_test.exe"

echo "=== icons_win_test ==="
"$CC" "${CFLAGS[@]}" -DICONS_WIN_TEST_HOOKS tests/icons_win_test.c libs/switchblade_host/win/icons_win.c \
  -o "$WORK/icons_win_test.exe" \
  -lshell32 -lole32 -loleaut32 -luuid -lwindowscodecs -luser32 -lgdi32 -ld2d1 -ldwrite -ladvapi32 -lshlwapi
"$WORK/icons_win_test.exe"

echo "=== dict_win_tests (offline fixtures) ==="
"$CC" "${CFLAGS[@]}" libs/switchblade_host/win/dict_win_tests.c \
  -o "$WORK/dict_win_tests.exe" -lwinhttp
"$WORK/dict_win_tests.exe"

echo "=== schedule_win_test (mocked COM, no Outlook) ==="
"$CC" "${CFLAGS[@]}" tests/schedule_win_test.c \
  -o "$WORK/schedule_win_test.exe" -lole32 -loleaut32 -luuid -lshell32
"$WORK/schedule_win_test.exe"

echo "=== camera_win_test (host 0 synthetic, no webcam) ==="
"$CC" "${CFLAGS[@]}" tests/camera_win.c libs/switchblade_host/win/camera_win.c \
  -o "$WORK/camera_win_test.exe" \
  -lmf -lmfplat -lmfreadwrite -lmfuuid -lwindowscodecs -lole32 -ladvapi32 -lshell32 -luser32
"$WORK/camera_win_test.exe"

echo "=== clip_win_test (mocked clipboard, zero real clipboard/input) ==="
"$CC" "${CFLAGS[@]}" tests/clip_win_test.c \
  -o "$WORK/clip_win_test.exe" \
  -luser32 -lole32 -lwindowscodecs -ldwmapi -ladvapi32 -luuid
"$WORK/clip_win_test.exe"

echo "=== windows_win_seq_test ==="
"$CC" "${CFLAGS[@]}" tests/windows_win_seq_test.c -o "$WORK/windows_win_seq_test.exe"
"$WORK/windows_win_seq_test.exe"

echo "=== tray_notify_win_core_test ==="
"$CC" "${CFLAGS[@]}" tests/tray_notify_win_core_test.c -o "$WORK/tray_notify_win_core_test.exe"
"$WORK/tray_notify_win_core_test.exe"

echo "=== focus_win_core_test ==="
"$CC" "${CFLAGS[@]}" tests/focus_win_core_test.c -o "$WORK/focus_win_core_test.exe"
"$WORK/focus_win_core_test.exe"

echo "=== apps_win_test (apps_win + watch_win, headless) ==="
"$CC" "${CFLAGS[@]}" -DAPPS_WIN_TEST_HOOKS -DWATCH_WIN_TEST_HOOKS -DSB_APPS_OWNS_LAUNCHERS tests/apps_win_test.c libs/switchblade_host/win/apps_win.c libs/switchblade_host/win/watch_win.c -o "$WORK/apps_win_test.exe" -lole32 -loleaut32 -luuid -lshell32 -lshlwapi -luser32 -ladvapi32 -liphlpapi -ldwmapi -lversion -lws2_32
"$WORK/apps_win_test.exe"

echo "test-win-host.sh: all 21 suites passed"
