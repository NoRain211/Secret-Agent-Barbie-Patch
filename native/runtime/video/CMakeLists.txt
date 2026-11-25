add_library(sab_video STATIC
  avi.c
  cinepak.c
  audio.c
  playback.c
  mci.c)
target_link_libraries(sab_video PUBLIC sab_headers)
target_include_directories(sab_video PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
