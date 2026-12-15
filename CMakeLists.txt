cmake_minimum_required(VERSION 3.24)

# CMP0091 must be NEW before project() enables the MSVC ABI.
cmake_policy(SET CMP0091 NEW)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
project(auto_cut_game_video VERSION 0.1.0 LANGUAGES CXX)

option(ACGV_PORTABLE_DEV "Build only the developer subset on a non-Windows host" OFF)
option(ACGV_WARNINGS_AS_ERRORS "Treat project compiler warnings as errors" ON)
option(ACGV_BUILD_DEPENDENCY_SMOKE "Compile and run the FFmpeg/OpenCV C API smoke" OFF)
option(ACGV_BUILD_MEDIA "Build the local read-only FFmpeg media module" OFF)
option(ACGV_BUILD_PROFILES "Build bounded profile JSON, verified assets, and immutable snapshots" OFF)
option(ACGV_BUILD_BOOTSTRAP "Build the diagnostic bootstrap (not the finished GUI)" ON)
option(ACGV_BUILD_BENCHMARK "Build the production-module probe-decode benchmark" OFF)

if(ACGV_BUILD_BENCHMARK AND NOT ACGV_BUILD_MEDIA)
    message(FATAL_ERROR "ACGV_BUILD_BENCHMARK requires ACGV_BUILD_MEDIA=ON.")
endif()
if(ACGV_BUILD_PROFILES AND NOT ACGV_BUILD_MEDIA)
    message(FATAL_ERROR "ACGV_BUILD_PROFILES requires ACGV_BUILD_MEDIA=ON.")
endif()

if(NOT WIN32 AND NOT ACGV_PORTABLE_DEV)
    message(FATAL_ERROR
        "The product target is native Windows 11. For supplemental development "
        "only, explicitly select a portable-dev preset or ACGV_PORTABLE_DEV=ON.")
endif()
if(WIN32)
    if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
        message(FATAL_ERROR "The current native Windows build candidate requires MSVC.")
    endif()
    if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8 OR
       (DEFINED CMAKE_CXX_COMPILER_ARCHITECTURE_ID AND
        NOT CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "x64"))
        message(FATAL_ERROR "The current Windows build candidate requires native x64.")
    endif()
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
include(CTest)
find_package(Threads REQUIRED)
include(cmake/ProjectOptions.cmake)

add_library(acgv_core STATIC src/core/time.cpp src/core/model.cpp)
add_library(acgv::core ALIAS acgv_core)
target_include_directories(acgv_core PUBLIC "$<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>")
target_compile_features(acgv_core PUBLIC cxx_std_20)
target_link_libraries(acgv_core PUBLIC Threads::Threads)
acgv_project_options(acgv_core)

if(ACGV_BUILD_BOOTSTRAP)
    add_executable(acgv_bootstrap src/app/main.cpp)
    target_link_libraries(acgv_bootstrap PRIVATE acgv::core)
    target_compile_definitions(acgv_bootstrap PRIVATE ACGV_PROJECT_VERSION="${PROJECT_VERSION}")
    acgv_project_options(acgv_bootstrap)
    if(ACGV_PORTABLE_DEV AND NOT WIN32)
        target_compile_definitions(acgv_bootstrap PRIVATE ACGV_PORTABLE_DEV=1)
    endif()
endif()

if(BUILD_TESTING)
    add_executable(acgv_core_tests tests/core/core_tests.cpp)
    target_link_libraries(acgv_core_tests PRIVATE acgv::core)
    acgv_project_options(acgv_core_tests)
    add_test(NAME core.contracts COMMAND acgv_core_tests)
    set_tests_properties(core.contracts PROPERTIES LABELS "unit;core" TIMEOUT 30)
    add_executable(acgv_time_difference_tests tests/core/time_difference_tests.cpp)
    target_link_libraries(acgv_time_difference_tests PRIVATE acgv::core)
    acgv_project_options(acgv_time_difference_tests)
    add_test(NAME core.time_difference COMMAND acgv_time_difference_tests)
    set_tests_properties(core.time_difference PROPERTIES LABELS "unit;core" TIMEOUT 30)
    if(TARGET acgv_bootstrap)
        add_test(NAME bootstrap.self_check COMMAND acgv_bootstrap --self-check)
        set_tests_properties(bootstrap.self_check PROPERTIES LABELS "smoke;bootstrap" TIMEOUT 10)
    endif()
