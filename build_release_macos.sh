#!/bin/bash

set -ex
set -o pipefail
SECONDS=0

while getopts ":dpa:snt:xbc:i:j:Tuh" opt; do
  case "${opt}" in
    d )
        export BUILD_TARGET="deps"
        ;;
    p )
        export PACK_DEPS="1"
        ;;
    a )
        export ARCH="$OPTARG"
        ;;
    s )
        export BUILD_TARGET="slicer"
        ;;
    n )
        export NIGHTLY_BUILD="1"
        ;;
    t )
        export OSX_DEPLOYMENT_TARGET="$OPTARG"
        ;;
    x )
        export SLICER_CMAKE_GENERATOR="Ninja Multi-Config"
        export SLICER_BUILD_TARGET="all"
        export DEPS_CMAKE_GENERATOR="Ninja"
        ;;
    b )
        export BUILD_ONLY="1"
        ;;
    c )
        export BUILD_CONFIG="$OPTARG"
        ;;
    i )
        export CMAKE_IGNORE_PREFIX_PATH="${CMAKE_IGNORE_PREFIX_PATH:+$CMAKE_IGNORE_PREFIX_PATH;}$OPTARG"
        ;;
    j )
        export CMAKE_BUILD_PARALLEL_LEVEL="$OPTARG"
        ;;
    T )
        export BUILD_TESTS="1"
        ;;
    u )
        export BUILD_TARGET="universal"
        ;;
    h ) echo "Usage: ./build_release_macos.sh [-d] [-- CMAKE_ARGS...]"
        echo "   -d: Build deps only"
        echo "   -a: Set ARCHITECTURE (arm64 or x86_64 or universal)"
        echo "   -s: Build slicer only"
        echo "   -u: Build universal app only (requires existing arm64 and x86_64 app bundles)"
        echo "   -n: Nightly build"
        echo "   -t: Specify minimum version of the target platform, default is 12.0"
        echo "   -x: Use Ninja Multi-Config CMake generator, default is Xcode (requires ninja; install with 'brew install ninja')"
        echo "   -b: Build without reconfiguring CMake"
        echo "   -c: Set CMake build configuration, default is Release"
        echo "   -i: Add a prefix to ignore during CMake dependency discovery (repeatable), defaults to /opt/local:/usr/local:/opt/homebrew"
        echo "   -j: Set the number of parallel build jobs (CMAKE_BUILD_PARALLEL_LEVEL)"
        echo "   -T: Build and run tests (set ORCA_TESTS_BUILD_ONLY=1 to build without running)"
        echo "   -- CMAKE_ARGS...: pass everything after '--' to the cmake configure step of the deps (-d) and slicer (-s) builds,"
        echo "       e.g. -DDESTDIR=<dir> for the deps, -DCMAKE_PREFIX_PATH=<dir>/usr/local -DSLIC3R_PCH=OFF for the slicer, --fresh."
        echo "       They come last on the cmake command line. Use absolute paths: cmake runs in the build directory."
        exit 0
        ;;
    : )
        echo "Option -${OPTARG} requires an argument, aborting."
        exit 1
        ;;
    * )
        echo "Unknown option -${OPTARG}, aborting. CMake arguments must follow '--'."
        exit 1
        ;;
  esac
done

