#!/bin/sh
# Dans le conteneur : compile en ARMv7 le code traduit du jeu (generado/), incrémental et en parallèle.
set -e
cd /work
TC=/opt/miyoomini-toolchain/arm-linux-gnueabihf
export OPC="--target=arm-linux-gnueabihf --sysroot=$TC/libc -mcpu=cortex-a7 -mfpu=neon-vfpv4 -mfloat-abi=hard -mthumb -O2 -w -D_GNU_SOURCE -Iruntime"
for d in generado/*/; do
    d=$(basename "$d"); mkdir -p "build/miyoo/$d"
    for f in generado/$d/*.c; do
        o=build/miyoo/$d/$(basename "$f" .c).o
        [ -f "$o" ] && [ "$o" -nt "$f" ] && [ "$o" -nt runtime/cpu.h ] || echo "$f $o $d"
    done
done | xargs -r -P "${JOBS:-6}" -L 1 sh -c '
    x=""; [ "$3" = mkds7 ] && x="-DCPU7"
    clang $OPC $x -Igenerado/$3 -c "$1" -o "$2.tmp" && mv "$2.tmp" "$2" && echo "ok $1" || { echo "ERREUR $1"; exit 1; }' sh
echo FINI
