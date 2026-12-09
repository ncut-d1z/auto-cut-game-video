# Configure-time provenance. A dirty checkout is explicitly identified; the
# source census binds benchmark binaries to exact C++/CMake inputs independently
# of the parent commit. Reports never pretend a dirty build is that commit.
find_package(Git QUIET)
set(ACGV_BENCH_GIT_COMMIT "unavailable")
set(ACGV_BENCH_SOURCE_STATE "unavailable")
if(GIT_FOUND)
    execute_process(COMMAND "${GIT_EXECUTABLE}" rev-parse HEAD
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
        OUTPUT_VARIABLE ACGV_BENCH_GIT_COMMIT OUTPUT_STRIP_TRAILING_WHITESPACE
        RESULT_VARIABLE ACGV_GIT_RESULT ERROR_QUIET)
    if(NOT ACGV_GIT_RESULT EQUAL 0)
        set(ACGV_BENCH_GIT_COMMIT "unavailable")
    else()
        execute_process(COMMAND "${GIT_EXECUTABLE}" status --porcelain --untracked-files=normal
            WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
            OUTPUT_VARIABLE ACGV_GIT_STATUS RESULT_VARIABLE ACGV_GIT_STATUS_RESULT ERROR_QUIET)
        if(ACGV_GIT_STATUS_RESULT EQUAL 0)
            if(ACGV_GIT_STATUS STREQUAL "")
                set(ACGV_BENCH_SOURCE_STATE "clean-at-configure")
            else()
                set(ACGV_BENCH_SOURCE_STATE "dirty-at-configure")
            endif()
        endif()
    endif()
endif()
file(GLOB_RECURSE ACGV_BENCH_CENSUS_FILES CONFIGURE_DEPENDS
    "${PROJECT_SOURCE_DIR}/include/*.hpp" "${PROJECT_SOURCE_DIR}/include/*.h"
    "${PROJECT_SOURCE_DIR}/src/*.cpp" "${PROJECT_SOURCE_DIR}/src/*.hpp"
    "${PROJECT_SOURCE_DIR}/src/*.h" "${PROJECT_SOURCE_DIR}/src/*.c"
    "${PROJECT_SOURCE_DIR}/tests/*.cpp" "${PROJECT_SOURCE_DIR}/tests/*.hpp"
    "${PROJECT_SOURCE_DIR}/tests/*.h" "${PROJECT_SOURCE_DIR}/tests/*.c"
    "${PROJECT_SOURCE_DIR}/cmake/*.cmake" "${PROJECT_SOURCE_DIR}/cmake/*.in")
list(APPEND ACGV_BENCH_CENSUS_FILES "${PROJECT_SOURCE_DIR}/CMakeLists.txt"
    "${PROJECT_SOURCE_DIR}/CMakePresets.json")
list(SORT ACGV_BENCH_CENSUS_FILES)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${ACGV_BENCH_CENSUS_FILES})
set(ACGV_BENCH_CENSUS "")
foreach(ACGV_BENCH_SOURCE IN LISTS ACGV_BENCH_CENSUS_FILES)
    file(SHA256 "${ACGV_BENCH_SOURCE}" ACGV_BENCH_FILE_HASH)
    file(RELATIVE_PATH ACGV_BENCH_RELATIVE "${PROJECT_SOURCE_DIR}" "${ACGV_BENCH_SOURCE}")
    string(APPEND ACGV_BENCH_CENSUS "${ACGV_BENCH_FILE_HASH}  ${ACGV_BENCH_RELATIVE}\n")
endforeach()
string(SHA256 ACGV_BENCH_SOURCE_SHA256 "${ACGV_BENCH_CENSUS}")
file(WRITE "${CMAKE_BINARY_DIR}/benchmark-source-sha256.txt" "${ACGV_BENCH_CENSUS}")
configure_file("${PROJECT_SOURCE_DIR}/cmake/BenchmarkBuildInfo.hpp.in"
    "${CMAKE_BINARY_DIR}/generated/acgv/benchmark_build_info.hpp" @ONLY)
