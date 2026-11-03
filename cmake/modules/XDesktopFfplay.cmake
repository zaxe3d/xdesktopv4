# Windows ffplay.exe for the Zaxe camera view.
#
# ZaxeDevice::switch_cam_on() runs "<exe dir>\ffplay.exe tcp://<ip>:5002 ...",
# so ffplay.exe has to sit next to XDesktop.exe. The deps FFmpeg package only
# carries the libav* DLLs, so ffplay.exe comes from one of two sources:
#
# 1. Default: the locally built minimal ffplay.exe from
#    scripts/build_ffplay_windows.sh (run in MSYS2: UCRT64 shell for x64,
#    CLANGARM64 shell for arm64), at
#      <repo>/package/bin/win64/ffplay.exe     (x64)
#      <repo>/package/bin/winarm64/ffplay.exe  (arm64)
#    (ignored by git). The configure fails if it is missing.
#
# 2. Opt-in with -DXDESKTOP_FFPLAY_DOWNLOAD=ON (e.g. for CI): a pinned
#    BtbN/FFmpeg-Builds release,
#      https://github.com/BtbN/FFmpeg-Builds/releases/tag/autobuild-2026-09-30-13-08
#    (a month-end build: BtbN keeps those long term, daily builds are pruned).
#    Variant "lgpl" (static, FFmpeg n8.1.3 release branch): a self-contained
#    ffplay.exe of about 137 MB that imports only Windows system DLLs and the
#    Universal CRT; LGPL v3 (the zip's LICENSE.txt). The zip is checked
#    against its SHA256 (EXPECTED_HASH), only bin/ffplay.exe is extracted and
#    checked against its own SHA256, and the result is kept in
#    <build>/.ffplay/btbn-<arch>/ffplay.exe, so it never overwrites the
#    locally built file in package/bin. A later configure reuses it without
#    downloading while its hash matches.
#    To update: pick a newer month-end autobuild release, replace the release
#    tag, zip names and both hashes per architecture below.

option(XDESKTOP_FFPLAY_DOWNLOAD "Windows: download the pinned BtbN ffplay.exe instead of using package/bin/<win64|winarm64>/ffplay.exe from scripts/build_ffplay_windows.sh" OFF)

