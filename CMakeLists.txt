cmake_minimum_required(VERSION 3.21)
project(isoLX VERSION 1.1.0 DESCRIPTION "Bootable USB drive creator for Linux (port of Rufus)" LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_STANDARD 11)
set(CMAKE_AUTOMOC ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

include(GNUInstallDirs)
find_package(Qt6 6.2 REQUIRED COMPONENTS Core Gui Widgets Concurrent Network DBus)

# Where the GUI looks for the helper and data files once installed
set(ISOLX_UPDATE_URL "" CACHE STRING "Version file read by the update check (empty: no default)")
set(ISOLX_HELPER_INSTALL_PATH "${CMAKE_INSTALL_FULL_LIBEXECDIR}/isolx/isolx-helper")
set(ISOLX_DATA_INSTALL_DIR "${CMAKE_INSTALL_FULL_DATADIR}/isolx")

# ---------------------------------------------------------------------------
# Bundled libcdio (from Rufus), ISO9660 + Joliet + Rock Ridge + UDF readers
# ---------------------------------------------------------------------------
set(CDIO_DIR ${CMAKE_SOURCE_DIR}/third_party/libcdio)
add_library(cdio STATIC
  ${CDIO_DIR}/driver/_cdio_stdio.c ${CDIO_DIR}/driver/_cdio_stream.c
  ${CDIO_DIR}/driver/disc.c ${CDIO_DIR}/driver/ds.c ${CDIO_DIR}/driver/logging.c
  ${CDIO_DIR}/driver/memory.c ${CDIO_DIR}/driver/read.c ${CDIO_DIR}/driver/sector.c
  ${CDIO_DIR}/driver/track.c ${CDIO_DIR}/driver/utf8.c ${CDIO_DIR}/driver/util.c
  ${CDIO_DIR}/iso9660/iso9660.c ${CDIO_DIR}/iso9660/iso9660_fs.c
  ${CDIO_DIR}/iso9660/rock.c ${CDIO_DIR}/iso9660/xa.c
  ${CDIO_DIR}/udf/filemode.c ${CDIO_DIR}/udf/udf.c ${CDIO_DIR}/udf/udf_file.c
  ${CDIO_DIR}/udf/udf_fs.c ${CDIO_DIR}/udf/udf_time.c
  ${CDIO_DIR}/isolx_stubs.c)
target_include_directories(cdio PUBLIC ${CDIO_DIR}
  PRIVATE ${CDIO_DIR}/driver ${CDIO_DIR}/iso9660 ${CDIO_DIR}/udf)
target_compile_definitions(cdio PUBLIC HAVE_CONFIG_H _FILE_OFFSET_BITS=64 DO_NOT_WANT_COMPATIBILITY EMPTY_ARRAY_SIZE=)
target_compile_options(cdio PRIVATE -include ${CDIO_DIR}/config.h -w)
set_target_properties(cdio PROPERTIES POSITION_INDEPENDENT_CODE ON)

# ---------------------------------------------------------------------------
# Bundled boot record code (from Rufus): ms-sys MBR/PBR writers and the
# Syslinux installer (libfat + libinstaller). Used by the helper only.
# ---------------------------------------------------------------------------
set(MSSYS_DIR ${CMAKE_SOURCE_DIR}/third_party/ms-sys)
set(SYSLINUX_DIR ${CMAKE_SOURCE_DIR}/third_party/syslinux)
add_library(bootrec STATIC
  ${MSSYS_DIR}/br.c ${MSSYS_DIR}/fat12.c ${MSSYS_DIR}/fat16.c ${MSSYS_DIR}/fat32.c
  ${MSSYS_DIR}/ntfs.c ${MSSYS_DIR}/partition_info.c ${MSSYS_DIR}/file_linux.c
  ${SYSLINUX_DIR}/libfat/cache.c ${SYSLINUX_DIR}/libfat/fatchain.c ${SYSLINUX_DIR}/libfat/open.c
  ${SYSLINUX_DIR}/libfat/searchdir.c ${SYSLINUX_DIR}/libfat/dumpdir.c
  ${SYSLINUX_DIR}/libinstaller/fs.c ${SYSLINUX_DIR}/libinstaller/setadv.c
  ${SYSLINUX_DIR}/libinstaller/syslxmod.c ${SYSLINUX_DIR}/syslinux_glue.c)
target_include_directories(bootrec PUBLIC ${MSSYS_DIR}/inc ${SYSLINUX_DIR}
  PRIVATE ${SYSLINUX_DIR}/libfat ${SYSLINUX_DIR}/libinstaller)
target_compile_definitions(bootrec PRIVATE NO_LIBINTL_OR_GETTEXT _FILE_OFFSET_BITS=64)
target_compile_options(bootrec PRIVATE -w)

# ---------------------------------------------------------------------------
# isolx-core: shared logic, no widgets
# ---------------------------------------------------------------------------
add_library(isolx-core STATIC
  src/core/Types.h src/core/Types.cpp
  src/core/Log.h src/core/Log.cpp
  src/core/Util.h src/core/Util.cpp
  src/core/DeviceManager.h src/core/DeviceManager.cpp
  src/core/IsoReader.h src/core/IsoReader.cpp
  src/core/ImageScanner.h src/core/ImageScanner.cpp
  src/core/Rules.h src/core/Rules.cpp
  src/core/Job.h src/core/Job.cpp
  src/core/BootFiles.h src/core/BootFiles.cpp
  src/core/DosLocale.h src/core/DosLocale.cpp
  src/core/VirtualDisk.h src/core/VirtualDisk.cpp
  src/core/BadBlocks.h src/core/BadBlocks.cpp
  src/core/WimInfo.h src/core/WimInfo.cpp
  src/core/Unattend.h src/core/Unattend.cpp
  src/core/ConfigPatch.h src/core/ConfigPatch.cpp
  src/core/Localization.h src/core/Localization.cpp
  src/core/UpdateInfo.h src/core/UpdateInfo.cpp
  src/core/Checksum.h src/core/Checksum.cpp
  third_party/rufus/dos_locale.c)
set_source_files_properties(third_party/rufus/dos_locale.c PROPERTIES COMPILE_OPTIONS "-w")
target_include_directories(isolx-core PUBLIC ${CMAKE_SOURCE_DIR}/src PRIVATE ${CMAKE_SOURCE_DIR}/third_party/rufus)
target_link_libraries(isolx-core PUBLIC Qt6::Core cdio)
target_compile_options(isolx-core PRIVATE -Wall -Wextra)
target_compile_definitions(isolx-core PUBLIC
  ISOLX_VERSION="${PROJECT_VERSION}"
  ISOLX_HELPER_INSTALL_PATH="${ISOLX_HELPER_INSTALL_PATH}"
  ISOLX_DATA_INSTALL_DIR="${ISOLX_DATA_INSTALL_DIR}"
  ISOLX_SOURCE_RES_DIR="${CMAKE_SOURCE_DIR}/res"
  ISOLX_UPDATE_URL="${ISOLX_UPDATE_URL}")

# ---------------------------------------------------------------------------
# isolx-helper: privileged worker (started through pkexec)
# ---------------------------------------------------------------------------
set(ISOLX_HELPER_SOURCES
  src/helper/Protocol.h src/helper/Protocol.cpp
  src/helper/BlockDevice.h src/helper/BlockDevice.cpp
  src/helper/PartitionTable.h src/helper/PartitionTable.cpp
  src/helper/Formatter.h src/helper/Formatter.cpp
  src/helper/IsoExtractor.h src/helper/IsoExtractor.cpp
  src/helper/ImageWriter.h src/helper/ImageWriter.cpp
  src/helper/BootRecords.h src/helper/BootRecords.cpp
  src/helper/Steps.h src/helper/Steps.cpp
  src/helper/DriveTools.h src/helper/DriveTools.cpp
  src/helper/WinCustomize.h src/helper/WinCustomize.cpp
  src/helper/Verify.h src/helper/Verify.cpp
  src/helper/RegHive.h src/helper/RegHive.cpp
  src/helper/WinToGo.h src/helper/WinToGo.cpp)
add_executable(isolx-helper src/helper/main.cpp ${ISOLX_HELPER_SOURCES})
target_link_libraries(isolx-helper PRIVATE isolx-core bootrec)
target_compile_options(isolx-helper PRIVATE -Wall -Wextra)

# ---------------------------------------------------------------------------
# isolx: Qt6 GUI
# ---------------------------------------------------------------------------
set(ISOLX_APP_SOURCES
  src/app/MainWindow.h src/app/MainWindow.cpp
  src/app/LogDialog.h src/app/LogDialog.cpp
  src/app/AboutDialog.h src/app/AboutDialog.cpp
  src/app/HelperRunner.h src/app/HelperRunner.cpp
  src/app/HashDialog.h src/app/HashDialog.cpp
  src/app/Downloader.h src/app/Downloader.cpp
  src/app/WueDialog.h src/app/WueDialog.cpp
  src/app/SettingsDialog.h src/app/SettingsDialog.cpp
  src/app/UpdateChecker.h src/app/UpdateChecker.cpp
  src/app/Theme.h src/app/Theme.cpp
  src/app/Desktop.h src/app/Desktop.cpp src/app/DesktopSignals.h)
qt_add_executable(isolx src/app/main.cpp ${ISOLX_APP_SOURCES})
file(GLOB ISOLX_UI_ICONS CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/res/icons/ui/*.svg)
qt_add_resources(isolx "isolx_res" PREFIX "/" BASE res FILES
  res/icons/hicolor/isolx-32.png res/icons/hicolor/isolx-64.png res/icons/hicolor/isolx-128.png
  res/icons/hicolor/isolx-256.png ${ISOLX_UI_ICONS})
target_link_libraries(isolx PRIVATE isolx-core Qt6::Widgets Qt6::Concurrent Qt6::Network Qt6::DBus)
target_compile_options(isolx PRIVATE -Wall -Wextra)

# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------
option(ISOLX_TESTS "Build the tests" OFF)
if(ISOLX_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()

# ---------------------------------------------------------------------------
# Install
# ---------------------------------------------------------------------------
install(TARGETS isolx RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(TARGETS isolx-helper RUNTIME DESTINATION ${CMAKE_INSTALL_LIBEXECDIR}/isolx)
install(FILES res/uefi-ntfs.img res/autorun.ico DESTINATION ${CMAKE_INSTALL_DATADIR}/isolx)
install(DIRECTORY res/syslinux res/grub2 res/grub res/freedos res/mbr res/md5 res/setup res/loc
  DESTINATION ${CMAKE_INSTALL_DATADIR}/isolx PATTERN "*.h" EXCLUDE PATTERN "*.c" EXCLUDE)
install(FILES res/org.isolx.isoLX.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES res/org.isolx.isoLX.metainfo.xml DESTINATION ${CMAKE_INSTALL_DATADIR}/metainfo)
install(FILES res/isolx.1 DESTINATION ${CMAKE_INSTALL_MANDIR}/man1)
foreach(size 16 24 32 48 64 128 256 512)
  install(FILES res/icons/hicolor/isolx-${size}.png RENAME isolx.png
    DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/${size}x${size}/apps)
endforeach()
configure_file(res/org.isolx.helper.policy.in ${CMAKE_BINARY_DIR}/org.isolx.helper.policy @ONLY)
install(FILES ${CMAKE_BINARY_DIR}/org.isolx.helper.policy DESTINATION ${CMAKE_INSTALL_DATADIR}/polkit-1/actions)
