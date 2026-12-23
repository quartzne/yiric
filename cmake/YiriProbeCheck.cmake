if(NOT DEFINED PROBE OR NOT DEFINED INPUT)
  message(FATAL_ERROR "YiriProbeCheck: missing PROBE/INPUT")
endif()
execute_process(
  COMMAND "${PROBE}" "${INPUT}"
  RESULT_VARIABLE RC
  OUTPUT_VARIABLE STDOUT
  ERROR_VARIABLE STDERR
)
if(NOT RC EQUAL 0)
  message(FATAL_ERROR "host probe failed (${RC})\n${STDERR}\n${STDOUT}")
endif()
string(REPLACE "\r\n" "\n" STDOUT "${STDOUT}")
string(REPLACE "\r" "\n" STDOUT "${STDOUT}")
set(WANT "10\n+\n3\n-\n2\n11\n6\n7\n0.25\n1.5\n8 119734787 4294967295 1036831949 0.100000001490116 1 -2147483648 4294967295\n1.5 1.75\n3ab 45 0 held400\n")
if(NOT STDOUT STREQUAL WANT)
  message(FATAL_ERROR "host probe stdout mismatch\ngot=[${STDOUT}]\nwant=[${WANT}]")
endif()
