# SPDX-License-Identifier: GPL-3.0-only
# Makes the Windows Setup program from the deployed folder, with Inno Setup's command-line
# compiler (ISCC.exe) and installer/PDFEditZD.iss. Run through the `installer` target
# (src/app/CMakeLists.txt), which makes the deployed folder first:
#
#   cmake --build build-win --target installer   ->  build-win/installer/PDFEditZD-<version>-Setup.exe
#
# Inno Setup is looked for when this runs, so installing it needs no new configure. Get it
# from https://jrsoftware.org/isdl.php (or `winget install JRSoftware.InnoSetup`).
#
# Inputs (-D): ISS (the script), SOURCE_DIR (the deployed folder), OUT_DIR (where the Setup
# program goes), VERSION, and optionally ISCC (the full path of ISCC.exe, if it isn't found).
cmake_minimum_required(VERSION 3.21)

foreach(v ISS SOURCE_DIR OUT_DIR VERSION)
  if(NOT ${v})
    message(FATAL_ERROR "MakeInstaller.cmake: ${v} is not set")
  endif()
endforeach()
if(NOT EXISTS "${SOURCE_DIR}/pdfeditzd.exe")
  message(FATAL_ERROR "MakeInstaller.cmake: no pdfeditzd.exe in ${SOURCE_DIR} (the deploy target makes it)")
endif()

# Inno Setup's folder: "Inno Setup 6", "Inno Setup 7"... under Program Files (either one), or
# under the user's programs when it was installed without an administrator. The newest wins.
if(NOT ISCC)
  set(_x86 "ProgramFiles(x86)")
  set(_roots "$ENV{ProgramFiles}" "$ENV{${_x86}}" "$ENV{ProgramW6432}" "$ENV{LOCALAPPDATA}/Programs"
             "C:/Program Files" "C:/Program Files (x86)")
  set(_dirs)
  foreach(root IN LISTS _roots)
    if(root)
      file(TO_CMAKE_PATH "${root}" root)
      file(GLOB _found "${root}/Inno Setup *")
      list(APPEND _dirs ${_found})
    endif()
  endforeach()
  list(REMOVE_DUPLICATES _dirs)
  set(_newest_first)
  foreach(dir IN LISTS _dirs)
    get_filename_component(_name "${dir}" NAME)
    list(APPEND _newest_first "${_name}|${dir}")
  endforeach()
  list(SORT _newest_first COMPARE NATURAL ORDER DESCENDING)
  set(_hints)
  foreach(entry IN LISTS _newest_first)
    string(REGEX REPLACE "^[^|]*\\|" "" dir "${entry}")
    list(APPEND _hints "${dir}")
  endforeach()
  find_program(_iscc NAMES ISCC iscc HINTS ${_hints})
  set(ISCC "${_iscc}")
endif()
if(NOT ISCC OR NOT EXISTS "${ISCC}")
  message(FATAL_ERROR
    "Inno Setup wasn't found. It makes the Setup program: install it from "
    "https://jrsoftware.org/isdl.php (or: winget install JRSoftware.InnoSetup) and build the "
    "installer target again. If it's installed somewhere unusual, configure with "
    "-DPDFZ_ISCC=C:/path/to/ISCC.exe.")
endif()

file(MAKE_DIRECTORY "${OUT_DIR}")
file(TO_NATIVE_PATH "${SOURCE_DIR}" _source)
file(TO_NATIVE_PATH "${OUT_DIR}" _out)
file(TO_NATIVE_PATH "${ISS}" _iss)
message(STATUS "Inno Setup: ${ISCC}")
execute_process(
  COMMAND "${ISCC}" "/Q" "/DAppVersion=${VERSION}" "/DSourceDir=${_source}" "/DOutputDir=${_out}" "${_iss}"
  RESULT_VARIABLE _rc)
if(NOT _rc EQUAL 0)
  message(FATAL_ERROR "MakeInstaller.cmake: Inno Setup failed (${_rc})")
endif()

set(_setup "${OUT_DIR}/PDFEditZD-${VERSION}-Setup.exe")
if(NOT EXISTS "${_setup}")
  message(FATAL_ERROR "MakeInstaller.cmake: Inno Setup made no ${_setup}")
endif()
file(SIZE "${_setup}" _bytes)
math(EXPR _mb "(${_bytes} + 524288) / 1048576")
file(SHA256 "${_setup}" _sha)
# The checksum goes beside it, for the release notes: whoever downloads it can check theirs.
file(WRITE "${_setup}.sha256" "${_sha}  PDFEditZD-${VERSION}-Setup.exe\n")
message(STATUS "Installer: ${_setup} (${_mb} MB)")
message(STATUS "SHA-256:   ${_sha}")
