# SPDX-License-Identifier: GPL-2.0-or-later
#
# The Firmarium importer: a C++20 library and the firmarium-import CLI.
# Configured on its own (cmake -S firmarium/importer) it builds on Linux
# against the host's zlib, bzip2, liblzma, brotli and (optionally) zstd.
cmake_minimum_required(VERSION 3.27)
project(FirmariumImporter LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

set(FIRMARIUM_REPOSITORY_ROOT "${CMAKE_CURRENT_LIST_DIR}/../..")

# On Apple platforms brotli comes from the Compression framework. On iOS,
# zstd and liblzma come only from the verified prefix that
# dependencies/build-ios-importer.sh publishes; zlib and bzip2 from the SDK.
if(APPLE)
    option(FIRMARIUM_APPLE_COMPRESSION "Decode brotli with Apple's Compression framework" ON)
else()
    set(FIRMARIUM_APPLE_COMPRESSION OFF)
endif()
set(FIRMARIUM_IOS_IMPORTER_PREFIX "" CACHE PATH "Verified iOS importer dependency prefix (zstd, liblzma)")

find_package(ZLIB REQUIRED)
find_package(BZip2 REQUIRED)
if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
    if(NOT FIRMARIUM_IOS_IMPORTER_PREFIX)
        message(FATAL_ERROR "an iOS build needs FIRMARIUM_IOS_IMPORTER_PREFIX (dependencies/build-ios-importer.sh)")
    endif()
    find_path(FIRMARIUM_LZMA_INCLUDE_DIR lzma.h PATHS "${FIRMARIUM_IOS_IMPORTER_PREFIX}/include" NO_DEFAULT_PATH REQUIRED)
    find_library(FIRMARIUM_LZMA_LIBRARY liblzma.a PATHS "${FIRMARIUM_IOS_IMPORTER_PREFIX}/lib" NO_DEFAULT_PATH REQUIRED)
    find_path(FIRMARIUM_ZSTD_INCLUDE_DIR zstd.h PATHS "${FIRMARIUM_IOS_IMPORTER_PREFIX}/include" NO_DEFAULT_PATH REQUIRED)
    find_library(FIRMARIUM_ZSTD_LIBRARY libzstd.a PATHS "${FIRMARIUM_IOS_IMPORTER_PREFIX}/lib" NO_DEFAULT_PATH REQUIRED)
    add_library(firmarium_lzma STATIC IMPORTED)
    set_target_properties(
        firmarium_lzma
        PROPERTIES IMPORTED_LOCATION "${FIRMARIUM_LZMA_LIBRARY}"
                   INTERFACE_INCLUDE_DIRECTORIES "${FIRMARIUM_LZMA_INCLUDE_DIR}"
                   INTERFACE_COMPILE_DEFINITIONS LZMA_API_STATIC
    )
    set(FIRMARIUM_LZMA_TARGET firmarium_lzma)
else()
    find_package(LibLZMA REQUIRED)
    set(FIRMARIUM_LZMA_TARGET LibLZMA::LibLZMA)
    find_path(FIRMARIUM_ZSTD_INCLUDE_DIR zstd.h)
    find_library(FIRMARIUM_ZSTD_LIBRARY NAMES zstd)
endif()
if(FIRMARIUM_APPLE_COMPRESSION)
    find_library(FIRMARIUM_COMPRESSION_LIBRARY compression REQUIRED)
else()
    find_path(FIRMARIUM_BROTLI_INCLUDE_DIR brotli/decode.h REQUIRED)
    find_library(FIRMARIUM_BROTLIDEC_LIBRARY NAMES brotlidec REQUIRED)
endif()

add_library(
    firmarium_importer
    STATIC
    src/analyze.cpp
    src/bootimg.cpp
    src/c_api.cpp
    src/codec.cpp
    src/erofs.cpp
    src/ext4.cpp
    src/fs.cpp
    src/importer.cpp
    src/io.cpp
    src/json.cpp
    src/payload.cpp
    src/sha256.cpp
    src/sparse.cpp
    src/super.cpp
    src/tar.cpp
    src/transfer.cpp
    src/zip.cpp
)
target_include_directories(
    firmarium_importer
    PUBLIC include
    PRIVATE src
)
target_compile_options(firmarium_importer PRIVATE -Wall -Wextra -Werror)
target_link_libraries(firmarium_importer PRIVATE ZLIB::ZLIB BZip2::BZip2 ${FIRMARIUM_LZMA_TARGET})
if(FIRMARIUM_APPLE_COMPRESSION)
    target_link_libraries(firmarium_importer PRIVATE "${FIRMARIUM_COMPRESSION_LIBRARY}")
    target_compile_definitions(firmarium_importer PRIVATE FIRMARIUM_APPLE_COMPRESSION=1)
else()
    target_include_directories(firmarium_importer PRIVATE "${FIRMARIUM_BROTLI_INCLUDE_DIR}")
    target_link_libraries(firmarium_importer PRIVATE "${FIRMARIUM_BROTLIDEC_LIBRARY}")
    target_compile_definitions(firmarium_importer PRIVATE FIRMARIUM_APPLE_COMPRESSION=0)
endif()
if(FIRMARIUM_ZSTD_INCLUDE_DIR AND FIRMARIUM_ZSTD_LIBRARY)
    target_include_directories(firmarium_importer PRIVATE "${FIRMARIUM_ZSTD_INCLUDE_DIR}")
    target_link_libraries(firmarium_importer PRIVATE "${FIRMARIUM_ZSTD_LIBRARY}")
    target_compile_definitions(firmarium_importer PRIVATE FIRMARIUM_HAVE_ZSTD=1)
else()
    target_compile_definitions(firmarium_importer PRIVATE FIRMARIUM_HAVE_ZSTD=0)
endif()

# The CLIs and tests run on build hosts; an iOS build makes the library alone.
if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
    return()
endif()

add_executable(firmarium-import tools/firmarium-import.cpp)
target_compile_options(firmarium-import PRIVATE -Wall -Wextra -Werror)
target_link_libraries(firmarium-import PRIVATE firmarium_importer)

# Inspects ext4 and EROFS images with the importer's readers.
add_executable(firmarium-fs tools/firmarium-fs.cpp)
target_compile_options(firmarium-fs PRIVATE -Wall -Wextra -Werror)
target_include_directories(firmarium-fs PRIVATE src)
target_link_libraries(firmarium-fs PRIVATE firmarium_importer)

include(CTest)
if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
