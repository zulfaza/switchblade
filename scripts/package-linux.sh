#!/usr/bin/env bash
# Package a Linux x86_64 release executable as AppImage, .deb, and .rpm.
#
#   scripts/package-linux.sh <executable> <output-dir>
#
# Reads SWITCHBLADE_VERSION (default: VERSION) and SWITCHBLADE_BUILD_CHANNEL
# (default: local). Writes into <output-dir>:
#   switchblade-<version>-linux-x64.AppImage
#   switchblade-<version>-linux-x64.deb
#   switchblade-<version>-linux-x64.rpm
set -euo pipefail

if [ $# -ne 2 ]; then
  echo "usage: scripts/package-linux.sh <executable> <output-dir>" >&2
  exit 2
fi

bin=$(realpath "$1")
mkdir -p "$2"
out=$(realpath "$2")
repo_root=$(realpath "$(dirname "$0")/..")

default_ver="0.1.0"
if [ -f "$repo_root/VERSION" ]; then
  default_ver=$(tr -d '[:space:]' < "$repo_root/VERSION")
fi
version="${SWITCHBLADE_VERSION:-$default_ver}"
channel="${SWITCHBLADE_BUILD_CHANNEL:-local}"
expected="switchblade $version ($channel)"

for cmd in curl sha256sum objdump mksquashfs rpmbuild rpm dpkg-deb; do
  command -v "$cmd" >/dev/null 2>&1 || {
    echo "package-linux.sh: missing required tool: $cmd" >&2
    exit 1
  }
done

[ -f "$bin" ] && [ -x "$bin" ] || {
  echo "package-linux.sh: executable not found or not executable: $bin" >&2
  exit 1
}
[ "$(head -c 4 "$bin" | od -An -tx1 | tr -d ' \n')" = "7f454c46" ] || {
  echo "package-linux.sh: $bin is not an ELF binary" >&2
  exit 1
}
actual=$("$bin" --version)
if [ "$actual" != "$expected" ]; then
  echo "package-linux.sh: version mismatch: got '$actual', expected '$expected'" >&2
  exit 1
fi

# Use the versions the executable imports. The build host may have a newer libc.
glibc_min=$(objdump -T "$bin" | sed -nE 's/.*\*UND\*.*\(GLIBC_([0-9.]+)\).*/\1/p' | sort -uV | tail -n 1)
[[ "$glibc_min" =~ ^[0-9]+(\.[0-9]+)+$ ]] || {
  echo "package-linux.sh: no versioned glibc imports in $bin" >&2
  exit 1
}

machine=$(uname -m)
case "$machine" in
  x86_64)
    arch=x64
    deb_arch=amd64
    runtime_sha=2fca8b443c92510f1483a883f60061ad09b46b978b2631c807cd873a47ec260d
    ;;
  *)
    echo "package-linux.sh: unsupported architecture: $machine" >&2
    exit 1
    ;;
esac

icon_src="$repo_root/assets/AppIcon-1024.png"
[ -f "$icon_src" ] || {
  echo "package-linux.sh: missing icon $icon_src" >&2
  exit 1
}

stem="$out/switchblade-$version-linux-$arch"
work=$(mktemp -d "$out/.package.XXXXXXXX")
trap 'rm -rf "$work"' EXIT

root="$work/root"
icon="share/icons/hicolor/1024x1024/apps/switchblade.png"
icon_512="share/icons/hicolor/512x512/apps/switchblade.png"
icon_512_2x="share/icons/hicolor/512x512@2/apps/switchblade.png"
icon_512_src="$repo_root/assets/icons/vamp.png"
desktop="share/applications/switchblade.desktop"
copyright="share/doc/switchblade/copyright"

