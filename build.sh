#!/bin/sh
# build.sh — construit, installe et rafraîchit SECURITY.
set -eu
cd "$(dirname "$0")"

PREFIX="${PREFIX:-$HOME/.local}"
BIN="$PREFIX/bin/security"

echo "== compilation"
make -B security

echo "== installation dans $PREFIX"
install -Dm755 security "$BIN"
install -Dm644 icon/security.svg "$PREFIX/share/icons/hicolor/scalable/apps/security.svg"
install -Dm644 org.taz.security.desktop "$PREFIX/share/applications/org.taz.security.desktop"
sed -i "s|^Exec=.*|Exec=$BIN|" "$PREFIX/share/applications/org.taz.security.desktop"

if command -v update-desktop-database >/dev/null 2>&1; then
    update-desktop-database "$PREFIX/share/applications" || true
fi
if command -v gtk-update-icon-cache >/dev/null 2>&1; then
    gtk-update-icon-cache -f -t "$PREFIX/share/icons/hicolor" 2>/dev/null || true
fi

echo "== installé :"
echo "   $BIN"
echo "   $PREFIX/share/applications/org.taz.security.desktop"
