# Runs the stub-table executable and checks the deliberate exit 2.
if(NOT DEFINED EXE)
  message(FATAL_ERROR "EXE is not set")
endif()
execute_process(
  COMMAND "${EXE}" --game-dir "${GAME_DIR}"
  RESULT_VARIABLE result
  OUTPUT_VARIABLE output
  ERROR_VARIABLE error)
if(NOT result EQUAL 2)
  message(FATAL_ERROR "expected exit code 2, got ${result}\nstdout:\n${output}\nstderr:\n${error}")
endif()
string(FIND "${error}" "no recompiled game code" pos)
if(pos EQUAL -1)
  message(FATAL_ERROR "missing diagnostic in stderr:\n${error}")
endif()
message(STATUS "stub executable exited 2 as expected")
