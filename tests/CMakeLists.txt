add_executable(protocol_test protocol_test.cpp)
target_link_libraries(protocol_test PRIVATE fuji_cam_wifi)
target_compile_definitions(protocol_test PRIVATE
  TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")
add_test(NAME protocol COMMAND protocol_test)

# The live view needs POSIX sockets.
if(NOT WIN32)
  find_package(Python3 COMPONENTS Interpreter)
  if(Python3_FOUND)
    add_test(NAME fake_camera
      COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/fake_camera_test.py
        $<TARGET_FILE:fuji_cam_wifi_tool>)
    set_tests_properties(fake_camera PROPERTIES TIMEOUT 120)
  endif()
endif()
