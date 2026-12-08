# Keep the media and vision dependency boundaries separate: the media module
# consumes FFmpeg only, while the combined API smoke also exercises OpenCV.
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

if(ACGV_BUILD_DEPENDENCY_SMOKE)
    find_package(OpenCV CONFIG REQUIRED COMPONENTS core imgproc imgcodecs)
    add_library(acgv_opencv_dependencies INTERFACE)
    add_library(acgv::opencv ALIAS acgv_opencv_dependencies)
    target_include_directories(acgv_opencv_dependencies SYSTEM INTERFACE ${OpenCV_INCLUDE_DIRS})
    target_link_libraries(acgv_opencv_dependencies INTERFACE ${OpenCV_LIBS})

    add_executable(acgv_dependency_smoke tests/integration/dependency_smoke.cpp)
    target_link_libraries(acgv_dependency_smoke PRIVATE acgv::core acgv::ffmpeg acgv::opencv)
    acgv_project_options(acgv_dependency_smoke)
    if(BUILD_TESTING)
        add_test(NAME dependencies.api_smoke COMMAND acgv_dependency_smoke)
        set_tests_properties(dependencies.api_smoke PROPERTIES LABELS "smoke;dependencies" TIMEOUT 30)
    endif()
endif()
