# Enabled explicitly by ACGV_BUILD_DEPENDENCY_SMOKE. Production media/vision
# modules will encapsulate these libraries when P1-T04/P2 are implemented.
find_package(OpenCV CONFIG REQUIRED COMPONENTS core imgproc imgcodecs)
add_library(acgv_media_dependencies INTERFACE)
target_include_directories(acgv_media_dependencies SYSTEM INTERFACE ${OpenCV_INCLUDE_DIRS})
target_link_libraries(acgv_media_dependencies INTERFACE ${OpenCV_LIBS})

if(WIN32)
    # Interface documented by the pinned vcpkg ffmpeg port's usage file.
    find_package(FFMPEG REQUIRED)
    target_include_directories(acgv_media_dependencies SYSTEM INTERFACE ${FFMPEG_INCLUDE_DIRS})
    target_link_directories(acgv_media_dependencies INTERFACE ${FFMPEG_LIBRARY_DIRS})
    target_link_libraries(acgv_media_dependencies INTERFACE ${FFMPEG_LIBRARIES})
else()
    # Supplemental developer check against explicitly installed host packages;
    # it does not validate the Windows/vcpkg lock or any product platform gate.
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(ACGV_FFMPEG REQUIRED IMPORTED_TARGET
        libavformat libavcodec libavutil libswscale libswresample)
    target_link_libraries(acgv_media_dependencies INTERFACE PkgConfig::ACGV_FFMPEG)
endif()

add_executable(acgv_dependency_smoke tests/integration/dependency_smoke.cpp)
target_link_libraries(acgv_dependency_smoke PRIVATE acgv::core acgv_media_dependencies)
acgv_project_options(acgv_dependency_smoke)
if(BUILD_TESTING)
    add_test(NAME dependencies.api_smoke COMMAND acgv_dependency_smoke)
    set_tests_properties(dependencies.api_smoke PROPERTIES LABELS "smoke;dependencies" TIMEOUT 30)
endif()
