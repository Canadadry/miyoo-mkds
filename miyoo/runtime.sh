#!/bin/sh
# Dans le conteneur : compile le runtime pour la Miyoo ; avec « lie », fait aussi l'exécutable.
set -e
cd /work
TC=/opt/miyoomini-toolchain/arm-linux-gnueabihf
GCC=/opt/miyoomini-toolchain/lib/gcc/arm-linux-gnueabihf/8.3.0
CIBLE="--target=arm-linux-gnueabihf --sysroot=$TC/libc -mcpu=cortex-a7 -mfpu=neon-vfpv4 -mfloat-abi=hard -mthumb"
export OPC="$CIBLE -O2 -ffast-math -fno-finite-math-only -g1 -w -Werror=implicit-function-declaration -D_GNU_SOURCE -DMIYOO -Iruntime -fno-pie"
S=build/miyoo/runtime; mkdir -p $S
ls runtime/*.c miyoo/*.c | grep -v -e /ventana.c -e /ventana_sdl.c -e /gpu3d_gl.c -e /repeticion.c -e /microfono.c -e /discord.c -e /banc3d.c |
    xargs -P 4 -I{} sh -c 'clang $OPC -c {} -o '$S'/$(basename {} .c).o || { echo "ERREUR {}"; exit 1; }'
# Fichiers dont toutes les variables sont l'état de la partie (sauvegardes d'état, estado_miyoo.c)
for o in ds cpu memoria hilos carrera8 wifi bios; do
    llvm-objcopy --rename-section .bss=estado_bss --rename-section .data=estado_data $S/$o.o
done
echo "runtime compilé"
[ "$1" = lie ] || exit 0
clang $CIBLE -no-pie -Wl,--build-id=sha1 -fuse-ld=lld -B$GCC -L$GCC -L$TC/libc/usr/lib -L$TC/libc/lib -Wl,--gc-sections -Wl,--allow-shlib-undefined \
    -o build/miyoo/mkds.elf build/miyoo/*/*.o -lSDL -lpthread -lm -ldl
llvm-strip -o build/miyoo/mkds.bin build/miyoo/mkds.elf
ls -la build/miyoo/mkds.elf build/miyoo/mkds.bin; llvm-readelf -d build/miyoo/mkds.bin | grep NEEDED
llvm-size build/miyoo/mkds.bin
llvm-readelf --dyn-syms build/miyoo/mkds.bin | grep -o 'GLIBC_[0-9.]*' | sort -uV | tail -1
