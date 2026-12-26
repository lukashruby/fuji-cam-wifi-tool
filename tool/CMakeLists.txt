# linenoise-ng asks for CMake 2.6, which CMake 4 no longer accepts
set(CMAKE_POLICY_VERSION_MINIMUM 3.5)
add_subdirectory(linenoise-ng EXCLUDE_FROM_ALL)
unset(CMAKE_POLICY_VERSION_MINIMUM)

add_executable(fuji_cam_wifi_tool
  src/live.cpp
  src/main.cpp
  src/session.cpp
)
target_include_directories(fuji_cam_wifi_tool SYSTEM PRIVATE linenoise-ng/include)
target_link_libraries(fuji_cam_wifi_tool PRIVATE fuji_cam_wifi linenoise)
if(NOT MSVC)
  target_compile_options(fuji_cam_wifi_tool PRIVATE -Wall -Wextra)
endif()

if(WITH_OPENCV)
  find_package(OpenCV REQUIRED COMPONENTS core imgproc imgcodecs highgui)
  target_sources(fuji_cam_wifi_tool PRIVATE src/stream_cv.cpp)
  target_compile_definitions(fuji_cam_wifi_tool PRIVATE WITH_OPENCV)
  target_link_libraries(fuji_cam_wifi_tool PRIVATE ${OpenCV_LIBS})
endif()
