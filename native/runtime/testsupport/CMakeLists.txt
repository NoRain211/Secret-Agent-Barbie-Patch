# Fake core for module unit tests (not linked into the game).
add_library(sab_fake_core STATIC fake_core.c)
target_link_libraries(sab_fake_core PUBLIC sab_headers)

add_executable(fake_core_selftest fake_core_selftest.c)
target_link_libraries(fake_core_selftest PRIVATE sab_fake_core)
add_test(NAME fake_core_selftest COMMAND fake_core_selftest)
