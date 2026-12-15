cmake_minimum_required(VERSION 3.15)
project(keypoint_demo CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Default to Release: without it CMAKE_BUILD_TYPE is empty, CXX_FLAGS is just
# -std=gnu++17 (i.e. -O0), and the host-side post-processing runs several times
# slower than the same code at -O3. Override with -DCMAKE_BUILD_TYPE=Debug etc.
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
    message(STATUS "CMAKE_BUILD_TYPE not set, defaulting to Release")
endif()

# Dependency locations; override with -D<VAR>=<path>.
set(OpenCV_DIR "/root/c_envs/opencv/opencv5_install/lib/cmake/opencv5" CACHE PATH "")
set(ONNXRUNTIME_DIR "/root/c_envs/spacemit_ort/spacemit-ort.riscv64.2.0.8/" CACHE PATH "")

find_package(OpenCV 5 REQUIRED COMPONENTS core imgproc imgcodecs geometry)
find_package(yaml-cpp REQUIRED)

# The CMake package in the ORT release tarball points at paths the tarball
# does not contain, so define the imported target directly.
find_library(ONNXRUNTIME_LIB onnxruntime PATHS "${ONNXRUNTIME_DIR}/lib" NO_DEFAULT_PATH REQUIRED)
add_library(onnxruntime::onnxruntime SHARED IMPORTED)
set_target_properties(onnxruntime::onnxruntime PROPERTIES
    IMPORTED_LOCATION "${ONNXRUNTIME_LIB}"
    INTERFACE_INCLUDE_DIRECTORIES "${ONNXRUNTIME_DIR}/include")

# SpaceMIT EP (optional, RISC-V only)
find_library(SPACEMIT_EP_LIB spacemit_ep PATHS "${ONNXRUNTIME_DIR}/lib" NO_DEFAULT_PATH)
if(SPACEMIT_EP_LIB)
    message(STATUS "SpaceMIT EP: ${SPACEMIT_EP_LIB}")
    add_library(spacemit_ep SHARED IMPORTED)
    set_target_properties(spacemit_ep PROPERTIES
        IMPORTED_LOCATION "${SPACEMIT_EP_LIB}"
        INTERFACE_INCLUDE_DIRECTORIES "${ONNXRUNTIME_DIR}/include")
else()
    message(STATUS "SpaceMIT EP: not found (CPU EP only)")
endif()

# Library: extractors, matchers and pipeline helpers.
add_library(keypoint STATIC
    src/config.cpp
    src/ort_model.cpp
    src/pipeline.cpp
    src/visualization.cpp
    src/features/base.cpp
    src/features/superpoint.cpp
    src/features/aliked.cpp
    src/features/traqpoint.cpp
    src/matchers/lightglue.cpp
    src/matchers/mnn.cpp
    src/matchers/dual_softmax.cpp
    src/matchers/slim.cpp
)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    set_source_files_properties(src/features/traqpoint.cpp src/matchers/dual_softmax.cpp
        PROPERTIES COMPILE_OPTIONS "-ffp-contract=off")
endif()
target_include_directories(keypoint PUBLIC include)
target_link_libraries(keypoint PUBLIC ${OpenCV_LIBS} onnxruntime::onnxruntime yaml-cpp::yaml-cpp)
if(SPACEMIT_EP_LIB)
    target_link_libraries(keypoint PUBLIC spacemit_ep)
    target_compile_definitions(keypoint PRIVATE HAVE_SPACEMIT_EP=1)
endif()

# Usage example.
add_executable(demo test/main.cpp)
target_link_libraries(demo PRIVATE keypoint)

option(BUILD_TESTING "Build keypoint regression tests (requires downloaded models)" OFF)
include(CTest)
if(BUILD_TESTING)
    find_package(Threads REQUIRED)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_executable(regression test/regression.cpp)
    target_link_libraries(regression PRIVATE keypoint Threads::Threads)
    foreach(case channels buffer concurrency empty lightglue aliked_resize slim_outputs slim_budget)
        add_test(NAME ${case} COMMAND regression ${case} "${CMAKE_CURRENT_SOURCE_DIR}/..")
    endforeach()
    add_test(NAME downloads COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/test/test_downloads.py")
    add_test(NAME output_errors COMMAND ${Python3_EXECUTABLE}
        "${CMAKE_CURRENT_SOURCE_DIR}/test/test_output_errors.py" $<TARGET_FILE:demo>)
endif()
