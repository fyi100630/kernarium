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

find_package(ZLIB REQUIRED)
find_package(BZip2 REQUIRED)
find_package(LibLZMA REQUIRED)
find_path(FIRMARIUM_BROTLI_INCLUDE_DIR brotli/decode.h REQUIRED)
find_library(FIRMARIUM_BROTLIDEC_LIBRARY NAMES brotlidec REQUIRED)
find_path(FIRMARIUM_ZSTD_INCLUDE_DIR zstd.h)
find_library(FIRMARIUM_ZSTD_LIBRARY NAMES zstd)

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
    PRIVATE src "${FIRMARIUM_BROTLI_INCLUDE_DIR}"
)
target_compile_options(firmarium_importer PRIVATE -Wall -Wextra -Werror)
target_link_libraries(
    firmarium_importer
    PRIVATE ZLIB::ZLIB BZip2::BZip2 LibLZMA::LibLZMA "${FIRMARIUM_BROTLIDEC_LIBRARY}"
)
if(FIRMARIUM_ZSTD_INCLUDE_DIR AND FIRMARIUM_ZSTD_LIBRARY)
    target_include_directories(firmarium_importer PRIVATE "${FIRMARIUM_ZSTD_INCLUDE_DIR}")
    target_link_libraries(firmarium_importer PRIVATE "${FIRMARIUM_ZSTD_LIBRARY}")
    target_compile_definitions(firmarium_importer PRIVATE FIRMARIUM_HAVE_ZSTD=1)
else()
    target_compile_definitions(firmarium_importer PRIVATE FIRMARIUM_HAVE_ZSTD=0)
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