endif()

if(ACGV_BUILD_DEPENDENCY_SMOKE OR ACGV_BUILD_MEDIA OR ACGV_BUILD_PROFILES)
    include(cmake/Dependencies.cmake)
endif()

if(ACGV_BUILD_MEDIA)
    add_library(acgv_media STATIC
        src/media/container_bounds.cpp src/media/input.cpp src/media/metadata.cpp
        src/media/probe.cpp src/media/reader.cpp src/media/timeline.cpp src/media/indexed_reader.cpp
        src/media/frame_locator.cpp src/media/start_evidence.cpp src/media/matroska_timing.cpp
        src/media/timeline_evidence.cpp)
    add_library(acgv::media ALIAS acgv_media)
    target_link_libraries(acgv_media PUBLIC acgv::core PRIVATE acgv::ffmpeg)
    acgv_project_options(acgv_media)
    if(BUILD_TESTING)
        add_library(acgv_media_fixtures STATIC tests/media/fixture.cpp)
        target_link_libraries(acgv_media_fixtures PRIVATE acgv::ffmpeg)
        acgv_project_options(acgv_media_fixtures)

        add_executable(acgv_media_probe_tests tests/media/probe_tests.cpp)
        target_link_libraries(acgv_media_probe_tests PRIVATE acgv::media acgv_media_fixtures)
        acgv_project_options(acgv_media_probe_tests)
        add_test(NAME media.probe COMMAND acgv_media_probe_tests)
        set_tests_properties(media.probe PROPERTIES LABELS "integration;media" TIMEOUT 30)

        add_executable(acgv_media_fingerprint_tests tests/media/source_fingerprint_tests.cpp)
        target_link_libraries(acgv_media_fingerprint_tests PRIVATE acgv::media acgv_media_fixtures acgv::ffmpeg)
        acgv_project_options(acgv_media_fingerprint_tests)
        add_test(NAME media.source_fingerprint COMMAND acgv_media_fingerprint_tests)
        set_tests_properties(media.source_fingerprint PROPERTIES LABELS "integration;media" TIMEOUT 30)

        add_executable(acgv_media_decode_tests tests/media/decode_tests.cpp)
        target_link_libraries(acgv_media_decode_tests PRIVATE acgv::media acgv_media_fixtures acgv::ffmpeg)
        acgv_project_options(acgv_media_decode_tests)
        add_test(NAME media.decode COMMAND acgv_media_decode_tests)
        set_tests_properties(media.decode PROPERTIES LABELS "integration;media" TIMEOUT 30)

        add_executable(acgv_media_metadata_tests
            tests/media/metadata_fixture.cpp tests/media/metadata_tests.cpp)
        target_link_libraries(acgv_media_metadata_tests PRIVATE
            acgv::media acgv_media_fixtures acgv::ffmpeg)
        acgv_project_options(acgv_media_metadata_tests)
        add_test(NAME media.metadata COMMAND acgv_media_metadata_tests)
        set_tests_properties(media.metadata PROPERTIES LABELS "integration;media" TIMEOUT 30)

        add_executable(acgv_media_robustness_tests tests/media/robustness_tests.cpp)
        target_link_libraries(acgv_media_robustness_tests PRIVATE
            acgv::media acgv_media_fixtures acgv::ffmpeg)
        acgv_project_options(acgv_media_robustness_tests)
        add_test(NAME media.robustness COMMAND acgv_media_robustness_tests)
        set_tests_properties(media.robustness PROPERTIES LABELS "integration;media" TIMEOUT 30)

        add_executable(acgv_media_container_bounds_tests tests/media/container_bounds_tests.cpp)
        target_include_directories(acgv_media_container_bounds_tests PRIVATE src/media)
        target_link_libraries(acgv_media_container_bounds_tests PRIVATE acgv::media)
        acgv_project_options(acgv_media_container_bounds_tests)
        add_test(NAME media.container_bounds COMMAND acgv_media_container_bounds_tests)
        set_tests_properties(media.container_bounds PROPERTIES LABELS "unit;media" TIMEOUT 30)

        add_executable(acgv_media_timeline_tests
            tests/media/timeline_tests.cpp tests/media/metadata_fixture.cpp)
        target_link_libraries(acgv_media_timeline_tests PRIVATE acgv::media acgv_media_fixtures acgv::ffmpeg)
        acgv_project_options(acgv_media_timeline_tests)
        add_test(NAME media.timeline COMMAND acgv_media_timeline_tests)
        set_tests_properties(media.timeline PROPERTIES LABELS "unit;integration;media" TIMEOUT 30)

        add_executable(acgv_media_indexed_reader_tests
            tests/media/indexed_reader_tests.cpp tests/media/timeline_fixture.cpp
            tests/media/metadata_fixture.cpp)
        target_link_libraries(acgv_media_indexed_reader_tests PRIVATE acgv::media acgv_media_fixtures acgv::ffmpeg)
        acgv_project_options(acgv_media_indexed_reader_tests)
        add_test(NAME media.indexed_reader COMMAND acgv_media_indexed_reader_tests)
        set_tests_properties(media.indexed_reader PROPERTIES LABELS "integration;media" TIMEOUT 30)

        add_executable(acgv_media_frame_locator_tests tests/media/frame_locator_tests.cpp)
        target_link_libraries(acgv_media_frame_locator_tests PRIVATE acgv::media)
        acgv_project_options(acgv_media_frame_locator_tests)
        add_test(NAME media.frame_locator COMMAND acgv_media_frame_locator_tests)
        set_tests_properties(media.frame_locator PROPERTIES LABELS "unit;media" TIMEOUT 30)

        add_executable(acgv_media_locate_tests tests/media/locate_tests.cpp
            tests/media/timeline_fixture.cpp tests/media/adversarial_timeline_fixture.cpp)
        target_link_libraries(acgv_media_locate_tests PRIVATE acgv::media acgv_media_fixtures acgv::ffmpeg)
        acgv_project_options(acgv_media_locate_tests)
        add_test(NAME media.locate COMMAND acgv_media_locate_tests)
        set_tests_properties(media.locate PROPERTIES LABELS "integration;media" TIMEOUT 30)

        add_executable(acgv_media_start_evidence_tests tests/media/start_evidence_tests.cpp
            tests/media/start_evidence_fixture.cpp tests/media/metadata_fixture.cpp)
        target_link_libraries(acgv_media_start_evidence_tests PRIVATE acgv::media acgv_media_fixtures acgv::ffmpeg)
        acgv_project_options(acgv_media_start_evidence_tests)
        add_test(NAME media.start_evidence COMMAND acgv_media_start_evidence_tests)
        set_tests_properties(media.start_evidence PROPERTIES LABELS "integration;media" TIMEOUT 30)

        add_executable(acgv_media_origin_adoption_tests tests/media/origin_adoption_tests.cpp
            tests/media/metadata_fixture.cpp tests/media/start_evidence_fixture.cpp
            tests/media/adversarial_timeline_fixture.cpp tests/media/timeline_fixture.cpp)
        target_link_libraries(acgv_media_origin_adoption_tests PRIVATE acgv::media acgv_media_fixtures acgv::ffmpeg)
        acgv_project_options(acgv_media_origin_adoption_tests)
        add_test(NAME media.origin_adoption COMMAND acgv_media_origin_adoption_tests)
        set_tests_properties(media.origin_adoption PROPERTIES LABELS "integration;media" TIMEOUT 30)

        add_executable(acgv_media_timing_policy_tests tests/media/timing_policy_tests.cpp
            tests/media/timing_policy_fixture.cpp)
        target_include_directories(acgv_media_timing_policy_tests PRIVATE src/media)
        target_link_libraries(acgv_media_timing_policy_tests PRIVATE acgv::media acgv::ffmpeg)
        acgv_project_options(acgv_media_timing_policy_tests)
        add_test(NAME media.timing_policy COMMAND acgv_media_timing_policy_tests)
        set_tests_properties(media.timing_policy PROPERTIES LABELS "integration;media" TIMEOUT 30)

        add_executable(acgv_media_end_boundary_tests tests/media/end_boundary_tests.cpp
            tests/media/end_boundary_fixture.cpp tests/media/metadata_fixture.cpp)
        target_include_directories(acgv_media_end_boundary_tests PRIVATE src/media)
        target_link_libraries(acgv_media_end_boundary_tests PRIVATE acgv::media acgv_media_fixtures acgv::ffmpeg)
        acgv_project_options(acgv_media_end_boundary_tests)
        add_test(NAME media.end_boundary COMMAND acgv_media_end_boundary_tests)
        set_tests_properties(media.end_boundary PROPERTIES LABELS "integration;media" TIMEOUT 30)

        add_executable(acgv_media_timeline_evidence_tests tests/media/timeline_evidence_tests.cpp
            tests/media/timeline_audit_fixture.cpp tests/media/end_boundary_fixture.cpp
            tests/media/start_evidence_fixture.cpp tests/media/metadata_fixture.cpp
            tests/media/adversarial_timeline_fixture.cpp tests/media/timing_policy_fixture.cpp)
        target_link_libraries(acgv_media_timeline_evidence_tests PRIVATE acgv::media acgv_media_fixtures acgv::ffmpeg)
        acgv_project_options(acgv_media_timeline_evidence_tests)
        add_test(NAME media.timeline_evidence COMMAND acgv_media_timeline_evidence_tests)
        set_tests_properties(media.timeline_evidence PROPERTIES LABELS "integration;media" TIMEOUT 60)
    endif()
    set(ACGV_MEDIA_SCOPE "local-read-only-probe-sequential-cpu-decode-and-indexed-replay")
