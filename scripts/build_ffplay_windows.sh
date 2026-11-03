#!/usr/bin/env bash
#
# Build a minimal, self-contained ffplay.exe for Windows (x64 or arm64).
#
# XDesktop opens the camera stream of Zaxe printers with the ffplay.exe that
# sits next to XDesktop.exe (ZaxeDevice::switch_cam_on()). The Windows build
# picks it up from package/bin/<win64|winarm64>/ffplay.exe
# (cmake/modules/XDesktopFfplay.cmake). This script builds that binary from
# pinned, hash-checked sources:
#   - SDL2 (static; Windows video driver with the Direct3D/OpenGL renderers,
#     audio through WASAPI, DirectSound and WinMM; joystick, haptic, sensors
#     and the other optional subsystems are left out)
#   - FFmpeg (static, only the components the camera stream needs; same
#     selection as scripts/build_ffplay_macos.sh and build_ffplay_linux.sh)
# The executable is linked with -static, so the compiler runtime (libgcc,
# libwinpthread, or libc++/libunwind/compiler-rt with clang) is inside it and
# it imports only Windows system DLLs (checked at the end).
#
# Runs inside MSYS2 (https://www.msys2.org) on Windows, in the shell that
# matches the target:
#   x64:   UCRT64 shell (recommended) or MINGW64 shell -> package/bin/win64/ffplay.exe
#   arm64: CLANGARM64 shell (on Windows on ARM)        -> package/bin/winarm64/ffplay.exe
#
# Prerequisites (run once in that shell):
#   UCRT64:     pacman -S --needed base-devel curl mingw-w64-ucrt-x86_64-toolchain mingw-w64-ucrt-x86_64-pkgconf mingw-w64-ucrt-x86_64-nasm
#   MINGW64:    pacman -S --needed base-devel curl mingw-w64-x86_64-toolchain mingw-w64-x86_64-pkgconf mingw-w64-x86_64-nasm
#   CLANGARM64: pacman -S --needed base-devel curl mingw-w64-clang-aarch64-toolchain mingw-w64-clang-aarch64-pkgconf
# (nasm is only used for the x86_64 SIMD code of FFmpeg; see -N.)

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

# DLLs ffplay.exe may import: Windows system libraries only (matched without
# regard to case). Anything else (libgcc_s_*.dll, libwinpthread-1.dll,
# libc++.dll, libunwind.dll, SDL2.dll, av*.dll, zlib1.dll, ...) fails the build.
ALLOWED_DLLS="KERNEL32 USER32 GDI32 WINMM IMM32 OLE32 OLEAUT32 SHELL32 SETUPAPI
VERSION ADVAPI32 WS2_32 BCRYPT MSVCRT UCRTBASE NTDLL CFGMGR32 SHLWAPI SECUR32
CRYPT32 IPHLPAPI DWMAPI UXTHEME SHCORE AVRT DSOUND DXGI D3D9 D3D11 D3D12
OPENGL32 RPCRT4 USERENV PSAPI COMDLG32"
ALLOWED_DLL_PREFIXES="API-MS-WIN-CRT- API-MS-WIN-CORE-"

# --- Arguments ----------------------------------------------------------------
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"

TMP_BASE="${TMPDIR:-/tmp}"
TMP_BASE="${TMP_BASE%/}"
WORK_DIR=""
OUTPUT_DIR=""
JOBS="$(nproc 2>/dev/null || echo 4)"
USE_ASM=1

usage() {
    cat <<EOF
Usage: scripts/build_ffplay_windows.sh [-w WORK_DIR] [-o OUTPUT_DIR] [-j JOBS] [-N] [-h]

Builds a minimal, self-contained ffplay.exe (FFmpeg ${FFMPEG_VERSION}, SDL2 ${SDL2_VERSION})
for Windows inside MSYS2. The target follows the MSYS2 shell:
  UCRT64 or MINGW64 shell -> x64,   output package/bin/win64/ffplay.exe
  CLANGARM64 shell        -> arm64, output package/bin/winarm64/ffplay.exe

  -w WORK_DIR    Download and build directory, outside the repository, no spaces
                 (default: $TMP_BASE/xdesktop-ffplay-build-windows-<arch>)
  -o OUTPUT_DIR  Where ffplay.exe goes
                 (default: <repo>/package/bin/<win64|winarm64>)
  -j JOBS        Parallel make jobs (default: $JOBS)
  -N             Build FFmpeg without assembly (x64: no nasm; slower decoding)
  -h             Show this help

Prerequisites (run once in the matching MSYS2 shell):
  UCRT64:     pacman -S --needed base-devel curl mingw-w64-ucrt-x86_64-toolchain mingw-w64-ucrt-x86_64-pkgconf mingw-w64-ucrt-x86_64-nasm
  MINGW64:    pacman -S --needed base-devel curl mingw-w64-x86_64-toolchain mingw-w64-x86_64-pkgconf mingw-w64-x86_64-nasm
  CLANGARM64: pacman -S --needed base-devel curl mingw-w64-clang-aarch64-toolchain mingw-w64-clang-aarch64-pkgconf

Downloads are checked against pinned SHA256 hashes. The script fails unless
ffplay.exe has the expected architecture and imports only Windows system DLLs.
After that, configure XDesktop as usual (build_win.bat); CMake copies the file
next to XDesktop.exe and into the installer.
EOF
}

