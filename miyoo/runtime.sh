#!/bin/sh
# Dans le conteneur : compile le runtime pour la Miyoo ; avec « lie », fait aussi l'exécutable.
set -e
cd /work
TC=/opt/miyoomini-toolchain/arm-linux-gnueabihf
GCC=/opt/miyoomini-toolchain/lib/gcc/arm-linux-gnueabihf/8.3.0
CIBLE="--target=arm-linux-gnueabihf --sysroot=$TC/libc -mcpu=cortex-a7 -mfpu=neon-vfpv4 -mfloat-abi=hard -mthumb"
export OPC="$CIBLE -O2 -ffast-math -fno-finite-math-only -g1 -w -Werror=implicit-function-declaration -D_GNU_SOURCE -DMIYOO -Iruntime"
S=build/miyoo/runtime; mkdir -p $S
ls runtime/*.c miyoo/*.c | grep -v -e /ventana.c -e /ventana_sdl.c -e /gpu3d_gl.c -e /repeticion.c -e /microfono.c -e /discord.c |
    xargs -P 4 -I{} sh -c 'clang $OPC -c {} -o '$S'/$(basename {} .c).o || { echo "ERREUR {}"; exit 1; }'
echo "runtime compilé"
[ "$1" = lie ] || exit 0
clang $CIBLE -fuse-ld=lld -B$GCC -L$GCC -L$TC/libc/usr/lib -L$TC/libc/lib -Wl,--gc-sections -Wl,--allow-shlib-undefined \
    -o build/miyoo/mkds build/miyoo/*/*.o -lSDL -lpthread -lm -ldl
llvm-strip -o build/miyoo/mkds.strip build/miyoo/mkds
ls -la build/miyoo/mkds build/miyoo/mkds.strip; llvm-readelf -d build/miyoo/mkds.strip | grep NEEDED
llvm-size build/miyoo/mkds.strip
llvm-readelf --dyn-syms build/miyoo/mkds.strip | grep -o 'GLIBC_[0-9.]*' | sort -uV | tail -1
