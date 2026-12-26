# Compilation croisée pour Miyoo Mini / Mini Plus / Mini Flip (Cortex-A7, glibc 2.28).
# clang tourne nativement sur l'hôte (arm64 ou amd64) ; de la toolchain Miyoo (x86_64)
# on n'utilise que le sysroot et les bibliothèques de GCC.
FROM debian:bookworm-slim
RUN apt-get update && apt-get install -y --no-install-recommends \
      clang lld llvm make python3 file ca-certificates wget xz-utils qemu-user \
    && rm -rf /var/lib/apt/lists/*
RUN wget -q -O /tmp/mm.tar.xz https://github.com/shauninman/miyoomini-toolchain-buildroot/releases/download/v0.0.3/miyoomini-toolchain.tar.xz \
    && tar xJf /tmp/mm.tar.xz -C /opt && rm /tmp/mm.tar.xz
WORKDIR /work
