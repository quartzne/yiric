function(yiri_add_conformance)
  set(PROBE_CPP "${YIRI_BOOTSTRAP_DIR}/probe.cpp")
  add_custom_command(
    OUTPUT "${PROBE_CPP}"
    COMMAND yiric_seed
            "${CMAKE_SOURCE_DIR}/selfhost/probes/bootstrap.yiri"
            --target cpp -o "${PROBE_CPP}"
    DEPENDS yiric_seed "${CMAKE_SOURCE_DIR}/selfhost/probes/bootstrap.yiri"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    VERBATIM
  )
  add_executable(yiri_host_probe "${PROBE_CPP}")
  target_include_directories(yiri_host_probe PRIVATE "${CMAKE_SOURCE_DIR}/cpp/include")
  target_link_libraries(yiri_host_probe PRIVATE yiri_host_rt)
  yiri_apply_bootstrap_cxx_flags(yiri_host_probe)
  yiri_apply_asan(yiri_host_probe)
  yiri_set_bin_dir(yiri_host_probe)

  add_test(NAME host_probe
    COMMAND ${CMAKE_COMMAND}
      -D PROBE=$<TARGET_FILE:yiri_host_probe>
      -D INPUT=${CMAKE_SOURCE_DIR}/selfhost/probes/arith.txt
      -P ${CMAKE_SOURCE_DIR}/cmake/YiriProbeCheck.cmake)
  yiri_asan_test(host_probe)

  set(PROBE_SELF_CPP "${YIRI_BOOTSTRAP_DIR}/probe_self.cpp")
  add_custom_command(
    OUTPUT "${PROBE_SELF_CPP}"
    COMMAND yiric
            "${CMAKE_SOURCE_DIR}/selfhost/probes/bootstrap.yiri"
            --target cpp -o "${PROBE_SELF_CPP}"
    DEPENDS yiric "${CMAKE_SOURCE_DIR}/selfhost/probes/bootstrap.yiri"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    VERBATIM
  )
  add_executable(yiri_host_probe_self "${PROBE_SELF_CPP}")
  target_include_directories(yiri_host_probe_self PRIVATE "${CMAKE_SOURCE_DIR}/cpp/include")
  target_link_libraries(yiri_host_probe_self PRIVATE yiri_host_rt)
  yiri_apply_bootstrap_cxx_flags(yiri_host_probe_self)
  yiri_apply_asan(yiri_host_probe_self)
  yiri_set_bin_dir(yiri_host_probe_self)

  add_test(NAME host_probe_self
    COMMAND ${CMAKE_COMMAND}
      -D PROBE=$<TARGET_FILE:yiri_host_probe_self>
      -D INPUT=${CMAKE_SOURCE_DIR}/selfhost/probes/arith.txt
      -P ${CMAKE_SOURCE_DIR}/cmake/YiriProbeCheck.cmake)
  yiri_asan_test(host_probe_self)

  set(PROBE_CTL_CPP "${YIRI_BOOTSTRAP_DIR}/probe_control.cpp")
  add_custom_command(
    OUTPUT "${PROBE_CTL_CPP}"
    COMMAND yiric
            "${CMAKE_SOURCE_DIR}/selfhost/probes/control.yiri"
            --target cpp -o "${PROBE_CTL_CPP}"
    DEPENDS yiric "${CMAKE_SOURCE_DIR}/selfhost/probes/control.yiri"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    VERBATIM
  )
  add_executable(yiri_host_probe_control "${PROBE_CTL_CPP}")
  target_include_directories(yiri_host_probe_control PRIVATE "${CMAKE_SOURCE_DIR}/cpp/include")
  target_link_libraries(yiri_host_probe_control PRIVATE yiri_host_rt)
  yiri_apply_bootstrap_cxx_flags(yiri_host_probe_control)
  yiri_apply_asan(yiri_host_probe_control)
  yiri_set_bin_dir(yiri_host_probe_control)
  add_test(NAME host_probe_control
    COMMAND ${CMAKE_COMMAND}
      -D PROBE=$<TARGET_FILE:yiri_host_probe_control>
      -D WANT=${CMAKE_SOURCE_DIR}/selfhost/probes/control.txt
      -P ${CMAKE_SOURCE_DIR}/cmake/YiriProbeGolden.cmake)
  yiri_asan_test(host_probe_control)

  set(PROBE_SHADOW_CPP "${YIRI_BOOTSTRAP_DIR}/probe_shadow.cpp")
  add_custom_command(
    OUTPUT "${PROBE_SHADOW_CPP}"
    COMMAND yiric
            "${CMAKE_SOURCE_DIR}/selfhost/probes/shadow.yiri"
            --target cpp -o "${PROBE_SHADOW_CPP}"
    DEPENDS yiric "${CMAKE_SOURCE_DIR}/selfhost/probes/shadow.yiri"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    VERBATIM
  )
  add_executable(yiri_host_probe_shadow "${PROBE_SHADOW_CPP}")
  target_include_directories(yiri_host_probe_shadow PRIVATE "${CMAKE_SOURCE_DIR}/cpp/include")
  target_link_libraries(yiri_host_probe_shadow PRIVATE yiri_host_rt)
  yiri_apply_bootstrap_cxx_flags(yiri_host_probe_shadow)
  yiri_apply_asan(yiri_host_probe_shadow)
  yiri_set_bin_dir(yiri_host_probe_shadow)
  add_test(NAME host_probe_shadow
    COMMAND ${CMAKE_COMMAND}
      -D PROBE=$<TARGET_FILE:yiri_host_probe_shadow>
      -D WANT=${CMAKE_SOURCE_DIR}/selfhost/probes/shadow.txt
      -P ${CMAKE_SOURCE_DIR}/cmake/YiriProbeGolden.cmake)
  yiri_asan_test(host_probe_shadow)

  set(PROBE_HOSTTY_CPP "${YIRI_BOOTSTRAP_DIR}/probe_hostty.cpp")
  add_custom_command(
    OUTPUT "${PROBE_HOSTTY_CPP}"
    COMMAND yiric
            "${CMAKE_SOURCE_DIR}/selfhost/probes/hostty.yiri"
            --target cpp -o "${PROBE_HOSTTY_CPP}"
    DEPENDS yiric "${CMAKE_SOURCE_DIR}/selfhost/probes/hostty.yiri"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    VERBATIM
  )
  add_executable(yiri_host_probe_hostty "${PROBE_HOSTTY_CPP}")
  target_include_directories(yiri_host_probe_hostty PRIVATE "${CMAKE_SOURCE_DIR}/cpp/include")
  target_link_libraries(yiri_host_probe_hostty PRIVATE yiri_host_rt)
  yiri_apply_bootstrap_cxx_flags(yiri_host_probe_hostty)
  yiri_apply_asan(yiri_host_probe_hostty)
  yiri_set_bin_dir(yiri_host_probe_hostty)
  add_test(NAME host_probe_hostty
    COMMAND ${CMAKE_COMMAND}
      -D PROBE=$<TARGET_FILE:yiri_host_probe_hostty>
      -D WANT=${CMAKE_SOURCE_DIR}/selfhost/probes/hostty.txt
      -P ${CMAKE_SOURCE_DIR}/cmake/YiriProbeGolden.cmake)
  yiri_asan_test(host_probe_hostty)

  add_test(NAME bootstrap_fixed_point
    COMMAND ${CMAKE_COMMAND} -E compare_files
            "${YIRI_BOOTSTRAP_DIR}/stage1.cpp"
            "${YIRI_BOOTSTRAP_DIR}/stage2.cpp")

  file(READ "${CMAKE_SOURCE_DIR}/tests/conformance/index.json" INDEX_TXT)
  string(JSON N LENGTH "${INDEX_TXT}")
  math(EXPR LAST "${N} - 1")
  foreach(I RANGE 0 ${LAST})
    string(JSON SRC GET "${INDEX_TXT}" ${I} source)
    string(JSON GROUP GET "${INDEX_TXT}" ${I} group)
    string(JSON STEM GET "${INDEX_TXT}" ${I} stem)
    set(GOLD "${CMAKE_SOURCE_DIR}/tests/conformance/kernels/${GROUP}/${STEM}")
    add_test(NAME "corpus.${GROUP}.${STEM}"
      COMMAND ${CMAKE_COMMAND}
        -D YIRIC=$<TARGET_FILE:yiric>
        -D SRC=${CMAKE_SOURCE_DIR}/${SRC}
        -D GOLD_DIR=${GOLD}
        -D OUT_DIR=${CMAKE_BINARY_DIR}/corpus-out/${GROUP}/${STEM}
        -P ${CMAKE_SOURCE_DIR}/cmake/YiriConformanceCheck.cmake)
    set_tests_properties("corpus.${GROUP}.${STEM}" PROPERTIES LABELS "corpus;conformance")
    yiri_asan_test("corpus.${GROUP}.${STEM}")
    add_test(NAME "corpus.stage1.${GROUP}.${STEM}"
      COMMAND ${CMAKE_COMMAND}
        -D YIRIC=$<TARGET_FILE:yiric_stage1>
        -D SRC=${CMAKE_SOURCE_DIR}/${SRC}
        -D GOLD_DIR=${GOLD}
        -D OUT_DIR=${CMAKE_BINARY_DIR}/corpus-out-stage1/${GROUP}/${STEM}
        -P ${CMAKE_SOURCE_DIR}/cmake/YiriConformanceCheck.cmake)
    set_tests_properties("corpus.stage1.${GROUP}.${STEM}" PROPERTIES LABELS "corpus;conformance;stage1")
    yiri_asan_test("corpus.stage1.${GROUP}.${STEM}")
  endforeach()

  file(READ "${CMAKE_SOURCE_DIR}/tests/conformance/diagnostics/index.json" DIDX)
  string(JSON DN LENGTH "${DIDX}")
  math(EXPR DLAST "${DN} - 1")
  foreach(I RANGE 0 ${DLAST})
    string(JSON NAME GET "${DIDX}" ${I} name)
    add_test(NAME "diag.${NAME}"
      COMMAND ${CMAKE_COMMAND}
        -D YIRIC=$<TARGET_FILE:yiric>
        -D SRC=${CMAKE_SOURCE_DIR}/tests/conformance/diagnostics/${NAME}.yiri
        -D EXPECT=${CMAKE_SOURCE_DIR}/tests/conformance/diagnostics/index.json
        -D CASE=${NAME}
        -D AT=${I}
        -D OUT_DIR=${CMAKE_BINARY_DIR}/diag-out/${NAME}
        -P ${CMAKE_SOURCE_DIR}/cmake/YiriDiagCheck.cmake)
    set_tests_properties("diag.${NAME}" PROPERTIES LABELS "diagnostics;conformance")
    yiri_asan_test("diag.${NAME}")
    add_test(NAME "diag.stage1.${NAME}"
      COMMAND ${CMAKE_COMMAND}
        -D YIRIC=$<TARGET_FILE:yiric_stage1>
        -D SRC=${CMAKE_SOURCE_DIR}/tests/conformance/diagnostics/${NAME}.yiri
        -D EXPECT=${CMAKE_SOURCE_DIR}/tests/conformance/diagnostics/index.json
        -D CASE=${NAME}
        -D AT=${I}
        -D OUT_DIR=${CMAKE_BINARY_DIR}/diag-out-stage1/${NAME}
        -P ${CMAKE_SOURCE_DIR}/cmake/YiriDiagCheck.cmake)
    set_tests_properties("diag.stage1.${NAME}" PROPERTIES LABELS "diagnostics;conformance;stage1")
    yiri_asan_test("diag.stage1.${NAME}")
  endforeach()

  file(READ "${CMAKE_SOURCE_DIR}/tests/regression/diagnostics/index.json" RIDX)
  string(JSON RN LENGTH "${RIDX}")
  math(EXPR RLAST "${RN} - 1")
  foreach(I RANGE 0 ${RLAST})
    string(JSON NAME GET "${RIDX}" ${I} name)
    add_test(NAME "reg.diag.${NAME}"
      COMMAND ${CMAKE_COMMAND}
        -D YIRIC=$<TARGET_FILE:yiric>
        -D SRC=${CMAKE_SOURCE_DIR}/tests/regression/diagnostics/${NAME}.yiri
        -D EXPECT=${CMAKE_SOURCE_DIR}/tests/regression/diagnostics/index.json
        -D CASE=${NAME}
        -D AT=${I}
        -D OUT_DIR=${CMAKE_BINARY_DIR}/reg-diag/${NAME}
        -P ${CMAKE_SOURCE_DIR}/cmake/YiriDiagCheck.cmake)
    set_tests_properties("reg.diag.${NAME}" PROPERTIES LABELS "diagnostics;regression")
    yiri_asan_test("reg.diag.${NAME}")
    add_test(NAME "reg.diag.stage1.${NAME}"
      COMMAND ${CMAKE_COMMAND}
        -D YIRIC=$<TARGET_FILE:yiric_stage1>
        -D SRC=${CMAKE_SOURCE_DIR}/tests/regression/diagnostics/${NAME}.yiri
        -D EXPECT=${CMAKE_SOURCE_DIR}/tests/regression/diagnostics/index.json
        -D CASE=${NAME}
        -D AT=${I}
        -D OUT_DIR=${CMAKE_BINARY_DIR}/reg-diag-stage1/${NAME}
        -P ${CMAKE_SOURCE_DIR}/cmake/YiriDiagCheck.cmake)
    set_tests_properties("reg.diag.stage1.${NAME}" PROPERTIES LABELS "diagnostics;regression;stage1")
    yiri_asan_test("reg.diag.stage1.${NAME}")
  endforeach()

  file(READ "${CMAKE_SOURCE_DIR}/tests/regression/kernels/index.json" RKIDX)
  string(JSON RKN LENGTH "${RKIDX}")
  math(EXPR RKLAST "${RKN} - 1")
  foreach(I RANGE 0 ${RKLAST})
    string(JSON NAME GET "${RKIDX}" ${I} name)
    set(RKGOLD "${CMAKE_SOURCE_DIR}/tests/regression/kernels/${NAME}")
    add_test(NAME "reg.kernel.${NAME}"
      COMMAND ${CMAKE_COMMAND}
        -D YIRIC=$<TARGET_FILE:yiric>
        -D SRC=${CMAKE_SOURCE_DIR}/tests/regression/kernels/${NAME}.yiri
        -D GOLD_DIR=${RKGOLD}
        -D OUT_DIR=${CMAKE_BINARY_DIR}/reg-kernel/${NAME}
        -P ${CMAKE_SOURCE_DIR}/cmake/YiriConformanceCheck.cmake)
    set_tests_properties("reg.kernel.${NAME}" PROPERTIES LABELS "corpus;regression")
    yiri_asan_test("reg.kernel.${NAME}")
    add_test(NAME "reg.kernel.stage1.${NAME}"
      COMMAND ${CMAKE_COMMAND}
        -D YIRIC=$<TARGET_FILE:yiric_stage1>
        -D SRC=${CMAKE_SOURCE_DIR}/tests/regression/kernels/${NAME}.yiri
        -D GOLD_DIR=${RKGOLD}
        -D OUT_DIR=${CMAKE_BINARY_DIR}/reg-kernel-stage1/${NAME}
        -P ${CMAKE_SOURCE_DIR}/cmake/YiriConformanceCheck.cmake)
    set_tests_properties("reg.kernel.stage1.${NAME}" PROPERTIES LABELS "corpus;regression;stage1")
    yiri_asan_test("reg.kernel.stage1.${NAME}")
  endforeach()

  file(READ "${CMAKE_SOURCE_DIR}/tests/regression/cli/index.json" CIDX)
  string(JSON CN LENGTH "${CIDX}")
  math(EXPR CLAST "${CN} - 1")
  foreach(I RANGE 0 ${CLAST})
    string(JSON NAME GET "${CIDX}" ${I} name)
    add_test(NAME "reg.cli.${NAME}"
      COMMAND ${CMAKE_COMMAND}
        -D YIRIC=$<TARGET_FILE:yiric>
        -D EXPECT=${CMAKE_SOURCE_DIR}/tests/regression/cli/index.json
        -D CASE=${NAME}
        -D AT=${I}
        -D SRC_DIR=${CMAKE_SOURCE_DIR}/tests/regression/cli
        -D OUT_DIR=${CMAKE_BINARY_DIR}/reg-cli/${NAME}
        -P ${CMAKE_SOURCE_DIR}/cmake/YiriCliCheck.cmake)
    set_tests_properties("reg.cli.${NAME}" PROPERTIES LABELS "cli;regression")
    yiri_asan_test("reg.cli.${NAME}")
    add_test(NAME "reg.cli.stage1.${NAME}"
      COMMAND ${CMAKE_COMMAND}
        -D YIRIC=$<TARGET_FILE:yiric_stage1>
        -D EXPECT=${CMAKE_SOURCE_DIR}/tests/regression/cli/index.json
        -D CASE=${NAME}
        -D AT=${I}
        -D SRC_DIR=${CMAKE_SOURCE_DIR}/tests/regression/cli
        -D OUT_DIR=${CMAKE_BINARY_DIR}/reg-cli-stage1/${NAME}
        -P ${CMAKE_SOURCE_DIR}/cmake/YiriCliCheck.cmake)
    set_tests_properties("reg.cli.stage1.${NAME}" PROPERTIES LABELS "cli;regression;stage1")
    yiri_asan_test("reg.cli.stage1.${NAME}")
  endforeach()

  file(READ "${CMAKE_SOURCE_DIR}/tests/regression/schedule/index.json" SIDX)
  string(JSON SN LENGTH "${SIDX}")
  math(EXPR SLAST "${SN} - 1")
  foreach(I RANGE 0 ${SLAST})
    string(JSON NAME GET "${SIDX}" ${I} name)
    add_test(NAME "reg.sched.${NAME}"
      COMMAND ${CMAKE_COMMAND}
        -D YIRIC=$<TARGET_FILE:yiric>
        -D EXPECT=${CMAKE_SOURCE_DIR}/tests/regression/schedule/index.json
        -D CASE=${NAME}
        -D AT=${I}
        -D SRC_DIR=${CMAKE_SOURCE_DIR}/tests/regression/schedule
        -D OUT_DIR=${CMAKE_BINARY_DIR}/reg-sched/${NAME}
        -P ${CMAKE_SOURCE_DIR}/cmake/YiriScheduleCheck.cmake)
    set_tests_properties("reg.sched.${NAME}" PROPERTIES LABELS "schedule;regression")
    yiri_asan_test("reg.sched.${NAME}")
    add_test(NAME "reg.sched.stage1.${NAME}"
      COMMAND ${CMAKE_COMMAND}
        -D YIRIC=$<TARGET_FILE:yiric_stage1>
        -D EXPECT=${CMAKE_SOURCE_DIR}/tests/regression/schedule/index.json
        -D CASE=${NAME}
        -D AT=${I}
        -D SRC_DIR=${CMAKE_SOURCE_DIR}/tests/regression/schedule
        -D OUT_DIR=${CMAKE_BINARY_DIR}/reg-sched-stage1/${NAME}
        -P ${CMAKE_SOURCE_DIR}/cmake/YiriScheduleCheck.cmake)
    set_tests_properties("reg.sched.stage1.${NAME}" PROPERTIES LABELS "schedule;regression;stage1")
    yiri_asan_test("reg.sched.stage1.${NAME}")
  endforeach()

  if(YIRI_NODE_EXE AND EXISTS "${CMAKE_SOURCE_DIR}/.git")
    add_test(NAME zero_audit
      COMMAND "${YIRI_NODE_EXE}" "${CMAKE_SOURCE_DIR}/tools/zero-audit.mjs"
      WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
  elseif(YIRI_NODE_EXE)
    message(STATUS "yiri gates: not a git checkout (no .git); zero_audit lists files with `git ls-files` and is not registered")
  else()
    message(STATUS "yiri gates: node not found; zero_audit is not registered")
  endif()

  if(YIRI_NODE_EXE)
    set(_vsc_diag "${CMAKE_SOURCE_DIR}/tools/vscode-yiri/test/check-diag.mjs")
    if(EXISTS "${_vsc_diag}")
      add_test(NAME vscode_diag_json
        COMMAND "${YIRI_NODE_EXE}" "${_vsc_diag}" --yiric $<TARGET_FILE:yiric>
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
      set_tests_properties(vscode_diag_json PROPERTIES LABELS "cli;regression")
    else()
      message(STATUS "yiri gates: tools/vscode-yiri is not here; vscode_diag_json is not registered")
    endif()
  endif()

  find_package(Python3 COMPONENTS Interpreter QUIET)
  if(Python3_Interpreter_FOUND)
    add_test(NAME wave_state_selfcheck
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/scripts/tir-wave-selfcheck.py
        --tree ${CMAKE_SOURCE_DIR} --min 25 $<TARGET_FILE:yiric>)
    set_tests_properties(wave_state_selfcheck PROPERTIES LABELS "regression")
  else()
    message(STATUS "yiri gates: python3 not found; wave_state_selfcheck is not registered")
  endif()

  find_program(YIRI_SPIRV_VAL_EXE spirv-val
    HINTS "$ENV{VULKAN_SDK}/Bin" "$ENV{VULKAN_SDK}/bin")
  if(YIRI_SPIRV_VAL_EXE)
    add_test(NAME spv_selftest_val
      COMMAND ${CMAKE_COMMAND}
        -D YIRIC=$<TARGET_FILE:yiric>
        -D SPIRV_VAL=${YIRI_SPIRV_VAL_EXE}
        -D OUT_DIR=${CMAKE_BINARY_DIR}/spv-selftest
        -P ${CMAKE_SOURCE_DIR}/cmake/YiriSpvSelftest.cmake)
    set_tests_properties(spv_selftest_val PROPERTIES LABELS "spirv")
  else()
    message(STATUS "yiri gates: spirv-val not found; spv_selftest_val is not registered")
  endif()

  set(_limits_val "")
  if(YIRI_SPIRV_VAL_EXE)
    set(_limits_val -D SPIRV_VAL=${YIRI_SPIRV_VAL_EXE})
  endif()
  add_test(NAME yiric_limits
    COMMAND ${CMAKE_COMMAND}
      -D YIRIC=$<TARGET_FILE:yiric>
      ${_limits_val}
      -D OUT_DIR=${CMAKE_BINARY_DIR}/limits
      -P ${CMAKE_SOURCE_DIR}/cmake/YiriLimitCheck.cmake)
  set_tests_properties(yiric_limits PROPERTIES LABELS "cli")

  if(YIRI_SPIRV_VAL_EXE)
    add_test(NAME tir_spv_selftest_val
      COMMAND ${CMAKE_COMMAND}
        -D YIRIC=$<TARGET_FILE:yiric>
        -D SPIRV_VAL=${YIRI_SPIRV_VAL_EXE}
        -D OUT_DIR=${CMAKE_BINARY_DIR}/tir-spv-selftest
        -P ${CMAKE_SOURCE_DIR}/cmake/YiriTirSpvSelftest.cmake)
    set_tests_properties(tir_spv_selftest_val PROPERTIES LABELS "spirv")

    add_test(NAME new_backend_val
      COMMAND ${CMAKE_COMMAND}
        -D YIRIC=$<TARGET_FILE:yiric>
        -D SPIRV_VAL=${YIRI_SPIRV_VAL_EXE}
        -D ROOT=${CMAKE_SOURCE_DIR}
        -D OUT_DIR=${CMAKE_BINARY_DIR}/new-backend-gate
        -D MIN_PASS=83
        -D MIN_WAVE=25
        -P ${CMAKE_SOURCE_DIR}/cmake/YiriNewBackendGate.cmake)
    set_tests_properties(new_backend_val PROPERTIES LABELS "spirv")

    find_program(YIRI_SPIRV_DIS_EXE spirv-dis
      HINTS "$ENV{VULKAN_SDK}/Bin" "$ENV{VULKAN_SDK}/bin")
    if(YIRI_SPIRV_DIS_EXE)
      add_test(NAME new_backend_nocontract
        COMMAND ${CMAKE_COMMAND}
          -D YIRIC=$<TARGET_FILE:yiric>
          -D SPIRV_DIS=${YIRI_SPIRV_DIS_EXE}
          -D SPIRV_VAL=${YIRI_SPIRV_VAL_EXE}
          -D SRC=${CMAKE_SOURCE_DIR}/examples/megakernel-path.yiri
          -D OUT_DIR=${CMAKE_BINARY_DIR}/new-backend-nocontract
          -D MIN=10
          -P ${CMAKE_SOURCE_DIR}/cmake/YiriNoContractCheck.cmake)
      set_tests_properties(new_backend_nocontract PROPERTIES LABELS "spirv")
    endif()
  endif()

  if(DEFINED ENV{YIRI_DXC} AND EXISTS "$ENV{YIRI_DXC}")
    set(YIRI_DXC_EXE "$ENV{YIRI_DXC}")
  else()
    find_program(YIRI_DXC_EXE dxc PATHS "$ENV{VULKAN_SDK}/Bin" "$ENV{VULKAN_SDK}/bin")
  endif()
  if(YIRI_DXC_EXE)
    add_test(NAME tir_hlsl_selftest_dxc
      COMMAND ${CMAKE_COMMAND}
        -D YIRIC=$<TARGET_FILE:yiric>
        -D DXC=${YIRI_DXC_EXE}
        -D OUT_DIR=${CMAKE_BINARY_DIR}/tir-hlsl-selftest
        -P ${CMAKE_SOURCE_DIR}/cmake/YiriTirHlslSelftest.cmake)
    set_tests_properties(tir_hlsl_selftest_dxc PROPERTIES LABELS "dxil")
    add_test(NAME new_backend_dxil
      COMMAND ${CMAKE_COMMAND}
        -D YIRIC=$<TARGET_FILE:yiric>
        -D DXC=${YIRI_DXC_EXE}
        -D ROOT=${CMAKE_SOURCE_DIR}
        -D OUT_DIR=${CMAKE_BINARY_DIR}/new-backend-dxil
        -D MIN_PASS=83
        -D MIN_WAVE=25
        -D MIN_STRIDE=514
        -D MIN_CBUF=11
        -D MIN_OPT0=2
        -P ${CMAKE_SOURCE_DIR}/cmake/YiriNewBackendDxilGate.cmake)
    set_tests_properties(new_backend_dxil PROPERTIES LABELS "dxil")
  else()
    message(STATUS "yiri gates: dxc not found; new_backend_dxil is not registered")
  endif()

  add_executable(yiri_fake_dxc "${CMAKE_SOURCE_DIR}/cpp/tests/fake_dxc.cpp")
  add_test(NAME dxc_side_by_side
    COMMAND ${CMAKE_COMMAND}
      -D YIRIC=$<TARGET_FILE:yiric>
      -D FAKE_DXC=$<TARGET_FILE:yiri_fake_dxc>
      -D WORK=${CMAKE_BINARY_DIR}/dxc-side-by-side
      -P ${CMAKE_SOURCE_DIR}/cmake/YiriFakeDxcCheck.cmake)
  set_tests_properties(dxc_side_by_side PROPERTIES LABELS "dxil")
  yiri_asan_test(dxc_side_by_side)

  foreach(_sec cli_patterns validation_run version_line gate_inventory program_imports)
    add_test(NAME check_selftest.${_sec}
      COMMAND ${CMAKE_COMMAND}
        -D SECTION=${_sec}
        -D SRC=${CMAKE_SOURCE_DIR}
        -D WORK=${CMAKE_BINARY_DIR}/check-selftest/${_sec}
        -P ${CMAKE_SOURCE_DIR}/cmake/YiriChecksSelftest.cmake)
    set_tests_properties(check_selftest.${_sec} PROPERTIES LABELS "regression;selftest")
  endforeach()
  foreach(_sec gate_skip diag_text)
    add_test(NAME check_selftest.${_sec}
      COMMAND ${CMAKE_COMMAND}
        -D SECTION=${_sec}
        -D SRC=${CMAKE_SOURCE_DIR}
        -D WORK=${CMAKE_BINARY_DIR}/check-selftest/${_sec}
        -D YIRIC=$<TARGET_FILE:yiric>
        -P ${CMAKE_SOURCE_DIR}/cmake/YiriChecksSelftest.cmake)
    set_tests_properties(check_selftest.${_sec} PROPERTIES LABELS "regression;selftest")
    yiri_asan_test(check_selftest.${_sec})
  endforeach()
endfunction()