# getopts stops at '--'; whatever follows is handed to cmake unchanged.
if [[ ${OPTIND} -le $# ]] ; then
    separator_index=$((OPTIND-1))
    if [[ "${!separator_index}" != "--" ]] ; then
        echo "Unexpected argument '${!OPTIND}': cmake arguments must follow '--', aborting."
        exit 1
    fi
fi
shift $((OPTIND-1))
EXTRA_CMAKE_ARGS=("$@")

# Set defaults

if [ -z "$ARCH" ]; then
    ARCH="$(uname -m)"
    export ARCH
fi

if [ -z "$BUILD_CONFIG" ]; then
  export BUILD_CONFIG="Release"
fi

if [ -z "$BUILD_TARGET" ]; then
  export BUILD_TARGET="all"
fi

if [ -z "$SLICER_CMAKE_GENERATOR" ]; then
  export SLICER_CMAKE_GENERATOR="Xcode"
fi

if [ -z "$SLICER_BUILD_TARGET" ]; then
  export SLICER_BUILD_TARGET="ALL_BUILD"
fi

if [ -z "$DEPS_CMAKE_GENERATOR" ]; then
  export DEPS_CMAKE_GENERATOR="Unix Makefiles"
fi

if [ -z "$OSX_DEPLOYMENT_TARGET" ]; then
  export OSX_DEPLOYMENT_TARGET="12.0"
fi

if [ -z "$CMAKE_IGNORE_PREFIX_PATH" ]; then
  export CMAKE_IGNORE_PREFIX_PATH="/opt/local:/usr/local:/opt/homebrew"
fi

if [[ "$SLICER_CMAKE_GENERATOR" == Ninja* || "$DEPS_CMAKE_GENERATOR" == Ninja* ]] && ! command -v ninja >/dev/null 2>&1; then
  echo "Error: Ninja is required when using the -x generator option."
  echo "Install it with Homebrew: brew install ninja"
  exit 1
fi

CMAKE_VERSION=$(cmake --version | head -1 | sed 's/[^0-9]*\([0-9]*\).*/\1/')
if [ "$CMAKE_VERSION" -ge 4 ] 2>/dev/null; then
  export CMAKE_POLICY_VERSION_MINIMUM=3.10
  export CMAKE_POLICY_COMPAT="-DCMAKE_POLICY_VERSION_MINIMUM=3.10"
  echo "Detected CMake 4.x, adding compatibility flag (env + cmake arg)"
else
  export CMAKE_POLICY_COMPAT=""
fi

# Compiler cache, as in build_linux.sh. The program comes from CMAKE_CCACHE, else from a
# launcher already set in the environment (the CI build sets ccache there), else sccache or
# ccache from PATH; one program serves both languages. Each run applies its own choice to the
# build directories, replacing a launcher an earlier run or a hand-run configure recorded.
CMAKE_CCACHE_ARGS=()
CCACHE_VAR=""
for var in CMAKE_CCACHE CMAKE_CXX_COMPILER_LAUNCHER CMAKE_C_COMPILER_LAUNCHER; do
    if [ -n "${!var:-}" ]; then
        CCACHE_VAR=$var
        break
    fi
done
if [ -n "$CCACHE_VAR" ]; then
    CCACHE_PROGRAM=${!CCACHE_VAR}
    echo "Checking ${CCACHE_VAR} environment variable for compiler cache program..."
    CMAKE_CCACHE=$(command -v "${CCACHE_PROGRAM}") || {
        echo "${CCACHE_VAR} environment variable is set to '${CCACHE_PROGRAM}' but it was not found in PATH."
        CMAKE_CCACHE=""
    }
elif command -v sccache >/dev/null 2>&1 ; then
    CMAKE_CCACHE=$(command -v sccache)
elif command -v ccache >/dev/null 2>&1 ; then
    CMAKE_CCACHE=$(command -v ccache)
fi
if [ -n "${CMAKE_CCACHE}" ] ; then
    echo "${CMAKE_CCACHE} found, enabling compiler caching..."
    CMAKE_CCACHE_ARGS=(-DCMAKE_C_COMPILER_LAUNCHER="${CMAKE_CCACHE}" -DCMAKE_CXX_COMPILER_LAUNCHER="${CMAKE_CCACHE}")
    # The same ccache settings as the CI build. Without this sloppiness ccache refuses every
    # compile that uses the precompiled header, which is most of OrcaSlicer, and skips headers
    # a checkout has just written. It is added to the sloppiness already configured, and
    # CCACHE_SLOPPINESS or CCACHE_(NO)DEPEND set in the environment win.
    if [[ "$(basename "${CMAKE_CCACHE}")" == ccache ]] ; then
        if [[ -z "${CCACHE_SLOPPINESS+x}" ]] ; then
            CCACHE_SLOPPINESS=$("${CMAKE_CCACHE}" --get-config sloppiness 2>/dev/null || true)
            export CCACHE_SLOPPINESS="${CCACHE_SLOPPINESS:+${CCACHE_SLOPPINESS},}pch_defines,time_macros,include_file_mtime,include_file_ctime"
        fi
        # Hash the includes the compiler reports instead of preprocessing every miss.
        if [[ -z "${CCACHE_DEPEND+x}${CCACHE_NODEPEND+x}" ]] ; then
            export CCACHE_DEPEND=1
        fi
    fi
else
    echo "Note: ccache or sccache are not found. Install either of them for faster rebuilds."
    # Clear a launcher recorded by an earlier configure. The entries must be set empty rather
    # than removed: CMake fills a missing launcher entry from the environment.
    CMAKE_CCACHE_ARGS=(-DCMAKE_C_COMPILER_LAUNCHER:STRING= -DCMAKE_CXX_COMPILER_LAUNCHER:STRING=)
fi

echo "Build params:"
echo " - ARCH: $ARCH"
echo " - BUILD_CONFIG: $BUILD_CONFIG"
echo " - BUILD_TARGET: $BUILD_TARGET"
echo " - CMAKE_GENERATOR: $SLICER_CMAKE_GENERATOR for Slicer, $DEPS_CMAKE_GENERATOR for deps"
echo " - OSX_DEPLOYMENT_TARGET: $OSX_DEPLOYMENT_TARGET"
echo " - CMAKE_IGNORE_PREFIX_PATH: $CMAKE_IGNORE_PREFIX_PATH"
echo

# if which -s brew; then
# 	brew --prefix libiconv
# 	brew --prefix zstd
# 	export LIBRARY_PATH=$LIBRARY_PATH:$(brew --prefix zstd)/lib/
# elif which -s port; then
# 	port install libiconv
# 	port install zstd
# 	export LIBRARY_PATH=$LIBRARY_PATH:/opt/local/lib
# else
# 	echo "Need either brew or macports to successfully build deps"
# 	exit 1
# fi

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_BUILD_DIR="$PROJECT_DIR/build_$ARCH"
DEPS_DIR="$PROJECT_DIR/deps"
DEPS_BUILD_DIR="$DEPS_DIR/build_$ARCH"
DEPS="$DEPS_BUILD_DIR/XDesktop_dep_$ARCH"

# For Multi-config generators like Ninja and Xcode
export BUILD_DIR_CONFIG_SUBDIR="/$BUILD_CONFIG"

function build_deps() {
    # iterate over two architectures: x86_64 and arm64
    for _ARCH in x86_64 arm64; do
        # if ARCH is universal or equal to _ARCH
        if [ "$ARCH" == "universal" ] || [ "$ARCH" == "$_ARCH" ]; then

            PROJECT_BUILD_DIR="$PROJECT_DIR/build_$_ARCH"
            DEPS_BUILD_DIR="$DEPS_DIR/build_$_ARCH"
            DEPS="$DEPS_BUILD_DIR/XDesktop_dep_$_ARCH"

            echo "Building deps..."
            (
                set -x
                mkdir -p "$DEPS"
                cd "$DEPS_BUILD_DIR"
                if [ "1." != "$BUILD_ONLY". ]; then
                    cmake "${DEPS_DIR}" \
                        -G "${DEPS_CMAKE_GENERATOR}" \
                        -DDESTDIR="$DEPS" \
                        -DCMAKE_BUILD_TYPE="$BUILD_CONFIG" \
                        -DCMAKE_OSX_ARCHITECTURES:STRING="${_ARCH}" \
                        -DCMAKE_OSX_DEPLOYMENT_TARGET="${OSX_DEPLOYMENT_TARGET}" \
                        -DCMAKE_IGNORE_PREFIX_PATH="${CMAKE_IGNORE_PREFIX_PATH}" \
                        "${CMAKE_CCACHE_ARGS[@]}" \
                        ${CMAKE_POLICY_COMPAT} \
                        "${EXTRA_CMAKE_ARGS[@]}"
                fi
                cmake --build . --config "$BUILD_CONFIG" --target deps -j4
            )
        fi
    done
}

function pack_deps() {
    echo "Packing deps..."
    (
        set -x
        mkdir -p "$DEPS"
        cd "$DEPS_BUILD_DIR"
        tar -zcvf "XDesktop_dep_mac_${ARCH}_$(date +"%Y%m%d").tar.gz" "XDesktop_dep_$ARCH"
    )
}

# codesign cannot seal the runtime's dotted directories (include/python3.12,
# lib/python3.12) anywhere under Contents/MacOS -- it mistakes any dotted
# directory there for a nested bundle and fails with "bundle format
# unrecognized" -- so packaged apps ship the runtime under Contents/Resources
# with a compatibility symlink that keeps every Contents/MacOS/python path and
# the @executable_path/python/lib rpath resolving unchanged.
function relocate_python_runtime() {
    local app="$1"
    local pydir="$app/Contents/MacOS/python"
    if [ -d "$pydir" ] && [ ! -L "$pydir" ]; then
        rm -rf "$app/Contents/Resources/python"
        mv "$pydir" "$app/Contents/Resources/python"
        ln -s ../Resources/python "$pydir"
    fi
}

# --- Bundled Python runtime verification --------------------------------------
# Relocation is handled at the source: deps/python3/python3.cmake stamps
# libpython with an @rpath id and src/CMakeLists.txt gives the app a matching
# rpath. This gate catches regressions that would otherwise only surface as
# launch failures on end users' machines (the absolute deps path still exists
# on the build host, so a plain run can pass while relocation is broken --
# hence the otool checks). The x86_64 leg runs under Rosetta on arm64 hosts.
function verify_python_runtime() {
    local app="$1"
    local pydir="$app/Contents/MacOS/python"
    [ -d "$pydir" ] || return 0  # app doesn't bundle Python (e.g. profile validator)
    if [ ! -L "$pydir" ]; then
        echo "ERROR: Contents/MacOS/python must be a symlink into Contents/Resources" >&2
        echo "       (see relocate_python_runtime in this script)" >&2
        exit 1
    fi
    # Version-agnostic interpreter name so a CPython version bump cannot
    # silently skip the gate; if the dir exists the interpreter must too.
    local pybin="$pydir/bin/python3"
    if [ ! -x "$pybin" ]; then
        echo "ERROR: bundled python/ present but no interpreter at $pybin" >&2
        exit 1
    fi
    echo "  Verifying bundled Python runtime in $(basename "$app")..."
    local bad
    bad=$(otool -arch all -L "$pybin" "$app/Contents/MacOS/XDesktop" | grep "libpython" | grep -v "@rpath/" || true)
    if [ -n "$bad" ]; then
        echo "ERROR: a bundled binary references libpython by absolute path (relocation regression):" >&2
        echo "$bad" >&2
        exit 1
    fi
    # otool -L shows load commands only; assert the consumer rpath separately.
    # Its loss is masked on the build host by CMake's absolute build-tree rpath.
    if ! otool -arch all -l "$app/Contents/MacOS/XDesktop" | grep -q "path @executable_path/python/lib "; then
        echo "ERROR: XDesktop lacks the @executable_path/python/lib rpath (relocation regression)" >&2
        exit 1
    fi
    if ! "$pybin" -c "import ssl"; then
        echo "ERROR: bundled Python failed to start (libpython relocation broken," >&2
        echo "       or missing Rosetta 2 for the x86_64 leg?)" >&2
        exit 1
    fi
}

# --- Camera player (ffplay) ---------------------------------------------------
# ZaxeDevice::switch_cam_on() starts Contents/MacOS/ffplay. The binaries are
# built by scripts/build_ffplay_macos.sh into package/bin (not in git). The app
# must get an ffplay of its own architecture: an x86_64 ffplay inside an arm64
# app needs Rosetta and triggers macOS's "Intel-based apps" warning.
FFPLAY_DIR="$PROJECT_DIR/package/bin"

# Print the ffplay binary to ship for $1 (arm64, x86_64 or universal).
# A thin binary is preferred; ffplay_universal covers either architecture.
function select_ffplay() {
    local arch="$1"
    local candidates
    case "$arch" in
        arm64|x86_64) candidates="ffplay_$arch ffplay_universal" ;;
        universal) candidates="ffplay_universal" ;;
        *) echo "ERROR: no ffplay mapping for architecture '$arch'" >&2; return 1 ;;
    esac
    local c
    for c in $candidates; do
        if [ -f "$FFPLAY_DIR/$c" ]; then
            echo "$FFPLAY_DIR/$c"
            return 0
        fi
    done
    echo "ERROR: no ffplay for the $arch build in $FFPLAY_DIR (looked for: $candidates)." >&2
    echo "       Build it with scripts/build_ffplay_macos.sh, then run this script again." >&2
    return 1
}

