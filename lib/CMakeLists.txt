add_library(fuji_cam_wifi
  src/camera.cpp
  src/capabilities.cpp
  src/comm.cpp
  src/log.cpp
  src/message.cpp
  src/photo.cpp
  src/settings.cpp
)
target_include_directories(fuji_cam_wifi PUBLIC include)
target_compile_features(fuji_cam_wifi PUBLIC cxx_std_23)
if(NOT MSVC)
  target_compile_options(fuji_cam_wifi PRIVATE -Wall -Wextra)
endif()

find_package(Threads REQUIRED)
target_link_libraries(fuji_cam_wifi PUBLIC Threads::Threads)
if(WIN32)
  target_link_libraries(fuji_cam_wifi PUBLIC ws2_32)
endif()
