#!/bin/bash
# Runs inside the build container: /project (ro), /sources (ro), /out (rw).
# Codec libraries are linked statically; SDL2 comes from the device, and so do
# PulseAudio and ALSA, of which a firmware may lack the first.
set -euo pipefail
umask 022

port=/project/portmaster
src=/out/src prefix=/out/prefix stage=/out/stage
triplet=aarch64-linux-gnu
jobs=$(nproc)
mkdir "$src" "$prefix" "$stage"

while IFS=$'\t' read -r name _ file sha _; do
    [ "$name" = name ] && continue
    echo "$sha  /sources/$file" | sha256sum -c --quiet -
    mkdir "$src/$name"
    tar -xf "/sources/$file" -C "$src/$name" --strip-components=1
done < "$port/sources.tsv"

export CC_FOR_BUILD=gcc-12 CXX_FOR_BUILD=g++-12
export CC=$triplet-gcc-12 CXX=$triplet-g++-12 AR=$triplet-ar RANLIB=$triplet-ranlib STRIP=$triplet-strip
export CFLAGS="-O2 -ffile-prefix-map=$src=." CXXFLAGS="-O2 -ffile-prefix-map=$src=."
export PKG_CONFIG_LIBDIR="$prefix/lib/pkgconfig:/usr/lib/$triplet/pkgconfig:/usr/share/pkgconfig"
unset PKG_CONFIG_PATH

autotools() {
    (cd "$src/$1" && ./configure --host=$triplet --prefix="$prefix" \
        --disable-shared --enable-static "${@:2}" && make -j"$jobs" && make install)
}
for lib in 'libpulse pulse null' 'alsa asound abort'; do
    # shellcheck disable=SC2086  # Three words each.
    bash "$port/optional-lib.sh" $triplet $lib "$prefix"
done
autotools libogg
autotools libvorbis --disable-docs --disable-examples --disable-oggtest
autotools flac --disable-programs --disable-examples --disable-cpplibs --disable-doxygen-docs

(cd "$src/ffmpeg" && ./configure --prefix="$prefix" --arch=aarch64 --target-os=linux \
    --enable-cross-compile --cross-prefix=$triplet- --cc="$CC" --cxx="$CXX" --pkg-config=pkg-config \
    --extra-cflags="-ffile-prefix-map=$src=." \
    --disable-everything --disable-autodetect --disable-programs --disable-doc --disable-network \
    --disable-avdevice --disable-avfilter --disable-swscale --enable-static --disable-shared \
    --enable-protocol=file \
    --enable-demuxer=mp3,aac,mov,flac,ogg,wav,w64,aiff,ape,caf \
    --enable-parser=aac,aac_latm,mpegaudio,flac,vorbis,opus \
    --enable-decoder=mp3float,mp3,aac,aac_latm,alac,flac,vorbis,opus,ape,pcm_s16le,pcm_s16be,pcm_s24le,pcm_s24be,pcm_s32le,pcm_s32be,pcm_f32le,pcm_f32be,pcm_f64le,pcm_u8,pcm_s8 \
    && make -j"$jobs" && make install)
grep -E 'CONFIG_(GPL|NONFREE|VERSION3) ' "$src/ffmpeg/config.h" | tee "$stage/ffmpeg-license-flags.txt"
if grep -qE ' 1$' "$stage/ffmpeg-license-flags.txt"; then echo 'Unexpected FFmpeg license flag' >&2; exit 1; fi

cmake -S "$src/fmt" -B "$src/fmt/out" -G Ninja -DCMAKE_SYSTEM_NAME=Linux -DCMAKE_SYSTEM_PROCESSOR=aarch64 \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$prefix" -DCMAKE_INSTALL_LIBDIR=lib \
    -DFMT_TEST=OFF -DFMT_DOC=OFF -DBUILD_SHARED_LIBS=OFF
cmake --build "$src/fmt/out" --target install