else()
    set(ACGV_MEDIA_SCOPE "disabled")
endif()

if(ACGV_BUILD_PROFILES)
    add_library(acgv_profile STATIC
        src/profile/json_document.cpp src/profile/template_asset.cpp
        src/profile/profile.cpp src/profile/snapshot.cpp)
    add_library(acgv::profile ALIAS acgv_profile)
    target_link_libraries(acgv_profile PUBLIC acgv::core acgv::json PRIVATE acgv::ffmpeg acgv::opencv ZLIB::ZLIB)
    acgv_project_options(acgv_profile)
    if(BUILD_TESTING)
        add_executable(acgv_profile_json_document_tests tests/profile/json_document_tests.cpp)
        target_link_libraries(acgv_profile_json_document_tests PRIVATE acgv::profile acgv::core)
        acgv_project_options(acgv_profile_json_document_tests)
        add_test(NAME profile.json_document COMMAND acgv_profile_json_document_tests)
        set_tests_properties(profile.json_document PROPERTIES LABELS "unit;profile" TIMEOUT 30)

        add_executable(acgv_profile_template_asset_tests tests/profile/template_asset_tests.cpp)
        target_link_libraries(acgv_profile_template_asset_tests PRIVATE
            acgv::profile acgv::core acgv::ffmpeg acgv::opencv ZLIB::ZLIB)
        acgv_project_options(acgv_profile_template_asset_tests)
        add_test(NAME profile.template_asset COMMAND acgv_profile_template_asset_tests)
        set_tests_properties(profile.template_asset PROPERTIES LABELS "unit;integration;profile" TIMEOUT 30)

        add_executable(acgv_profile_tests tests/profile/profile_tests.cpp)
        target_link_libraries(acgv_profile_tests PRIVATE acgv::profile acgv::core acgv::ffmpeg acgv::opencv)
        acgv_project_options(acgv_profile_tests)
        add_test(NAME profile.contracts COMMAND acgv_profile_tests)
        set_tests_properties(profile.contracts PROPERTIES LABELS "unit;integration;profile" TIMEOUT 30)
    endif()
