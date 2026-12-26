#!/bin/sh
# Sur l'hôte : fait build/paquet (App et Roms, sans ROM) à fusionner avec la racine de la carte SD.
# Le jeu apparaît dans les Ports ; config.json.hidden le masque des Apps.
set -e
cd "$(dirname "$0")/.."
D=build/paquet/App/MarioKartDS
mkdir -p "$D/rom"
cp miyoo/app/icon.png miyoo/app/launch.sh "$D/"
rm -f "$D/config.json"
cp miyoo/app/config.json "$D/config.json.hidden"
mkdir -p build/paquet/Roms/PORTS/Shortcuts
cp "miyoo/app/Mario Kart DS.port" build/paquet/Roms/PORTS/Shortcuts/
cp build/miyoo/mkds.bin "$D/mkds"
: > "$D/full_resolution"  # Onion : écran en 752x560 sur Mini v4 et Flip
chmod +x "$D/launch.sh" "$D/mkds"
du -sh "$D"