while getopts ":w:o:j:Nh" opt; do
    case "$opt" in
        w) WORK_DIR="$OPTARG" ;;
        o) OUTPUT_DIR="$OPTARG" ;;
        j) JOBS="$OPTARG" ;;
        N) USE_ASM=0 ;;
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
    printf '       FFmpeg configure log: %s/ffmpeg-build/ffbuild/config.log\n' "$WORK_DIR" >&2
    printf '       SDL2 configure log:   %s/sdl2-build/config.log\n' "$WORK_DIR" >&2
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
    grep -q "^#define $define " "$config" || die "SDL2: $what is missing ($define not set in $config)"
}

# Is DLL name $1 on the allow list?
dll_allowed() {
    local name allowed prefix
    name="$(printf '%s' "$1" | tr '[:lower:]' '[:upper:]')"
    name="${name%.DLL}"
    for allowed in $ALLOWED_DLLS; do
        [ "$name" = "$allowed" ] && return 0
    done
    for prefix in $ALLOWED_DLL_PREFIXES; do
        case "$name" in
            "$prefix"*) return 0 ;;
        esac
    done
    return 1
}

# Check the final executable: PE for the target architecture, system DLL
# imports only.
verify_binary() {
    local file="$1" header dlls dll bad="" size
    header="$("$OBJDUMP_BIN" -f "$file")" || die "$OBJDUMP_BIN -f failed for $file"
    # objdump -f prints e.g. "file format pei-x86-64" (binutils) or
    # "file format coff-arm64" (llvm-objdump).
    local format_ok=0 format
    format="$(printf '%s\n' "$header" | grep -i 'file format' | tr '[:upper:]' '[:lower:]' || true)"
    if [ "$ARCH" = "x86_64" ]; then
        case "$format" in *x86-64*) format_ok=1 ;; esac
    else
        case "$format" in *arm64*|*aarch64*) format_ok=1 ;; esac
    fi
    [ "$format_ok" = "1" ] || die "$file does not look like a $ARCH executable:
$header"
    dlls="$("$OBJDUMP_BIN" -p "$file" | awk '/DLL Name:/ {print $3}' | sort -u -f || true)"
    [ -n "$dlls" ] || die "$file: $OBJDUMP_BIN -p shows no imported DLLs"
    for dll in $dlls; do
        dll_allowed "$dll" || bad="$bad $dll"
    done
    if [ -n "$bad" ]; then
        die "$file imports non-system DLLs:$bad
       All imports: $(printf '%s ' $dlls)"
    fi
    size="$(wc -c < "$file" | tr -d ' ')"
    echo "  format: ${format#*file format }"
    echo "  imports: $(printf '%s ' $dlls)"
    echo "  size: $size bytes ($(( (size + 524288) / 1048576 )) MB)"
}

# --- Environment --------------------------------------------------------------
MSYSTEM_NAME="${MSYSTEM:-}"
case "$MSYSTEM_NAME" in
    UCRT64|MINGW64)
        ARCH="x86_64"
        FF_ARCH="x86_64"
        OUT_SUBDIR="win64"
        CC_NAME="gcc"
        ;;
    CLANGARM64)
        ARCH="aarch64"
        FF_ARCH="aarch64"
        OUT_SUBDIR="winarm64"
        CC_NAME="clang"
        ;;
    "")
        die "this script runs inside MSYS2 on Windows (MSYSTEM is not set).
       Open the UCRT64 (x64) or CLANGARM64 (arm64) shell from the MSYS2 start menu entries." ;;
    *)
        die "unsupported MSYS2 shell '$MSYSTEM_NAME'.
       Use the UCRT64 or MINGW64 shell for x64, or the CLANGARM64 shell for arm64." ;;
esac
HOST_TRIPLET="${MINGW_CHOST:-}"
[ -n "$HOST_TRIPLET" ] || die "MINGW_CHOST is not set; open a real $MSYSTEM_NAME shell (not 'env MSYSTEM=...')"
PKG_PREFIX="${MINGW_PACKAGE_PREFIX:-mingw-w64-?}"
NASM_PKG=""
if [ "$ARCH" = "x86_64" ]; then
    NASM_PKG=" ${PKG_PREFIX}-nasm"
