#!/usr/bin/env bash
# Puts the built widget and what goes with it under a folder: scripts/install-files.sh [--remove] FOLDER [FINAL_FOLDER]
set -euo pipefail
cd "$(dirname "$(readlink -f "$0")")/.."
remove=''
if [[ ${1:-} == --remove ]]; then remove=1; shift; fi
to=${1:?folder} final=${2:-$1}
program=$to/bin/blood-widget
entry=$to/share/applications/blood-widget.desktop
icon=$to/share/icons/hicolor/128x128/apps/blood-widget.png
notes=$to/share/licenses/blood-widget
if [[ $remove ]]; then
    rm -f "$program" "$entry" "$icon" "$notes"/{LICENSE,OFL.txt,Blood.txt}
    [[ ! -d $notes ]] || rmdir --ignore-fail-on-non-empty "$notes"
    exit
fi
install -Dm755 widget "$program"
install -Dm644 docs/icon.png "$icon"
install -Dm644 LICENSE "$notes/LICENSE"
install -Dm644 native/linux/fonts/OFL.txt "$notes/OFL.txt"
install -Dm644 "${BLOOD_TOOLS:-${XDG_DATA_HOME:-$HOME/.local/share}/blood}/0.0.21/LICENSE" "$notes/Blood.txt"
install -d "$(dirname "$entry")"
cat > "$entry" <<ENTRY
[Desktop Entry]
Type=Application
Name=BloodWidget
Comment=Clock, music and system meters
Comment[es]=Reloj, música y medidores del sistema
Exec=$final/bin/blood-widget
Icon=blood-widget
Categories=Utility;
StartupNotify=false
ENTRY
chmod 644 "$entry"
