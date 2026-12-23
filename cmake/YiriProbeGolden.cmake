if(NOT DEFINED PROBE OR NOT DEFINED WANT)
  message(FATAL_ERROR "YiriProbeGolden: missing PROBE/WANT")
endif()
execute_process(
  COMMAND "${PROBE}"
  RESULT_VARIABLE RC
  OUTPUT_VARIABLE STDOUT
  ERROR_VARIABLE STDERR
)
if(NOT RC EQUAL 0)
  message(FATAL_ERROR "probe failed (${RC})\n${STDERR}\n${STDOUT}")
endif()
string(REPLACE "\r\n" "\n" STDOUT "${STDOUT}")
file(READ "${WANT}" GOLD)
string(REPLACE "\r\n" "\n" GOLD "${GOLD}")
if(NOT STDOUT STREQUAL GOLD)
  message(FATAL_ERROR "probe stdout mismatch\ngot=[${STDOUT}]\nwant=[${GOLD}]")
endif()
