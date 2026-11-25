# USER32 + GDI32 runtime module.
add_library(sab_user32 STATIC
  user32.c
  queue.c
  wsprintf.c
  gdi.c
  gdi_text.c)
target_link_libraries(sab_user32 PUBLIC sab_headers m)
target_include_directories(sab_user32 PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

add_executable(user32_tests tests/test_user32.c)
target_link_libraries(user32_tests PRIVATE sab_user32 sab_fake_core)
target_include_directories(user32_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

set(SAB_USER32_TEST_ENV "SDL_VIDEODRIVER=dummy;SDL_AUDIODRIVER=dummy")
foreach(subtest window queue keys wsprintf gdi bitmap sysmetrics)
  add_test(NAME user32_${subtest} COMMAND user32_tests ${subtest})
  set_tests_properties(user32_${subtest} PROPERTIES ENVIRONMENT "${SAB_USER32_TEST_ENV}")
endforeach()