# Copy the matching ffplay into the app bundle $2 for architecture $1 and check
# that it contains the needed slices and links only against system libraries.
function install_ffplay() {
    local arch="$1"
    local app="$2"
    local src
    src=$(select_ffplay "$arch") || exit 1
    local needed="$arch"
    [ "$arch" = "universal" ] && needed="arm64 x86_64"
    local have
    have=$(lipo -archs "$src")
    local a
    for a in $needed; do
        case " $have " in
            *" $a "*) ;;
            *) echo "ERROR: $src has no $a slice (lipo -archs: $have)." >&2
               echo "       Rebuild it with scripts/build_ffplay_macos.sh." >&2
               exit 1 ;;
        esac
        local bad
        bad=$(otool -arch "$a" -L "$src" | tail -n +2 | awk '{print $1}' | grep -v -E '^(/System/Library/|/usr/lib/)' || true)
        if [ -n "$bad" ]; then
            echo "ERROR: $src ($a) links against non-system libraries:" >&2
            echo "$bad" >&2
            echo "       Rebuild it with scripts/build_ffplay_macos.sh." >&2
            exit 1
        fi
    done
    echo "Installing $(basename "$src") as $app/Contents/MacOS/ffplay"
    cp "$src" "$app/Contents/MacOS/ffplay"
    chmod 755 "$app/Contents/MacOS/ffplay"
}

