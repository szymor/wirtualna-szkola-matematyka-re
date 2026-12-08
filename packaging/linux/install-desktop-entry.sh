#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Adds the player to the desktop's application menu for this user (a menu entry pointing at this
# folder; run it again after moving the folder). --remove takes the entry away.
set -e
dir=$(cd "$(dirname "$0")" && pwd)
apps="${XDG_DATA_HOME:-$HOME/.local/share}/applications"
entry="$apps/wsm-matematyka.desktop"
if [ "$1" = "--remove" ]; then
    rm -f "$entry"
    echo "removed $entry"
    exit 0
fi
mkdir -p "$apps"
sed "s|@WSM_DIR@|$dir|g" "$dir/wsm.desktop.in" > "$entry"
chmod 644 "$entry"
command -v update-desktop-database > /dev/null 2>&1 && update-desktop-database "$apps" || true
echo "added $entry"