install -Dm755 "$bin" "$root/usr/bin/switchblade"
# hicolor-icon-theme's index.theme lists 512x512 and 512x512@2 (not 1024x1024);
# keep 1024x1024 as well for compatibility with existing package checks.
install -Dm644 "$icon_src" "$root/usr/$icon"
install -Dm644 "$icon_src" "$root/usr/$icon_512_2x"
[ -f "$icon_512_src" ] && install -Dm644 "$icon_512_src" "$root/usr/$icon_512"
install -Dm644 "$repo_root/LICENSE" "$root/usr/$copyright"
printf '\nWebAssembly runtime\n\n' >> "$root/usr/$copyright"
cat "$repo_root/libs/bwasm/LICENSE" >> "$root/usr/$copyright"
printf '\nEmoji keywords (Unicode CLDR)\n\n' >> "$root/usr/$copyright"
cat "$repo_root/src/emoji/UNICODE-LICENSE" >> "$root/usr/$copyright"
mkdir -p "$root/usr/share/applications"
cat > "$root/usr/$desktop" <<'EOF'
[Desktop Entry]
Type=Application
Name=Switchblade
Comment=Fast native launcher
Exec=switchblade %u
Icon=switchblade
Terminal=false
Categories=Utility;
MimeType=x-scheme-handler/switchblade;
StartupNotify=false
StartupWMClass=switchblade
EOF
chmod 0644 "$root/usr/$desktop"

# 1. Type 2 AppImage: pinned AppImage runtime + squashfs AppDir.
curl --fail --location --silent --show-error --retry 3 \
  "https://github.com/AppImage/type2-runtime/releases/download/20251108/runtime-$machine" \
  -o "$work/runtime"
echo "$runtime_sha  $work/runtime" | sha256sum --check --status
mkdir -p "$work/AppDir"
cp -al "$root/usr" "$work/AppDir/"
ln -s usr/bin/switchblade "$work/AppDir/AppRun"
ln -s "usr/$icon" "$work/AppDir/switchblade.png"
ln -s "usr/$icon" "$work/AppDir/.DirIcon"
ln -s "usr/$desktop" "$work/AppDir/switchblade.desktop"
mksquashfs "$work/AppDir" "$work/app.squashfs" -root-owned -noappend -comp gzip -no-progress >/dev/null
cat "$work/runtime" "$work/app.squashfs" > "$stem.AppImage"
chmod 0755 "$stem.AppImage"
appimage_ver=$(cd "$work" && "$stem.AppImage" --appimage-extract-and-run --version)
if [ "$appimage_ver" != "$expected" ]; then
  echo "package-linux.sh: AppImage version mismatch: got '$appimage_ver', expected '$expected'" >&2
  exit 1
fi