fi
PACMAN_HINT="Install the prerequisites with:
       pacman -S --needed base-devel curl ${PKG_PREFIX}-toolchain ${PKG_PREFIX}-pkgconf${NASM_PKG}"

[ -n "$WORK_DIR" ] || WORK_DIR="$TMP_BASE/xdesktop-ffplay-build-windows-$OUT_SUBDIR"
[ -n "$OUTPUT_DIR" ] || OUTPUT_DIR="$REPO_DIR/package/bin/$OUT_SUBDIR"

require_tool "$CC_NAME" "$PACMAN_HINT"
require_tool make "$PACMAN_HINT"
require_tool pkg-config "$PACMAN_HINT"
require_tool curl "$PACMAN_HINT"
require_tool sha256sum "sha256sum is part of coreutils"
require_tool tar "tar is part of the MSYS2 base system"

# Prefer the toolchain's own objdump: llvm-objdump in the clang environment
# (an MSYS binutils objdump earlier in PATH would not know ARM64 PE files).
if [ "$CC_NAME" = "clang" ]; then
    OBJDUMP_BIN="$(command -v llvm-objdump || command -v objdump || true)"
else
    OBJDUMP_BIN="$(command -v objdump || command -v llvm-objdump || true)"
fi
[ -n "$OBJDUMP_BIN" ] || die "objdump / llvm-objdump not found. $PACMAN_HINT"

ASM_OPTS=""
NASM_BIN=""
if [ "$USE_ASM" = "1" ]; then
    if [ "$ARCH" = "x86_64" ]; then
        NASM_BIN="$(command -v nasm || true)"
        [ -n "$NASM_BIN" ] || die "nasm not found (needed for the FFmpeg x86_64 SIMD code).
       Install it with: pacman -S --needed ${PKG_PREFIX}-nasm
       or run with -N to build without SIMD (slower decoding)."
        ASM_OPTS="--x86asmexe=$NASM_BIN"
    fi
else
    ASM_OPTS="--disable-asm"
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

# Keep the host environment out of the build: no inherited flags. pkg-config
# only sees the local prefix, so no MSYS2 package (zlib, libiconv, ...) is
# picked up by accident.
unset CFLAGS CXXFLAGS CPPFLAGS LDFLAGS LIBS CPATH C_INCLUDE_PATH \
      CPLUS_INCLUDE_PATH LIBRARY_PATH PKG_CONFIG_PATH PKG_CONFIG_SYSROOT_DIR || true

CC_BIN="$(command -v "$CC_NAME")"
PKG_CONFIG_BIN="$(command -v pkg-config)"

echo "XDesktop ffplay build (Windows)"
echo "  FFmpeg:      $FFMPEG_VERSION"
echo "  SDL2:        $SDL2_VERSION"
echo "  MSYS2 shell: $MSYSTEM_NAME ($HOST_TRIPLET)"
echo "  Arch:        $ARCH"
echo "  cc:          $CC_BIN ($("$CC_BIN" -dumpversion 2>/dev/null || echo unknown))"
echo "  pkg-config:  $PKG_CONFIG_BIN"
echo "  objdump:     $OBJDUMP_BIN"
echo "  nasm:        ${NASM_BIN:-not used}"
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

PREFIX="$WORK_DIR/prefix"
rm -rf "$PREFIX"
mkdir -p "$PREFIX"

