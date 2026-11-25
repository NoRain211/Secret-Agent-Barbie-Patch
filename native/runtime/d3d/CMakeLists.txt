# Direct3D 7 device on OpenGL 3.3 core.  ddraw owns the context and
# surfaces; this library only renders through the gfx.h surface API.
add_library(sab_d3d STATIC
  d3d_math.c
  d3d_fvf.c
  d3d_state.c
  d3d_shader.c
  d3d_gl.c
  d3d_device.c
  d3d_main.c)
target_link_libraries(sab_d3d PUBLIC sab_headers)

# Small test-only implementation of the gfx.h surface API, with a real
# offscreen GL 3.3 context when one can be created.
add_library(sab_d3d_test_gfx STATIC tests/fake_gfx.c)
target_link_libraries(sab_d3d_test_gfx PUBLIC sab_headers)
target_include_directories(sab_d3d_test_gfx PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

function(sab_d3d_test name source)
  add_executable(${name} ${source})
  target_link_libraries(${name} PRIVATE sab_d3d sab_d3d_test_gfx sab_fake_core)
  add_test(NAME ${name} COMMAND ${name})
  set_tests_properties(${name} PROPERTIES SKIP_RETURN_CODE 77)
endfunction()

sab_d3d_test(test_d3d_math tests/test_math.c)
sab_d3d_test(test_d3d_fvf tests/test_fvf.c)
sab_d3d_test(test_d3d_state tests/test_state.c)
sab_d3d_test(test_d3d_shader tests/test_shader.c)
sab_d3d_test(test_d3d_vtable tests/test_vtable.c)
sab_d3d_test(test_d3d_draw tests/test_draw.c)
sab_d3d_test(test_d3d_device tests/test_device.c)
