if(NOT DEFINED YIRIC OR NOT DEFINED SPIRV_VAL OR NOT DEFINED OUT_DIR)
  message(FATAL_ERROR "YiriTirSpvSelftest: missing YIRIC/SPIRV_VAL/OUT_DIR")
endif()

file(REMOVE_RECURSE "${OUT_DIR}")
file(MAKE_DIRECTORY "${OUT_DIR}")

execute_process(
  COMMAND "${YIRIC}" --tir-spv-selftest "${OUT_DIR}"
  RESULT_VARIABLE RC OUTPUT_VARIABLE SOUT ERROR_VARIABLE SERR)
if(NOT RC EQUAL 0)
  message(FATAL_ERROR "yiric --tir-spv-selftest exited ${RC}\n${SOUT}${SERR}")
endif()

set(WANT tir_spv_core tir_spv_core_main_main tir_spv_res tir_spv_res_image_main)
foreach(NAME IN LISTS WANT)
  if(NOT EXISTS "${OUT_DIR}/${NAME}.spv")
    message(FATAL_ERROR "yiric --tir-spv-selftest exited 0 but wrote no ${OUT_DIR}/${NAME}.spv")
  endif()
endforeach()

file(GLOB SPVS "${OUT_DIR}/*.spv")
foreach(SPV IN LISTS SPVS)
  execute_process(
    COMMAND "${SPIRV_VAL}" --target-env vulkan1.3 "${SPV}"
    RESULT_VARIABLE VRC OUTPUT_VARIABLE VOUT ERROR_VARIABLE VERR)
  if(NOT VRC EQUAL 0)
    message(FATAL_ERROR "spirv-val rejected ${SPV}:\n${VOUT}${VERR}\nyiric printed:\n${SOUT}")
  endif()
  message(STATUS "tir_spv_selftest_val: spirv-val --target-env vulkan1.3 accepted ${SPV}")
endforeach()
