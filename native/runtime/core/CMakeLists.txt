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
  target_include_directories(secret-agent-barbie PRIVATE "${SAB_GEN_DIR}")
else()
  target_sources(secret-agent-barbie PRIVATE src/stub_func_table.c)
endif()
