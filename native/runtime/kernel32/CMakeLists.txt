add_library(sab_kernel32 STATIC
  kernel32.c
  heap.c
  path.c
  file.c
  env.c
  strings.c
  registry.c
  ole32.c)
target_link_libraries(sab_kernel32 PUBLIC sab_headers)
target_include_directories(sab_kernel32 PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

# Unit tests run against the fake core, with no game files or display.
add_executable(kernel32_core_tests tests/test_core.c)
target_link_libraries(kernel32_core_tests PRIVATE sab_kernel32 sab_fake_core)
add_test(NAME kernel32_core_tests COMMAND kernel32_core_tests)
set_tests_properties(kernel32_core_tests PROPERTIES
  ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_AUDIODRIVER=dummy")

add_executable(kernel32_heap_tests tests/test_heap.c)
target_link_libraries(kernel32_heap_tests PRIVATE sab_kernel32 sab_fake_core)
add_test(NAME kernel32_heap_tests COMMAND kernel32_heap_tests)
set_tests_properties(kernel32_heap_tests PROPERTIES
  ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_AUDIODRIVER=dummy")

add_executable(kernel32_file_tests tests/test_file.c)
target_link_libraries(kernel32_file_tests PRIVATE sab_kernel32 sab_fake_core)
add_test(NAME kernel32_file_tests COMMAND kernel32_file_tests)
set_tests_properties(kernel32_file_tests PROPERTIES
  ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_AUDIODRIVER=dummy")

add_executable(kernel32_registry_tests tests/test_registry.c)
target_link_libraries(kernel32_registry_tests PRIVATE sab_kernel32 sab_fake_core)
add_test(NAME kernel32_registry_tests COMMAND kernel32_registry_tests)
set_tests_properties(kernel32_registry_tests PROPERTIES
  ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_AUDIODRIVER=dummy")

add_executable(kernel32_string_tests tests/test_strings.c)
target_link_libraries(kernel32_string_tests PRIVATE sab_kernel32 sab_fake_core)
add_test(NAME kernel32_string_tests COMMAND kernel32_string_tests)
set_tests_properties(kernel32_string_tests PROPERTIES
  ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_AUDIODRIVER=dummy")

add_executable(kernel32_ole_tests tests/test_ole.c)
target_link_libraries(kernel32_ole_tests PRIVATE sab_kernel32 sab_fake_core)
add_test(NAME kernel32_ole_tests COMMAND kernel32_ole_tests)
set_tests_properties(kernel32_ole_tests PROPERTIES
  ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_AUDIODRIVER=dummy")
