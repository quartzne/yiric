if(NOT DEFINED YIRIC OR NOT DEFINED SPIRV_VAL OR NOT DEFINED OUT_DIR)
  message(FATAL_ERROR "YiriSpvSelftest: missing YIRIC/SPIRV_VAL/OUT_DIR")
endif()

file(MAKE_DIRECTORY "${OUT_DIR}")
set(SPV "${OUT_DIR}/selftest.spv")
file(REMOVE "${SPV}")

execute_process(
  COMMAND "${YIRIC}" --spv-selftest "${SPV}"
  RESULT_VARIABLE RC OUTPUT_VARIABLE SOUT ERROR_VARIABLE SERR)
if(NOT RC EQUAL 0)
  message(FATAL_ERROR "yiric --spv-selftest exited ${RC}\n${SOUT}${SERR}")
endif()
if(NOT EXISTS "${SPV}")
  message(FATAL_ERROR "yiric --spv-selftest exited 0 but wrote no ${SPV}")
endif()

execute_process(
  COMMAND "${SPIRV_VAL}" --target-env vulkan1.3 "${SPV}"
  RESULT_VARIABLE VRC OUTPUT_VARIABLE VOUT ERROR_VARIABLE VERR)
if(NOT VRC EQUAL 0)
  message(FATAL_ERROR "spirv-val rejected ${SPV}:\n${VOUT}${VERR}\nyiric printed:\n${SOUT}")
endif()
message(STATUS "spv_selftest_val: spirv-val --target-env vulkan1.3 accepted ${SPV}")
