# Keep the compiler beside the sealed standard library from the same release.
BLOOD_TAG="0.0.27"
BLOOD_COMMIT="635fdfc3b31d20361847ba01d5da6d3fd8193937"
BLOOD_MACOS_TAR_SHA256="cc95dee3f8a31e936fe7514a99278d6b0498cbb72079a117b37cb08515e1ce2a"
BLOOD_LINUX_TAR_SHA256="cf8ed8424b7a6bf28425c3464ba9f4d4c005bd0a3c424a14df612ece0e28878a"
BLOOD_LINUX_ARM64_TAR_SHA256="ad4bcbe4fe12e65ca046b0d20f3ee0da6071c7149c9a466cf1626da9133971a8"
BLOOD_WINDOWS_ZIP_SHA256="38552892462cdf22eb3e1cf50a91ad9946105e298c2b87b2864ae0acc6eb0051"
BLOOD_MACOS_SHA256="46658db85fb6f459f9c483be2286b0ebd7692dee026e1f2144df73248adda9cc"
BLOOD_LINUX_SHA256="56875836675404255cedcf0958773d954955e3f8b75611410aecd569285cbf6f"
BLOOD_LINUX_ARM64_SHA256="2a465369aabbd08b85da8160332bdd8f6538a363c000b06d34d0f74253cd8920"
BLOOD_WINDOWS_SHA256="161fd80cb00db60b481deeab6209e09143ab60dff1ece01ba8898e1ee0c79fa1"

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
