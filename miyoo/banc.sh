#!/bin/sh
# Dans le conteneur : compile le banc d'essai du rasteriseur (build/miyoo/banc3d).
cd /work
TC=/opt/miyoomini-toolchain/arm-linux-gnueabihf; GCC=/opt/miyoomini-toolchain/lib/gcc/arm-linux-gnueabihf/8.3.0
clang --target=arm-linux-gnueabihf --sysroot=$TC/libc -mcpu=cortex-a7 -mfpu=neon-vfpv4 -mfloat-abi=hard -mthumb -O2 -ffast-math \
    -fno-finite-math-only -w -D_GNU_SOURCE -DMIYOO -Iruntime -fuse-ld=lld -B$GCC -L$GCC miyoo/banc3d.c -o build/miyoo/banc3d -lpthread -lm
