add_library(sab_video STATIC
  avi.c
  cinepak.c
  audio.c
  playback.c
  mci.c)
target_link_libraries(sab_video PUBLIC sab_headers)
target_include_directories(sab_video PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

# Unit tests build against the fake core and run headless.
set(SAB_VIDEO_TESTS avi cinepak audio mci)
foreach(test ${SAB_VIDEO_TESTS})
  add_executable(video_test_${test}
    tests/test_${test}.c
    tests/avi_builder.c)
  target_link_libraries(video_test_${test} PRIVATE sab_video sab_fake_core)
  add_test(NAME video_${test} COMMAND video_test_${test})
  set_tests_properties(video_${test} PROPERTIES
    ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_AUDIODRIVER=dummy")
endforeach()

# Decodes the player's own cutscene files when SAB_GAME_DIR is set; skipped
# (exit 77) otherwise.
add_executable(video_test_real tests/test_real_videos.c tests/avi_builder.c)
target_link_libraries(video_test_real PRIVATE sab_video sab_fake_core)
add_test(NAME video_real COMMAND video_test_real)
set_tests_properties(video_real PROPERTIES
  SKIP_RETURN_CODE 77
  ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_AUDIODRIVER=dummy")
