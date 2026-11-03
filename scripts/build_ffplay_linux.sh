#!/usr/bin/env bash
#
# Build a self-contained ffplay for Linux x86_64 (AppImage, also used for Pardus).
#
# XDesktop opens the camera stream of Zaxe printers with the ffplay binary that
# build_linux_image.sh (src/dev-utils/platform/unix/build_linux_image.sh.in)
# copies next to the XDesktop binary in the AppDir. This script builds that
# binary from pinned, hash-checked sources:
#   - SDL2 (static; video through X11 and Wayland, audio through ALSA and
#     PulseAudio, which also covers PipeWire through pipewire-pulse). Every
#     backend library (libX11, libwayland-*, libxkbcommon, libEGL/libGL,
#     libasound, libpulse) is loaded at runtime with dlopen, so none of them
#     is a link-time dependency and missing ones only disable that backend.
#   - FFmpeg (static, only the components the camera stream needs; same
#     selection as scripts/build_ffplay_macos.sh)
#
# Output (default: <repo>/package/bin):
#   ffplay_linux_x86_64
# The binary is not committed to git.
#
# Runtime dependencies (checked with ldd at the end, the script fails on any
# other library): the glibc parts linux-vdso.so.1, libc.so.6, libm.so.6,
# ld-linux-x86-64.so.2, and on glibc < 2.34 also libpthread.so.0, libdl.so.2
# and librt.so.1 (merged into libc.so.6 since glibc 2.34). libmvec.so.1 (the
# glibc vector math library) is allowed too in case the compiler vectorizes
# math calls. glibc itself cannot be linked statically because SDL2 needs
# dlopen for its backends.
#
# glibc compatibility: the binary needs the glibc version of the machine that
# builds it (the script prints the highest GLIBC_ symbol version). Build it on
# the same distribution as the AppImage, or an older one.
#
# Prerequisites (Debian / Ubuntu / Pardus):
#   sudo apt install build-essential nasm pkg-config curl file \
#       libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxi-dev \
#       libxfixes-dev libxss-dev \
#       libwayland-dev libxkbcommon-dev libegl-dev libgl-dev libgles-dev \
#       libasound2-dev libpulse-dev
#   - build-essential: gcc, make, binutils (objdump); ldd comes with libc-bin
#   - nasm: x86_64 SIMD code of FFmpeg (see -N to build without it)
#   - libx11-dev, libxext-dev: required for the SDL2 X11 video driver;
#     libxrandr/xcursor/xi/xfixes/xss-dev are optional X11 extensions
#   - libwayland-dev (wayland-client, wayland-cursor, wayland-egl,
#     wayland-scanner), libxkbcommon-dev, libegl-dev, libgles-dev: required for
#     the SDL2 Wayland video driver (SDL2 2.30 needs EGL and GLES2 headers for it)
#   - libgl-dev: OpenGL renderer headers
#   - libasound2-dev, libpulse-dev: ALSA and PulseAudio audio drivers
# The script fails if SDL2 does not end up with the X11, Wayland, ALSA and
# PulseAudio drivers, all loaded dynamically.

set -Eeuo pipefail

# --- Pinned sources -----------------------------------------------------------
# Same versions and hashes as scripts/build_ffplay_macos.sh.
# FFmpeg: same tarball and hash as deps/FFMPEG/FFMPEG.cmake.
FFMPEG_VERSION="n7.0.3"
FFMPEG_URL="https://github.com/FFmpeg/FFmpeg/archive/refs/tags/${FFMPEG_VERSION}.tar.gz"
FFMPEG_SHA256="deedcabe339165214a3637df4c86a507aef0d793cf8774ff68735f4737e8ddbc"
FFMPEG_TARBALL="FFmpeg-${FFMPEG_VERSION}.tar.gz"
FFMPEG_SRC_NAME="FFmpeg-${FFMPEG_VERSION}"

