if(NOT DEFINED YIRIC OR NOT DEFINED YIRI OR NOT DEFINED VERSION_FILE OR NOT DEFINED LANGUAGE)
  message(FATAL_ERROR "YiriVersionCheck: missing YIRIC/YIRI/VERSION_FILE/LANGUAGE")
endif()

file(STRINGS "${VERSION_FILE}" VER LIMIT_COUNT 1)
string(STRIP "${VER}" VER)

function(yiri_check_version_line NAME TEXT)
  if(NOT TEXT MATCHES "^${NAME} v([^ \t\r\n]+) \\(language v([^) \t\r\n]+)\\)")
    message(FATAL_ERROR "${NAME} --version: the first line is not `${NAME} v<version> (language v<n>)`:\n${TEXT}")
  endif()
  set(GOT_PACKAGE "${CMAKE_MATCH_1}")
  set(GOT_LANGUAGE "${CMAKE_MATCH_2}")
  if(NOT GOT_PACKAGE STREQUAL VER)
    message(FATAL_ERROR "${NAME} --version missing package v${VER} (it says v${GOT_PACKAGE}):\n${TEXT}")
  endif()
  if(NOT GOT_LANGUAGE STREQUAL LANGUAGE)
    message(FATAL_ERROR "${NAME} --version missing language v${LANGUAGE} (it says v${GOT_LANGUAGE}):\n${TEXT}")
  endif()
endfunction()

execute_process(
  COMMAND "${YIRIC}" ${YIRIC_ARGS} --version
  RESULT_VARIABLE RC1
  OUTPUT_VARIABLE YIRIC_V
  ERROR_VARIABLE YIRIC_E
)
if(NOT RC1 EQUAL 0)
  message(FATAL_ERROR "yiric --version failed (${RC1})\n${YIRIC_E}\n${YIRIC_V}")
endif()
yiri_check_version_line(yiric "${YIRIC_V}")

execute_process(
  COMMAND "${YIRI}" ${YIRI_ARGS} --version
  RESULT_VARIABLE RC2
  OUTPUT_VARIABLE YIRI_V
  ERROR_VARIABLE YIRI_E
)
if(NOT RC2 EQUAL 0)
  message(FATAL_ERROR "yiri --version failed (${RC2})\n${YIRI_E}\n${YIRI_V}")
endif()
yiri_check_version_line(yiri "${YIRI_V}")
