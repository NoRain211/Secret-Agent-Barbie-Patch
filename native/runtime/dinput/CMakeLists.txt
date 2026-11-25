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

add_executable(test_dinput tests/test_dinput.c)
target_link_libraries(test_dinput PRIVATE sab_dinput sab_fake_core)
add_test(NAME dinput COMMAND test_dinput)
set_tests_properties(dinput PROPERTIES
  ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_AUDIODRIVER=dummy")