# SDL2: official release asset from github.com/libsdl-org/SDL.
SDL2_VERSION="2.30.12"
SDL2_URL="https://github.com/libsdl-org/SDL/releases/download/release-${SDL2_VERSION}/SDL2-${SDL2_VERSION}.tar.gz"
SDL2_SHA256="ac356ea55e8b9dd0b2d1fa27da40ef7e238267ccf9324704850d5d47375b48ea"
SDL2_TARBALL="SDL2-${SDL2_VERSION}.tar.gz"
SDL2_SRC_NAME="SDL2-${SDL2_VERSION}"

ARCH="x86_64"
OUTPUT_NAME="ffplay_linux_${ARCH}"

# Libraries ffplay may link against at runtime (see the header).
ALLOWED_LIBS_REGEX='^(linux-vdso\.so\.1|libc\.so\.6|libm\.so\.6|libmvec\.so\.1|libpthread\.so\.0|libdl\.so\.2|librt\.so\.1|ld-linux-x86-64\.so\.2)$'

# --- Arguments ----------------------------------------------------------------
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"

TMP_BASE="${TMPDIR:-/tmp}"
TMP_BASE="${TMP_BASE%/}"
WORK_DIR="$TMP_BASE/xdesktop-ffplay-build-linux"
OUTPUT_DIR="$REPO_DIR/package/bin"
JOBS="$(nproc 2>/dev/null || echo 4)"
USE_X86ASM=1

usage() {
    cat <<EOF
Usage: scripts/build_ffplay_linux.sh [-w WORK_DIR] [-o OUTPUT_DIR] [-j JOBS] [-N] [-h]

Builds a self-contained ffplay (FFmpeg ${FFMPEG_VERSION}, SDL2 ${SDL2_VERSION}) for
Linux ${ARCH}, used by the XDesktop AppImage (also on Pardus).

  -w WORK_DIR    Download and build directory, outside the repository
                 (default: $WORK_DIR)
  -o OUTPUT_DIR  Where ${OUTPUT_NAME} goes
                 (default: $OUTPUT_DIR)
  -j JOBS        Parallel make jobs (default: $JOBS)
  -N             Build FFmpeg without nasm (no x86 SIMD, slower decoding)
  -h             Show this help

Prerequisites (Debian / Ubuntu / Pardus):
  sudo apt install build-essential nasm pkg-config curl file \\
      libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxi-dev \\
      libxfixes-dev libxss-dev \\
      libwayland-dev libxkbcommon-dev libegl-dev libgl-dev libgles-dev \\
      libasound2-dev libpulse-dev

Downloads are checked against pinned SHA256 hashes. The script fails unless
SDL2 has the X11, Wayland, ALSA and PulseAudio drivers (loaded with dlopen)
and the binary links only against glibc libraries.
EOF
}

while getopts ":w:o:j:Nh" opt; do
    case "$opt" in
        w) WORK_DIR="$OPTARG" ;;
        o) OUTPUT_DIR="$OPTARG" ;;
        j) JOBS="$OPTARG" ;;
        N) USE_X86ASM=0 ;;
        h) usage; exit 0 ;;
        :) echo "Option -$OPTARG requires an argument." >&2; usage >&2; exit 1 ;;
        *) echo "Unknown option -$OPTARG." >&2; usage >&2; exit 1 ;;
    esac
