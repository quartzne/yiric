if(NOT DEFINED EXE)
  message(FATAL_ERROR "YiriValidationRun: missing EXE")
endif()

execute_process(
  COMMAND "${CMAKE_COMMAND}" -E env
          VK_LOADER_LAYERS_ENABLE=VK_LAYER_KHRONOS_validation
          VK_LOADER_DEBUG=layer
          "${EXE}" ${EXE_ARGS}
  RESULT_VARIABLE RC
  OUTPUT_VARIABLE SOUT
  ERROR_VARIABLE SERR)

set(ALL "${SOUT}\n${SERR}")

if(NOT RC EQUAL 0)
  message(FATAL_ERROR "${EXE} exited ${RC}\n${ALL}")
endif()

if(ALL MATCHES "VUID")
  string(REGEX MATCHALL "VUID-[A-Za-z0-9-]+" HITS "${ALL}")
  list(REMOVE_DUPLICATES HITS)
  string(REPLACE ";" "\n  " MSG "${HITS}")
  message(FATAL_ERROR "validation layer complained:\n  ${MSG}\n\n${ALL}")
endif()

if(NOT ALL MATCHES "(^|[\r\n])[ \t]*device: ")
  message(STATUS "validation_run: no Vulkan device; nothing was checked")
  return()
endif()

if(NOT ALL MATCHES "Insert instance layer \"?VK_LAYER_KHRONOS_validation")
  message(STATUS "validation_run: no VUID, but the loader never reported inserting VK_LAYER_KHRONOS_validation -- nothing shows the layer checked this run (is the Vulkan validation layer installed?)")
  return()
endif()

message(STATUS "validation_run: clean (VK_LAYER_KHRONOS_validation was inserted)")