endif()


# CPU vision operates on immutable, geometry-checked frame and asset inputs.
if(ACGV_BUILD_PROFILES)
    add_library(acgv_vision STATIC
        src/vision/geometry.cpp src/vision/sampling.cpp src/vision/matcher.cpp src/vision/frame_matcher.cpp)
    add_library(acgv::vision ALIAS acgv_vision)
    target_link_libraries(acgv_vision PUBLIC acgv::profile acgv::media PRIVATE acgv::opencv)
    acgv_project_options(acgv_vision)
    if(BUILD_TESTING)
        add_executable(acgv_vision_geometry_tests tests/vision/geometry_tests.cpp)
        target_link_libraries(acgv_vision_geometry_tests PRIVATE
            acgv::vision acgv::ffmpeg acgv::opencv)
        acgv_project_options(acgv_vision_geometry_tests)
        add_test(NAME vision.geometry COMMAND acgv_vision_geometry_tests)
        set_tests_properties(vision.geometry PROPERTIES LABELS "unit;vision;profile" TIMEOUT 30)

        add_executable(acgv_vision_sampling_tests tests/vision/sampling_tests.cpp)
        target_link_libraries(acgv_vision_sampling_tests PRIVATE
            acgv::vision acgv_media_fixtures acgv::ffmpeg acgv::opencv)
        acgv_project_options(acgv_vision_sampling_tests)
        add_test(NAME vision.sampling COMMAND acgv_vision_sampling_tests)
        set_tests_properties(vision.sampling PROPERTIES LABELS "integration;vision;profile;media" TIMEOUT 30)

        add_executable(acgv_vision_matcher_tests tests/vision/matcher_tests.cpp)
        target_link_libraries(acgv_vision_matcher_tests PRIVATE acgv::vision acgv::ffmpeg acgv::opencv)
        acgv_project_options(acgv_vision_matcher_tests)
        add_test(NAME vision.matcher COMMAND acgv_vision_matcher_tests)
        set_tests_properties(vision.matcher PROPERTIES LABELS "unit;integration;vision;profile" TIMEOUT 30)

        add_executable(acgv_vision_trial_tests tests/vision/trial_tests.cpp)
        target_link_libraries(acgv_vision_trial_tests PRIVATE
            acgv::vision acgv_media_fixtures acgv::ffmpeg acgv::opencv)
        acgv_project_options(acgv_vision_trial_tests)
        add_test(NAME vision.trial COMMAND acgv_vision_trial_tests)
        set_tests_properties(vision.trial PROPERTIES LABELS "integration;vision;profile;media" TIMEOUT 30)
    endif()