done
shift $((OPTIND - 1))
if [ $# -gt 0 ]; then
    echo "Unexpected argument: $1" >&2
    usage >&2
    exit 1
fi

# --- Helpers ------------------------------------------------------------------
APT_HINT="Install the prerequisites with:
       sudo apt install build-essential nasm pkg-config curl file libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxi-dev libxfixes-dev libxss-dev libwayland-dev libxkbcommon-dev libegl-dev libgl-dev libgles-dev libasound2-dev libpulse-dev"

log() {
    printf '\n==> %s\n' "$*"
}

die() {
    printf '\nERROR: %s\n' "$*" >&2
    exit 1
}

on_error() {
    printf '\nERROR: build failed (line %s). Logs and build trees are in %s\n' "$1" "$WORK_DIR" >&2
    printf '       FFmpeg configure log: %s/%s/ffmpeg-build/ffbuild/config.log\n' "$WORK_DIR" "$ARCH" >&2
    printf '       SDL2 configure log:   %s/%s/sdl2-build/config.log\n' "$WORK_DIR" "$ARCH" >&2
}
trap 'on_error $LINENO' ERR

require_tool() {
    command -v "$1" >/dev/null 2>&1 || die "'$1' not found. $2"
}

# Absolute path of a directory that may not exist yet.
abs_dir() {
    mkdir -p "$1"
    (cd "$1" && pwd)
}

# Download $1 to $2 unless a file with the expected SHA256 ($3) is already there.
fetch() {
    local url="$1" dest="$2" sha="$3" actual
    if [ -f "$dest" ]; then
        actual="$(sha256sum "$dest" | awk '{print $1}')"
        if [ "$actual" = "$sha" ]; then
            echo "Using cached $(basename "$dest") (SHA256 OK)"
            return 0
        fi
        echo "Cached $(basename "$dest") has a wrong hash, downloading again"
        rm -f "$dest"
    fi
    echo "Downloading $url"
    curl -fL --retry 3 -o "$dest.part" "$url"
    actual="$(sha256sum "$dest.part" | awk '{print $1}')"
    if [ "$actual" != "$sha" ]; then
        rm -f "$dest.part"
        die "SHA256 mismatch for $url
       expected: $sha
       actual:   $actual"
    fi
    mv "$dest.part" "$dest"
}

# Fail unless SDL_config.h ($1) defines $2.
require_sdl_define() {
    local config="$1" define="$2" what="$3"
    grep -q "^#define $define " "$config" || die "SDL2: $what is missing ($define not set in $config).
       $APT_HINT"
}

# Check the final binary: ELF x86-64, dynamically linked against glibc only.
verify_binary() {
    local file="$1" desc ldd_out libs bad glibc
    desc="$(file -b "$file")"
    case "$desc" in
        *"ELF 64-bit"*"x86-64"*) ;;
        *) die "$file is not an x86-64 ELF binary: $desc" ;;
    esac
    case "$desc" in
        *"dynamically linked"*) ;;
        *) die "$file is not dynamically linked against glibc: $desc" ;;
    esac
    ldd_out="$(ldd "$file" 2>&1)" || die "ldd failed for $file:
$ldd_out"
    case "$ldd_out" in
        *"not found"*) die "$file has unresolved libraries:
$ldd_out" ;;
    esac
    libs="$(printf '%s\n' "$ldd_out" | awk '{print $1}' | sed 's|.*/||')"
    [ -n "$libs" ] || die "$file: ldd returned no libraries"
    bad="$(printf '%s\n' "$libs" | grep -v -E "$ALLOWED_LIBS_REGEX" || true)"
    if [ -n "$bad" ]; then
        die "$file links against libraries outside glibc:
$bad
       Full ldd output:
$ldd_out"
    fi
    glibc="$(objdump -T "$file" | grep -o 'GLIBC_[0-9.]*' | sort -u -V | tail -n 1 || true)"
    echo "  file: $desc"
    echo "  libraries: $(printf '%s\n' "$libs" | tr '\n' ' ')"
    echo "  needs glibc: ${glibc:-unknown}"
}

# --- Environment --------------------------------------------------------------
[ "$(uname -s)" = "Linux" ] || die "this script only runs on Linux"
[ "$(uname -m)" = "$ARCH" ] || die "this script builds on and for $ARCH only (host: $(uname -m))"

require_tool cc "$APT_HINT"
require_tool make "$APT_HINT"
require_tool objdump "$APT_HINT"
require_tool pkg-config "$APT_HINT"
require_tool curl "$APT_HINT"
require_tool file "$APT_HINT"
require_tool ldd "ldd is part of glibc (libc-bin)"
require_tool sha256sum "sha256sum is part of coreutils"
require_tool tar "tar is required"

