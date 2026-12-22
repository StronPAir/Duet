#!/usr/bin/env bash
set -eu
cd "$(dirname "$0")"
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j2
ctest --test-dir build --output-on-failure
mkdir -p "$HOME/.local/bin" "$HOME/.local/share/applications" "$HOME/.local/share/icons/hicolor/scalable/apps"
install -m 755 build/duet "$HOME/.local/bin/duet"
install -m 644 duet.svg "$HOME/.local/share/icons/hicolor/scalable/apps/duet.svg"
cat > "$HOME/.local/share/applications/duet.desktop" <<DESKTOP
[Desktop Entry]
Type=Application
Name=Duet
Comment=Два голосовых чата
Exec="$HOME/.local/bin/duet"
Icon=duet
Terminal=false
Categories=Network;Audio;
StartupWMClass=Duet
DESKTOP
