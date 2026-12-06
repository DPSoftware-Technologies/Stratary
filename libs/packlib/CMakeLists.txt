# packlib - memory-mapped, chunk-compressed, optionally encrypted asset packs.
#
# Builds two ways:
#
#   standalone   cmake -S libs/packlib -B build/packlib && cmake --build build/packlib
#                zstd comes from find_package(zstd) or, failing that, is fetched.
#                Builds the `packlib` CLI and `packlib_test` too.
#
#   embedded     add_subdirectory(libs/packlib) from a host project (Stratary). The host
#                sets PACKLIB_ZSTD_INCLUDE_DIR to the zstd headers it already compiles,
#                and links the zstd symbols itself - packlib must not bring a second
#                copy into a binary that already has one.
#
# packlib uses no exceptions and no RTTI, so it is ABI-safe inside a host built with
# them off; it adds no flags of its own that would turn them on.

cmake_minimum_required(VERSION 3.19)

if (CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(packlib VERSION 0.1.0 LANGUAGES C CXX)
    set(PACKLIB_STANDALONE ON)
else()
    set(PACKLIB_STANDALONE OFF)
endif()

option(PACKLIB_BUILD_TOOLS "Build the packlib command-line tool" ${PACKLIB_STANDALONE})
option(PACKLIB_BUILD_TESTS "Build packlib_test"                  ${PACKLIB_STANDALONE})
set(PACKLIB_ZSTD_INCLUDE_DIR "" CACHE PATH
    "Directory holding zstd.h supplied by a host that links zstd itself (empty = find or fetch)")

add_library(packlib STATIC
    src/Pack.cpp
    src/PackWriter.cpp
    src/Crypto.cpp
    src/Seal.h
    third_party/monocypher/monocypher.c
    include/packlib/Format.h
    include/packlib/Hash.h
    include/packlib/Crypto.h
    include/packlib/Pack.h
    include/packlib/PackWriter.h
)
add_library(packlib::packlib ALIAS packlib)
target_include_directories(packlib
    PUBLIC  ${CMAKE_CURRENT_SOURCE_DIR}/include
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/third_party/monocypher)
target_compile_features(packlib PUBLIC cxx_std_17)
set_target_properties(packlib PROPERTIES POSITION_INDEPENDENT_CODE ON)
if (WIN32)
    target_link_libraries(packlib PUBLIC bcrypt)   # BCryptGenRandom (pack salts)
endif()
# Monocypher is third-party C: keep the host's warning level off it.
if (MSVC)
    set_source_files_properties(third_party/monocypher/monocypher.c PROPERTIES COMPILE_OPTIONS "/w")
else()
    set_source_files_properties(third_party/monocypher/monocypher.c PROPERTIES COMPILE_OPTIONS "-w")
endif()

# zstd
if (PACKLIB_ZSTD_INCLUDE_DIR)
    # Host-provided: headers only; the host links the symbols.
    target_include_directories(packlib PRIVATE ${PACKLIB_ZSTD_INCLUDE_DIR})
else()
    find_package(zstd CONFIG QUIET)
    if (TARGET zstd::libzstd_static)
        target_link_libraries(packlib PUBLIC zstd::libzstd_static)
    elseif (TARGET zstd::libzstd_shared)
        target_link_libraries(packlib PUBLIC zstd::libzstd_shared)
    else()
        include(FetchContent)
        FetchContent_Declare(zstd
            URL https://github.com/facebook/zstd/releases/download/v1.5.6/zstd-1.5.6.tar.gz
            URL_HASH SHA256=8c29e06cf42aacc1eafc4077ae2ec6c6fcb96a626157e0593d5e82a34fd403c1
            SOURCE_SUBDIR build/cmake
            DOWNLOAD_EXTRACT_TIMESTAMP ON)
        set(ZSTD_BUILD_PROGRAMS OFF CACHE BOOL "" FORCE)
        set(ZSTD_BUILD_SHARED   OFF CACHE BOOL "" FORCE)
        set(ZSTD_BUILD_STATIC   ON  CACHE BOOL "" FORCE)
        set(ZSTD_BUILD_TESTS    OFF CACHE BOOL "" FORCE)
        FetchContent_MakeAvailable(zstd)
        target_link_libraries(packlib PUBLIC libzstd_static)
        target_include_directories(packlib PRIVATE ${zstd_SOURCE_DIR}/lib)
    endif()
endif()

if (PACKLIB_BUILD_TOOLS)
    add_executable(packlib_cli tools/packlib_cli.cpp)
    set_target_properties(packlib_cli PROPERTIES OUTPUT_NAME packlib)
    target_link_libraries(packlib_cli PRIVATE packlib)
endif()

if (PACKLIB_BUILD_TESTS)
    enable_testing()
    add_executable(packlib_test tests/packlib_test.cpp)
    target_link_libraries(packlib_test PRIVATE packlib)
    add_test(NAME packlib_test COMMAND packlib_test)
endif()

# Boundary: packlib must stay standalone. A source that includes a host header would
# build inside Stratary and break the moment the library leaves it, so fail early.
file(GLOB_RECURSE _packlib_sources CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp ${CMAKE_CURRENT_SOURCE_DIR}/src/*.h
    ${CMAKE_CURRENT_SOURCE_DIR}/include/*.h ${CMAKE_CURRENT_SOURCE_DIR}/tools/*.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/*.cpp)
foreach (_f IN LISTS _packlib_sources)
    file(STRINGS "${_f}" _bad REGEX "#include[ \t]+[\"<](wi[A-Z]|Framework/|io/asset/|Utility/|st[A-Z][A-Za-z]*\\.h)")
    if (_bad)
        message(FATAL_ERROR "packlib must not include host headers: ${_f}: ${_bad}")
    endif()
endforeach()