# Tilde sorts prereleases before stable, and neither deb nor rpm allows '-' in
# the upstream version: 0.1.0-dev.42 becomes 0.1.0~dev.42.
pkg_version=${version/-/\~}
pkg_version=${pkg_version//-/.}

# 2. RPM package (Fedora / openSUSE).
mkdir -p "$work/rpm"
cat > "$work/switchblade.spec" <<EOF
Name: switchblade
Version: $pkg_version
Release: 1
Summary: Fast native launcher by Anomaly
License: MIT
URL: https://github.com/anomalyco/switchblade
AutoReqProv: no
Requires: glibc >= $glibc_min, libgcc_s.so.1()(64bit)
Requires: libcairo.so.2()(64bit), libpng16.so.16()(64bit), libharfbuzz.so.0()(64bit), libfontconfig.so.1()(64bit), libfreetype.so.6()(64bit), libwayland-client.so.0()(64bit), libxkbcommon.so.0()(64bit), libxcb.so.1()(64bit), libvulkan.so.1()(64bit), curl
Recommends: wl-clipboard, xclip, xdg-utils, libnotify

%description
Switchblade is a fast native launcher for Linux (Wayland/X11 + Vulkan).

%install
mkdir -p "%{buildroot}"
cp -a "$root/usr" "%{buildroot}/"

%files
%license /usr/$copyright
/usr/bin/switchblade
/usr/$icon
/usr/$icon_512_2x
$( [ -f "$icon_512_src" ] && printf '/usr/%s' "$icon_512" )
/usr/$desktop

%post
if command -v gtk-update-icon-cache >/dev/null 2>&1; then
  gtk-update-icon-cache -q -t -f /usr/share/icons/hicolor || true
fi
if command -v update-desktop-database >/dev/null 2>&1; then
  update-desktop-database -q /usr/share/applications || true
fi

%postun
if command -v gtk-update-icon-cache >/dev/null 2>&1; then
  gtk-update-icon-cache -q -t -f /usr/share/icons/hicolor || true
fi
if command -v update-desktop-database >/dev/null 2>&1; then
  update-desktop-database -q /usr/share/applications || true
fi
EOF
rpmbuild -bb --define "_topdir $work/rpm" --define 'debug_package %{nil}' --define '__strip /bin/true' "$work/switchblade.spec"
cp "$work/rpm/RPMS/$machine/"*.rpm "$stem.rpm"
rpm_files=$(rpm -qp --list "$stem.rpm")
grep -Fxq /usr/bin/switchblade <<< "$rpm_files"
grep -Fxq "/usr/$desktop" <<< "$rpm_files"
grep -Fxq "/usr/$icon" <<< "$rpm_files"
[ "$(rpm -qp --queryformat '%{LICENSE}' "$stem.rpm")" = MIT ]
rpm_licenses=$(rpm -qp --list --licensefiles "$stem.rpm")
grep -Fxq "/usr/$copyright" <<< "$rpm_licenses"

# 3. DEB package (Debian / Ubuntu).
mkdir -p "$root/DEBIAN"
cat > "$root/DEBIAN/control" <<EOF
Package: switchblade
Version: $pkg_version
Architecture: $deb_arch
Section: utils
Priority: optional
Maintainer: Anomaly <support@anoma.ly>
Homepage: https://github.com/anomalyco/switchblade
Depends: libc6 (>= $glibc_min), libgcc-s1, libcairo2, libpng16-16t64 | libpng16-16, libharfbuzz0b, libfontconfig1, libfreetype6, libwayland-client0, libxkbcommon0, libxcb1, libvulkan1, curl
Recommends: mesa-vulkan-drivers, wl-clipboard, xclip, xdg-utils, libnotify-bin
Description: Fast native launcher by Anomaly
 Switchblade is a fast native launcher for Linux (Wayland/X11 + Vulkan).
EOF
cat > "$root/DEBIAN/postinst" <<'EOF'
#!/bin/sh
set -e
if [ "${1:-}" = "configure" ]; then
  if command -v gtk-update-icon-cache >/dev/null 2>&1; then
    gtk-update-icon-cache -q -t -f /usr/share/icons/hicolor || true
  fi
  if command -v update-desktop-database >/dev/null 2>&1; then
    update-desktop-database -q /usr/share/applications || true
  fi
fi
EOF
cat > "$root/DEBIAN/postrm" <<'EOF'
#!/bin/sh
set -e
if [ "${1:-}" = "remove" ] || [ "${1:-}" = "purge" ]; then
  if command -v gtk-update-icon-cache >/dev/null 2>&1; then
    gtk-update-icon-cache -q -t -f /usr/share/icons/hicolor || true
  fi
  if command -v update-desktop-database >/dev/null 2>&1; then
    update-desktop-database -q /usr/share/applications || true
  fi
fi
EOF
chmod 0755 "$root/DEBIAN/postinst" "$root/DEBIAN/postrm"
dpkg-deb --root-owner-group --build "$root" "$stem.deb"
dpkg-deb --extract "$stem.deb" "$work/installed"
deb_ver=$("$work/installed/usr/bin/switchblade" --version)
if [ "$deb_ver" != "$expected" ]; then
  echo "package-linux.sh: deb binary version mismatch: got '$deb_ver', expected '$expected'" >&2
  exit 1
fi
grep -Fxq "Exec=switchblade %u" "$work/installed/usr/$desktop"
grep -Fxq "MimeType=x-scheme-handler/switchblade;" "$work/installed/usr/$desktop"
cmp "$root/usr/$copyright" "$work/installed/usr/$copyright"

ls -lh "$stem.AppImage" "$stem.deb" "$stem.rpm"
