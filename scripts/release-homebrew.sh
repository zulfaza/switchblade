#!/bin/sh
# Renders the Homebrew cask anomalyco/tap/switchblade
# (anomalyco/homebrew-tap, Casks/switchblade.rb) from
# packaging/homebrew/switchblade.rb, without secrets. The Release workflow's
# Homebrew job pushes it with .github/release/push-homebrew.sh.
#
#   release-homebrew.sh render <version> <dmg-url> <sha256> <out>
#
# The DMG URL is the release service's macos-arm64-dmg file.
set -eu

root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
usage() {
  echo "Usage: $0 render <version> <dmg-url> <sha256> <out>" >&2
  exit 1
}

case "${1:-}" in
  render)
    [ $# -eq 5 ] || usage
    version=$2 url=$3 sha256=$4 out=$5
    printf '%s\n' "$version" | grep -Eq '^[0-9]+\.[0-9]+\.[0-9]+(-(beta|dev)\.[0-9]+)?$'
    printf '%s\n' "$sha256" | grep -Eq '^[0-9a-f]{64}$'
    expected_url="https://anoma.ly/release/switchblade/files/$sha256/Switchblade-$version-macos-arm64.dmg"
    if [ "$url" != "$expected_url" ]; then
      echo "Unexpected DMG URL: $url (expected $expected_url)" >&2
      exit 1
    fi
    # Interpolate #{version} in the filename so Homebrew audits it as versioned.
    cask_url="https://anoma.ly/release/switchblade/files/$sha256/Switchblade-#{version}-macos-arm64.dmg"
    sed -e "s|@VERSION@|$version|" -e "s|@SHA256@|$sha256|" -e "s|@URL@|$cask_url|" \
      "$root/packaging/homebrew/switchblade.rb" > "$out"
    if grep -q '@[A-Z0-9_]*@' "$out"; then
      echo "The cask has an unfilled placeholder." >&2
      exit 1
    fi
    echo "$out"
    ;;
  *) usage ;;
esac
