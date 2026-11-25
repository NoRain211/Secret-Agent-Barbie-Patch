# Runtime core: guest memory and heap, PE loading, dispatch, registry, SEH,
# logging, the TEB/PEB and the secret-agent-barbie executable.

add_library(sab_core STATIC
  src/guest.c
  src/memory.c
  src/heap.c
  src/log.c
  src/registry.c
  src/pe.c
  src/call.c
  src/seh.c
  src/process.c
)
target_include_directories(sab_core PUBLIC include)
find_package(Threads REQUIRED)
target_link_libraries(sab_core PUBLIC sab_headers Threads::Threads)

add_executable(secret-agent-barbie src/main.c)
target_link_libraries(secret-agent-barbie PRIVATE
  sab_kernel32
  sab_user32
  sab_ddraw
  sab_d3d
  sab_dsound
  sab_video
  sab_dinput
  sab_core
)

if(SAB_GEN_DIR)
  include("${SAB_GEN_DIR}/sources.cmake")
  target_sources(secret-agent-barbie PRIVATE ${SAB_GEN_SOURCES})
  # Generated code reads guest memory at several widths through the same
  # bytes (see native/recomp/CONTRACT_REQUESTS.md).
  set_source_files_properties(${SAB_GEN_SOURCES} PROPERTIES
    COMPILE_OPTIONS "-fno-strict-aliasing")
  target_include_directories(secret-agent-barbie PRIVATE "${SAB_GEN_DIR}")
else()
  target_sources(secret-agent-barbie PRIVATE src/stub_func_table.c)
endif()

# ── Tests ─────────────────────────────────────────────────────────────────
function(core_test name)
  add_executable(${name} tests/${name}.c tests/test_common.c tests/test_stub.c)
  target_link_libraries(${name} PRIVATE sab_core)
  add_test(NAME ${name} COMMAND ${name})
  set_tests_properties(${name} PROPERTIES
    ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_AUDIODRIVER=dummy")
endfunction()

core_test(memory_test)
core_test(heap_test)
core_test(registry_test)
core_test(pe_image_test)
core_test(pe_mingw_test)
set_tests_properties(pe_mingw_test PROPERTIES SKIP_RETURN_CODE 77)

add_executable(call_test tests/call_test.c tests/test_common.c)
target_link_libraries(call_test PRIVATE sab_core)
add_test(NAME call_test COMMAND call_test)
set_tests_properties(call_test PROPERTIES
  ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_AUDIODRIVER=dummy")

add_executable(seh_test tests/seh_test.c tests/test_common.c)
target_link_libraries(seh_test PRIVATE sab_core)
add_test(NAME seh_test COMMAND seh_test)
set_tests_properties(seh_test PROPERTIES
  ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_AUDIODRIVER=dummy")

if(NOT SAB_GEN_DIR)
  add_test(NAME core_stub_smoke
    COMMAND ${CMAKE_COMMAND}
            -DEXE=$<TARGET_FILE:secret-agent-barbie>
            -DGAME_DIR=${CMAKE_CURRENT_BINARY_DIR}/smoke-game
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/main_exit_test.cmake)
endif()
