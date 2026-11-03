#!/bin/bash
#
# Build a self-contained ffplay for macOS (arm64, x86_64 and a universal binary).
#
# XDesktop opens the camera stream of Zaxe printers with the ffplay binary that
# build_release_macos.sh copies into XDesktop.app/Contents/MacOS. This script
# builds that binary from pinned, hash-checked sources:
#   - SDL2 (static, video through Cocoa/Metal, audio through CoreAudio only)
#   - FFmpeg (static, only the components the camera stream needs)
# The result links against macOS system libraries and frameworks only.
#
# Output (default: <repo>/package/bin):
#   ffplay_arm64, ffplay_x86_64, ffplay_universal
# The binaries are not committed to git.
#
# Prerequisites:
#   - Xcode Command Line Tools (clang, make, lipo, otool, strip, codesign):
#       xcode-select --install
#   - pkg-config or pkgconf (only used to read the locally built sdl2.pc):
#       brew install pkgconf
#   - nasm (x86_64 SIMD code of FFmpeg; see -N to build without it):
#       brew install nasm
#   - curl and shasum (part of macOS)
#
# Works with the bash 3.2 that ships with macOS.

set -Eeuo pipefail

# --- Pinned sources -----------------------------------------------------------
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

# Same minimum macOS version as the app (build_release_macos.sh -t default).
MIN_MACOS="12.0"
ARCHS="arm64 x86_64"

# --- Arguments ----------------------------------------------------------------
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"

TMP_BASE="${TMPDIR:-/tmp}"
TMP_BASE="${TMP_BASE%/}"
WORK_DIR="$TMP_BASE/xdesktop-ffplay-build"
OUTPUT_DIR="$REPO_DIR/package/bin"
JOBS="$(sysctl -n hw.ncpu 2>/dev/null || echo 4)"
USE_X86ASM=1

usage() {
    cat <<EOF
Usage: scripts/build_ffplay_macos.sh [-w WORK_DIR] [-o OUTPUT_DIR] [-j JOBS] [-N] [-h]

Builds a self-contained ffplay (FFmpeg ${FFMPEG_VERSION}, SDL2 ${SDL2_VERSION}) for
arm64 and x86_64 and combines them into a universal binary.

  -w WORK_DIR    Download and build directory, outside the repository
                 (default: $WORK_DIR)
  -o OUTPUT_DIR  Where ffplay_arm64, ffplay_x86_64 and ffplay_universal go
                 (default: $OUTPUT_DIR)
  -j JOBS        Parallel make jobs (default: $JOBS)
  -N             Build the x86_64 FFmpeg without nasm (no x86 SIMD, slower decoding)
  -h             Show this help

Prerequisites: Xcode Command Line Tools, pkg-config (or pkgconf), nasm.
Downloads are checked against pinned SHA256 hashes. The script fails unless
every binary contains the expected architectures, targets macOS ${MIN_MACOS} and
links only against /System/Library/... and /usr/lib/... libraries.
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
log() {
    printf '\n==> %s\n' "$*"
}

die() {
    printf '\nERROR: %s\n' "$*" >&2
    exit 1
}

on_error() {
    printf '\nERROR: build failed (line %s). Logs and build trees are in %s\n' "$1" "$WORK_DIR" >&2
    printf '       FFmpeg configure log: %s/<arch>/ffmpeg-build/ffbuild/config.log\n' "$WORK_DIR" >&2
    printf '       SDL2 configure log:   %s/<arch>/sdl2-build/config.log\n' "$WORK_DIR" >&2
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
        actual="$(shasum -a 256 "$dest" | awk '{print $1}')"
        if [ "$actual" = "$sha" ]; then
            echo "Using cached $(basename "$dest") (SHA256 OK)"
            return 0
        fi
        echo "Cached $(basename "$dest") has a wrong hash, downloading again"
        rm -f "$dest"
    fi
    echo "Downloading $url"
    curl -fL --retry 3 -o "$dest.part" "$url"
    actual="$(shasum -a 256 "$dest.part" | awk '{print $1}')"
    if [ "$actual" != "$sha" ]; then
        rm -f "$dest.part"
        die "SHA256 mismatch for $url
       expected: $sha
       actual:   $actual"
    fi
    mv "$dest.part" "$dest"
}

# Check one architecture slice of a Mach-O file: minimum macOS version and
# linked libraries (system only). Exits on failure.
verify_slice() {
    local file="$1" arch="$2" minos libs bad
    minos="$(otool -arch "$arch" -l "$file" | awk '/LC_BUILD_VERSION/ {found=1} found && !done && $1 == "minos" {print $2; done=1}')"
    if [ "$minos" != "$MIN_MACOS" ]; then
        die "$file ($arch): minimum macOS is '${minos:-unknown}', expected $MIN_MACOS"
    fi
    libs="$(otool -arch "$arch" -L "$file" | tail -n +2 | awk '{print $1}')"
    [ -n "$libs" ] || die "$file ($arch): otool -L returned no libraries"
    bad="$(printf '%s\n' "$libs" | grep -v -E '^(/System/Library/|/usr/lib/)' || true)"
    if [ -n "$bad" ]; then
        die "$file ($arch) links against non-system libraries:
$bad"
    fi
    echo "  $arch: minos $minos, $(printf '%s\n' "$libs" | wc -l | tr -d ' ') system libraries"
}

# Check that $1 contains exactly the architectures listed in $2.
verify_archs() {
    local file="$1" expected="$2" actual a
    actual="$(lipo -archs "$file")"
    for a in $expected; do
        case " $actual " in
            *" $a "*) ;;
            *) die "$file: architecture $a missing (lipo -archs: $actual)" ;;
        esac
    done
    for a in $actual; do
        case " $expected " in
            *" $a "*) ;;
            *) die "$file: unexpected architecture $a (lipo -archs: $actual)" ;;
        esac
    done
}

