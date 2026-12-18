# SPDX-License-Identifier: GPL-2.0-or-later
#
# The importer's tests, registered through the repository's suite helpers:
# one unit test per case of firmarium-importer-tests, and the fixture test
# that builds ext4, EROFS, sparse and OTA images with host tools.
if(NOT DEFINED UML_UNIT_TEST_DEFAULT_TIMEOUT)
    set(UML_UNIT_TEST_DEFAULT_TIMEOUT 600)
endif()
if(NOT DEFINED UML_TEST_TIMEOUT_GRACE_PERIOD)
    set(UML_TEST_TIMEOUT_GRACE_PERIOD 5)
endif()
include("${FIRMARIUM_REPOSITORY_ROOT}/cmake/UmlTesting.cmake")
find_package(Python3 3.11 COMPONENTS Interpreter)

add_executable(firmarium-importer-tests importer_tests.cpp)
target_compile_options(firmarium-importer-tests PRIVATE -Wall -Wextra -Werror)
target_include_directories(
    firmarium-importer-tests
    PRIVATE ../src "${FIRMARIUM_REPOSITORY_ROOT}/tests/unit"
)
target_link_libraries(
    firmarium-importer-tests
    PRIVATE firmarium_importer ZLIB::ZLIB BZip2::BZip2 LibLZMA::LibLZMA
)

set(FIRMARIUM_IMPORTER_TEST_CASES
    sha256
    json
    lz4-blocks
    lz4-frames
    stream-codecs
    sparse
    super
    payload
    transfer-list
    zip
    tar
    boot-image
    build-prop
    init-rc
    path-suggestion
    no-space
    import-zip
    import-without-system
    c-api
)
foreach(_case IN LISTS FIRMARIUM_IMPORTER_TEST_CASES)
    uml_add_unit_test(
        NAME "firmarium-importer-${_case}"
        COMMAND $<TARGET_FILE:firmarium-importer-tests> "${_case}"
        TIMEOUT 120
    )
endforeach()

if(Python3_FOUND)
    uml_add_tooling_test(
        NAME firmarium-importer-fixtures
        COMMAND
            ${Python3_EXECUTABLE} -B "${CMAKE_CURRENT_SOURCE_DIR}/test_fixtures.py"
            --import $<TARGET_FILE:firmarium-import>
            --fs $<TARGET_FILE:firmarium-fs>
        TIMEOUT 600
    )
    # Exit status 77: a host tool the fixtures need (mke2fs, mkfs.erofs,
    # img2simg, brotli, lz4) is missing.
    set_tests_properties(firmarium-importer-fixtures PROPERTIES SKIP_RETURN_CODE 77)
endif()
if(Python3_FOUND)
    uml_add_tooling_test(
        NAME firmarium-path-t-release
        COMMAND
            ${Python3_EXECUTABLE} -B "${CMAKE_CURRENT_SOURCE_DIR}/test_path_t.py"
            --fs $<TARGET_FILE:firmarium-fs>
            --path-t $<TARGET_FILE:firmarium-path-t>
        TIMEOUT 600
    )
    set_tests_properties(firmarium-path-t-release PROPERTIES SKIP_RETURN_CODE 77)
endif()
