#!/usr/bin/env bash
set -euo pipefail

if [ "$#" -ne 2 ]; then
  echo "usage: $0 <WiiRecomp_Studio> <output.AppImage>" >&2
  exit 2
fi

exe="$1"
out="$2"
[ -s "$exe" ] || { echo "Studio executable not found: $exe" >&2; exit 1; }
if [ "$(od -An -tx1 -N4 "$exe" | tr -d ' \n')" != "7f454c46" ]; then
  echo "Not a native ELF executable: $exe" >&2
  exit 1
fi

script_dir="$(cd "$(dirname "$0")" && pwd)"
repo_root="$(cd "$script_dir/../.." && pwd)"
cache="${WII_APPIMAGE_CACHE:-$repo_root/build/appimage-cache}"
mkdir -p "$cache"
cache="$(cd "$cache" && pwd)"

deploy_version="1-alpha-20251107-1"
deploy_archive="linuxdeploy-x86_64.AppImage"
deploy_sha256="c20cd71e3a4e3b80c3483cef793cda3f4e990aca14014d23c544ca3ce1270b4d"
deploy_url="https://github.com/linuxdeploy/linuxdeploy/releases/download/${deploy_version}/${deploy_archive}"

runtime_version="20251108"
runtime_archive="runtime-x86_64"
runtime_sha256="2fca8b443c92510f1483a883f60061ad09b46b978b2631c807cd873a47ec260d"
runtime_url="https://github.com/AppImage/type2-runtime/releases/download/${runtime_version}/${runtime_archive}"

tool_version="1.9.1"
tool_archive="appimagetool-${tool_version}-x86_64.AppImage"
tool_sha256="ed4ce84f0d9caff66f50bcca6ff6f35aae54ce8135408b3fa33abfc3cb384eb0"
tool_url="https://github.com/AppImage/appimagetool/releases/download/${tool_version}/${tool_archive}"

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

fetch "$deploy_url" "$cache/$deploy_archive" "$deploy_sha256"
fetch "$runtime_url" "$cache/$runtime_archive" "$runtime_sha256"
fetch "$tool_url" "$cache/$tool_archive" "$tool_sha256"
chmod +x "$cache/$deploy_archive" "$cache/$tool_archive"

qt_plugins="${QT_PLUGINS_DIR:-}"
if [ -z "$qt_plugins" ] && command -v qmake6 >/dev/null 2>&1; then
  qt_plugins="$(qmake6 -query QT_INSTALL_PLUGINS 2>/dev/null || true)"
fi
if [ -z "$qt_plugins" ] || [ ! -f "$qt_plugins/platforms/libqxcb.so" ]; then
  qxcb="$(find /usr/lib /usr/lib64 /usr/lib/x86_64-linux-gnu \
    -path '*/qt6/plugins/platforms/libqxcb.so' 2>/dev/null | head -n 1 || true)"
  if [ -n "$qxcb" ]; then
    qt_plugins="$(dirname "$(dirname "$qxcb")")"
  fi
fi
if [ -z "$qt_plugins" ] || [ ! -f "$qt_plugins/platforms/libqxcb.so" ]; then
  echo "Qt6 xcb platform plugin not found; set QT_PLUGINS_DIR" >&2
  exit 1
fi

work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
appdir="$work/AppDir"
mkdir -p "$appdir/usr/bin" \
  "$appdir/usr/plugins/platforms" \
  "$appdir/usr/plugins/tls" \
  "$appdir/usr/plugins/xcbglintegrations"
cp "$exe" "$appdir/usr/bin/WiiRecomp_Studio"
chmod +x "$appdir/usr/bin/WiiRecomp_Studio"
cp "$qt_plugins/platforms/libqxcb.so" "$appdir/usr/plugins/platforms/"
if [ -f "$qt_plugins/tls/libqopensslbackend.so" ]; then
  cp "$qt_plugins/tls/libqopensslbackend.so" "$appdir/usr/plugins/tls/"
fi
cp "$qt_plugins"/xcbglintegrations/libqxcb-*.so "$appdir/usr/plugins/xcbglintegrations/" 2>/dev/null || true

{
  printf '<svg xmlns="http://www.w3.org/2000/svg" width="256" height="256" viewBox="0 0 256 256">\n'
  printf '  <image width="256" height="256" preserveAspectRatio="xMidYMid meet" href="data:image/jpeg;base64,'
  base64 -w0 "$repo_root/assets/logo.jpeg"
  printf '"/>\n</svg>\n'
} > "$work/wii-recomp-studio.svg"

deploy_args=(
  --appdir "$appdir"
  --executable "$appdir/usr/bin/WiiRecomp_Studio"
  --desktop-file "$script_dir/wii-recomp-studio.desktop"
  --icon-file "$work/wii-recomp-studio.svg"
  --custom-apprun "$script_dir/AppRun"
)
for plugin in "$appdir/usr/plugins/platforms/libqxcb.so" \
              "$appdir/usr/plugins/tls/libqopensslbackend.so" \
              "$appdir"/usr/plugins/xcbglintegrations/libqxcb-*.so; do
  if [ -f "$plugin" ]; then
    deploy_args+=(--deploy-deps-only "$plugin")
  fi
done

mkdir -p "$work/bin"
ln -s "$cache/$deploy_archive" "$work/bin/linuxdeploy"
PATH="$work/bin:$PATH" APPIMAGE_EXTRACT_AND_RUN=1 ARCH=x86_64 NO_STRIP=1 \
  linuxdeploy "${deploy_args[@]}"

cat > "$appdir/usr/bin/qt.conf" <<'EOF'
[Paths]
Plugins = ../plugins
Libraries = ../lib
EOF

out_dir="$(dirname "$out")"
mkdir -p "$out_dir"
out_dir="$(cd "$out_dir" && pwd)"
out="$out_dir/$(basename "$out")"
rm -f "$out"

ARCH=x86_64 APPIMAGE_EXTRACT_AND_RUN=1 "$cache/$tool_archive" \
  --runtime-file "$cache/$runtime_archive" "$appdir" "$out"
