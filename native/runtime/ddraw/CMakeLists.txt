# DirectDraw 7: DDRAW exports, surfaces, OpenGL presentation.
add_library(sab_ddraw STATIC
  ddraw.c
  ddraw_com.c
  ddraw_convert.c
  ddraw_gl.c
  ddraw_palette.c
  ddraw_surface.c
  defaults.c)
target_link_libraries(sab_ddraw PUBLIC sab_headers)
target_include_directories(sab_ddraw PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

# Unit tests. They link the fake core (guest memory, registries, COM calls)
# and never need game files.
set(DDRAW_TESTS test_convert test_surface test_gl test_exports)

foreach(test ${DDRAW_TESTS})
  add_executable(${test} tests/${test}.c)
  target_link_libraries(${test} PRIVATE sab_ddraw sab_fake_core)
  target_include_directories(${test} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  add_test(NAME ${test} COMMAND ${test})
  set_tests_properties(${test} PROPERTIES
    ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_AUDIODRIVER=dummy"
    SKIP_RETURN_CODE 77)
endforeach()
