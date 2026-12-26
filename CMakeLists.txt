cmake_minimum_required(VERSION 3.25)
project(fuji_cam_wifi_tool LANGUAGES C CXX)

set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
endif()

option(WITH_OPENCV "Build with OpenCV" OFF)

add_subdirectory(lib)
add_subdirectory(tool)

include(CTest)
if(BUILD_TESTING)
  add_subdirectory(tests)
endif()
