# DirectSound 7 (DSOUND.DLL ordinal 1) on SDL3.
add_library(sab_dsound STATIC dsound.c mixer.c)
target_link_libraries(sab_dsound PUBLIC sab_headers)
target_link_libraries(sab_dsound PRIVATE m)

# Guest ABI, vtable order, export registration.
add_executable(dsound_layout_test tests/layout_test.c)
target_link_libraries(dsound_layout_test PRIVATE sab_dsound sab_fake_core)
target_include_directories(dsound_layout_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
add_test(NAME dsound_layout_test COMMAND dsound_layout_test)

# Pure mixer math on synthetic buffers.
add_executable(dsound_mixer_test tests/mixer_test.c)
target_link_libraries(dsound_mixer_test PRIVATE sab_dsound sab_fake_core)
target_include_directories(dsound_mixer_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
add_test(NAME dsound_mixer_test COMMAND dsound_mixer_test)

# COM interface flow with the dummy audio device.
add_executable(dsound_api_test tests/api_test.c)
target_link_libraries(dsound_api_test PRIVATE sab_dsound sab_fake_core)
target_include_directories(dsound_api_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
add_test(NAME dsound_api_test COMMAND dsound_api_test device)

# Same, with no audio device: cursors must still advance on the clock.
add_test(NAME dsound_api_test_no_device COMMAND dsound_api_test nodevice)

foreach(test dsound_layout_test dsound_mixer_test dsound_api_test dsound_api_test_no_device)
  set_tests_properties(${test} PROPERTIES
    ENVIRONMENT "SDL_AUDIODRIVER=dummy;SDL_VIDEODRIVER=dummy")
endforeach()
set_tests_properties(dsound_api_test PROPERTIES TIMEOUT 60)
set_tests_properties(dsound_api_test_no_device PROPERTIES TIMEOUT 60)
