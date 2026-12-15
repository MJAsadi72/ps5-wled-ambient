#!/usr/bin/env bash
# Builds a tiny static libavcodec: the H.264 decoder and parser, nothing else.
#
#   scripts/build-ffmpeg.sh ps5    -> deps/ps5/{lib,include}
#   scripts/build-ffmpeg.sh host   -> deps/host/{lib,include}
#
# PS5: uses the payload SDK's cross environment (toolchain/prospero.sh) and
# FreeBSD as the closest target OS. Other PS5 homebrew (EVOPlayer) ships
# FFmpeg built with the same SDK.
#
# x86 assembly (motion compensation, transforms) makes the H.264 decoder
# 7-17 % faster on real pictures, measured with the console toolchain's clang.
# The PS5 build has it on and needs nasm; FFMPEG_ASM=0 leaves it out. The host
# build leaves it out unless FFMPEG_ASM=1 is set.
set -euo pipefail

TARGET="${1:-}"
FFMPEG_TAG="n7.1.5"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SRC="$ROOT/deps/src/ffmpeg"
OUT="$ROOT/deps/$TARGET"
BUILD="$OUT/obj/ffmpeg"

if [ ! -f "$SRC/configure" ]; then
  mkdir -p "$ROOT/deps/src"
  git clone --depth 1 --branch "$FFMPEG_TAG" https://github.com/FFmpeg/FFmpeg.git "$SRC"
fi

COMMON=(
  --prefix="$OUT"
  --enable-static --disable-shared --enable-pic
  --disable-programs --disable-doc --disable-debug
  --disable-everything --disable-autodetect --disable-network
  --disable-avdevice --disable-avformat --disable-avfilter
  --disable-swscale --disable-swresample --disable-postproc
  --enable-avcodec --enable-avutil
  --enable-decoder=h264 --enable-parser=h264
)
case "$TARGET" in
  ps5) ASM_DEFAULT=1 ;;
  *)   ASM_DEFAULT=0 ;;
esac
if [ "${FFMPEG_ASM:-$ASM_DEFAULT}" != "1" ]; then
  COMMON+=(--disable-x86asm)
fi

case "$TARGET" in
  ps5)
    : "${PS5_PAYLOAD_SDK:?set PS5_PAYLOAD_SDK to the installed ps5-payload-sdk}"
    # shellcheck disable=SC1091
    source "$PS5_PAYLOAD_SDK/toolchain/prospero.sh"
    EXTRA=(
      --enable-cross-compile --target-os=freebsd --arch=x86_64
      --cc="$CC" --cxx="$CXX" --ar="$AR" --ranlib="$RANLIB" --nm="$NM"
      --strip="$STRIP" --pkg-config="$PKG_CONFIG" --host-cc=cc
    )
    ;;
  host)
    EXTRA=()
    ;;
  *)
    echo "usage: $0 ps5|host" >&2
    exit 2
    ;;
esac

rm -rf "$BUILD"
mkdir -p "$BUILD"
cd "$BUILD"
"$SRC/configure" "${COMMON[@]}" "${EXTRA[@]}" > configure.log 2>&1 || {
  tail -40 configure.log
  echo "FFmpeg configure failed; full log: $BUILD/configure.log (and ffbuild/config.log)" >&2
  exit 1
}
make -j"$(nproc 2>/dev/null || echo 4)" > make.log 2>&1 || {
  tail -40 make.log
  echo "FFmpeg build failed; full log: $BUILD/make.log" >&2
  exit 1
}
# prospero.sh exports DESTDIR (the SDK sysroot); install into deps/ instead.
make install DESTDIR= > /dev/null
echo "libavcodec ($FFMPEG_TAG, H.264 decoder only) -> $OUT/lib"
