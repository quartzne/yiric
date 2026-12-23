if(NOT DEFINED YIRIC OR NOT DEFINED EXE OR NOT DEFINED SRC_DIR OR NOT DEFINED OUT_DIR
   OR NOT DEFINED KERNELS)
  message(FATAL_ERROR "YiriRuntimeKernels: missing YIRIC/EXE/SRC_DIR/OUT_DIR/KERNELS")
endif()

file(REMOVE_RECURSE "${OUT_DIR}")
file(MAKE_DIRECTORY "${OUT_DIR}")

string(REPLACE "," ";" KERNEL_LIST "${KERNELS}")
set(TARGETS spirv)
if(DXIL)
  list(APPEND TARGETS dxil)
endif()

foreach(K IN LISTS KERNEL_LIST)
  foreach(T IN LISTS TARGETS)
    execute_process(
      COMMAND "${YIRIC}" "${SRC_DIR}/${K}.yiri" --target ${T} -o "${OUT_DIR}/${K}"
      RESULT_VARIABLE RC OUTPUT_VARIABLE OUT ERROR_VARIABLE ERR)
    if(NOT RC EQUAL 0)
      message(FATAL_ERROR "${K}.yiri --target ${T}: yiric exited ${RC}\n${OUT}${ERR}")
    endif()
  endforeach()
endforeach()

execute_process(
  COMMAND "${EXE}" "${OUT_DIR}"
  RESULT_VARIABLE RC OUTPUT_VARIABLE OUT ERROR_VARIABLE ERR)
message(STATUS "${OUT}${ERR}")
if(RC EQUAL 77)
  message(STATUS "YIRI_RUNTIME_SKIP: ${EXE} found no device for part of the test")
  return()
endif()
if(NOT RC EQUAL 0)
  message(FATAL_ERROR "${EXE} exited ${RC}\n${OUT}${ERR}")
endif()
