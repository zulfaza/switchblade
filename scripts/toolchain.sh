# Keep the compiler beside the sealed standard library from the same release.
BLOOD_TAG="0.0.26"
BLOOD_COMMIT="5e39bf1df33b6f948a10ad29dc8060682bf0233d"
BLOOD_MACOS_TAR_SHA256="d057a989731a975d68da322a5cee546b72dff5a0553ae9a7df0bf3cdbe2bf028"
BLOOD_LINUX_TAR_SHA256="48d8559540831112ae35d5699db990eec5176566eee8e3ac29505fd34e62c1e6"
BLOOD_LINUX_ARM64_TAR_SHA256="5dfb7513c951b806aa32caf6c2bfedefd07e509571634624f5f27062ad219870"
BLOOD_WINDOWS_ZIP_SHA256="99ce754484151e748bb0a02d67c5e2889c25ba56f1b1a805a28bc4d96d3f3cbb"
BLOOD_MACOS_SHA256="24396022cdd65d8bbf61c8f4d4e3e091847107a4add767a15f679929cf5aef7b"
BLOOD_LINUX_SHA256="f6f1c44da629d35f7fc79dfb3fe16bbc4ed8aaeaba0877659229b579e2413f40"
BLOOD_LINUX_ARM64_SHA256="8d0df82d3051b200ef1c2b041ec62920c60455dab84893e99ebab2fb51ef47a0"
BLOOD_WINDOWS_SHA256="580804f535ec219689eb722b37f3d7e0c6d2265040b2dc7744290341782568a4"

_sb_has_std_store() {
  local bdir store
  bdir="$(dirname "$1")"
  if [ -f "$bdir/std-store/sysroot.k2" ]; then
    store="$bdir/std-store"
  else
    store="$bdir/../share/blood/std-store"
  fi
  [ -f "$store/sysroot.k2" ] && [ -d "$store/k2-std" ]
}

_sb_sha256_matches() {
  local file expected actual
  file="$1"
  expected="$2"
  [ -n "$expected" ] || return 1
  if command -v sha256sum >/dev/null 2>&1; then
    actual="$(sha256sum "$file" 2>/dev/null | cut -d' ' -f1)" || return 1
  elif command -v shasum >/dev/null 2>&1; then
    actual="$(shasum -a 256 "$file" 2>/dev/null | cut -d' ' -f1)" || return 1
  else
    return 1
  fi
  [ "$actual" = "$expected" ]
}

_sb_resolve_blood() {
  local rel expected local_bin dir cand
  case "$(uname -s)/$(uname -m)" in
    Darwin/arm64)                              rel="blood";         expected="$BLOOD_MACOS_SHA256" ;;
    Linux/x86_64)                              rel="blood";         expected="$BLOOD_LINUX_SHA256" ;;
    Linux/aarch64|Linux/arm64)                 rel="blood";         expected="$BLOOD_LINUX_ARM64_SHA256" ;;
    MINGW*/x86_64|MSYS*/x86_64|CYGWIN*/x86_64) rel="bin/blood.exe"; expected="$BLOOD_WINDOWS_SHA256" ;;
    MINGW*|MSYS*|CYGWIN*)                      rel="bin/blood.exe"; expected="" ;;
    *)                                         rel="blood";         expected="" ;;
  esac
  local_bin="$ROOT/.toolchain/$BLOOD_TAG/$rel"
  if [ -x "$local_bin" ] || { [ "$rel" = "bin/blood.exe" ] && [ -f "$local_bin" ]; }; then
    BLOOD="$local_bin"
    return 0
  fi
  # Reuse a shared `blood toolchain install` copy only when its std-store and pinned SHA-256 match.
  if [ -n "${HOME:-}" ] && [ -n "$expected" ]; then
    for dir in "$HOME/.blood/toolchains/v$BLOOD_TAG" "$HOME/.blood/toolchains/$BLOOD_TAG"; do
      cand="$dir/$rel"
      if { [ -x "$cand" ] || { [ "$rel" = "bin/blood.exe" ] && [ -f "$cand" ]; }; } \
        && _sb_has_std_store "$cand" \
        && _sb_sha256_matches "$cand" "$expected"; then
        BLOOD="$cand"
        return 0
      fi
    done
  fi
  BLOOD="$local_bin"
}

if [ -n "${SWITCHBLADE_BLOOD:-}" ]; then
  BLOOD="$SWITCHBLADE_BLOOD"
else
  _sb_resolve_blood
fi

ensure_std_store() {
  local bdir store
  bdir="$(dirname "$BLOOD")"
  if [ -n "${BLOOD_STD_STORE:-}" ]; then
    store="$BLOOD_STD_STORE"
  elif [ -f "$bdir/std-store/sysroot.k2" ]; then
    store="$bdir/std-store"
  else
    store="$bdir/../share/blood/std-store"
  fi
  if [ ! -f "$store/sysroot.k2" ] || [ ! -d "$store/k2-std" ]; then
    echo "Missing Blood $BLOOD_TAG std-store. Run ./scripts/install-toolchain.sh." >&2
    return 1
  fi
  if [ -e "$ROOT/std/package.blood" ]; then
    echo "An old std/ package would shadow the pinned std-store. Move std/ aside before building." >&2
    return 1
  fi
  export BLOOD_STD_STORE="$store"
}
