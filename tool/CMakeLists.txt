# linenoise-ng asks for CMake 2.6, which CMake 4 no longer accepts
set(CMAKE_POLICY_VERSION_MINIMUM 3.5)
add_subdirectory(linenoise-ng EXCLUDE_FROM_ALL)
unset(CMAKE_POLICY_VERSION_MINIMUM)

add_executable(fuji_cam_wifi_tool
  src/commands.cpp
  src/engine.cpp
  src/live.cpp
  src/main.cpp
)
target_include_directories(fuji_cam_wifi_tool SYSTEM PRIVATE linenoise-ng/include)
target_link_libraries(fuji_cam_wifi_tool PRIVATE fuji_cam_wifi linenoise)
if(NOT MSVC)
  target_compile_options(fuji_cam_wifi_tool PRIVATE -Wall -Wextra)
endif()

# The web interface needs POSIX sockets.
if(NOT WIN32)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS web/index.html)
  file(READ web/index.html WEB_PAGE)
  configure_file(src/web_page.cpp.in web_page.cpp @ONLY)
  target_sources(fuji_cam_wifi_tool PRIVATE
    src/http_server.cpp
    src/web_ui.cpp
    ${CMAKE_CURRENT_BINARY_DIR}/web_page.cpp
  )
endif()

if(WITH_OPENCV)
  find_package(OpenCV REQUIRED COMPONENTS core imgproc imgcodecs highgui)
  target_sources(fuji_cam_wifi_tool PRIVATE src/stream_cv.cpp)
  target_compile_definitions(fuji_cam_wifi_tool PRIVATE WITH_OPENCV)
  target_link_libraries(fuji_cam_wifi_tool PRIVATE ${OpenCV_LIBS})
endif()