# --- Environment --------------------------------------------------------------
[ "$(uname -s)" = "Darwin" ] || die "this script only runs on macOS"

require_tool xcrun "Install the Xcode Command Line Tools: xcode-select --install"
require_tool make "Install the Xcode Command Line Tools: xcode-select --install"
require_tool lipo "Install the Xcode Command Line Tools: xcode-select --install"
require_tool otool "Install the Xcode Command Line Tools: xcode-select --install"
require_tool codesign "Install the Xcode Command Line Tools: xcode-select --install"
require_tool curl "curl is part of macOS"
require_tool shasum "shasum is part of macOS"

CLANG="$(xcrun --sdk macosx --find clang)" || die "clang not found. Install the Xcode Command Line Tools: xcode-select --install"
SDK_PATH="$(xcrun --sdk macosx --show-sdk-path)" || die "macOS SDK not found. Install the Xcode Command Line Tools: xcode-select --install"

PKG_CONFIG_BIN="$(command -v pkg-config || command -v pkgconf || true)"
[ -n "$PKG_CONFIG_BIN" ] || die "pkg-config not found. Install it with: brew install pkgconf"

NASM_BIN=""
if [ "$USE_X86ASM" = "1" ]; then
    NASM_BIN="$(command -v nasm || true)"
    [ -n "$NASM_BIN" ] || die "nasm not found (needed for the x86_64 FFmpeg SIMD code).
       Install it with: brew install nasm
       or run with -N to build the x86_64 slice without SIMD (slower decoding)."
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

# Keep the host environment out of the build: no inherited flags, no Homebrew or
# MacPorts libraries. pkg-config only sees the local per-arch prefix.
unset CFLAGS CXXFLAGS OBJCFLAGS CPPFLAGS LDFLAGS LIBS CPATH C_INCLUDE_PATH \
      OBJC_INCLUDE_PATH CPLUS_INCLUDE_PATH LIBRARY_PATH DYLD_LIBRARY_PATH \
      DYLD_FALLBACK_LIBRARY_PATH PKG_CONFIG_SYSROOT_DIR || true
