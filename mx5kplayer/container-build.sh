#!/bin/bash
# Runs inside the build container: /project (ro), /sources (ro), /out (rw).
# FFmpeg is linked statically. SDL2, libstdc++ and libc come from the device.
set -euo pipefail
umask 022

prefix=/out/prefix stage=/out/stage
triplet=aarch64-linux-gnu
export CC=$triplet-gcc-9 CXX=$triplet-g++-9
export PKG_CONFIG_LIBDIR="$prefix/lib/pkgconfig:/usr/lib/$triplet/pkgconfig:/usr/share/pkgconfig"
mkdir -p "$stage/licenses"

if [ ! -f "$prefix/done" ]; then
    rm -rf /out/ffmpeg "$prefix"
    mkdir /out/ffmpeg "$prefix"
    echo "7f607a00dd0d28a729d5a4811205812eef01cf6ef6155025febb6f36a9062d52  /sources/ffmpeg-9.0.tar.xz" | sha256sum -c -
    tar -xf /sources/ffmpeg-9.0.tar.xz -C /out/ffmpeg --strip-components=1
    (cd /out/ffmpeg && ./configure --prefix="$prefix" --arch=aarch64 --target-os=linux \
        --enable-cross-compile --cross-prefix=$triplet- --cc="$CC" --pkg-config=pkg-config \
        --extra-cflags="-ffile-prefix-map=/out/ffmpeg=." \
        --disable-everything --disable-autodetect --disable-programs --disable-doc --disable-network \
        --disable-avdevice --disable-avfilter --disable-swscale --enable-static --disable-shared \
        --enable-protocol=file \
        --enable-demuxer=mp3,aac,mov,flac,ogg,wav,w64,aiff,ape,caf \
        --enable-parser=aac,aac_latm,mpegaudio,flac,vorbis,opus \
        --enable-decoder=mp3float,aac,aac_latm,alac,flac,vorbis,opus,ape,pcm_s16le,pcm_s16be,pcm_s24le,pcm_s24be,pcm_s32le,pcm_s32be,pcm_f32le,pcm_f32be,pcm_f64le,pcm_u8,pcm_s8 \
        && make -j"$(nproc)" && make install)
    # LGPL only: none of these may be on.
    if grep -qE 'CONFIG_(GPL|NONFREE|VERSION3) 1' /out/ffmpeg/config.h; then echo 'Error: FFmpeg license' >&2; exit 1; fi
    touch "$prefix/done"
fi

build=$(cd /project/src && cat -- * | sha256sum | cut -c1-8)
cmake -S /project/src -B /out/player -G Ninja -DCMAKE_SYSTEM_NAME=Linux -DCMAKE_SYSTEM_PROCESSOR=aarch64 -DCMAKE_BUILD_TYPE=Release -DPLAYER_BUILD="$build"
cmake --build /out/player

$triplet-strip -o "$stage/mx5kplayer.aarch64" /out/player/mx5kplayer
cp /out/ffmpeg/COPYING.LGPLv2.1 "$stage/licenses/LICENSE.ffmpeg.txt"
{
    echo "Build $build"
    file -b "$stage/mx5kplayer.aarch64"
    $triplet-readelf -d "$stage/mx5kplayer.aarch64" | sed -n 's/.*Shared library: //p'
    for name in GLIBC GLIBCXX CXXABI; do
        $triplet-objdump -T "$stage/mx5kplayer.aarch64" | grep -oE "${name}_[0-9.]+" | sort -Vu | tail -1
    done
} | tee "$stage/elf.txt"
