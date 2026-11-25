# Native Linux build of Secret Agent Barbie: statically recompiled game code
# (native/recomp output, generated from the player's own SecretAgent.exe)
# linked against a host runtime that implements the Win32 and DirectX APIs
# the game uses on top of SDL3 and OpenGL 3.3. See DESIGN.md.
cmake_minimum_required(VERSION 3.20)
project(secret_agent_barbie_native C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON) # gnu11
add_compile_options(-Wall -Wextra)

include(FetchContent)
set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
FetchContent_Declare(SDL3
  URL https://github.com/libsdl-org/SDL/archive/refs/tags/release-3.4.18.tar.gz
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(SDL3)
find_package(OpenGL REQUIRED)

# Shared contract headers (include/sab/*.h) plus SDL3 and OpenGL.
add_library(sab_headers INTERFACE)
target_include_directories(sab_headers INTERFACE runtime/include)
target_link_libraries(sab_headers INTERFACE SDL3::SDL3-static OpenGL::GL)

# Directory holding recompiled C from native/recomp. Empty builds a stub
# function table so the runtime and its tests build without game files.
set(SAB_GEN_DIR "" CACHE PATH "Generated recompiled game sources")

enable_testing()
add_subdirectory(runtime/testsupport)

# Every import's stdcall stack size must match Windows (tools/check_arg_bytes.py).
find_package(Python3 COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
  add_test(NAME import_arg_bytes
           COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tools/check_arg_bytes.py)
  set_tests_properties(import_arg_bytes PROPERTIES SKIP_RETURN_CODE 77)
  # ...and every COM method's size must match its SDK signature.
  add_test(NAME com_arg_bytes
           COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tools/check_com_arg_bytes.py)
  set_tests_properties(com_arg_bytes PROPERTIES SKIP_RETURN_CODE 77)
endif()

# Each module builds a static library named sab_<module>; runtime/core links
# them all into the secret-agent-barbie executable.
foreach(module kernel32 user32 ddraw d3d dsound video dinput core)
  add_subdirectory(runtime/${module})
endforeach()
