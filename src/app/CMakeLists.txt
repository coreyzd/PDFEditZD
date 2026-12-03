set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

# Qt SVG reads SVG files for stamps and signatures (MSYS2: mingw-w64-ucrt-x86_64-qt6-svg).
# Qt Network: a second start hands its files to the copy already running (QLocalSocket).
find_package(Qt6 6.4 REQUIRED COMPONENTS Core Gui Widgets PrintSupport Svg Network)

add_executable(pdfeditzd
  main.cpp
  MainWindow.cpp
  DocumentView.cpp
  PageRenderer.cpp
  PageOrganizer.cpp
  ActivityMonitor.cpp
  ThumbnailPanel.cpp
  Printing.cpp
  PrintBackend.cpp
  OfficeImport.cpp
  WinPrint.cpp
  TextSearch.cpp
  FindBar.cpp
  DocumentTab.cpp
  InlineTextEdit.cpp
  Markup.cpp
  Forms.cpp
  Links.cpp
  Signatures.cpp
  Stamps.cpp
  Fonts.cpp
  ContentEdit.cpp
  RichText.cpp
  VectorArt.cpp
  SignatureDialog.cpp
  CommentDialog.cpp
  CommentsPanel.cpp
  ToolIcons.cpp
  SidePanels.cpp
  DocumentTabs.cpp
  SingleInstance.cpp
  resources.qrc  # the icon's SVGs, for the windows
)
target_compile_definitions(pdfeditzd PRIVATE PDFZ_VERSION="${PROJECT_VERSION}")
if(WIN32)
  set_target_properties(pdfeditzd PROPERTIES WIN32_EXECUTABLE ON)  # a GUI program: no console window
  # The icon and the version information in the .exe, for Explorer, the taskbar's pinned
  # button and "Open with" (src/icon/PDFEditZD.ico; the windows take theirs from the SVGs).
  string(REPLACE "." "," PDFZ_VERSION_COMMAS "${PROJECT_VERSION}")
  set(PDFZ_ICON_FILE "${PROJECT_SOURCE_DIR}/src/icon/PDFEditZD.ico")
  configure_file(pdfeditzd.rc.in "${CMAKE_CURRENT_BINARY_DIR}/pdfeditzd.rc" @ONLY)
  target_sources(pdfeditzd PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/pdfeditzd.rc")
  if(MSVC)
    # MSVC's CRT reads char strings in the ANSI code page; the manifest makes that UTF-8.
    # (MinGW links a default manifest of its own and pdfz passes paths as UTF-16 anyway.)
    target_sources(pdfeditzd PRIVATE pdfeditzd.manifest)
  endif()
endif()

target_link_libraries(pdfeditzd PRIVATE pdfz_core pdfz_warnings
  Qt6::Core Qt6::Gui Qt6::Widgets Qt6::PrintSupport Qt6::Svg Qt6::Network)
if(WIN32)
  target_link_libraries(pdfeditzd PRIVATE winspool gdi32)  # WinPrint: printing through the Windows API
endif()

# HarfBuzz's subsetter: Edit PDF embeds only the characters it writes, not the whole font file
# (Arial is a megabyte). It comes with HarfBuzz, which Qt already uses (MSYS2:
# mingw-w64-ucrt-x86_64-harfbuzz; Debian/Ubuntu: libharfbuzz-dev). Without it, whole files.
find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
  pkg_check_modules(HB_SUBSET QUIET IMPORTED_TARGET harfbuzz-subset)
endif()
if(HB_SUBSET_FOUND)
  target_link_libraries(pdfeditzd PRIVATE PkgConfig::HB_SUBSET)
  target_compile_definitions(pdfeditzd PRIVATE PDFZ_HAVE_HB_SUBSET)
else()
  find_path(PDFZ_HB_INCLUDE hb-subset.h PATH_SUFFIXES harfbuzz)
  find_library(PDFZ_HB_LIB NAMES harfbuzz)
  find_library(PDFZ_HB_SUBSET_LIB NAMES harfbuzz-subset)
  if(PDFZ_HB_INCLUDE AND PDFZ_HB_LIB AND PDFZ_HB_SUBSET_LIB)
    target_include_directories(pdfeditzd PRIVATE "${PDFZ_HB_INCLUDE}")
    target_link_libraries(pdfeditzd PRIVATE "${PDFZ_HB_SUBSET_LIB}" "${PDFZ_HB_LIB}")
    target_compile_definitions(pdfeditzd PRIVATE PDFZ_HAVE_HB_SUBSET)
  else()
    message(WARNING "HarfBuzz's subsetter (harfbuzz-subset) wasn't found: Edit PDF will embed whole font files")
  endif()
endif()

install(TARGETS pdfeditzd)
if(NOT WIN32)
  install(FILES "${PDFZ_PDFIUM_RUNTIME}" TYPE LIB)
endif()

# Windows: `cmake --build <build dir> --target deploy` makes <build dir>/deploy/PDFEditZD, a
# folder with pdfeditzd.exe, pdfium.dll, every other DLL it needs and Qt's plugins, which runs
# from Explorer or on a PC without MSYS2 (cmake/DeployWindows.cmake).
if(WIN32)
  get_filename_component(_ccbin "${CMAKE_CXX_COMPILER}" DIRECTORY)
  get_filename_component(_pdfium_bin "${PDFZ_PDFIUM_RUNTIME}" DIRECTORY)
  set(_objdump "${CMAKE_OBJDUMP}")
  if(NOT _objdump)
    find_program(_objdump NAMES objdump HINTS "${_ccbin}")
  endif()
  set(_strip "${CMAKE_STRIP}")
  if(NOT _strip)
    find_program(_strip NAMES strip HINTS "${_ccbin}")
  endif()
  # The licenses of the libraries that go along (MSYS2 keeps each package's in
  # share/licenses/<package>; the ones that aren't there are skipped). THIRD-PARTY-NOTICES.txt
  # names them all.
  set(_license_packages qt6-base qt6-svg gcc libgcc libstdc++ libwinpthread winpthreads
      harfbuzz freetype graphite2 icu glib2 libiconv gettext-runtime pcre2 libjpeg-turbo
      libpng zlib zstd brotli bzip2 libb2 double-conversion md4c)
  list(JOIN _license_packages "$<SEMICOLON>" _license_packages)
  add_custom_target(deploy
    COMMAND "${CMAKE_COMMAND}"
            "-DOUT=${CMAKE_BINARY_DIR}/deploy/PDFEditZD"
            "-DEXES=$<TARGET_FILE:pdfeditzd>$<SEMICOLON>$<TARGET_FILE:pdfz-info>"
            "-DPLUGINS_DIR=${QT6_INSTALL_PREFIX}/${QT6_INSTALL_PLUGINS}"
            "-DDLL_DIRS=${_pdfium_bin}$<SEMICOLON>${QT6_INSTALL_PREFIX}/${QT6_INSTALL_BINS}$<SEMICOLON>${_ccbin}"
            "-DOBJDUMP=${_objdump}"
            "-DEXTRA_FILES=${PROJECT_SOURCE_DIR}/LICENSE$<SEMICOLON>${PROJECT_SOURCE_DIR}/THIRD-PARTY-NOTICES.txt"
            "-DLICENSE_DIRS=${PDFZ_PDFIUM_LICENSES}"
            "-DLICENSES_ROOT=${QT6_INSTALL_PREFIX}/share/licenses"
            "-DLICENSE_PACKAGES=${_license_packages}"
            "-DSTRIP=${_strip}"
            -P "${PROJECT_SOURCE_DIR}/cmake/DeployWindows.cmake"
    DEPENDS pdfeditzd pdfz-info
    COMMENT "Making a self-contained PDFEditZD folder in ${CMAKE_BINARY_DIR}/deploy/PDFEditZD"
    VERBATIM)

  # `cmake --build <build dir> --target installer` makes the deployed folder, then
  # <build dir>/installer/PDFEditZD-<version>-Setup.exe from it with Inno Setup
  # (installer/PDFEditZD.iss, cmake/MakeInstaller.cmake). Inno Setup is looked for when the
  # target runs; PDFZ_ISCC names ISCC.exe if it's somewhere unusual.
  set(PDFZ_ISCC "" CACHE FILEPATH "Inno Setup's ISCC.exe, for the installer target (found by itself when empty)")
  add_custom_target(installer
    COMMAND "${CMAKE_COMMAND}"
            "-DISS=${PROJECT_SOURCE_DIR}/installer/PDFEditZD.iss"
            "-DSOURCE_DIR=${CMAKE_BINARY_DIR}/deploy/PDFEditZD"
            "-DOUT_DIR=${CMAKE_BINARY_DIR}/installer"
            "-DVERSION=${PROJECT_VERSION}"
            "-DISCC=${PDFZ_ISCC}"
            -P "${PROJECT_SOURCE_DIR}/cmake/MakeInstaller.cmake"
    COMMENT "Making PDFEditZD-${PROJECT_VERSION}-Setup.exe in ${CMAKE_BINARY_DIR}/installer"
    VERBATIM)
  add_dependencies(installer deploy)
endif()
