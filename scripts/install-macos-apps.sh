#!/bin/bash
# Install clickable EXOR, CoCo, Dragon, and APF apps for macOS.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
APP_DIR=${MIMIC_APP_DIR:-$HOME/Applications}
BRAND=$ROOT/mimic/branding

need() {
  if [ ! -x "$1" ]; then
    echo "install-macos-apps: $1 is not built" >&2
    exit 1
  fi
}

need "$ROOT/mimic/bin/mimic"
need "$ROOT/scripts/EXOR"
mkdir -p "$APP_DIR"

make_icns() {
  local png=$1 dest=$2
  local set
  set=$(mktemp -d /tmp/mimic-iconset-XXXX)/icon.iconset
  mkdir -p "$set"
  sips -z 16 16 "$png" --out "$set/icon_16x16.png" >/dev/null
  sips -z 32 32 "$png" --out "$set/icon_16x16@2x.png" >/dev/null
  sips -z 32 32 "$png" --out "$set/icon_32x32.png" >/dev/null
  sips -z 64 64 "$png" --out "$set/icon_32x32@2x.png" >/dev/null
  sips -z 128 128 "$png" --out "$set/icon_128x128.png" >/dev/null
  sips -z 256 256 "$png" --out "$set/icon_128x128@2x.png" >/dev/null
  sips -z 256 256 "$png" --out "$set/icon_256x256.png" >/dev/null
  sips -z 512 512 "$png" --out "$set/icon_256x256@2x.png" >/dev/null
  sips -z 512 512 "$png" --out "$set/icon_512x512.png" >/dev/null
  cp "$png" "$set/icon_512x512@2x.png"
  iconutil -c icns "$set" -o "$dest"
  rm -rf "$(dirname "$set")"
}

install_app() {
  local name=$1 cmd=$2 icon=$3
  local app=$APP_DIR/$name.app
  rm -rf "$app"
  mkdir -p "$app/Contents/MacOS" "$app/Contents/Resources"
  make_icns "$BRAND/$icon" "$app/Contents/Resources/$name.icns"
  cat > "$app/Contents/Info.plist" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>CFBundleName</key><string>$name</string>
  <key>CFBundleDisplayName</key><string>$name</string>
  <key>CFBundleIdentifier</key><string>com.binary-systems.mimic.$name</string>
  <key>CFBundleVersion</key><string>1.0</string>
  <key>CFBundlePackageType</key><string>APPL</string>
  <key>CFBundleExecutable</key><string>$name</string>
  <key>CFBundleIconFile</key><string>$name</string>
  <key>LSMinimumSystemVersion</key><string>10.15</string>
  <key>NSHighResolutionCapable</key><true/>
</dict>
</plist>
EOF
  cat > "$app/Contents/MacOS/$name" <<EOF
#!/bin/sh
export MIMIC_BRAND="$BRAND"
if [ -x "$ROOT/bin/$cmd" ]; then
  exec "$ROOT/bin/$cmd" "\$@"
fi
if [ -x "$ROOT/mimic/bin/$cmd" ]; then
  exec "$ROOT/mimic/bin/$cmd" "\$@"
fi
exec "$ROOT/scripts/$cmd" "\$@"
EOF
  chmod +x "$app/Contents/MacOS/$name"
  echo "installed $app"
}

make -C "$ROOT" >/dev/null
install_app EXOR EXOR exor-icon.png
install_app CoCo CoCo coco3-icon.png
install_app Dragon Dragon dragon-icon.png
install_app APF APF apf-icon.png
echo "Mac apps are in $APP_DIR"
