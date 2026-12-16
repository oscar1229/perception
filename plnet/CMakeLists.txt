cmake_minimum_required(VERSION 3.18)
project(plnet_cpp_demo VERSION 1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# The host-side steps (NMS, matching, LOI sampling) are plain C++ loops, so an
# unoptimized build is several times slower.
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

set(ONNXRUNTIME_ROOT "/usr"
    CACHE PATH "onnxruntime package (include/ and lib/)")

# geometry provides findFundamentalMat in OpenCV 5 (calib3d in OpenCV 4).
find_package(OpenCV 5 REQUIRED COMPONENTS core imgproc imgcodecs geometry)
# The onnxruntimeConfig.cmake shipped in the tarball points at include/onnxruntime,
# which the tarball does not have, so link by path instead.
find_library(ONNXRUNTIME_LIB onnxruntime PATHS "${ONNXRUNTIME_ROOT}/lib" NO_DEFAULT_PATH REQUIRED)
# SpaceMIT EP (provider: spacemit) ships in the same package; without it only
# the CPU execution provider is built.
find_library(SPACEMIT_EP_LIB spacemit_ep PATHS "${ONNXRUNTIME_ROOT}/lib" NO_DEFAULT_PATH)
if(SPACEMIT_EP_LIB)
  message(STATUS "SpaceMIT EP: ${SPACEMIT_EP_LIB}")
else()
  message(STATUS "SpaceMIT EP: not found under ${ONNXRUNTIME_ROOT}/lib, CPU EP only")
endif()

add_library(plnet STATIC
  src/plnet.cpp
  src/line_matcher.cpp
)
target_include_directories(plnet PUBLIC include "${ONNXRUNTIME_ROOT}/include")
target_link_libraries(plnet PUBLIC ${ONNXRUNTIME_LIB} ${OpenCV_LIBS})
if(SPACEMIT_EP_LIB)
  target_link_libraries(plnet PUBLIC ${SPACEMIT_EP_LIB})
  target_compile_definitions(plnet PUBLIC HAVE_SPACEMIT_EP=1)
endif()
target_compile_options(plnet PRIVATE -Wall -Wextra)

# Demo: single-image detection or two-image matching, driven by cpp/config.yaml
add_executable(plnet_demo test/main.cpp test/options.cpp test/draw.cpp)
target_link_libraries(plnet_demo PRIVATE plnet)
target_compile_options(plnet_demo PRIVATE -Wall -Wextra)
target_compile_definitions(plnet_demo PRIVATE PLNET_CPP_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
# Find libonnxruntime / libopencv at run time without LD_LIBRARY_PATH.
set_target_properties(plnet_demo PROPERTIES
  BUILD_RPATH "${ONNXRUNTIME_ROOT}/lib;${OpenCV_INSTALL_PATH}/lib")
