cmake_minimum_required(VERSION 3.16)
project(imu_stabilizer LANGUAGES CXX)

include(GNUInstallDirs)

# A default single-config build is used for playback on the target board.
if(NOT CMAKE_CONFIGURATION_TYPES AND NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# Prefer the board's OpenCV 5 package while honoring an explicit OpenCV_DIR.
find_package(OpenCV REQUIRED COMPONENTS core imgproc video
    HINTS /opt/opencv-spacemit/lib/cmake/opencv5 /opt/opencv-spacemit/lib/cmake/opencv4)
if(OpenCV_VERSION_MAJOR GREATER_EQUAL 5)
    find_package(OpenCV REQUIRED COMPONENTS features geometry)
elseif(OpenCV_VERSION_MAJOR LESS 4)
    message(FATAL_ERROR "EIS requires OpenCV 4 or later")
endif()
find_package(Eigen3 3.3 REQUIRED NO_MODULE)
find_package(nlohmann_json 3.2 REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(FFMPEG REQUIRED IMPORTED_TARGET libavcodec libavformat libavutil)

add_library(vqf STATIC third_party/vqf/vqf.cpp)
target_include_directories(vqf PUBLIC third_party/vqf)

add_library(stabilizer
    src/input/config.cpp
    src/input/imu_json.cpp
    src/input/frames_csv.cpp
    src/input/imu_csv.cpp
    src/synchronization/time_offset.cpp
    src/motion/quaternion.cpp
    src/motion/optical_correction.cpp
    src/lens/fisheye.cpp
    src/mapping/rolling_shutter.cpp
    src/mapping/adaptive_zoom.cpp
    src/mapping/gyroflow_map.cpp
    src/sampling/lanczos4.cpp
    src/pipeline/online_stabilizer.cpp
    src/pipeline/gyroflow_smoothing.cpp
    src/pipeline/timing.cpp
)
target_include_directories(stabilizer PUBLIC include ${OpenCV_INCLUDE_DIRS})
target_link_libraries(stabilizer PUBLIC Eigen3::Eigen nlohmann_json::nlohmann_json ${OpenCV_LIBS} vqf)
# Fused multiply-add changes the sampler's rounding relative to Rust's f32 operations.
target_compile_options(stabilizer PRIVATE -Wall -Wextra -Wpedantic -ffp-contract=off)

# CPU access to decoder frames is shared by optical correction and preview fallback.
add_library(video_frames STATIC src/video/optical_frame.cpp src/video/drm_layout.cpp)
target_link_libraries(video_frames PUBLIC stabilizer PkgConfig::FFMPEG)
target_compile_options(video_frames PRIVATE -Wall -Wextra -Wpedantic)

add_executable(imu_stabilizer test/main.cpp src/video/video.cpp src/video/encoding.cpp)
target_link_libraries(imu_stabilizer PRIVATE video_frames)
target_compile_options(imu_stabilizer PRIVATE -Wall -Wextra -Wpedantic)
# The board OpenCV libraries live outside the system loader search path.
set_property(TARGET imu_stabilizer PROPERTY INSTALL_RPATH_USE_LINK_PATH ON)

# OpenGL ES is the default preview backend. Disable it explicitly for headless builds.
option(EIS_OPENGL_DISPLAY "Build the OpenGL ES display backend" ON)
option(EIS_VULKAN_DISPLAY "Build the optional Vulkan display backend" OFF)
message(STATUS "OpenGL ES display backend (EIS_OPENGL_DISPLAY): ${EIS_OPENGL_DISPLAY}")
message(STATUS "Vulkan display backend (EIS_VULKAN_DISPLAY): ${EIS_VULKAN_DISPLAY}")
if(EIS_OPENGL_DISPLAY OR EIS_VULKAN_DISPLAY)
    pkg_check_modules(SDL2 REQUIRED IMPORTED_TARGET sdl2)
    target_sources(imu_stabilizer PRIVATE src/video/display.cpp)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        target_sources(video_frames PRIVATE src/video/mapped_drm_frame.cpp)
        target_compile_definitions(video_frames PUBLIC EIS_DRM_MAPPING=1)
    endif()
    target_link_libraries(imu_stabilizer PRIVATE PkgConfig::SDL2)
endif()

if(EIS_OPENGL_DISPLAY)
    pkg_check_modules(GLES REQUIRED IMPORTED_TARGET egl glesv2)
    target_sources(imu_stabilizer PRIVATE src/video/opengl_display.cpp)
    target_compile_definitions(imu_stabilizer PRIVATE EIS_OPENGL_DISPLAY=1)
    target_link_libraries(imu_stabilizer PRIVATE PkgConfig::GLES)
endif()

if(EIS_VULKAN_DISPLAY)
    find_package(Vulkan REQUIRED)
    find_program(GLSLANG_VALIDATOR glslangValidator)
    if(NOT GLSLANG_VALIDATOR)
        message(FATAL_ERROR "Install glslang-tools or configure with -DEIS_VULKAN_DISPLAY=OFF")
    endif()
    target_sources(imu_stabilizer PRIVATE src/video/vulkan_display.cpp)
    foreach(variant IN ITEMS remap texture_remap atlas_remap
            direct_remap direct_texture_remap direct_atlas_remap)
        set(defines)
        if(variant MATCHES "^direct_")
            list(APPEND defines -DDIRECT_OUTPUT=1)
        endif()
        if(variant MATCHES "atlas")
            list(APPEND defines -DDMA_ATLAS=1)
        endif()
        if(variant MATCHES "texture_remap$")
            list(APPEND defines -DTEXTURE_NV12=1)
        endif()
        set(header "${CMAKE_CURRENT_BINARY_DIR}/${variant}_spv.hpp")
        add_custom_command(OUTPUT "${header}"
            COMMAND "${GLSLANG_VALIDATOR}" -V ${defines} --vn ${variant}_spv -o "${header}"
                    "${CMAKE_CURRENT_SOURCE_DIR}/src/video/remap.comp"
            DEPENDS src/video/remap.comp VERBATIM)
        target_sources(imu_stabilizer PRIVATE "${header}")
    endforeach()
    target_include_directories(imu_stabilizer PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
    target_compile_definitions(imu_stabilizer PRIVATE EIS_VULKAN_DISPLAY=1)
    target_link_libraries(imu_stabilizer PRIVATE Vulkan::Vulkan)
endif()

if(NOT EIS_OPENGL_DISPLAY AND NOT EIS_VULKAN_DISPLAY)
    message(STATUS "Display backends are disabled; only video output is available")
endif()

include(CTest)
if(BUILD_TESTING)
    add_executable(drm_layout_test test/drm_layout_test.cpp src/video/drm_layout.cpp)
    target_include_directories(drm_layout_test PRIVATE include)
    target_link_libraries(drm_layout_test PRIVATE PkgConfig::FFMPEG)
    add_test(NAME drm_layout COMMAND drm_layout_test)

    add_executable(adaptive_zoom_test test/adaptive_zoom_test.cpp)
    target_link_libraries(adaptive_zoom_test PRIVATE stabilizer)
    add_test(NAME adaptive_zoom COMMAND adaptive_zoom_test "${CMAKE_CURRENT_SOURCE_DIR}/config/gopro6_online.json")

    add_executable(optical_correction_test test/optical_correction_test.cpp)
    target_link_libraries(optical_correction_test PRIVATE video_frames)
    add_test(NAME optical_correction COMMAND optical_correction_test)

    add_executable(online_test test/online_test.cpp)
    target_link_libraries(online_test PRIVATE stabilizer)
    add_test(NAME online_lookahead COMMAND online_test "${CMAKE_CURRENT_BINARY_DIR}/online_test.json")

    add_executable(gyroflow_smoothing_test test/gyroflow_smoothing_test.cpp)
    target_link_libraries(gyroflow_smoothing_test PRIVATE stabilizer)
    add_test(NAME gyroflow_smoothing COMMAND gyroflow_smoothing_test)

    add_executable(run_config_test test/run_config_test.cpp)
    target_link_libraries(run_config_test PRIVATE stabilizer)
    add_test(NAME run_config COMMAND run_config_test "${CMAKE_CURRENT_SOURCE_DIR}/config/gopro6_online.json"
        "${CMAKE_CURRENT_BINARY_DIR}/run_config_test.json")

    add_executable(sampling_test test/sampling_test.cpp)
    target_link_libraries(sampling_test PRIVATE stabilizer)
    add_test(NAME sampling_lanczos4 COMMAND sampling_test)

    add_executable(csv_input_test test/csv_input_test.cpp)
    target_link_libraries(csv_input_test PRIVATE stabilizer)
    add_test(NAME csv_input COMMAND csv_input_test "${CMAKE_CURRENT_BINARY_DIR}/csv_input_test_data")

    add_executable(edu_config_test test/edu_config_test.cpp)
    target_link_libraries(edu_config_test PRIVATE stabilizer)
    add_test(NAME edu_config COMMAND edu_config_test "${CMAKE_CURRENT_SOURCE_DIR}/config/edu_online.json"
        "${CMAKE_CURRENT_BINARY_DIR}/edu_config_test.json")
endif()

install(TARGETS imu_stabilizer RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES config/gopro6_online.json
    DESTINATION ${CMAKE_INSTALL_DATADIR}/eis/config)
install(FILES data/gopro6_imu_reference.json
    DESTINATION ${CMAKE_INSTALL_DATADIR}/eis/data)
install(PROGRAMS data/download.sh
    DESTINATION ${CMAKE_INSTALL_DATADIR}/eis/data)
install(FILES README.md LICENSE
    DESTINATION ${CMAKE_INSTALL_DOCDIR})
install(DIRECTORY docs/
    DESTINATION ${CMAKE_INSTALL_DOCDIR}/docs)
install(FILES third_party/vqf/LICENSE
    DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/eis-vqf)
