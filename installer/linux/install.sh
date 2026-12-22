#!/usr/bin/env bash
set -euo pipefail

usage() {
  cat <<'EOF'
usage: install.sh [--appimage PATH | --binary PATH] [--prefix DIR] [--no-desktop]
       install.sh --uninstall [--prefix DIR]

Installs WiiRecomp Studio for the current user (default prefix: ~/.local).
  --prefix DIR    installation prefix (binary in DIR/bin, desktop entry in DIR/share)
  --no-desktop    skip the .desktop entry and icon
  --uninstall     remove a previous installation from the same prefix
EOF
}

script_dir="$(cd "$(dirname "$0")" && pwd)"
repo_root="$(cd "$script_dir/../.." && pwd)"

source=""
prefix="${HOME:-/tmp}/.local"
desktop=1
uninstall=0

while [ "$#" -gt 0 ]; do
  case "$1" in
    --appimage|--binary)
      [ "$#" -ge 2 ] || { echo "missing argument for $1" >&2; exit 2; }
      source="$2"; shift 2 ;;
    --prefix)
      [ "$#" -ge 2 ] || { echo "missing argument for --prefix" >&2; exit 2; }
      prefix="$2"; shift 2 ;;
    --no-desktop)
      desktop=0; shift ;;
    --uninstall)
      uninstall=1; shift ;;
    -h|--help)
      usage; exit 0 ;;
    *)
      echo "unknown option: $1" >&2; usage >&2; exit 2 ;;
  esac
done

case "$prefix" in
  /*) ;;
  *) prefix="$PWD/$prefix" ;;
esac

dest="$prefix/bin/WiiRecomp_Studio"
desktop_file="$prefix/share/applications/wii-recomp-studio.desktop"
icon_svg="$prefix/share/icons/hicolor/scalable/apps/wii-recomp-studio.svg"
icon_jpeg="$prefix/share/icons/hicolor/256x256/apps/wii-recomp-studio.jpeg"

if [ "$uninstall" -eq 1 ]; then
  rm -f "$dest" "$desktop_file" "$icon_svg" "$icon_jpeg"
  echo "Removed WiiRecomp Studio from $prefix"
  exit 0
fi

if [ -z "$source" ]; then
  for candidate in \
    "$repo_root/build/appimage/WiiRecomp_Studio-x86_64.AppImage" \
    "$repo_root/build-linux/Release/WiiRecomp_Studio"; do
    if [ -f "$candidate" ]; then source="$candidate"; break; fi
  done
fi
[ -n "$source" ] && [ -f "$source" ] || {
  echo "Studio binary or AppImage not found; pass --appimage PATH or --binary PATH" >&2
  exit 1
}

mkdir -p "$prefix/bin"
cp "$source" "$dest"
chmod 755 "$dest"
echo "Installed: $dest"

if [ "$desktop" -eq 1 ]; then
  mkdir -p "$(dirname "$desktop_file")"
  icon=""
  logo="$repo_root/assets/logo.jpeg"
  if [ -f "$logo" ] && command -v base64 >/dev/null 2>&1; then
    mkdir -p "$(dirname "$icon_svg")"
    {
      printf '<svg xmlns="http://www.w3.org/2000/svg" width="256" height="256" viewBox="0 0 256 256">\n'
      printf '  <image width="256" height="256" preserveAspectRatio="xMidYMid meet" href="data:image/jpeg;base64,'
      base64 -w0 "$logo"
      printf '"/>\n</svg>\n'
    } > "$icon_svg"
    icon="$icon_svg"
  elif [ -f "$logo" ]; then
    mkdir -p "$(dirname "$icon_jpeg")"
    cp "$logo" "$icon_jpeg"
    icon="$icon_jpeg"
  fi
  {
    printf '[Desktop Entry]\n'
    printf 'Type=Application\n'
    printf 'Name=WiiRecomp Studio\n'
    printf 'Comment=Static recompilation for Wii games\n'
    printf 'Exec="%s"\n' "$dest"
    [ -n "$icon" ] && printf 'Icon=%s\n' "$icon"
    printf 'Categories=Development;\n'
    printf 'Terminal=false\n'
  } > "$desktop_file"
  echo "Desktop entry: $desktop_file"
fi
