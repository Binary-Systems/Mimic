#!/bin/bash
# Install EXOR, CoCo, Dragon, and APF launchers for a MATE session.
# Icons go in the user hicolor theme. Desktop files go in
# ~/.local/share/applications, on the Desktop, and on Cairo Dock when
# that dock is running. Commodore OS Vision uses this same layout.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
APP_DIR=${XDG_DATA_HOME:-$HOME/.local/share}/applications
ICON_ROOT=${XDG_DATA_HOME:-$HOME/.local/share}/icons/hicolor
DESKTOP_DIR=$(xdg-user-dir DESKTOP 2>/dev/null || echo "$HOME/Desktop")
BRAND=$ROOT/mimic/branding

if [ ! -x "$ROOT/mimic/bin/mimic" ]; then
  echo "install-linux-desktop: mimic is not built" >&2
  exit 1
fi

mkdir -p "$APP_DIR" "$HOME/.local/bin" "$DESKTOP_DIR" "$HOME/.local/share/mimic/branding"
cp "$BRAND"/* "$HOME/.local/share/mimic/branding/"

resize_icon() {
  local src=$1 dest=$2 size=$3
  if command -v convert >/dev/null 2>&1; then
    convert "$src" -resize ${size}x${size} "$dest"
  elif command -v sips >/dev/null 2>&1; then
    sips -z "$size" "$size" "$src" --out "$dest" >/dev/null
  else
    cp "$src" "$dest"
  fi
}

install_one() {
  local name=$1 cmd=$2 icon=$3 class=$4 comment=$5
  local bin=$ROOT/mimic/bin/$cmd
  if [ ! -x "$bin" ]; then
    bin=$ROOT/scripts/$cmd
  fi
  ln -sfn "$bin" "$HOME/.local/bin/$cmd"
  local size dir
  for size in 16 24 32 48 64 128 256 512; do
    dir=$ICON_ROOT/${size}x${size}/apps
    mkdir -p "$dir"
    resize_icon "$BRAND/$icon" "$dir/mimic-$name.png" "$size"
  done
  local desktop=$APP_DIR/mimic-$name.desktop
  cat > "$desktop" <<EOF
[Desktop Entry]
Version=1.0
Type=Application
Name=$name
GenericName=$comment
Comment=$comment
Exec=$bin
Icon=mimic-$name
Terminal=false
Categories=System;Emulator;
StartupNotify=true
StartupWMClass=$class
Keywords=Mimic;$name;
EOF
  chmod 644 "$desktop"
  local desk=$DESKTOP_DIR/mimic-$name.desktop
  cp "$desktop" "$desk"
  chmod 755 "$desk"
  gio set "$desk" metadata::trusted true >/dev/null 2>&1 || true

  if dbus-send --session --dest=org.cairodock.CairoDock --print-reply \
      /org/cairodock/CairoDock org.freedesktop.DBus.Peer.Ping >/dev/null 2>&1; then
    python3 - "$desktop" "$name" "$bin" "mimic-$name" "$class" <<'PY'
import sys
import dbus

desktop, name, binary, icon, wmclass = sys.argv[1:6]
bus = dbus.SessionBus()
dock = dbus.Interface(
    bus.get_object("org.cairodock.CairoDock", "/org/cairodock/CairoDock"),
    "org.cairodock.CairoDock",
)
existing = dock.GetProperties("type=Launcher & name=" + name)
if existing:
    added = existing[0]["config-file"]
    print("cairo-dock:", name, "already present")
else:
    added = dock.Add({"type": "Launcher", "config-file": desktop})
    print("cairo-dock:", added)
found = dock.GetProperties("type=Launcher & name=" + name)
launcher = found[0]["config-file"] if found else ""
print(launcher)
PY
    launcher=$(python3 - "$name" <<'PY'
import sys, os, dbus
name = sys.argv[1]
bus = dbus.SessionBus()
dock = dbus.Interface(
    bus.get_object("org.cairodock.CairoDock", "/org/cairodock/CairoDock"),
    "org.cairodock.CairoDock",
)
found = dock.GetProperties("type=Launcher & name=" + name)
print(found[0]["config-file"] if found else "")
PY
)
    if [ -n "$launcher" ]; then
      conf=$HOME/.config/cairo-dock/current_theme/launchers/$launcher
      if [ -f "$conf" ]; then
        sed -i \
          -e "s|^Name=.*|Name=$name|" \
          -e "s|^Icon=.*|Icon=mimic-$name|" \
          -e "s|^Exec=.*|Exec=$bin|" \
          -e "s|^StartupWMClass=.*|StartupWMClass=$class|" \
          "$conf"
        python3 - "$conf" <<'PY'
import sys, dbus
bus = dbus.SessionBus()
dock = dbus.Interface(
    bus.get_object("org.cairodock.CairoDock", "/org/cairodock/CairoDock"),
    "org.cairodock.CairoDock",
)
dock.Reload("config-file=" + sys.argv[1])
PY
      fi
    fi
  fi
  echo "installed $name launcher"
  echo "  $desktop"
  echo "  $desk"
}

make -C "$ROOT/mimic" systems mimicVM mimic >/dev/null
gtk-update-icon-cache -f -t "$ICON_ROOT" >/dev/null 2>&1 || true
install_one EXOR EXOR exor-icon.png EXOR "Motorola EXORciser"
install_one CoCo CoCo coco3-icon.png CoCo "Tandy Color Computer 3"
install_one Dragon Dragon dragon-icon.png Dragon "Dragon 64"
install_one APF APF apf-icon.png APF "APF Imagination Machine"
if [ ! "$HOME/.local/bin/CoCo" -ef "$HOME/.local/bin/Coco" ] 2>/dev/null; then
  ln -sfn CoCo "$HOME/.local/bin/Coco"
fi
update-desktop-database "$APP_DIR" >/dev/null 2>&1 || true
gtk-update-icon-cache -f -t "$ICON_ROOT" >/dev/null 2>&1 || true
echo "Linux launchers installed"