export PKG_CONFIG_PATH=""
export MACOSX_DEPLOYMENT_TARGET="$MIN_MACOS"
# The toolchain clang found through xcrun (unlike the /usr/bin/clang shim) has
# no default SDK: without -isysroot or SDKROOT it cannot find <ctype.h>. Point
# SDKROOT at the selected SDK so that every compiler call gets it, including
# the ones that do not see our CFLAGS (autoconf preprocessor checks in SDL2,
# FFmpeg's host compiler).
export SDKROOT="$SDK_PATH"

HOST_ARCH="$(uname -m)"

echo "XDesktop ffplay build"
echo "  FFmpeg:      $FFMPEG_VERSION"
echo "  SDL2:        $SDL2_VERSION"
echo "  Archs:       $ARCHS (host: $HOST_ARCH)"
echo "  macOS min:   $MIN_MACOS"
echo "  SDK:         $SDK_PATH"
echo "  clang:       $CLANG"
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
    local arch="$1" prefix="$2" build="$3" triplet host_opts=""
    case "$arch" in
        arm64) triplet="aarch64-apple-darwin" ;;
        x86_64) triplet="x86_64-apple-darwin" ;;
    esac
    if [ "$arch" != "$HOST_ARCH" ]; then
        host_opts="--host=$triplet"
    fi

    log "SDL2 $SDL2_VERSION ($arch): configure"
    rm -rf "$build"
    mkdir -p "$build"
    # Static library only. ffplay needs video (Cocoa + Metal renderer), audio
    # (CoreAudio) and events; joystick, haptic, HIDAPI, sensors, power, X11,
    # OpenGL/GLES and Vulkan are left out, and SDL's own iconv replaces the
    # system one.
    (
        cd "$build"
        CC="$CLANG -arch $arch" \
        CFLAGS="-O2 -isysroot $SDK_PATH -mmacosx-version-min=$MIN_MACOS" \
        LDFLAGS="-isysroot $SDK_PATH -mmacosx-version-min=$MIN_MACOS" \
        PKG_CONFIG="$PKG_CONFIG_BIN" \
        PKG_CONFIG_LIBDIR="$prefix/lib/pkgconfig" \
        "$SDL2_SRC/configure" \
            --prefix="$prefix" \
            $host_opts \
            --disable-shared \
            --enable-static \
            --disable-rpath \
            --enable-video \
            --enable-video-cocoa \
            --enable-video-metal \
            --enable-render-metal \
            --enable-audio \
            --disable-joystick \
            --disable-joystick-mfi \
            --disable-joystick-virtual \
            --disable-hidapi \
            --disable-haptic \
            --disable-sensor \
            --disable-power \
            --disable-video-x11 \
            --disable-video-wayland \
            --disable-video-kmsdrm \
            --disable-video-rpi \
            --disable-video-vivante \
            --disable-video-opengl \
            --disable-video-opengles \
            --disable-video-vulkan \
            --disable-libsamplerate \
            --disable-system-iconv \
            --disable-dbus \
            --disable-ibus \
            --disable-fcitx
    )

    log "SDL2 $SDL2_VERSION ($arch): build"
    make -C "$build" -j"$JOBS"
    make -C "$build" install

    [ -f "$prefix/lib/libSDL2.a" ] || die "SDL2 ($arch): libSDL2.a was not installed"
    [ -f "$prefix/lib/pkgconfig/sdl2.pc" ] || die "SDL2 ($arch): sdl2.pc was not installed"
    if ls "$prefix"/lib/*.dylib >/dev/null 2>&1; then
        die "SDL2 ($arch): a shared library was built, expected static only"
    fi
}

# --- FFmpeg -------------------------------------------------------------------
build_ffmpeg() {
    local arch="$1" prefix="$2" build="$3" ff_arch cross_opts="" asm_opts=""
    case "$arch" in
        arm64) ff_arch="aarch64" ;;
        x86_64) ff_arch="x86_64" ;;
    esac
    if [ "$arch" != "$HOST_ARCH" ]; then
        cross_opts="--enable-cross-compile"
    fi
    if [ "$arch" = "x86_64" ]; then
        if [ -n "$NASM_BIN" ]; then
            asm_opts="--x86asmexe=$NASM_BIN"
        else
            asm_opts="--disable-x86asm"
        fi
    fi

    log "FFmpeg $FFMPEG_VERSION ($arch): configure"
    rm -rf "$build"
    mkdir -p "$build"
    # Component selection follows deps/FFMPEG/FFMPEG.cmake (minus https, which
    # would need TLS), plus the mjpeg demuxer and the filters ffplay uses for
    # rotated streams. Autodetection is off, so nothing from the host (Homebrew,
    # VideoToolbox, AudioToolbox, SecureTransport, zlib, iconv, ...) is picked
    # up; SDL2 is the only external library and comes from the local prefix.
    # The host compiler (for build-time helpers, and configure's C11 check) is
    # set explicitly: the same clang without -arch, so it targets the machine
    # running the build for both slices, with the SDK given directly since it
    # does not see --extra-cflags/--extra-ldflags.
    (
        cd "$build"
        PKG_CONFIG_LIBDIR="$prefix/lib/pkgconfig" \
        "$FFMPEG_SRC/configure" \
            --prefix="$prefix" \
            --target-os=darwin \
            --arch="$ff_arch" \
            $cross_opts \
            --cc="$CLANG -arch $arch" \
            --extra-cflags="-isysroot $SDK_PATH -mmacosx-version-min=$MIN_MACOS" \
            --extra-ldflags="-isysroot $SDK_PATH -mmacosx-version-min=$MIN_MACOS" \
            --host-cc="$CLANG" \
            --host-cflags="-isysroot $SDK_PATH" \
            --host-ldflags="-isysroot $SDK_PATH" \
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
            --disable-videotoolbox \
            --disable-audiotoolbox \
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

    grep -q '^#define CONFIG_SDL2 1' "$build/config.h" || die "FFmpeg ($arch): SDL2 was not found by configure"
    grep -q '^#define CONFIG_FFPLAY 1' "$build/config.h" || die "FFmpeg ($arch): ffplay is not enabled after configure"

    log "FFmpeg $FFMPEG_VERSION ($arch): build"
    make -C "$build" -j"$JOBS"
    [ -x "$build/ffplay" ] || die "FFmpeg ($arch): ffplay was not built"
}

# --- Per-architecture builds --------------------------------------------------
for arch in $ARCHS; do
    prefix="$WORK_DIR/$arch/prefix"
    rm -rf "$prefix"
    mkdir -p "$prefix"
    build_sdl2 "$arch" "$prefix" "$WORK_DIR/$arch/sdl2-build"
    build_ffmpeg "$arch" "$prefix" "$WORK_DIR/$arch/ffmpeg-build"

    log "ffplay ($arch): verify and install"
    out="$OUTPUT_DIR/ffplay_$arch"
    cp "$WORK_DIR/$arch/ffmpeg-build/ffplay" "$out.tmp"
    # The binary is stripped by the FFmpeg build; give it a fresh ad-hoc
    # signature so it runs as is (arm64 requires a signature).
    codesign --force --sign - "$out.tmp"
    verify_archs "$out.tmp" "$arch"
    verify_slice "$out.tmp" "$arch"
    mv "$out.tmp" "$out"
    echo "  -> $out"
done

# --- Universal binary ---------------------------------------------------------
log "ffplay universal: lipo and verify"
universal="$OUTPUT_DIR/ffplay_universal"
lipo -create "$OUTPUT_DIR/ffplay_arm64" "$OUTPUT_DIR/ffplay_x86_64" -output "$universal.tmp"
verify_archs "$universal.tmp" "$ARCHS"
for arch in $ARCHS; do
    verify_slice "$universal.tmp" "$arch"
done
codesign --verify "$universal.tmp"
mv "$universal.tmp" "$universal"

log "Done"
lipo -info "$universal"
for arch in $ARCHS; do
    echo "otool -L ($arch):"
    otool -arch "$arch" -L "$universal" | tail -n +2
done
ls -l "$OUTPUT_DIR"/ffplay_arm64 "$OUTPUT_DIR"/ffplay_x86_64 "$OUTPUT_DIR"/ffplay_universal
echo
echo "build_release_macos.sh picks the matching binary from $OUTPUT_DIR."
