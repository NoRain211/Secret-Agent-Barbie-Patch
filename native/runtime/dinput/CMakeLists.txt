find_package(Threads REQUIRED)

add_library(sab_dinput STATIC
  dinput.c
  device.c
  input.c
  joystick.c
  keyboard.c
  mouse.c
  guids.c)
target_link_libraries(sab_dinput PUBLIC sab_headers Threads::Threads m)
target_include_directories(sab_dinput PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
