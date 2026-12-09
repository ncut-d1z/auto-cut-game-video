# Keep the media and vision dependency boundaries separate: the media module
# consumes FFmpeg only; profile assets and the combined API smoke use OpenCV.
add_library(acgv_ffmpeg_dependencies INTERFACE)
add_library(acgv::ffmpeg ALIAS acgv_ffmpeg_dependencies)

if(WIN32)
    # Interface documented by the pinned vcpkg ffmpeg port's usage file.
    find_package(FFMPEG REQUIRED)
    target_include_directories(acgv_ffmpeg_dependencies SYSTEM INTERFACE ${FFMPEG_INCLUDE_DIRS})
    target_link_directories(acgv_ffmpeg_dependencies INTERFACE ${FFMPEG_LIBRARY_DIRS})
    target_link_libraries(acgv_ffmpeg_dependencies INTERFACE ${FFMPEG_LIBRARIES})
else()
    # Supplemental developer check against explicitly installed host packages;
    # it does not validate the Windows/vcpkg lock or any product platform gate.
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(ACGV_FFMPEG REQUIRED IMPORTED_TARGET
        libavformat libavcodec libavutil libswscale libswresample)
    target_link_libraries(acgv_ffmpeg_dependencies INTERFACE PkgConfig::ACGV_FFMPEG)
endif()

if(ACGV_BUILD_DEPENDENCY_SMOKE OR ACGV_BUILD_PROFILES)
    find_package(OpenCV CONFIG REQUIRED COMPONENTS core imgproc imgcodecs)
    add_library(acgv_opencv_dependencies INTERFACE)
    add_library(acgv::opencv ALIAS acgv_opencv_dependencies)
    target_include_directories(acgv_opencv_dependencies SYSTEM INTERFACE ${OpenCV_INCLUDE_DIRS})
    target_link_libraries(acgv_opencv_dependencies INTERFACE ${OpenCV_LIBS})
endif()

if(ACGV_BUILD_DEPENDENCY_SMOKE)
    add_executable(acgv_dependency_smoke tests/integration/dependency_smoke.cpp)
    target_link_libraries(acgv_dependency_smoke PRIVATE acgv::core acgv::ffmpeg acgv::opencv)
    acgv_project_options(acgv_dependency_smoke)
    if(BUILD_TESTING)
        add_test(NAME dependencies.api_smoke COMMAND acgv_dependency_smoke)
        set_tests_properties(dependencies.api_smoke PROPERTIES LABELS "smoke;dependencies" TIMEOUT 30)
    endif()
endif()

if(ACGV_BUILD_PROFILES)
    find_package(ZLIB REQUIRED)
    add_library(acgv_json_dependencies INTERFACE)
    add_library(acgv::json ALIAS acgv_json_dependencies)
    if(WIN32)
        find_package(nlohmann_json 3.12.0 EXACT CONFIG REQUIRED)
        target_link_libraries(acgv_json_dependencies INTERFACE nlohmann_json::nlohmann_json)
        target_include_directories(acgv_json_dependencies SYSTEM INTERFACE
            "$<TARGET_PROPERTY:nlohmann_json::nlohmann_json,INTERFACE_INCLUDE_DIRECTORIES>")
    else()
        set(ACGV_JSON_INCLUDE_DIR
            "${PROJECT_SOURCE_DIR}/artifacts/host-dependencies/nlohmann-json-3.12.0/include"
            CACHE PATH "Directory containing the verified upstream nlohmann/json 3.12.0 single header")
        set(ACGV_JSON_HEADER "${ACGV_JSON_INCLUDE_DIR}/nlohmann/json.hpp")
        if(NOT EXISTS "${ACGV_JSON_HEADER}")
            message(FATAL_ERROR
                "Pinned nlohmann/json 3.12.0 header is missing. Run "
                "scripts/prepare_profile_json_dependency.py or set ACGV_JSON_INCLUDE_DIR "
                "to the prepared include directory.")
        endif()
        foreach(ACGV_JSON_COMPONENT MAJOR MINOR PATCH)
            file(STRINGS "${ACGV_JSON_HEADER}" ACGV_JSON_VERSION_LINE
                REGEX "^#define NLOHMANN_JSON_VERSION_${ACGV_JSON_COMPONENT} [0-9]+")
            if(NOT ACGV_JSON_VERSION_LINE MATCHES
               "^#define NLOHMANN_JSON_VERSION_${ACGV_JSON_COMPONENT} ([0-9]+)")
                message(FATAL_ERROR "Unable to read the pinned nlohmann/json version macros.")
            endif()
            set(ACGV_JSON_VERSION_${ACGV_JSON_COMPONENT} "${CMAKE_MATCH_1}")
        endforeach()
        set(ACGV_JSON_VERSION
            "${ACGV_JSON_VERSION_MAJOR}.${ACGV_JSON_VERSION_MINOR}.${ACGV_JSON_VERSION_PATCH}")
        if(NOT ACGV_JSON_VERSION VERSION_EQUAL "3.12.0")
            message(FATAL_ERROR "nlohmann/json must be exactly 3.12.0; found ${ACGV_JSON_VERSION}.")
        endif()
        file(SHA256 "${ACGV_JSON_HEADER}" ACGV_JSON_HEADER_SHA256)
        if(NOT ACGV_JSON_HEADER_SHA256 STREQUAL
           "aaf127c04cb31c406e5b04a63f1ae89369fccde6d8fa7cdda1ed4f32dfc5de63")
            message(FATAL_ERROR "nlohmann/json 3.12.0 header differs from the pinned upstream SHA-256.")
        endif()
        target_include_directories(acgv_json_dependencies SYSTEM INTERFACE "${ACGV_JSON_INCLUDE_DIR}")
    endif()
endif()