# Repository root (this file is <repo>/cmake/modules/XDesktopFfplay.cmake).
get_filename_component(XDESKTOP_FFPLAY_REPO_DIR "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)

set(XDESKTOP_FFPLAY_WIN_RELEASE "autobuild-2026-09-30-13-08")
set(XDESKTOP_FFPLAY_WIN_BASE_URL "https://github.com/BtbN/FFmpeg-Builds/releases/download/${XDESKTOP_FFPLAY_WIN_RELEASE}")

# x64
set(XDESKTOP_FFPLAY_WIN_DIR_x64 "win64")
set(XDESKTOP_FFPLAY_WIN_ZIP_x64 "ffmpeg-n8.1.3-9-g29e619e767-win64-lgpl-8.1")
set(XDESKTOP_FFPLAY_WIN_ZIP_SHA256_x64 "4a7642b2264c03e8a0ce8a3825b933ee5580656f45695a086fe7e294045ffc0a")
set(XDESKTOP_FFPLAY_WIN_EXE_SHA256_x64 "376c7be11551121223c8e7c892d48d72e1fbf0f991c23b9d4d6a60a72761d894")

# arm64
set(XDESKTOP_FFPLAY_WIN_DIR_arm64 "winarm64")
set(XDESKTOP_FFPLAY_WIN_ZIP_arm64 "ffmpeg-n8.1.3-9-g29e619e767-winarm64-lgpl-8.1")
set(XDESKTOP_FFPLAY_WIN_ZIP_SHA256_arm64 "9e49da7acb363b60bf60f9efad2ac0281cf68d43930ec4b1b8dd6a4f20dd7e5f")
set(XDESKTOP_FFPLAY_WIN_EXE_SHA256_arm64 "2e413186fb68c74dcc526e1df5d40eeebc35c507327675cacefaadfc663853fd")

# xdesktop_fetch_ffplay_win(<out_var>)
# Sets <out_var> to the path of the ffplay.exe for the target architecture:
# the locally built one by default, the verified BtbN download with
# XDESKTOP_FFPLAY_DOWNLOAD=ON. Fails the configure otherwise.
function(xdesktop_fetch_ffplay_win out_var)
    # Same architecture detection as orcaslicer_copy_dlls() (top-level
    # CMakeLists.txt) and the deps build (deps/CMakeLists.txt).
    if ("${CMAKE_SYSTEM_PROCESSOR}" STREQUAL "AMD64")
        set(_arch "x64")
        set(_msys2_shell "UCRT64")
    elseif ("${CMAKE_SYSTEM_PROCESSOR}" STREQUAL "ARM64")
        set(_arch "arm64")
        set(_msys2_shell "CLANGARM64")
    else ()
        message(FATAL_ERROR "ffplay.exe: unsupported architecture '${CMAKE_SYSTEM_PROCESSOR}' (x64 and arm64 only).")
    endif ()

    # --- Default: locally built ffplay.exe ------------------------------------
    if (NOT XDESKTOP_FFPLAY_DOWNLOAD)
        set(_local "${XDESKTOP_FFPLAY_REPO_DIR}/package/bin/${XDESKTOP_FFPLAY_WIN_DIR_${_arch}}/ffplay.exe")
        if (NOT EXISTS "${_local}")
            message(FATAL_ERROR
                "ffplay.exe (${_arch}) not found at ${_local}\n"
                "The Zaxe camera view needs ffplay.exe next to XDesktop.exe. Build it first:\n"
                "  1. Install MSYS2 (https://www.msys2.org) and open its ${_msys2_shell} shell.\n"
                "  2. Install the prerequisites listed in scripts/build_ffplay_windows.sh -h.\n"
                "  3. Run scripts/build_ffplay_windows.sh from the repository.\n"
                "Then configure again. To use the pinned BtbN download instead (about 137 MB), "
                "configure with -DXDESKTOP_FFPLAY_DOWNLOAD=ON.")
        endif ()
        message(STATUS "ffplay.exe (${_arch}): using the local build ${_local}")
        set(${out_var} "${_local}" PARENT_SCOPE)
        return()
    endif ()

    # --- Opt-in: pinned BtbN download -----------------------------------------
    set(_zip_name "${XDESKTOP_FFPLAY_WIN_ZIP_${_arch}}")
    set(_zip_sha256 "${XDESKTOP_FFPLAY_WIN_ZIP_SHA256_${_arch}}")
    set(_exe_sha256 "${XDESKTOP_FFPLAY_WIN_EXE_SHA256_${_arch}}")
    set(_work_dir "${CMAKE_BINARY_DIR}/.ffplay")
    set(_dest_dir "${_work_dir}/btbn-${_arch}")
    set(_dest "${_dest_dir}/ffplay.exe")

    if (EXISTS "${_dest}")
        file(SHA256 "${_dest}" _actual)
        if ("${_actual}" STREQUAL "${_exe_sha256}")
            message(STATUS "ffplay.exe (${_arch}): using the BtbN download ${_dest}")
            set(${out_var} "${_dest}" PARENT_SCOPE)
            return()
        endif ()
        message(STATUS "ffplay.exe (${_arch}): ${_dest} has a different hash, fetching the pinned build again")
        file(REMOVE "${_dest}")
    endif ()

    set(_url "${XDESKTOP_FFPLAY_WIN_BASE_URL}/${_zip_name}.zip")
    set(_zip "${_work_dir}/${_zip_name}.zip")
    file(MAKE_DIRECTORY "${_work_dir}")

    # file(DOWNLOAD) skips the transfer when the zip is already there with the
    # expected hash, and fails on a hash mismatch.
    message(STATUS "ffplay.exe (${_arch}): downloading ${_url}")
    file(DOWNLOAD "${_url}" "${_zip}"
        EXPECTED_HASH SHA256=${_zip_sha256}
        TLS_VERIFY ON
        STATUS _status)
    list(GET _status 0 _status_code)
    list(GET _status 1 _status_msg)
    if (NOT _status_code EQUAL 0)
        file(REMOVE "${_zip}")
        message(FATAL_ERROR
            "ffplay.exe (${_arch}): download failed: ${_status_msg}\n"
            "  URL: ${_url}\n"
            "Check the network, or build ffplay.exe locally with scripts/build_ffplay_windows.sh "
            "and configure without -DXDESKTOP_FFPLAY_DOWNLOAD=ON.")
    endif ()

    set(_extract_dir "${_work_dir}/extract-${_arch}")
    file(REMOVE_RECURSE "${_extract_dir}")
    file(ARCHIVE_EXTRACT INPUT "${_zip}" DESTINATION "${_extract_dir}" PATTERNS "${_zip_name}/bin/ffplay.exe")
    set(_extracted "${_extract_dir}/${_zip_name}/bin/ffplay.exe")
    if (NOT EXISTS "${_extracted}")
        message(FATAL_ERROR "ffplay.exe (${_arch}): bin/ffplay.exe not found in ${_zip}")
    endif ()
    file(SHA256 "${_extracted}" _actual)
    if (NOT "${_actual}" STREQUAL "${_exe_sha256}")
        message(FATAL_ERROR
            "ffplay.exe (${_arch}): checksum mismatch for the extracted ffplay.exe\n"
            "  expected ${_exe_sha256}\n"
            "  actual   ${_actual}")
    endif ()

    file(MAKE_DIRECTORY "${_dest_dir}")
    file(COPY "${_extracted}" DESTINATION "${_dest_dir}")
    file(REMOVE_RECURSE "${_extract_dir}")
    # The verified ffplay.exe is the cache from now on; the zip (~170 MB) is
    # not needed any more.
    file(REMOVE "${_zip}")
    message(STATUS "ffplay.exe (${_arch}): stored the BtbN download as ${_dest}")
    set(${out_var} "${_dest}" PARENT_SCOPE)
endfunction()