# --- SDL2 ---------------------------------------------------------------------
build_sdl2() {
    local prefix="$1" build="$2" config

    log "SDL2 $SDL2_VERSION: configure"
    rm -rf "$build"
    mkdir -p "$build"
    # Static library only. ffplay needs video, audio and events. Video: the
    # Windows driver with the Direct3D 9/11/12 and OpenGL renderers (all
    # loaded at runtime). Audio: WASAPI, DirectSound and WinMM. Joystick,
    # haptic, HIDAPI, XInput, sensors, power, Vulkan and OpenGL ES are left
    # out, and SDL's own iconv replaces libiconv. --build/--host follow the
    # MSYS2 environment (MSYS2's own uname reports x86_64 on ARM64 machines).
    (
        cd "$build"
        CC="$CC_BIN" \
        CFLAGS="-O2" \
        PKG_CONFIG="$PKG_CONFIG_BIN" \
        PKG_CONFIG_LIBDIR="$prefix/lib/pkgconfig" \
        "$SDL2_SRC/configure" \
            --prefix="$prefix" \
            --build="$HOST_TRIPLET" \
            --host="$HOST_TRIPLET" \
            --disable-shared \
            --enable-static \
            --disable-rpath \
            --enable-video \
            --enable-directx \
            --enable-render-d3d \
            --enable-video-opengl \
            --disable-video-opengles \
            --disable-video-vulkan \
            --enable-audio \
            --enable-wasapi \
            --disable-diskaudio \
            --disable-libsamplerate \
            --disable-joystick \
            --disable-joystick-virtual \
            --disable-hidapi \
            --disable-xinput \
            --disable-haptic \
            --disable-sensor \
            --disable-power \
            --disable-system-iconv \
            --disable-libiconv
    )

    log "SDL2 $SDL2_VERSION: build"
    make -C "$build" -j"$JOBS"
    make -C "$build" install

    [ -f "$prefix/lib/libSDL2.a" ] || die "SDL2: libSDL2.a was not installed"
    [ -f "$prefix/lib/pkgconfig/sdl2.pc" ] || die "SDL2: sdl2.pc was not installed"
    if ls "$prefix"/bin/SDL2*.dll "$prefix"/lib/libSDL2*.dll.a >/dev/null 2>&1; then
        die "SDL2: a shared library was built, expected static only"
    fi

    config="$prefix/include/SDL2/SDL_config.h"
    [ -f "$config" ] || die "SDL2: $config was not installed"
    require_sdl_define "$config" SDL_VIDEO_DRIVER_WINDOWS "the Windows video driver"
    require_sdl_define "$config" SDL_AUDIO_DRIVER_WASAPI "the WASAPI audio driver"
    require_sdl_define "$config" SDL_AUDIO_DRIVER_WINMM "the WinMM audio driver"
    echo "  SDL2 config: $(grep -E '^#define SDL_(VIDEO_RENDER|AUDIO_DRIVER)_[A-Z0-9_]+ ' "$config" | awk '{print $2}' | tr '\n' ' ')"
}

# --- FFmpeg -------------------------------------------------------------------
build_ffmpeg() {
    local prefix="$1" build="$2"

    log "FFmpeg $FFMPEG_VERSION: configure"
    rm -rf "$build"
    mkdir -p "$build"
    # Component selection is the same as in scripts/build_ffplay_macos.sh:
    # deps/FFMPEG/FFMPEG.cmake (minus https, which would need TLS), plus the
    # mjpeg demuxer and the filters ffplay uses for rotated streams.
    # Autodetection is off, so nothing from MSYS2 or Windows (schannel,
    # Media Foundation, D3D11VA/DXVA2, zlib, iconv, ...) is picked up; SDL2 is
    # the only external library and comes from the local prefix. Windows
    # system libraries that FFmpeg needs for its own code (ws2_32 for
    # networking, bcrypt for random seeds) are still linked. As on macOS this
    # also leaves out threading: decoding is single-threaded, which avoids the
    # extra latency of frame threading for the live camera stream.
    # -static links the compiler runtime into ffplay.exe.
    # $prefix/bin goes first in PATH: if pkg-config cannot find our sdl2.pc,
    # FFmpeg falls back to sdl2-config from PATH, which must then be ours and
    # not one from an MSYS2 SDL2 package (shared SDL2.dll).
    (
        cd "$build"
        PATH="$prefix/bin:$PATH" \
        PKG_CONFIG_LIBDIR="$prefix/lib/pkgconfig" \
        "$FFMPEG_SRC/configure" \
            --prefix="$prefix" \
            --target-os=mingw32 \
            --arch="$FF_ARCH" \
            --cc="$CC_BIN" \
            --pkg-config="$PKG_CONFIG_BIN" \
            --pkg-config-flags=--static \
            --extra-ldflags=-static \
            $ASM_OPTS \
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
            --disable-schannel \
            --disable-mediafoundation \
            --disable-d3d11va \
            --disable-d3d12va \
            --disable-dxva2 \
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
    [ -f "$build/ffplay.exe" ] || die "FFmpeg: ffplay.exe was not built"
}

# --- Build --------------------------------------------------------------------
build_sdl2 "$PREFIX" "$WORK_DIR/sdl2-build"
build_ffmpeg "$PREFIX" "$WORK_DIR/ffmpeg-build"

log "ffplay.exe: verify and install"
out="$OUTPUT_DIR/ffplay.exe"
# The FFmpeg build already strips ffplay.exe (ffplay_g.exe keeps the symbols).
cp "$WORK_DIR/ffmpeg-build/ffplay.exe" "$out.tmp"
verify_binary "$out.tmp"
mv -f "$out.tmp" "$out"

log "Done"
ls -l "$out"
echo
echo "Next: configure and build XDesktop (build_win.bat); CMake takes $out"
echo "and puts it next to XDesktop.exe and into the installer."
