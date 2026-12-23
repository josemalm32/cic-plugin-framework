# Free SH4 compiler for isolated CFW apps: docker build -t cfw-sh4-free toolchain
FROM debian:trixie-slim
RUN apt-get update && apt-get install -y --no-install-recommends \
    gcc-sh4-linux-gnu binutils-sh4-linux-gnu && rm -rf /var/lib/apt/lists/*
