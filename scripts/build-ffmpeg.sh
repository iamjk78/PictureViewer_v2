#!/bin/bash
# Sestaví knihovnu avcodec z FFmpeg, která umí AV1 dekódovat i bez podpory
# v hardwaru (dekodér dav1d). Nahrazuje stejnojmennou knihovnu dodávanou s Qt.
# Používá ji release.yml: macOS přímo, Windows z MSYS2 v prostředí Visual Studia.
#
#   scripts/build-ffmpeg.sh <výstupní složka>
#
# FFmpeg je tatáž verze a se stejnými volbami jako v Qt (coin/provisioning
# v repozitáři qt/qt5), navíc jen --enable-libdav1d a scripts/ffmpeg/*.patch.
# Při změně verze Qt zkontrolovat verzi FFmpeg; replace-avcodec.py neshodu odmítne.
set -euo pipefail

ffmpeg_sha=946fcce07b6dcd0331c8cc609192aeff5e1924f8   # n9.0.2
dav1d_sha=fea5342874fecce9020b0580073962b1e4999b15    # 1.6.0
zlib_sha=99623ef7097352da7993ba614161fd6a311e046e     # v1.4, jen Windows
qt_options="--disable-programs --disable-doc --disable-debug --enable-network --disable-lzma
    --enable-pic --disable-vulkan --disable-v4l2-m2m --disable-decoder=truemotion1
    --disable-avdevice --disable-avfilter --enable-shared --disable-static"

[ $# -eq 1 ] || { echo "Usage: $0 <output-dir>" >&2; exit 1; }
here="$(cd "$(dirname "$0")" && pwd)"
mkdir -p "$1"
out="$(cd "$1" && pwd)"
work="$out/work"
rm -rf "$work"
mkdir -p "$work"
jobs="$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)"

# Zdroj podle otisku commitu, ne podle značky — tu lze v repozitáři přesunout.
fetch() {
    git init -q "$work/$1"
    git -C "$work/$1" config core.autocrlf false
    git -C "$work/$1" fetch -q --depth 1 "$2" "$3"
    git -C "$work/$1" checkout -q FETCH_HEAD
    [ "$(git -C "$work/$1" rev-parse HEAD)" = "$3" ]
}

fetch ffmpeg https://github.com/FFmpeg/FFmpeg.git "$ffmpeg_sha"
fetch dav1d https://github.com/videolan/dav1d.git "$dav1d_sha"
for patch in "$here"/ffmpeg/*.patch; do
    git -C "$work/ffmpeg" apply --verbose "$patch"
done

# build_dav1d <předpona> <další volby meson…>
build_dav1d() {
    local prefix="$1"; shift
    meson setup "$prefix/dav1d-build" "$work/dav1d" --prefix="$prefix" --libdir=lib \
        --buildtype=release --default-library=static \
        -Denable_tools=false -Denable_tests=false "$@"
    meson compile -C "$prefix/dav1d-build"
    meson install -C "$prefix/dav1d-build"
    export PKG_CONFIG_LIBDIR="$prefix/lib/pkgconfig"
}

# build_avcodec <složka> <další volby configure…>
build_avcodec() {
    mkdir -p "$1"
    cd "$1"; shift
    # shellcheck disable=SC2086
    "$work/ffmpeg/configure" $qt_options --enable-libdav1d --pkg-config-flags=--static "$@" \
        || { tail -40 ffbuild/config.log; exit 1; }
    make -j"$jobs" install-libavcodec-shared DESTDIR="$PWD/installed"
}

build_macos() {
    export MACOSX_DEPLOYMENT_TARGET=12.0
    local prefix=/usr/local/FFmpeg-n9.0.2 arch family lib slices=()
    for arch in arm64 x86_64; do
        family="${arch/arm64/aarch64}"
        cat > "$work/$arch.ini" <<EOF
[binaries]
c = ['clang', '-arch', '$arch']
ar = 'ar'
strip = 'strip'
nasm = 'nasm'
pkg-config = 'pkg-config'
[host_machine]
system = 'darwin'
cpu_family = '$family'
cpu = '$family'
endian = 'little'
EOF
        build_dav1d "$work/deps-$arch" --cross-file "$work/$arch.ini"
        build_avcodec "$work/ffmpeg-$arch" --disable-libxcb --disable-xlib --prefix="$prefix" \
            --enable-cross-compile --arch="$arch" --cc="clang -arch $arch"
        lib="$PWD/installed$prefix/lib/libavcodec.63.dylib"
        install_name_tool -id @rpath/libavcodec.63.dylib "$lib"
        otool -L "$lib" | awk -v p="$prefix/lib/" 'index($1, p) == 1 { print $1 }' | sort -u |
            while IFS= read -r dep; do
                [ "${dep##*/}" = libavcodec.63.dylib ] \
                    || install_name_tool -change "$dep" "@loader_path/${dep##*/}" "$lib"
            done
        slices+=("$lib")
    done
    lipo -create "${slices[@]}" -output "$out/libavcodec.63.dylib"
    codesign --force --sign - "$out/libavcodec.63.dylib"
    otool -L "$out/libavcodec.63.dylib"
}

build_windows() {
    # Nástroje Visual Studia před MSYS2, které má vlastní link.exe.
    PATH="$(dirname "$(command -v cl)"):$PATH"
    export PATH
    local deps="$work/deps"
    build_dav1d "$deps" --vsenv -Db_vscrt=mt
    cp "$deps/lib/libdav1d.a" "$deps/lib/dav1d.lib"

    fetch zlib https://github.com/madler/zlib.git "$zlib_sha"
    (cd "$work/zlib" && MSYS2_ARG_CONV_EXCL='*' nmake -nologo -f win32/Makefile.msc LOC=-MT zlib.lib)
    cp "$work/zlib/zlib.lib" "$deps/lib/"
    cp "$work/zlib/zlib.h" "$work/zlib/zconf.h" "$deps/include/"

    build_avcodec "$work/ffmpeg-x64" --toolchain=msvc --prefix=/ffmpeg --enable-zlib \
        --extra-cflags="-I$(cygpath -m "$deps/include")" \
        --extra-ldflags="-LIBPATH:$(cygpath -m "$deps/lib")"
    cp installed/ffmpeg/bin/avcodec-63.dll "$out/"
    MSYS2_ARG_CONV_EXCL='*' dumpbin -nologo -dependents "$(cygpath -w "$out/avcodec-63.dll")"
}

case "$(uname -s)" in
    Darwin)      build_macos ;;
    MSYS*|MINGW*) build_windows ;;
    *) echo "Unsupported system: $(uname -s)" >&2; exit 1 ;;
esac

rm -rf "$work"
ls -l "$out"