function build_slicer() {
    # iterate over two architectures: x86_64 and arm64
    for _ARCH in x86_64 arm64; do
        # if ARCH is universal or equal to _ARCH
        if [ "$ARCH" == "universal" ] || [ "$ARCH" == "$_ARCH" ]; then

            PROJECT_BUILD_DIR="$PROJECT_DIR/build_$_ARCH"
            DEPS_BUILD_DIR="$DEPS_DIR/build_$_ARCH"
            DEPS="$DEPS_BUILD_DIR/XDesktop_dep_$_ARCH"

            echo "Building slicer for $_ARCH..."
            (
                set -x
            mkdir -p "$PROJECT_BUILD_DIR"
            cd "$PROJECT_BUILD_DIR"
            if [ "1." != "$BUILD_ONLY". ]; then
                cmake "${PROJECT_DIR}" \
                    -G "${SLICER_CMAKE_GENERATOR}" \
                    -DBBL_RELEASE_TO_PUBLIC=1 \
                    -DORCA_TOOLS=OFF \
                    ${ORCA_UPDATER_SIG_KEY:+-DORCA_UPDATER_SIG_KEY="$ORCA_UPDATER_SIG_KEY"} \
                    ${BUILD_TESTS:+-DBUILD_TESTS=ON} \
                    -DCMAKE_PREFIX_PATH="$DEPS/usr/local" \
                    -DCMAKE_INSTALL_PREFIX="$PWD/XDesktop" \
                    -DCMAKE_BUILD_TYPE="$BUILD_CONFIG" \
                    -DCMAKE_OSX_ARCHITECTURES="${_ARCH}" \
                    -DCMAKE_OSX_DEPLOYMENT_TARGET="${OSX_DEPLOYMENT_TARGET}" \
                    -DCMAKE_IGNORE_PREFIX_PATH="${CMAKE_IGNORE_PREFIX_PATH}" \
                    "${CMAKE_CCACHE_ARGS[@]}" \
                    ${CMAKE_POLICY_COMPAT} \
                    "${EXTRA_CMAKE_ARGS[@]}"
            fi
            cmake --build . --config "$BUILD_CONFIG" --target "$SLICER_BUILD_TARGET" -j8
        )

        # -T also runs the tests; ORCA_TESTS_BUILD_ONLY=1 builds them without
        # running, so CI can build here and run them in a dedicated job.
        if [ "1." == "$BUILD_TESTS". ] && [ "1." != "$ORCA_TESTS_BUILD_ONLY". ]; then
            "$PROJECT_DIR/scripts/run_unit_tests.sh" "build/$_ARCH/tests" "$BUILD_CONFIG"
        fi

        echo "Verify localization with gettext..."
        (
            cd "$PROJECT_DIR"
            ./scripts/run_gettext.sh
        )

        echo "Fix macOS app package..."
        (
            pushd "$PROJECT_BUILD_DIR"
            mkdir -p XDesktop
            cd XDesktop
            # remove previously built app
            rm -rf ./XDesktop.app
            # fully copy newly built app
            cp -pR "../src$BUILD_DIR_CONFIG_SUBDIR/XDesktop.app" ./XDesktop.app
            # fix resources
            resources_path=$(readlink ./XDesktop.app/Contents/Resources)
            rm ./XDesktop.app/Contents/Resources
            cp -R "$resources_path" ./XDesktop.app/Contents/Resources
            relocate_python_runtime ./XDesktop.app
            # delete .DS_Store file
            find ./XDesktop.app/ -name '.DS_Store' -delete

            verify_python_runtime ./XDesktop.app

            # Camera player (ZaxeDevice::switch_cam_on) matching this build's architecture
            install_ffplay "$_ARCH" ./XDesktop.app

            # Copy XDesktop_profile_validator.app if it exists
            if [ -f "../src$BUILD_DIR_CONFIG_SUBDIR/XDesktop_profile_validator.app/Contents/MacOS/XDesktop_profile_validator" ]; then
                echo "Copying XDesktop_profile_validator.app..."
                rm -rf ./XDesktop_profile_validator.app
                cp -pR "../src$BUILD_DIR_CONFIG_SUBDIR/XDesktop_profile_validator.app" ./XDesktop_profile_validator.app
                # delete .DS_Store file
                find ./XDesktop_profile_validator.app/ -name '.DS_Store' -delete
                verify_python_runtime ./XDesktop_profile_validator.app
            fi

            popd
        )

        # extract version
        # export ver=$(grep '^#define SoftFever_VERSION' ../src/libslic3r/libslic3r_version.h | cut -d ' ' -f3)
        # ver="_V${ver//\"}"
        # echo $PWD
        # if [ "1." != "$NIGHTLY_BUILD". ];
        # then
        #     ver=${ver}_dev
        # fi

        # zip -FSr XDesktop${ver}_Mac_${_ARCH}.zip XDesktop.app

    fi
    done
}