cat > "$src/cross.ini" <<EOF
[binaries]
c = '$CC'
cpp = '$CXX'
ar = '$AR'
strip = '$STRIP'
pkg-config = 'pkg-config'
[properties]
pkg_config_libdir = '$PKG_CONFIG_LIBDIR'
[host_machine]
system = 'linux'
cpu_family = 'aarch64'
cpu = 'aarch64'
endian = 'little'
EOF
meson() { python3 "$src/meson/meson.py" "$@"; }
meson setup "$src/libmpdclient/out" "$src/libmpdclient" --cross-file "$src/cross.ini" --prefix "$prefix" \
    --libdir lib --buildtype release --default-library static
meson install -C "$src/libmpdclient/out"

for change in "$port"/patches/mpd/*.patch; do patch -d "$src/mpd" -p1 --fuzz=0 < "$change"; done
meson setup "$src/mpd/out" "$src/mpd" --cross-file "$src/cross.ini" --prefix "$prefix" --libdir lib \
    --buildtype release --prefer-static -Db_ndebug=true -Dauto_features=disabled \
    -Dcpp_link_args='-static-libstdc++ -static-libgcc' \
    -Ddatabase=true -Dlocal_socket=true -Dtcp=false -Dhttpd=false -Dzeroconf=disabled -Dsystemd=disabled \
    -Dinotify=true -Dflac=enabled -Dvorbis=enabled -Dffmpeg=enabled -Dpulse=enabled -Dalsa=enabled
meson compile -C "$src/mpd/out"

cp -r /project/apps/gkd-dap-ui "$src/ui"
for change in "$port"/patches/*.patch; do patch -d "$src/ui" -p1 --fuzz=0 < "$change"; done
cmake -S "$src/ui" -B "$src/ui/out" -G Ninja -DCMAKE_SYSTEM_NAME=Linux -DCMAKE_SYSTEM_PROCESSOR=aarch64 \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_EXE_LINKER_FLAGS='-static-libstdc++ -static-libgcc -Wl,--as-needed'
cmake --build "$src/ui/out"

install -d "$stage/bin" "$stage/licenses"
$STRIP -o "$stage/bin/mpd" "$src/mpd/out/mpd"
$STRIP -o "$stage/bin/gkd-dap-ui" "$src/ui/out/gkd-dap-ui"
cp "$src/mpd/COPYING" "$stage/licenses/MPD-GPL-2.0.txt"
cp "$src/ffmpeg/COPYING.LGPLv2.1" "$stage/licenses/FFmpeg-LGPL-2.1.txt"
cp "$src/ffmpeg/LICENSE.md" "$stage/licenses/FFmpeg-LICENSE.md"
cp "$src/flac/COPYING.Xiph" "$stage/licenses/FLAC-BSD.txt"
cp "$src/libogg/COPYING" "$stage/licenses/libogg-BSD.txt"
cp "$src/libvorbis/COPYING" "$stage/licenses/libvorbis-BSD.txt"
cp "$src/fmt/LICENSE" "$stage/licenses/fmt-MIT.txt"
cat "$src"/libmpdclient/LICENSES/* > "$stage/licenses/libmpdclient-BSD.txt"
cp /usr/share/doc/gcc-12-base/copyright "$stage/licenses/GCC-runtime.txt" 2>/dev/null ||
    cp /usr/share/doc/gcc-12-aarch64-linux-gnu-base/copyright "$stage/licenses/GCC-runtime.txt"

for bin in "$stage"/bin/*; do
    echo "== ${bin##*/}"
    file -b "$bin"
    $triplet-readelf -d "$bin" | sed -n 's/.*Shared library: //p'
    $triplet-objdump -T "$bin" | grep -oE 'GLIBC_[0-9.]+' | sort -Vu | tail -1
done | tee "$stage/elf.txt"
if grep -qE 'libpulse|libasound' "$stage/elf.txt"; then echo 'A sound library became mandatory' >&2; exit 1; fi
