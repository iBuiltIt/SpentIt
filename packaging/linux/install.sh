#!/bin/sh
# Per-user iSpentIt installer. tools/package.py writes the payload offset and
# appends the archive. Run it with: sh iSpentIt-setup.run
set -eu

launch=1
if [ "${1:-}" = "--no-launch" ]; then
  launch=0
fi

if [ -z "${HOME:-}" ]; then
  echo "iSpentIt could not find your home folder." >&2
  exit 1
fi

# Keep program files separate from persistent document locks.
prefix="$HOME/.local/opt/iSpentIt"
apps="$HOME/.local/share/applications"
mime_root="$HOME/.local/share/mime"
icons="$HOME/.local/share/icons/hicolor"
desktop="$apps/iSpentIt.desktop"
raw_offset=@PAYLOAD_OFFSET@
# The stored offset is zero-padded. Dash treats a leading zero as octal.
offset=$(printf '%s\n' "$raw_offset" | sed 's/^0*//')
if [ -z "$offset" ]; then
  offset=0
fi

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
tail -c +$((offset + 1)) "$0" > "$work/payload.tar.gz"
tar -xzf "$work/payload.tar.gz" -C "$work"
if [ ! -x "$work/iSpentIt/iSpentIt" ]; then
  echo "This iSpentIt installer is incomplete." >&2
  exit 1
fi

mkdir -p "$(dirname "$prefix")"
if [ -d "$prefix" ] && ! rm -rf "$prefix"; then
  echo "Quit iSpentIt, then run this installer again." >&2
  exit 1
fi
mkdir -p "$prefix" "$apps" "$mime_root/packages"

cp -a "$work/iSpentIt/." "$prefix/"
if [ -d "$prefix/share/icons/hicolor" ]; then
  mkdir -p "$icons"
  cp -a "$prefix/share/icons/hicolor/." "$icons/"
fi

cat > "$desktop" << EOF
[Desktop Entry]
Type=Application
Name=iSpentIt
Comment=Where did my money go?
Exec=$prefix/iSpentIt %f
Icon=$prefix/share/icons/hicolor/256x256/apps/iSpentIt.png
Terminal=false
Categories=Office;Finance;
MimeType=application/x-ispentit;
StartupWMClass=iSpentIt
EOF

cat > "$mime_root/packages/ispentit.xml" << 'EOF'
<?xml version="1.0" encoding="UTF-8"?>
<mime-info xmlns="http://www.freedesktop.org/standards/shared-mime-info">
  <mime-type type="application/x-ispentit">
    <comment>iSpentIt file</comment>
    <icon name="iSpentIt"/>
    <glob pattern="*.ispentit"/>
    <glob pattern="*.spentit"/>
  </mime-type>
</mime-info>
EOF

cat > "$prefix/uninstall" << EOF
#!/bin/sh
set -eu
if [ -d "$prefix" ] && ! rm -rf "$prefix"; then
  echo "Quit iSpentIt, then run uninstall again." >&2
  exit 1
fi
rm -f "$desktop"
rm -f "$mime_root/packages/ispentit.xml"
for size in 16 32 64 128 256 512 1024; do
  rm -f "$icons/\${size}x\${size}/apps/iSpentIt.png"
done
if command -v update-desktop-database >/dev/null 2>&1; then
  update-desktop-database "$apps" >/dev/null 2>&1 || true
fi
if command -v update-mime-database >/dev/null 2>&1; then
  update-mime-database "$mime_root" >/dev/null 2>&1 || true
fi
echo "iSpentIt was removed. Files you saved were not removed."
EOF
chmod 755 "$prefix/uninstall" "$prefix/iSpentIt" "$prefix/iSpentIt.bin"

if command -v update-desktop-database >/dev/null 2>&1; then
  update-desktop-database "$apps" >/dev/null 2>&1 || true
fi
if command -v update-mime-database >/dev/null 2>&1; then
  update-mime-database "$mime_root" >/dev/null 2>&1 || true
fi
if command -v xdg-mime >/dev/null 2>&1; then
  xdg-mime default iSpentIt.desktop application/x-ispentit >/dev/null 2>&1 || true
fi

echo "iSpentIt is installed."
if [ "$launch" -eq 1 ] && [ -n "${DISPLAY:-}${WAYLAND_DISPLAY:-}" ]; then
  if command -v nohup >/dev/null 2>&1; then
    nohup "$prefix/iSpentIt" >/dev/null 2>&1 &
  else
    "$prefix/iSpentIt" >/dev/null 2>&1 &
  fi
fi
exit 0