function lipo_dir() {
    local universal_dir="$1"
    local x86_64_dir="$2"

    # Find all Mach-O files in the universal (arm64-based) copy and lipo them
    while IFS= read -r -d '' f; do
        local rel="${f#"$universal_dir"/}"
        local x86="$x86_64_dir/$rel"
        if [ -f "$x86" ]; then
            echo "  lipo: $rel"
            lipo -create "$f" "$x86" -output "$f.tmp"
            mv "$f.tmp" "$f"
        else
            echo "  warning: no x86_64 counterpart for $rel, keeping arm64 only"
        fi
    done < <(find "$universal_dir" -type f -print0 | while IFS= read -r -d '' candidate; do
        if file "$candidate" | grep -q "Mach-O"; then
            printf '%s\0' "$candidate"
        fi
    done)
}

function build_universal() {
    echo "Building universal binary..."

    PROJECT_BUILD_DIR="$PROJECT_DIR/build_$ARCH"
    ARM64_APP="$PROJECT_DIR/build_arm64/XDesktop/XDesktop.app"
    X86_64_APP="$PROJECT_DIR/build_x86_64/XDesktop/XDesktop.app"

    mkdir -p "$PROJECT_BUILD_DIR/XDesktop"
    UNIVERSAL_APP="$PROJECT_BUILD_DIR/XDesktop/XDesktop.app"
    rm -rf "$UNIVERSAL_APP"
    cp -R "$ARM64_APP" "$UNIVERSAL_APP"
    # ffplay is not lipo'd from the two app bundles: they may already carry
    # ffplay_universal, which lipo cannot merge again. Ship ffplay_universal.
    rm -f "$UNIVERSAL_APP/Contents/MacOS/ffplay"

    echo "Creating universal binaries for XDesktop.app..."
    lipo_dir "$UNIVERSAL_APP" "$X86_64_APP"
    install_ffplay universal "$UNIVERSAL_APP"
    echo "Universal XDesktop.app created at $UNIVERSAL_APP"
    verify_python_runtime "$UNIVERSAL_APP"

    # Create universal binary for profile validator if it exists
    ARM64_VALIDATOR="$PROJECT_DIR/build_arm64/XDesktop/XDesktop_profile_validator.app"
    X86_64_VALIDATOR="$PROJECT_DIR/build_x86_64/XDesktop/XDesktop_profile_validator.app"
    if [ -d "$ARM64_VALIDATOR" ] && [ -d "$X86_64_VALIDATOR" ]; then
        echo "Creating universal binaries for XDesktop_profile_validator.app..."
        UNIVERSAL_VALIDATOR_APP="$PROJECT_BUILD_DIR/XDesktop/XDesktop_profile_validator.app"
        rm -rf "$UNIVERSAL_VALIDATOR_APP"
        cp -R "$ARM64_VALIDATOR" "$UNIVERSAL_VALIDATOR_APP"
        lipo_dir "$UNIVERSAL_VALIDATOR_APP" "$X86_64_VALIDATOR"
        echo "Universal XDesktop_profile_validator.app created at $UNIVERSAL_VALIDATOR_APP"
    fi
}

case "${BUILD_TARGET}" in
    all)
        build_deps
        build_slicer
        ;;
    deps)
        build_deps
        ;;
    slicer)
        build_slicer
        ;;
    universal)
        build_universal
        ;;
    *)
        echo "Unknown target: $BUILD_TARGET. Available targets: deps, slicer, universal, all."
        exit 1
        ;;
esac

if [ "$ARCH" = "universal" ] && { [ "$BUILD_TARGET" = "all" ] || [ "$BUILD_TARGET" = "slicer" ]; }; then
    build_universal
fi

if [ "1." == "$PACK_DEPS". ]; then
    pack_deps
fi

elapsed=$SECONDS
printf "\nBuild completed in %dh %dm %ds\n" $((elapsed/3600)) $((elapsed%3600/60)) $((elapsed%60))
