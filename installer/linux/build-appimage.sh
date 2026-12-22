#!/usr/bin/env bash
set -euo pipefail

if [ "$#" -ne 2 ]; then
  echo "usage: $0 <WiiRecomp_Studio.exe> <output.AppImage>" >&2
  exit 2
fi

exe="$1"
out="$2"
[ -s "$exe" ] || { echo "Studio executable not found: $exe" >&2; exit 1; }

script_dir="$(cd "$(dirname "$0")" && pwd)"
repo_root="$(cd "$script_dir/../.." && pwd)"
cache="${WII_APPIMAGE_CACHE:-$repo_root/build/appimage-cache}"
mkdir -p "$cache"

wine_version="11.23"
wine_archive="wine-${wine_version}-staging-amd64.tar.xz"
wine_sha256="bb412017e246bd2376849645d195557faa8e93faf99e57b1d7a2a1156df04771"
wine_url="https://github.com/Kron4ek/Wine-Builds/releases/download/${wine_version}/${wine_archive}"

tool_version="1.9.1"
tool_archive="appimagetool-${tool_version}-x86_64.AppImage"
tool_sha256="ed4ce84f0d9caff66f50bcca6ff6f35aae54ce8135408b3fa33abfc3cb384eb0"
tool_url="https://github.com/AppImage/appimagetool/releases/download/${tool_version}/appimagetool-x86_64.AppImage"

fetch() {
  local url="$1" dest="$2" sha="$3"
  if [ -f "$dest" ] && printf '%s  %s\n' "$sha" "$dest" | sha256sum -c --status; then
    return
  fi
  echo "Downloading $(basename "$dest")..."
  curl -fsSL --retry 3 -o "$dest.tmp" "$url"
  if ! printf '%s  %s\n' "$sha" "$dest.tmp" | sha256sum -c --status; then
    rm -f "$dest.tmp"
    echo "Checksum mismatch: $dest" >&2
    exit 1
  fi
  mv "$dest.tmp" "$dest"
}

fetch "$wine_url" "$cache/$wine_archive" "$wine_sha256"
fetch "$tool_url" "$cache/$tool_archive" "$tool_sha256"

wine_dir="$cache/wine-${wine_version}"
if [ ! -x "$wine_dir/bin/wine" ]; then
  rm -rf "$wine_dir"
  mkdir -p "$wine_dir"
  tar -xJf "$cache/$wine_archive" -C "$wine_dir" --strip-components=1 \
    --exclude='*/include' \
    --exclude='*/lib/wine/i386-*' \
    --exclude='*/share/man' \
    --exclude='*/share/applications'
fi

appdir="$(mktemp -d)"
trap 'rm -rf "$appdir"' EXIT

mkdir -p "$appdir/usr/bin" "$appdir/usr/lib" \
  "$appdir/usr/share/applications" \
  "$appdir/usr/share/icons/hicolor/scalable/apps"
cp "$exe" "$appdir/usr/bin/WiiRecomp_Studio.exe"
cp -a "$wine_dir" "$appdir/usr/lib/wine"
cp "$script_dir/AppRun" "$appdir/AppRun"
cp "$script_dir/wii-recomp-studio.desktop" "$appdir/wii-recomp-studio.desktop"
cp "$script_dir/wii-recomp-studio.desktop" "$appdir/usr/share/applications/wii-recomp-studio.desktop"
{
  printf '<svg xmlns="http://www.w3.org/2000/svg" width="256" height="256" viewBox="0 0 256 256">\n'
  printf '  <image width="256" height="256" preserveAspectRatio="xMidYMid meet" href="data:image/jpeg;base64,'
  base64 -w0 "$repo_root/assets/logo.jpeg"
  printf '"/>\n</svg>\n'
} > "$appdir/wii-recomp-studio.svg"
cp "$appdir/wii-recomp-studio.svg" "$appdir/usr/share/icons/hicolor/scalable/apps/wii-recomp-studio.svg"
chmod +x "$appdir/AppRun"

out_dir="$(dirname "$out")"
mkdir -p "$out_dir"
out_dir="$(cd "$out_dir" && pwd)"
out="$out_dir/$(basename "$out")"
rm -f "$out"

tool="$cache/$tool_archive"
chmod +x "$tool"
ARCH=x86_64 "$tool" --appimage-extract-and-run "$appdir" "$out"
