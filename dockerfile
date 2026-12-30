# Builds the CLI for the Raspberry Pi 5 (linux/arm64, Debian 13 "Trixie") and runs the simulator test.
#
# Not tried (no Docker on the PC where it was written). The packages are made on a Raspberry Pi, see docs/pi5-setup.md.
#
#   docker build --platform linux/arm64 -f dockerfile -t lbe-mini-arm64 .
#   docker create --name lbe lbe-mini-arm64
#   docker cp lbe:/src/build/linux/lbe-mini-gpsdo-control-cli .
#   docker rm lbe
#
# On an x64 PC this runs under QEMU (Docker Desktop has it) and takes minutes. There is no USB in it.
FROM debian:trixie
RUN apt-get update && apt-get install -y --no-install-recommends \
        ca-certificates gcc libc6-dev make pkgconf libhidapi-dev libcurl4-openssl-dev \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /src
COPY makefile.linux ./
COPY core/compat.h core/lbe-mini-gpsdo-control-core.c core/lbe-mini-gpsdo-control-core.h core/
COPY plat/plat.h plat/plat-linux.c plat/70-lbe-mini.rules plat/
COPY cli/lbe-mini-gpsdo-control-cli.c cli/
RUN make -f makefile.linux CFLAGS="-O2 -Werror" && make -f makefile.linux test
