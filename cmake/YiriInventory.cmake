set(YIRI_COND_GATES
  mutation_corpus zero_audit vscode_diag_json
  jit_diff jit_diag_conformance jit_diag_regression jit_gate_selftest
  wave_state_selfcheck
  spv_selftest_val tir_spv_selftest_val new_backend_val new_backend_nocontract
  tir_hlsl_selftest_dxc new_backend_dxil
  runtime_host external_device gpu_trace gpu_guard
  gpu_guard_validated gpu_trace_validated external_device_validated texture3d render_sample render_sample_europa
  runtime_host_dx12 push_sets small_dispatch
  dx12_wave-continue dx12_wave-continue-sort
  dx12_wave-continue-carried dx12_wave-continue-carried-sort dx12_wave-step-effect
  dx12_wave-return-prologue dx12_wave-return-stale dx12_wave-return-loop
  dx12_wave-trace-switch dx12_wave-trace-switch-sort dx12_wave-trace-do
  windows_utf8_manifest
  yiri.install_registry yiri.uninstall_self
  yiri.install_env
  yiri.utf8_path
  program_imports
  package_consume
)

function(yiri_collect_tests OUT_VAR)
  set(_all "")
  get_property(_here DIRECTORY "${CMAKE_SOURCE_DIR}" PROPERTY TESTS)
  list(APPEND _all ${_here})
  get_property(_subs DIRECTORY "${CMAKE_SOURCE_DIR}" PROPERTY SUBDIRECTORIES)
  foreach(_d ${_subs})
    get_property(_t DIRECTORY "${_d}" PROPERTY TESTS)
    list(APPEND _all ${_t})
  endforeach()
  set(${OUT_VAR} "${_all}" PARENT_SCOPE)
endfunction()

function(yiri_gate_verdict NAMES BASE OUT_FATAL OUT_NOTES)
  list(LENGTH NAMES _total)
  list(LENGTH YIRI_COND_GATES _ncond)

  set(_missing "")
  foreach(_g IN LISTS YIRI_COND_GATES)
    list(FIND NAMES "${_g}" _i)
    if(_i EQUAL -1)
      list(APPEND _missing "${_g}")
    endif()
  endforeach()
  list(LENGTH _missing _nmissing)
  math(EXPR _cond_here "${_ncond} - ${_nmissing}")

  math(EXPR _always "${_total} - ${_cond_here}")
  math(EXPR _always_base "${BASE} - ${_ncond}")

  set(_fatal "")
  set(_notes "")
  if(_nmissing GREATER 0)
    string(REPLACE ";" ", " _m "${_missing}")
    list(APPEND _notes "yiri gates: not registered here (tool, platform, option or tree absent) -> ${_m}")
  endif()

  if(_always LESS _always_base)
    math(EXPR _lost "${_always_base} - ${_always}")
    string(CONCAT _fatal
      "gate inventory: ${_lost} of the gates that every host registers are gone "
      "(${_always} registered, baseline says ${_always_base}; ${_total} in all, ${_nmissing} conditional gates absent here).\n"
      "  Gates left the suite and nothing failed; the pass rate reads 100% either way.\n"
      "  If the loss is deliberate, lower tests/gate-count.txt in the same commit\n"
      "  and say in the message which gates left and why. If a test that registers only under a condition\n"
      "  (a tool, a platform, an option) was added, its name belongs in YIRI_COND_GATES in cmake/YiriInventory.cmake.")
  elseif(_always GREATER _always_base)
    math(EXPR _raise "${BASE} + ${_always} - ${_always_base}")
    list(APPEND _notes
      "yiri gates: ${_always} registered on every host, baseline ${_always_base} -- raise tests/gate-count.txt to ${_raise} (and list a conditionally registered test in YIRI_COND_GATES)")
  endif()

  set(${OUT_FATAL} "${_fatal}" PARENT_SCOPE)
  set(${OUT_NOTES} "${_notes}" PARENT_SCOPE)
endfunction()

function(yiri_gate_inventory)
  yiri_collect_tests(_tests)
  list(LENGTH _tests _total)

  set(_off "")
  foreach(_opt YIRI_BUILD_JIT YIRI_BUILD_BENCH YIRI_BUILD_RUNTIME YIRI_BUILD_VIEW)
    if(NOT ${_opt})
      list(APPEND _off "${_opt}")
    endif()
  endforeach()

  message(STATUS "yiri gates: ${_total} tests registered")

  if(_off)
    string(REPLACE ";" ", " _o "${_off}")
    message(STATUS "yiri gates: OFF -> ${_o} (their tests are not registered)")
  endif()

  set(_base_file "${CMAKE_SOURCE_DIR}/tests/gate-count.txt")
  if(NOT EXISTS "${_base_file}")
    yiri_gate_verdict("${_tests}" "${_total}" _fatal _notes)
    list(LENGTH _notes _nnotes)
    if(_nnotes EQUAL 0 AND NOT _off)
      message(STATUS "yiri gates: no baseline at ${_base_file}; writing ${_total}")
      file(WRITE "${_base_file}" "${_total}\n")
    else()
      message(STATUS "yiri gates: no baseline at ${_base_file}, and this configuration lacks gates; nothing written")
    endif()
    return()
  endif()
  file(READ "${_base_file}" _base)
  string(STRIP "${_base}" _base)

  yiri_gate_verdict("${_tests}" "${_base}" _fatal _notes)
  foreach(_n IN LISTS _notes)
    message(STATUS "${_n}")
  endforeach()
  if(_fatal)
    message(FATAL_ERROR "${_fatal}")
  endif()
endfunction()
