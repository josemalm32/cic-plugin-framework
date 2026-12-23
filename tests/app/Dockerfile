# Runs the isolated app tests: docker build -t cfw-app-test tests/app
FROM debian:trixie-slim
RUN apt-get update && apt-get install -y --no-install-recommends \
    gcc libc6-dev python3 gcc-sh4-linux-gnu binutils-sh4-linux-gnu libc6-dev-sh4-cross \
    qemu-user && rm -rf /var/lib/apt/lists/*
