# Build and host-test environment for the PortMaster edition.
# Ubuntu 22.04 keeps the arm64 binaries at glibc 2.35 or older.
FROM ubuntu:22.04@sha256:f8094bc50f643efc04935a4bc01e4050c7e117cfaefc6653c8215aa876f7762f
ENV DEBIAN_FRONTEND=noninteractive
RUN dpkg --add-architecture arm64 \
 && sed -i -E 's|^deb (http)|deb [arch=amd64] \1|' /etc/apt/sources.list \
 && for s in jammy jammy-updates jammy-security; do \
      echo "deb [arch=arm64] http://ports.ubuntu.com/ubuntu-ports $s main universe"; \
    done > /etc/apt/sources.list.d/arm64.list \
 && apt-get update \
 && apt-get install -y --no-install-recommends \
      ca-certificates file make patch xz-utils bzip2 zip unzip python3 python3-setuptools \
      cmake ninja-build pkg-config shellcheck \
      gcc-12-aarch64-linux-gnu g++-12-aarch64-linux-gnu binutils-aarch64-linux-gnu \
      libsdl2-dev:arm64 libsdl2-image-dev:arm64 libsdl2-ttf-dev:arm64 libpulse-dev:arm64 \
      qemu-user-static xvfb xdotool pulseaudio pulseaudio-utils ffmpeg imagemagick \
 && rm -rf /var/lib/apt/lists/*
# FFmpeg and MPD compile small generators for the build machine.
RUN apt-get update && apt-get install -y --no-install-recommends gcc g++-12 libc6-dev \
 && rm -rf /var/lib/apt/lists/*
