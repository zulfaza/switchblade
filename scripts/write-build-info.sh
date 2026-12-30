#!/usr/bin/env bash
# Stamp src/build_info.blood from SWITCHBLADE_VERSION / SWITCHBLADE_BUILD_CHANNEL / SWITCHBLADE_URL_SCHEME.
# Shared by scripts/build.sh, scripts/build-linux.sh, and scripts/build-windows.sh so all platforms write
# identical bytes; with no argument and no matching environment variable set, it leaves the file alone.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"

DEFAULT_VER="0.1.0"
if [ -f "$ROOT/VERSION" ]; then
  DEFAULT_VER="$(tr -d '[:space:]' < "$ROOT/VERSION")"
fi
VERSION="${1:-${SWITCHBLADE_VERSION:-}}"
CHANNEL="${2:-${SWITCHBLADE_BUILD_CHANNEL:-}}"
URL_SCHEME="${3:-${SWITCHBLADE_URL_SCHEME:-}}"
[ -n "$VERSION" ] || [ -n "$CHANNEL" ] || [ -n "$URL_SCHEME" ] || exit 0
VERSION="${VERSION:-$DEFAULT_VER}"
CHANNEL="${CHANNEL:-local}"
URL_SCHEME="${URL_SCHEME:-switchblade}"

cat > "$ROOT/src/build_info.blood" <<BUILDINFO
/// Build-time release metadata for Switchblade. Local builds keep these defaults;
/// \`scripts/build.sh\` overrides \`SWITCHBLADE_VERSION\`, \`SWITCHBLADE_BUILD_CHANNEL\`, and \`SWITCHBLADE_URL_SCHEME\`.
namespace switchblade

pub const SWITCHBLADE_VERSION: str = "$VERSION"
pub const SWITCHBLADE_BUILD_CHANNEL: str = "$CHANNEL"
pub const SWITCHBLADE_URL_SCHEME: str = "$URL_SCHEME"
priv const SWITCHBLADE_RELEASE_SERVICE: str = "https://anoma.ly/release"
priv const SWITCHBLADE_RELEASE_APP: str = "switchblade"
priv const SWITCHBLADE_RELEASE_ARTIFACT: str = "desktop"
priv const SWITCHBLADE_RELEASE_TARGET: str = "macos-arm64"
priv const SWITCHBLADE_LINUX_TARGET: str = "linux-x64"
priv const SWITCHBLADE_WINDOWS_TARGET: str = "windows-x64"
priv const SWITCHBLADE_RELEASE_TEAM: str = "5NZ4Q7NXJ4"
priv const SWITCHBLADE_LINUX_TEAM: str = "linux"
priv const SWITCHBLADE_WINDOWS_TEAM: str = "windows"
BUILDINFO

# Keep the embedded offline release notes in sync with changelog/*.md across all platform builds.
if [ -f "$ROOT/tools/gen_changelog.blood" ] && [ -d "$ROOT/changelog" ]; then
  # shellcheck source=scripts/toolchain.sh
  . "$ROOT/scripts/toolchain.sh"
  if { [ -x "$BLOOD" ] || [ -f "$BLOOD" ]; } && ensure_std_store; then
    (cd "$ROOT" && "$BLOOD" run tools/gen_changelog.blood)
  fi
fi
