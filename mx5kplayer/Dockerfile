# Build and host-test environment for MX5K Player.
# Ubuntu 20.04 keeps the arm64 binary at glibc 2.31 or older, and at the libstdc++ of GCC 9,
# which the firmwares have themselves.
FROM ubuntu:20.04
ENV DEBIAN_FRONTEND=noninteractive
RUN dpkg --add-architecture arm64 \
 && sed -i -E 's|^deb (http)|deb [arch=amd64] \1|' /etc/apt/sources.list \
 && for s in focal focal-updates focal-security; do \
      echo "deb [arch=arm64] http://ports.ubuntu.com/ubuntu-ports $s main universe"; \
    done > /etc/apt/sources.list.d/arm64.list \
 && apt-get update \
 && apt-get install -y --no-install-recommends \
      ca-certificates file make patch xz-utils zip unzip python3 cmake ninja-build pkg-config shellcheck \
      gcc libc6-dev g++-9-aarch64-linux-gnu gcc-9-aarch64-linux-gnu binutils-aarch64-linux-gnu \
      libsdl2-dev:arm64 libsdl2-image-dev:arm64 libsdl2-ttf-dev:arm64 \
      qemu-user-static xvfb xdotool pulseaudio pulseaudio-utils ffmpeg imagemagick \
 && rm -rf /var/lib/apt/lists/*