NASM_BIN=""
if [ "$USE_X86ASM" = "1" ]; then
    NASM_BIN="$(command -v nasm || true)"
    [ -n "$NASM_BIN" ] || die "nasm not found (needed for the FFmpeg SIMD code).
       Install it with: sudo apt install nasm
       or run with -N to build without SIMD (slower decoding)."
fi

case "$JOBS" in
    ''|*[!0-9]*) die "-j expects a number, got '$JOBS'" ;;
esac

WORK_DIR="$(abs_dir "$WORK_DIR")"
OUTPUT_DIR="$(abs_dir "$OUTPUT_DIR")"
case "$WORK_DIR" in
    *" "*) die "WORK_DIR must not contain spaces (autotools/FFmpeg configure limitation): $WORK_DIR" ;;
esac
case "$WORK_DIR/" in
    "$REPO_DIR"/*) die "WORK_DIR must be outside the repository: $WORK_DIR" ;;
esac

# Keep the host environment out of the build: no inherited flags or library
# paths. SDL2's configure still uses the system pkg-config files (X11,
# Wayland, ALSA, PulseAudio headers); FFmpeg only sees the local prefix.
unset CFLAGS CXXFLAGS CPPFLAGS LDFLAGS LIBS CPATH C_INCLUDE_PATH \
      CPLUS_INCLUDE_PATH LIBRARY_PATH LD_LIBRARY_PATH PKG_CONFIG_LIBDIR \
      PKG_CONFIG_SYSROOT_DIR || true
export PKG_CONFIG_PATH=""

CC_BIN="$(command -v cc)"
PKG_CONFIG_BIN="$(command -v pkg-config)"

echo "XDesktop ffplay build (Linux)"
echo "  FFmpeg:      $FFMPEG_VERSION"
echo "  SDL2:        $SDL2_VERSION"
echo "  Arch:        $ARCH"
echo "  cc:          $CC_BIN ($("$CC_BIN" -dumpfullversion -dumpversion 2>/dev/null || echo unknown))"
echo "  glibc:       $(ldd --version 2>/dev/null | head -n 1)"
echo "  pkg-config:  $PKG_CONFIG_BIN"
echo "  nasm:        ${NASM_BIN:-disabled (-N)}"
echo "  Work dir:    $WORK_DIR"
echo "  Output dir:  $OUTPUT_DIR"
echo "  Jobs:        $JOBS"

# --- Sources ------------------------------------------------------------------
log "Fetching sources"
mkdir -p "$WORK_DIR/downloads"
fetch "$FFMPEG_URL" "$WORK_DIR/downloads/$FFMPEG_TARBALL" "$FFMPEG_SHA256"
fetch "$SDL2_URL" "$WORK_DIR/downloads/$SDL2_TARBALL" "$SDL2_SHA256"

log "Extracting sources"
rm -rf "$WORK_DIR/src"
mkdir -p "$WORK_DIR/src"
tar -xzf "$WORK_DIR/downloads/$FFMPEG_TARBALL" -C "$WORK_DIR/src"
tar -xzf "$WORK_DIR/downloads/$SDL2_TARBALL" -C "$WORK_DIR/src"
FFMPEG_SRC="$WORK_DIR/src/$FFMPEG_SRC_NAME"
SDL2_SRC="$WORK_DIR/src/$SDL2_SRC_NAME"
[ -x "$FFMPEG_SRC/configure" ] || die "FFmpeg configure not found in $FFMPEG_SRC"
[ -x "$SDL2_SRC/configure" ] || die "SDL2 configure not found in $SDL2_SRC"

# --- SDL2 ---------------------------------------------------------------------
build_sdl2() {
    local prefix="$1" build="$2" config

    log "SDL2 $SDL2_VERSION: configure"
    rm -rf "$build"
    mkdir -p "$build"
    # Static library only. ffplay needs video, audio and events. Video: X11
    # and Wayland (Wayland needs EGL + GLES2 in SDL2 2.30), with the OpenGL /
    # GLES2 renderers; libdecor is left out (SDL2 prefers X11/XWayland
    # anyway). Audio: ALSA and PulseAudio (PipeWire systems run
    # pipewire-pulse). Every backend uses the *-shared (dlopen) mode, so
    # nothing ends up in the binary's NEEDED list. Joystick, haptic, HIDAPI,
    # sensors, power, udev, D-Bus, IME, KMSDRM, Vulkan and the other audio
    # backends are left out, and SDL's own iconv replaces the system one.
    (
        cd "$build"
        CC="$CC_BIN" \
        CFLAGS="-O2" \
        PKG_CONFIG="$PKG_CONFIG_BIN" \
        "$SDL2_SRC/configure" \
            --prefix="$prefix" \
            --disable-shared \
            --enable-static \
            --disable-rpath \
            --enable-video \
            --enable-video-x11 \
            --enable-x11-shared \
            --enable-video-wayland \
            --enable-wayland-shared \
            --disable-libdecor \
            --enable-video-opengl \
            --enable-video-opengles \
            --enable-video-opengles2 \
            --disable-video-opengles1 \
            --disable-video-vulkan \
            --disable-video-kmsdrm \
            --disable-video-rpi \
            --disable-video-vivante \
            --disable-video-directfb \
            --enable-audio \
            --enable-alsa \
            --enable-alsa-shared \
            --enable-pulseaudio \
            --enable-pulseaudio-shared \
            --disable-pipewire \
            --disable-jack \
            --disable-esd \
            --disable-arts \
            --disable-nas \
            --disable-sndio \
            --disable-fusionsound \
            --disable-oss \
            --disable-libsamplerate \
            --disable-joystick \
            --disable-joystick-virtual \
            --disable-hidapi \
            --disable-haptic \
            --disable-sensor \
            --disable-power \
            --disable-libudev \
            --disable-dbus \
            --disable-ime \
            --disable-ibus \
            --disable-fcitx \
            --disable-system-iconv
    )

    log "SDL2 $SDL2_VERSION: build"
    make -C "$build" -j"$JOBS"
    make -C "$build" install

    [ -f "$prefix/lib/libSDL2.a" ] || die "SDL2: libSDL2.a was not installed"
    [ -f "$prefix/lib/pkgconfig/sdl2.pc" ] || die "SDL2: sdl2.pc was not installed"
    if ls "$prefix"/lib/libSDL2*.so* >/dev/null 2>&1; then
        die "SDL2: a shared library was built, expected static only"
    fi

    config="$prefix/include/SDL2/SDL_config.h"
    [ -f "$config" ] || die "SDL2: $config was not installed"
    require_sdl_define "$config" SDL_VIDEO_DRIVER_X11 "the X11 video driver"
    require_sdl_define "$config" SDL_VIDEO_DRIVER_X11_DYNAMIC "dynamic loading of libX11"
    require_sdl_define "$config" SDL_VIDEO_DRIVER_X11_DYNAMIC_XEXT "dynamic loading of libXext"
    require_sdl_define "$config" SDL_VIDEO_DRIVER_WAYLAND "the Wayland video driver"
    require_sdl_define "$config" SDL_VIDEO_DRIVER_WAYLAND_DYNAMIC "dynamic loading of libwayland-client"
    require_sdl_define "$config" SDL_AUDIO_DRIVER_ALSA "the ALSA audio driver"
    require_sdl_define "$config" SDL_AUDIO_DRIVER_ALSA_DYNAMIC "dynamic loading of libasound"
    require_sdl_define "$config" SDL_AUDIO_DRIVER_PULSEAUDIO "the PulseAudio audio driver"
    require_sdl_define "$config" SDL_AUDIO_DRIVER_PULSEAUDIO_DYNAMIC "dynamic loading of libpulse"
    echo "  SDL2 drivers: X11, Wayland, ALSA, PulseAudio (all dlopen)"
}

# --- FFmpeg -------------------------------------------------------------------
build_ffmpeg() {
    local prefix="$1" build="$2" asm_opts

    if [ -n "$NASM_BIN" ]; then
        asm_opts="--x86asmexe=$NASM_BIN"
    else
        asm_opts="--disable-x86asm"
    fi

    log "FFmpeg $FFMPEG_VERSION: configure"
    rm -rf "$build"
    mkdir -p "$build"
    # Component selection is the same as in scripts/build_ffplay_macos.sh:
    # deps/FFMPEG/FFMPEG.cmake (minus https, which would need TLS), plus the
    # mjpeg demuxer and the filters ffplay uses for rotated streams.
    # Autodetection is off, so nothing from the host (VAAPI, VDPAU, Xlib/XCB,
    # ALSA, zlib, iconv, ...) is picked up; SDL2 is the only external library
    # and comes from the local prefix. As on macOS, this also leaves out
    # pthreads: decoding is single-threaded, which avoids the extra latency of
    # frame threading for the live camera stream.
    (
        cd "$build"
        PKG_CONFIG_LIBDIR="$prefix/lib/pkgconfig" \
        "$FFMPEG_SRC/configure" \
            --prefix="$prefix" \
            --target-os=linux \
            --arch="$ARCH" \
            --cc="$CC_BIN" \
            --pkg-config="$PKG_CONFIG_BIN" \
            --pkg-config-flags=--static \
            $asm_opts \
            --enable-static \
            --disable-shared \
            --disable-autodetect \
            --disable-doc \
            --disable-programs \
            --enable-ffplay \
            --disable-ffmpeg \
            --disable-ffprobe \
            --enable-sdl2 \
            --disable-avdevice \
            --disable-vaapi \
            --disable-vdpau \
            --disable-xlib \
            --disable-libxcb \
            --disable-alsa \
            --disable-zlib \
            --disable-bzlib \
            --disable-lzma \
            --disable-iconv \
            --disable-openssl \
            --enable-small \
            --disable-outdevs \
            --disable-filters \
            --enable-filter='*null*,afade,*fifo,*format,*resample,aeval,allrgb,allyuv,atempo,pan,*bars,color,*key,crop,draw*,eq*,framerate,*_qsv,*_vaapi,*v4l2*,hw*,scale,volume,test*,transpose,hflip,vflip,rotate' \
            --disable-protocols \
            --enable-protocol=file,fd,pipe,tcp,udp,rtp,http \
            --disable-muxers \
            --enable-muxer=rtp \
            --disable-encoders \
            --disable-decoders \
            --enable-decoder='*aac*,h264*,mp3*,mjpeg,rv*' \
            --disable-demuxers \
            --enable-demuxer=h264,mjpeg,mp3,mov,mpjpeg,rtsp,sdp
    )

    grep -q '^#define CONFIG_SDL2 1' "$build/config.h" || die "FFmpeg: SDL2 was not found by configure"
    grep -q '^#define CONFIG_FFPLAY 1' "$build/config.h" || die "FFmpeg: ffplay is not enabled after configure"

    log "FFmpeg $FFMPEG_VERSION: build"
    make -C "$build" -j"$JOBS"
    [ -x "$build/ffplay" ] || die "FFmpeg: ffplay was not built"
}

# --- Build --------------------------------------------------------------------
prefix="$WORK_DIR/$ARCH/prefix"
rm -rf "$prefix"
mkdir -p "$prefix"
build_sdl2 "$prefix" "$WORK_DIR/$ARCH/sdl2-build"
build_ffmpeg "$prefix" "$WORK_DIR/$ARCH/ffmpeg-build"

log "ffplay: verify and install"
out="$OUTPUT_DIR/$OUTPUT_NAME"
# The FFmpeg build already strips ffplay (ffplay_g keeps the symbols).
cp "$WORK_DIR/$ARCH/ffmpeg-build/ffplay" "$out.tmp"
chmod 755 "$out.tmp"
verify_binary "$out.tmp"
mv "$out.tmp" "$out"

log "Done"
ldd "$out"
ls -l "$out"
echo
echo "build_linux_image.sh copies $out into the AppDir as bin/ffplay."
