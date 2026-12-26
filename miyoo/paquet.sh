#!/bin/sh
# Sur l'hôte : fait build/paquet/App/MarioKartDS (sans ROM) à copier à la racine de la carte SD.
set -e
cd "$(dirname "$0")/.."
D=build/paquet/App/MarioKartDS
mkdir -p "$D/rom"
cp miyoo/app/config.json miyoo/app/icon.png miyoo/app/launch.sh "$D/"
cp build/miyoo/mkds.bin "$D/mkds"
: > "$D/full_resolution"  # Onion : écran en 752x560 sur Mini v4 et Flip
chmod +x "$D/launch.sh" "$D/mkds"
du -sh "$D"
