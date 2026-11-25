add_library(sab_video STATIC
  avi.c
  cinepak.c
  audio.c
  frame_decode.c
  paths.c
  cdaudio.c
  playback.c
  amstream.c
  mci.c)
target_link_libraries(sab_video PUBLIC sab_headers)
target_include_directories(sab_video PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

# Unit tests build against the fake core and run headless.
set(SAB_VIDEO_TESTS avi cinepak audio mci amstream)
foreach(test ${SAB_VIDEO_TESTS})
  add_executable(video_test_${test}
    tests/test_${test}.c
    tests/avi_builder.c)
  target_link_libraries(video_test_${test} PRIVATE sab_video sab_fake_core)
  add_test(NAME video_${test} COMMAND video_test_${test})
  set_tests_properties(video_${test} PROPERTIES
    ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_AUDIODRIVER=dummy")
endforeach()

# The same stream against the real DirectDraw module (surface creation and
# RGB565 conversion through the actual IDirectDraw7 implementation).
add_executable(video_test_amstream_ole tests/test_amstream_ole.c)
target_link_libraries(video_test_amstream_ole PRIVATE sab_video sab_kernel32
  sab_fake_core)
add_test(NAME video_amstream_ole COMMAND video_test_amstream_ole)
set_tests_properties(video_amstream_ole PROPERTIES
  ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_AUDIODRIVER=dummy")

add_executable(video_test_amstream_ddraw
  tests/test_amstream_ddraw.c
  tests/avi_builder.c)
target_link_libraries(video_test_amstream_ddraw PRIVATE sab_video sab_ddraw
  sab_fake_core)
add_test(NAME video_amstream_ddraw COMMAND video_test_amstream_ddraw)
set_tests_properties(video_amstream_ddraw PROPERTIES
  ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_AUDIODRIVER=dummy")

# Decodes the player's own cutscene files when SAB_GAME_DIR is set; skipped
# (exit 77) otherwise.
add_executable(video_test_real tests/test_real_videos.c tests/avi_builder.c)
target_link_libraries(video_test_real PRIVATE sab_video sab_fake_core)
add_test(NAME video_real COMMAND video_test_real)
set_tests_properties(video_real PROPERTIES
  SKIP_RETURN_CODE 77
  ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_AUDIODRIVER=dummy")

add_executable(video_test_real_amstream tests/test_real_amstream.c tests/avi_builder.c)
target_link_libraries(video_test_real_amstream PRIVATE sab_video sab_fake_core)
add_test(NAME video_real_amstream COMMAND video_test_real_amstream)
set_tests_properties(video_real_amstream PROPERTIES
  SKIP_RETURN_CODE 77
  ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_AUDIODRIVER=dummy")