endif()

if(ACGV_BUILD_BENCHMARK)
    include(cmake/BenchmarkBuildInfo.cmake)
    add_library(acgv_diagnostics STATIC src/diagnostics/process_metrics.cpp)
    add_library(acgv::diagnostics ALIAS acgv_diagnostics)
    target_link_libraries(acgv_diagnostics PUBLIC acgv::core)
    if(WIN32)
        target_link_libraries(acgv_diagnostics PRIVATE Psapi Advapi32)
        target_compile_definitions(acgv_diagnostics PRIVATE _WIN32_WINNT=0x0A00)
    endif()
    acgv_project_options(acgv_diagnostics)
    add_library(acgv_benchmark STATIC src/benchmark/probe_decode.cpp)
    add_library(acgv::benchmark ALIAS acgv_benchmark)
    target_include_directories(acgv_benchmark PRIVATE "${CMAKE_BINARY_DIR}/generated")
    target_link_libraries(acgv_benchmark PUBLIC acgv::media PRIVATE acgv::diagnostics acgv::ffmpeg)
    target_compile_definitions(acgv_benchmark PRIVATE ACGV_BENCH_CONFIGURATION="$<CONFIG>")
    acgv_project_options(acgv_benchmark)
    add_executable(acgv_bench src/benchmark/main.cpp)
    target_link_libraries(acgv_bench PRIVATE acgv::benchmark)
    acgv_project_options(acgv_bench)
    if(BUILD_TESTING)
        add_executable(acgv_process_metrics_tests tests/diagnostics/process_metrics_tests.cpp)
        target_link_libraries(acgv_process_metrics_tests PRIVATE acgv::diagnostics)
        acgv_project_options(acgv_process_metrics_tests)
        add_test(NAME diagnostics.process_metrics COMMAND acgv_process_metrics_tests)
        set_tests_properties(diagnostics.process_metrics PROPERTIES LABELS "unit;diagnostics" TIMEOUT 30)
        add_executable(acgv_benchmark_tests tests/benchmark/benchmark_tests.cpp)
        target_include_directories(acgv_benchmark_tests PRIVATE tests/media)
        target_link_libraries(acgv_benchmark_tests PRIVATE acgv::benchmark acgv_media_fixtures acgv::ffmpeg)
        acgv_project_options(acgv_benchmark_tests)
        add_test(NAME benchmark.probe_decode COMMAND acgv_benchmark_tests)
        set_tests_properties(benchmark.probe_decode PROPERTIES LABELS "integration;benchmark" TIMEOUT 60)
        add_executable(acgv_bench_fixture tests/tools/benchmark_fixture_generator.cpp)
        target_include_directories(acgv_bench_fixture PRIVATE tests/media)
        target_link_libraries(acgv_bench_fixture PRIVATE acgv_media_fixtures acgv::ffmpeg)
        acgv_project_options(acgv_bench_fixture)
    endif()
