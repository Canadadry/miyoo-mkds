#!/bin/sh
# Sur l'hôte : fait build/paquet/App/MarioKartDS (sans ROM) à copier à la racine de la carte SD.
set -e
cd "$(dirname "$0")/.."
D=build/paquet/App/MarioKartDS
mkdir -p "$D/rom"
cp miyoo/app/config.json miyoo/app/icon.png miyoo/app/launch.sh "$D/"
cp build/miyoo/mkds.strip "$D/mkds"
chmod +x "$D/launch.sh" "$D/mkds"
du -sh "$D"
