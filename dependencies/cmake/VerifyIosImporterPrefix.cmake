# SPDX-License-Identifier: GPL-2.0-or-later

if(NOT DEFINED PREFIX)
    message(FATAL_ERROR "PREFIX is required for dependency verification")
endif()
if(NOT DEFINED SOURCE_ROOT)
    message(FATAL_ERROR "SOURCE_ROOT is required for dependency verification")
endif()
if(NOT DEFINED PLATFORM)
    set(PLATFORM ios-simulator)
endif()
include("${CMAKE_CURRENT_LIST_DIR}/VerifyManifestProduct.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/VerifyPrefix.cmake")
if(PLATFORM STREQUAL "ios-simulator")
    set(_platform_receipt ios-simulator-importer-arm64.tsv)
    set(_mach_platform 7)
elseif(PLATFORM STREQUAL "ios")
    set(_platform_receipt ios-device-importer-arm64.tsv)
    set(_mach_platform 2)
else()
    message(FATAL_ERROR "Unsupported iOS importer platform: ${PLATFORM}")
endif()

uml_require_prefix_files(
    LABEL "iOS importer"
    FILES
        "${PREFIX}/lib/libzstd.a"
        "${PREFIX}/lib/liblzma.a"
        "${PREFIX}/include/zstd.h"
        "${PREFIX}/include/lzma.h"
)

uml_verify_dependency_manifest_product(
    SOURCE "${SOURCE_ROOT}/dependencies/manifest.tsv"
    INSTALLED "${PREFIX}/share/uml-dependencies/manifest.tsv"
    PRODUCT ios-importer
    LABEL "iOS importer"
)
uml_verify_provenance_copy(
    LABEL "iOS importer"
    SOURCE "${SOURCE_ROOT}/dependencies/platforms/${_platform_receipt}"
    INSTALLED "${PREFIX}/share/uml-dependencies/${_platform_receipt}"
)

foreach(_archive IN ITEMS libzstd.a liblzma.a)
    uml_verify_apple_binary(PATH "${PREFIX}/lib/${_archive}" PLATFORM ${_mach_platform} MINOS 26.0)
endforeach()