endif()

if(MSVC)
    set(ACGV_RUNTIME_DESCRIPTION "${CMAKE_MSVC_RUNTIME_LIBRARY}")
else()
    set(ACGV_RUNTIME_DESCRIPTION "N/A (non-MSVC developer build)")
endif()

file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/build-manifest-$<CONFIG>.txt" CONTENT
"project=auto-cut-game-video\nproject_version=${PROJECT_VERSION}\nconfiguration=$<CONFIG>\nhost_system=${CMAKE_HOST_SYSTEM_NAME}\ntarget_system=${CMAKE_SYSTEM_NAME}\ntarget_processor=${CMAKE_SYSTEM_PROCESSOR}\ncompiler=${CMAKE_CXX_COMPILER_ID}\ncompiler_version=${CMAKE_CXX_COMPILER_VERSION}\ncmake_version=${CMAKE_VERSION}\ncxx_standard=20\ncxx_extensions=OFF\npointer_bytes=${CMAKE_SIZEOF_VOID_P}\nportable_dev=${ACGV_PORTABLE_DEV}\nmsvc_runtime=${ACGV_RUNTIME_DESCRIPTION}\ndependency_smoke=${ACGV_BUILD_DEPENDENCY_SMOKE}\nvcpkg_manifest_mode=${VCPKG_MANIFEST_MODE}\nmedia_scope=${ACGV_MEDIA_SCOPE}\nprofiles=${ACGV_BUILD_PROFILES}\ngui=not-implemented\nwindows11_runtime_acceptance=not-established-by-build\n")
message(STATUS "Building core; media scope: ${ACGV_MEDIA_SCOPE}; profiles: ${ACGV_BUILD_PROFILES}; full workflow and GUI pending.")
message(STATUS "Build success does not establish Windows 11 runtime or release acceptance.")
