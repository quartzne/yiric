add_library(yiri_manifest STATIC
  manifest/json.cpp
  manifest/manifest.cpp
)
target_include_directories(yiri_manifest PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
  $<INSTALL_INTERFACE:include>
)
target_compile_features(yiri_manifest PUBLIC cxx_std_20)
add_library(yiri::manifest ALIAS yiri_manifest)
set_target_properties(yiri_manifest PROPERTIES EXPORT_NAME manifest)

yiri_apply_asan(yiri_manifest)

add_executable(yiri_manifest_test tests/manifest_test.cpp)
target_link_libraries(yiri_manifest_test PRIVATE yiri_manifest)
yiri_apply_asan(yiri_manifest_test)
add_test(NAME manifest_unit COMMAND yiri_manifest_test)
yiri_asan_test(manifest_unit)

add_executable(yiri_schema_test tests/schema_test.cpp)
target_link_libraries(yiri_schema_test PRIVATE yiri_manifest)
yiri_apply_asan(yiri_schema_test)
add_test(NAME manifest_schema COMMAND yiri_schema_test)
yiri_asan_test(manifest_schema)

add_executable(yiri_equivalence_test tests/equivalence_test.cpp)
target_link_libraries(yiri_equivalence_test PRIVATE yiri_manifest)
target_include_directories(yiri_equivalence_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
yiri_apply_asan(yiri_equivalence_test)
add_test(NAME equivalence_unit COMMAND yiri_equivalence_test)
yiri_asan_test(equivalence_unit)

if(YIRI_BUILD_JIT)
  add_executable(yiri_jit
    vm/eval.cpp
    vm/jit_main.cpp
    src/pool_alloc.cpp
  )
  target_include_directories(yiri_jit PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
  if(TARGET yiri_seed_core)
    target_link_libraries(yiri_jit PRIVATE yiri_seed_core)
  else()
    target_sources(yiri_jit PRIVATE
      src/lexparse.cpp
      src/driver.cpp
      src/ty.cpp
    )
  endif()
  yiri_apply_bootstrap_cxx_flags(yiri_jit)
  yiri_big_stack(yiri_jit)
  yiri_apply_asan(yiri_jit)
  yiri_set_bin_dir(yiri_jit)

  if(YIRI_NODE_EXE)
    add_test(NAME jit_diff
      COMMAND "${YIRI_NODE_EXE}" "${CMAKE_SOURCE_DIR}/tools/jit-diff.mjs"
      WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    add_test(NAME jit_diag_conformance
      COMMAND "${YIRI_NODE_EXE}" "${CMAKE_SOURCE_DIR}/tools/jit-diag.mjs" --conformance
      WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    add_test(NAME jit_diag_regression
      COMMAND "${YIRI_NODE_EXE}" "${CMAKE_SOURCE_DIR}/tools/jit-diag.mjs" --regression
      WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    set_tests_properties(jit_diff jit_diag_conformance jit_diag_regression
      PROPERTIES LABELS jit
      ENVIRONMENT "YIRIC=$<TARGET_FILE:yiric>;YIRI_JIT=$<TARGET_FILE:yiri_jit>")
    add_test(NAME jit_gate_selftest
      COMMAND "${YIRI_NODE_EXE}" "${CMAKE_SOURCE_DIR}/tools/jit-gate-selftest.mjs"
      WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    set_tests_properties(jit_gate_selftest PROPERTIES LABELS jit)
    set_tests_properties(jit_diff jit_gate_selftest PROPERTIES RESOURCE_LOCK jitdiff_tmp)
    foreach(_jit_test jit_diff jit_diag_conformance jit_diag_regression jit_gate_selftest)
      yiri_asan_test(${_jit_test})
    endforeach()
  else()
    message(STATUS
      "yiri gates: node not found; jit_diff, jit_diag_conformance, jit_diag_regression, jit_gate_selftest are not registered")
  endif()
endif()

add_executable(yiri cli/main.cpp)
target_compile_definitions(yiri PRIVATE
  YIRI_VERSION="${PROJECT_VERSION}"
  YIRI_LANGUAGE_VERSION="${YIRI_LANGUAGE_VERSION}"
)
target_link_libraries(yiri PRIVATE yiri_manifest)
if(WIN32)
  target_link_libraries(yiri PRIVATE advapi32 user32 shell32)
  set(_yiri_ico "${CMAKE_CURRENT_SOURCE_DIR}/cli/yiri-file.ico")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_yiri_ico}")
  file(READ "${_yiri_ico}" _yiri_ico_hex HEX)
  string(REGEX REPLACE "(................................)" "\\1\n" _yiri_ico_hex "${_yiri_ico_hex}")
  string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," _yiri_ico_bytes "${_yiri_ico_hex}")
  file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/generated/yiri_file_icon.h"
    CONTENT "// Made from cpp/cli/yiri-file.ico by cpp/CMakeLists.txt.\n#pragma once\ninline constexpr unsigned char kYiriFileIcon[] = {\n@_yiri_ico_bytes@\n};\n"
    @ONLY)
  target_include_directories(yiri PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
endif()
yiri_apply_asan(yiri)
yiri_set_bin_dir(yiri)
if(TARGET yiric)
  add_dependencies(yiri yiric)
endif()

if(YIRI_BUILD_RUNTIME)
  find_package(Vulkan QUIET)
  if(Vulkan_FOUND)
    add_library(yiri_runtime_vk STATIC
      runtime/vk/gpu.cpp
      runtime/vk/trace.cpp
      runtime/vk/guard.cpp
      runtime/vk/compute.cpp
      runtime/vk/staged.cpp
    )
    target_include_directories(yiri_runtime_vk PUBLIC
      $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
      $<INSTALL_INTERFACE:include>
    )
    target_link_libraries(yiri_runtime_vk PUBLIC yiri_manifest Vulkan::Vulkan)
    add_library(yiri::runtime_vk ALIAS yiri_runtime_vk)
    set_target_properties(yiri_runtime_vk PROPERTIES EXPORT_NAME runtime_vk)
    yiri_apply_asan(yiri_runtime_vk)

    add_executable(yiri_runtime_host_test tests/runtime_host_test.cpp)
    target_link_libraries(yiri_runtime_host_test PRIVATE yiri_runtime_vk)
    if(MSVC)
      target_link_options(yiri_runtime_host_test PRIVATE /DELAYLOAD:vulkan-1.dll)
      target_link_libraries(yiri_runtime_host_test PRIVATE delayimp)
    endif()
    yiri_apply_asan(yiri_runtime_host_test)
    add_test(NAME runtime_host COMMAND yiri_runtime_host_test)
    yiri_asan_test(runtime_host)

    add_executable(yiri_external_device_test tests/external_device_test.cpp)
    target_link_libraries(yiri_external_device_test PRIVATE yiri_runtime_vk)
    yiri_apply_asan(yiri_external_device_test)
    add_test(NAME external_device COMMAND yiri_external_device_test)
    set_tests_properties(external_device PROPERTIES LABELS "runtime")
    yiri_asan_test(external_device)

    add_executable(yiri_gpu_trace_test tests/gpu_trace_test.cpp)
    target_link_libraries(yiri_gpu_trace_test PRIVATE yiri_runtime_vk)
    yiri_apply_asan(yiri_gpu_trace_test)
    add_test(NAME gpu_trace COMMAND yiri_gpu_trace_test)
    set_tests_properties(gpu_trace PROPERTIES LABELS "runtime")
    yiri_asan_test(gpu_trace)

    add_executable(yiri_gpu_guard_test tests/gpu_guard_test.cpp)
    target_link_libraries(yiri_gpu_guard_test PRIVATE yiri_runtime_vk)
    yiri_apply_asan(yiri_gpu_guard_test)
    add_test(NAME gpu_guard COMMAND yiri_gpu_guard_test)
    set_tests_properties(gpu_guard PROPERTIES LABELS "runtime")
    yiri_asan_test(gpu_guard)

    add_test(NAME gpu_guard_validated
      COMMAND ${CMAKE_COMMAND}
              -DEXE=$<TARGET_FILE:yiri_gpu_guard_test>
              -P ${CMAKE_SOURCE_DIR}/cmake/YiriValidationRun.cmake)
    set_tests_properties(gpu_guard_validated PROPERTIES LABELS "runtime")

    add_test(NAME gpu_trace_validated
      COMMAND ${CMAKE_COMMAND}
              -DEXE=$<TARGET_FILE:yiri_gpu_trace_test>
              -P ${CMAKE_SOURCE_DIR}/cmake/YiriValidationRun.cmake)
    set_tests_properties(gpu_trace_validated PROPERTIES LABELS "runtime")

    add_test(NAME external_device_validated
      COMMAND ${CMAKE_COMMAND}
              -DEXE=$<TARGET_FILE:yiri_external_device_test>
              -P ${CMAKE_SOURCE_DIR}/cmake/YiriValidationRun.cmake)
    set_tests_properties(external_device_validated PROPERTIES LABELS "runtime")

  endif()
  if(WIN32)
    add_library(yiri_runtime_dx12 STATIC
      runtime/dx12/device.cpp
      runtime/dx12/pipeline.cpp
      runtime/dx12/staged.cpp
      runtime/dx12/submit.cpp
      runtime/dx12/debug.cpp
    )
    target_include_directories(yiri_runtime_dx12 PUBLIC
      $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
      $<INSTALL_INTERFACE:include>
    )
    target_link_libraries(yiri_runtime_dx12 PUBLIC yiri_manifest d3d12 dxgi)
    add_library(yiri::runtime_dx12 ALIAS yiri_runtime_dx12)
    set_target_properties(yiri_runtime_dx12 PROPERTIES EXPORT_NAME runtime_dx12)
    yiri_apply_asan(yiri_runtime_dx12)

    add_executable(yiri_runtime_host_dx12_test tests/runtime_host_dx12_test.cpp)
    target_link_libraries(yiri_runtime_host_dx12_test PRIVATE yiri_runtime_dx12)
    yiri_apply_asan(yiri_runtime_host_dx12_test)
    add_test(NAME runtime_host_dx12 COMMAND yiri_runtime_host_dx12_test)
    yiri_asan_test(runtime_host_dx12)
  endif()
endif()

if(YIRI_BUILD_VIEW AND TARGET yiri_runtime_vk AND WIN32)
  add_executable(yiri_view
    viewer/main.cpp
    bench/scene.cpp
    bench/obj.cpp
    bench/accel_vk.cpp
  )
  target_include_directories(yiri_view PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
  target_link_libraries(yiri_view PRIVATE yiri_manifest yiri_runtime_vk)
  target_compile_definitions(yiri_view PRIVATE YIRI_HAS_VULKAN=1)
  yiri_apply_asan(yiri_view)
endif()

if(TARGET yiri_runtime_vk AND TARGET yiri_runtime_dx12)
  add_executable(yiri_resource_formats_test tests/resource_formats_test.cpp)
  target_link_libraries(yiri_resource_formats_test PRIVATE yiri_runtime_vk yiri_runtime_dx12)
  yiri_apply_asan(yiri_resource_formats_test)
endif()

if(TARGET yiri_runtime_vk AND TARGET yiri_runtime_dx12 AND TARGET yiric)
  add_executable(yiri_push_sets_test tests/push_sets_test.cpp bench/accel_vk.cpp)
  target_include_directories(yiri_push_sets_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
  target_link_libraries(yiri_push_sets_test PRIVATE yiri_manifest yiri_runtime_vk yiri_runtime_dx12)
  target_compile_definitions(yiri_push_sets_test PRIVATE YIRI_HAS_VULKAN=1)
  yiri_apply_asan(yiri_push_sets_test)
  add_test(NAME push_sets
    COMMAND ${CMAKE_COMMAND}
      -D YIRIC=$<TARGET_FILE:yiric>
      -D EXE=$<TARGET_FILE:yiri_push_sets_test>
      -D SRC_DIR=${CMAKE_SOURCE_DIR}/tests/regression/kernels
      -D OUT_DIR=${CMAKE_BINARY_DIR}/push-sets
      -D KERNELS=push-per-dispatch,push-pingpong,push-wavefront
      -D DXIL=ON
      -P ${CMAKE_SOURCE_DIR}/cmake/YiriRuntimeKernels.cmake)
  set_tests_properties(push_sets PROPERTIES LABELS "runtime"
    SKIP_REGULAR_EXPRESSION "YIRI_RUNTIME_SKIP")
  yiri_asan_test(push_sets)

  add_executable(yiri_small_dispatch_test tests/small_dispatch_test.cpp bench/accel_vk.cpp)
  target_include_directories(yiri_small_dispatch_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
  target_link_libraries(yiri_small_dispatch_test PRIVATE yiri_manifest yiri_runtime_vk yiri_runtime_dx12)
  target_compile_definitions(yiri_small_dispatch_test PRIVATE YIRI_HAS_VULKAN=1)
  yiri_apply_asan(yiri_small_dispatch_test)
  add_test(NAME small_dispatch
    COMMAND ${CMAKE_COMMAND}
      -D YIRIC=$<TARGET_FILE:yiric>
      -D EXE=$<TARGET_FILE:yiri_small_dispatch_test>
      -D SRC_DIR=${CMAKE_SOURCE_DIR}/tests/runtime
      -D OUT_DIR=${CMAKE_BINARY_DIR}/small-dispatch
      -D KERNELS=few_rays,few_rays_sort,half_read
      -D DXIL=ON
      -P ${CMAKE_SOURCE_DIR}/cmake/YiriRuntimeKernels.cmake)
  set_tests_properties(small_dispatch PROPERTIES LABELS "runtime"
    SKIP_REGULAR_EXPRESSION "YIRI_RUNTIME_SKIP")
  yiri_asan_test(small_dispatch)
endif()

if(YIRI_BUILD_VIEW AND TARGET yiri_runtime_dx12)
  add_executable(yiri_dx12_smoke
    viewer/dx12_smoke.cpp
    bench/scene.cpp
  )
  target_include_directories(yiri_dx12_smoke PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
  target_link_libraries(yiri_dx12_smoke PRIVATE yiri_manifest yiri_runtime_dx12)
  target_compile_definitions(yiri_dx12_smoke PRIVATE YIRI_HAS_DX12=1)
  yiri_apply_asan(yiri_dx12_smoke)

  add_executable(yiri_dx12_wave_smoke
    viewer/dx12_wave_smoke.cpp
    bench/scene.cpp
  )
  target_include_directories(yiri_dx12_wave_smoke PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
  target_link_libraries(yiri_dx12_wave_smoke PRIVATE yiri_manifest yiri_runtime_dx12)
  target_compile_definitions(yiri_dx12_wave_smoke PRIVATE YIRI_HAS_DX12=1)
  yiri_apply_asan(yiri_dx12_wave_smoke)

  if(DEFINED ENV{YIRI_DXC} AND EXISTS "$ENV{YIRI_DXC}")
    set(_yiri_wc_dxc "$ENV{YIRI_DXC}")
  else()
    find_program(YIRI_DXC_EXE dxc PATHS "$ENV{VULKAN_SDK}/Bin" "$ENV{VULKAN_SDK}/bin")
    set(_yiri_wc_dxc "${YIRI_DXC_EXE}")
  endif()
  if(TARGET yiric AND _yiri_wc_dxc)
    foreach(YIRI_WC wave-continue wave-continue-sort wave-continue-carried wave-continue-carried-sort wave-step-effect
        wave-trace-switch wave-trace-switch-sort wave-trace-do)
      add_test(NAME "dx12_${YIRI_WC}"
        COMMAND ${CMAKE_COMMAND}
          -D YIRIC=$<TARGET_FILE:yiric>
          -D SMOKE=$<TARGET_FILE:yiri_dx12_wave_smoke>
          -D SRC=${CMAKE_SOURCE_DIR}/tests/regression/kernels/${YIRI_WC}.yiri
          -D OUT_DIR=${CMAKE_BINARY_DIR}/dx12-wave/${YIRI_WC}
          -P ${CMAKE_SOURCE_DIR}/cmake/YiriWaveSmokeRun.cmake)
      set_tests_properties("dx12_${YIRI_WC}" PROPERTIES LABELS "runtime")
    endforeach()
    foreach(YIRI_WC wave-return-prologue wave-return-stale wave-return-loop)
      add_test(NAME "dx12_${YIRI_WC}"
        COMMAND ${CMAKE_COMMAND}
          -D YIRIC=$<TARGET_FILE:yiric>
          -D SMOKE=$<TARGET_FILE:yiri_dx12_wave_smoke>
          -D SRC=${CMAKE_SOURCE_DIR}/tests/regression/kernels/${YIRI_WC}.yiri
          -D OUT_DIR=${CMAKE_BINARY_DIR}/dx12-wave/${YIRI_WC}
          -D COST2=7
          -P ${CMAKE_SOURCE_DIR}/cmake/YiriWaveSmokeRun.cmake)
      set_tests_properties("dx12_${YIRI_WC}" PROPERTIES LABELS "runtime")
    endforeach()
  endif()

  add_executable(yiri_dx12_view
    viewer/dx12_main.cpp
    bench/scene.cpp
    bench/obj.cpp
  )
  target_include_directories(yiri_dx12_view PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
  target_link_libraries(yiri_dx12_view PRIVATE yiri_manifest yiri_runtime_dx12 dxgi)
  target_compile_definitions(yiri_dx12_view PRIVATE YIRI_HAS_DX12=1)
  yiri_apply_asan(yiri_dx12_view)

endif()

if(YIRI_BUILD_BENCH)
  add_executable(yiri_bench
    bench/main.cpp
    bench/scene.cpp
    bench/obj.cpp
    bench/accel_vk.cpp
    bench/view.cpp
    bench/dx12_validate.cpp
  )
  target_include_directories(yiri_bench PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
  target_link_libraries(yiri_bench PRIVATE yiri_manifest)
  if(TARGET yiri_runtime_vk)
    target_link_libraries(yiri_bench PRIVATE yiri_runtime_vk)
    target_compile_definitions(yiri_bench PRIVATE YIRI_HAS_VULKAN=1)
  endif()
  if(TARGET yiri_runtime_dx12)
    target_link_libraries(yiri_bench PRIVATE yiri_runtime_dx12)
    target_compile_definitions(yiri_bench PRIVATE YIRI_HAS_DX12=1)
  endif()
  option(YIRI_BENCH_BUNDLE_YIRIC "Build repo yiric before yiri_bench" OFF)
  if(YIRI_BENCH_BUNDLE_YIRIC AND TARGET yiric)
    add_dependencies(yiri_bench yiric)
  endif()
  yiri_apply_asan(yiri_bench)
  yiri_set_bin_dir(yiri_bench)

  option(YIRI_BUILD_SHADER_LAB "Build yiri_shader_lab (driver statistics, A/B timing of compiled shaders)" ${WIN32})
  if(YIRI_BUILD_SHADER_LAB)
    find_package(Vulkan QUIET)
    if(Vulkan_FOUND)
      add_executable(yiri_shader_lab bench/shader_lab.cpp)
      target_link_libraries(yiri_shader_lab PRIVATE Vulkan::Vulkan)
      if(WIN32)
        target_sources(yiri_shader_lab PRIVATE bench/shader_lab_dx12.cpp)
        target_link_libraries(yiri_shader_lab PRIVATE d3d12 dxgi dxguid)
      endif()
      set_property(TARGET yiri_shader_lab PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
      yiri_set_bin_dir(yiri_shader_lab)
    endif()
  endif()
endif()

add_executable(yiri_host_rt_test tests/host_rt_test.cpp)
target_link_libraries(yiri_host_rt_test PRIVATE yiri_host_rt)
yiri_apply_asan(yiri_host_rt_test)
add_test(NAME host_rt COMMAND yiri_host_rt_test)
yiri_asan_test(host_rt)

find_package(Threads REQUIRED)
add_executable(yiri_pool_alloc_test tests/pool_alloc_test.cpp src/pool_alloc.cpp)
target_compile_options(yiri_pool_alloc_test PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/EHsc>)
target_link_libraries(yiri_pool_alloc_test PRIVATE Threads::Threads)
yiri_apply_asan(yiri_pool_alloc_test)
add_test(NAME pool_alloc COMMAND yiri_pool_alloc_test)
yiri_asan_test(pool_alloc)

add_executable(yiri_host_plan_sample ${CMAKE_SOURCE_DIR}/samples/host-plan/main.cpp)
target_link_libraries(yiri_host_plan_sample PRIVATE yiri_manifest)
yiri_apply_asan(yiri_host_plan_sample)
add_test(NAME host_plan_sample
  COMMAND yiri_host_plan_sample ${CMAKE_SOURCE_DIR}/samples/host-plan/fixture.yiri.json 64)
yiri_asan_test(host_plan_sample)
add_test(NAME host_plan_sample_bad_count
  COMMAND yiri_host_plan_sample ${CMAKE_SOURCE_DIR}/samples/host-plan/fixture.yiri.json abc)
add_test(NAME host_plan_sample_bad_width
  COMMAND yiri_host_plan_sample ${CMAKE_SOURCE_DIR}/samples/host-plan/fixture.yiri.json 64 4294967296)
set_tests_properties(host_plan_sample_bad_count host_plan_sample_bad_width PROPERTIES
  PASS_REGULAR_EXPRESSION "usage: yiri_host_plan")
yiri_asan_test(host_plan_sample_bad_count)
yiri_asan_test(host_plan_sample_bad_width)

add_executable(yiri_render_png_test tests/render_png_test.cpp ${CMAKE_SOURCE_DIR}/samples/render/image.cpp)
yiri_apply_asan(yiri_render_png_test)
add_test(NAME render_sample_png COMMAND yiri_render_png_test)
yiri_asan_test(render_sample_png)
if(TARGET yiric)
  foreach(_scene pool europa)
    set(_name render_sample_kernel)
    if(_scene STREQUAL "europa")
      set(_name render_sample_kernel_europa)
    endif()
    add_test(NAME ${_name} COMMAND ${CMAKE_COMMAND}
      -D YIRIC=$<TARGET_FILE:yiric> -D SRC=${CMAKE_SOURCE_DIR}/samples/render/${_scene}.yiri
      -D OUT_DIR=${CMAKE_BINARY_DIR}/render-sample/check-${_scene} -P ${CMAKE_SOURCE_DIR}/cmake/YiriRenderSampleCheck.cmake)
    yiri_asan_test(${_name})
  endforeach()
endif()
if(TARGET yiri_runtime_vk AND TARGET yiric)
  add_subdirectory(${CMAKE_SOURCE_DIR}/samples/render ${CMAKE_BINARY_DIR}/render-sample)
  yiri_apply_asan(yiri_render)
  yiri_set_bin_dir(yiri_render)
  foreach(_scene pool europa)
    set(_name render_sample)
    if(_scene STREQUAL "europa")
      set(_name render_sample_europa)
    endif()
    add_test(NAME ${_name} COMMAND ${CMAKE_COMMAND}
      -D RENDER=$<TARGET_FILE:yiri_render> -D SCENE=${_scene} -D OUT_DIR=${CMAKE_BINARY_DIR}/render-sample/runtime-${_scene}
      -P ${CMAKE_SOURCE_DIR}/cmake/YiriRenderSampleCheck.cmake)
    set_tests_properties(${_name} PROPERTIES LABELS "runtime" SKIP_REGULAR_EXPRESSION "YIRI_RUNTIME_SKIP")
    yiri_asan_test(${_name})
  endforeach()
endif()

if(NOT YIRI_ASAN AND NOT YIRI_UBSAN)
  if(TARGET yiri_runtime_vk)
    set(_pkg_vk 1)
  else()
    set(_pkg_vk 0)
  endif()
  add_test(NAME package_consume COMMAND ${CMAKE_COMMAND}
    -D BUILD=${CMAKE_BINARY_DIR} -D CONFIG=$<CONFIG> -D SOURCE=${CMAKE_SOURCE_DIR}
    -D OUT=${CMAKE_BINARY_DIR}/package-consume -D GENERATOR=${CMAKE_GENERATOR} -D PLATFORM=${CMAKE_GENERATOR_PLATFORM}
    -D TOOLSET=${CMAKE_GENERATOR_TOOLSET} -D CXX=$<$<NOT:$<BOOL:${CMAKE_CONFIGURATION_TYPES}>>:${CMAKE_CXX_COMPILER}>
    -D HAS_VK=${_pkg_vk} -P ${CMAKE_SOURCE_DIR}/cmake/YiriPackageCheck.cmake)
endif()

if(TARGET yiric)
  add_test(NAME version_binaries
    COMMAND ${CMAKE_COMMAND}
      -D YIRIC=$<TARGET_FILE:yiric>
      -D YIRI=$<TARGET_FILE:yiri>
      -D VERSION_FILE=${CMAKE_SOURCE_DIR}/VERSION
      -D LANGUAGE=${YIRI_LANGUAGE_VERSION}
      -P ${CMAKE_SOURCE_DIR}/cmake/YiriVersionCheck.cmake)
  yiri_asan_test(version_binaries)

  if(YIRI_NODE_EXE)
    add_test(NAME mutation_corpus
      COMMAND "${YIRI_NODE_EXE}" "${CMAKE_SOURCE_DIR}/tools/mutation-corpus.mjs"
      WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    set_tests_properties(mutation_corpus PROPERTIES
      ENVIRONMENT "YIRIC=$<TARGET_FILE:yiric>")
    yiri_asan_test(mutation_corpus)
  else()
    message(STATUS "yiri gates: node not found; mutation_corpus is not registered")
  endif()

  set(_ym ${CMAKE_SOURCE_DIR}/cmake/YiriManagerCheck.cmake)
  function(yiri_manager_test name)
    cmake_parse_arguments(T "" "CASE;SRC;JSON;SRC_DIR" "" ${ARGN})
    add_test(NAME "yiri.${name}"
      COMMAND ${CMAKE_COMMAND}
        -D YIRI=$<TARGET_FILE:yiri>
        -D YIRIC=$<TARGET_FILE:yiric>
        -D CASE=${T_CASE}
        -D SRC=${T_SRC}
        -D JSON=${T_JSON}
        -D SRC_DIR=${T_SRC_DIR}
        -D OUT_DIR=${CMAKE_BINARY_DIR}/yiri-cli/${name}
        -P ${_ym})
    set_tests_properties(yiri.${name} PROPERTIES LABELS "cli")
    yiri_asan_test("yiri.${name}")
  endfunction()
  yiri_manager_test(check_ok CASE check_ok
    SRC ${CMAKE_SOURCE_DIR}/tests/regression/cli/ok_kernel.yiri)
  yiri_manager_test(check_fail CASE check_fail
    SRC ${CMAKE_SOURCE_DIR}/tests/regression/cli/bad_kernel.yiri)
  yiri_manager_test(validate CASE validate
    JSON ${CMAKE_SOURCE_DIR}/samples/host-plan/fixture.yiri.json)
  yiri_manager_test(plan CASE plan
    JSON ${CMAKE_SOURCE_DIR}/samples/host-plan/fixture.yiri.json)
  yiri_manager_test(list CASE list
    JSON ${CMAKE_SOURCE_DIR}/samples/host-plan/fixture.yiri.json)
  yiri_manager_test(init CASE init)
  yiri_manager_test(compile_dir CASE compile_dir
    SRC_DIR ${CMAKE_SOURCE_DIR}/tests/regression/yiri-cli/compile-dir)
  yiri_manager_test(compile_dir_import CASE compile_dir_import)
  yiri_manager_test(outputs_apart CASE outputs_apart)
  yiri_manager_test(compile_dir_check CASE compile_dir_check)
  yiri_manager_test(failures_say_so CASE failures_say_so)
  yiri_manager_test(plan_capacity CASE plan_capacity
    SRC_DIR ${CMAKE_SOURCE_DIR}/tests/regression/schedule)
  yiri_manager_test(plan_bounces CASE plan_bounces
    JSON ${CMAKE_SOURCE_DIR}/tests/conformance/kernels/examples/wavefront-sort/wavefront-sort.yiri.json)
  yiri_manager_test(compile_dir_flags CASE compile_dir_flags
    SRC_DIR ${CMAKE_SOURCE_DIR}/tests/regression/yiri-cli/compile-dir)
  yiri_manager_test(forward_args CASE forward_args)
  yiri_manager_test(doctor_path CASE doctor_path)
  yiri_manager_test(doctor CASE doctor)
  if(WIN32)
    yiri_manager_test(install_registry CASE install_registry
      SRC ${CMAKE_CURRENT_SOURCE_DIR}/cli/yiri-file.ico)
    yiri_manager_test(uninstall_self CASE uninstall_self)
  else()
    yiri_manager_test(install_env CASE install_env)
  endif()
  yiri_manager_test(help CASE help)
  yiri_manager_test(subcommand_help CASE subcommand_help)
  yiri_manager_test(ignored_arguments CASE ignored_arguments)
  yiri_manager_test(odd_input CASE odd_input
    SRC ${CMAKE_SOURCE_DIR}/tests/regression/cli/ok_kernel.yiri
    JSON ${CMAKE_SOURCE_DIR}/samples/host-plan/fixture.yiri.json)
  yiri_manager_test(install_over_running CASE install_over_running)
  yiri_manager_test(install_foreign_env CASE install_foreign_env)
  yiri_manager_test(unknown_command CASE unknown_command
    SRC ${CMAKE_SOURCE_DIR}/tests/regression/cli/ok_kernel.yiri)
  yiri_manager_test(source_inspect CASE source_inspect
    SRC_DIR ${CMAKE_SOURCE_DIR}/tests/regression/cli)
  yiri_manager_test(plan_args CASE plan_args
    JSON ${CMAKE_SOURCE_DIR}/samples/host-plan/fixture.yiri.json)
  if(NOT WIN32 OR YIRI_WIN_UTF8_MANIFEST)
    yiri_manager_test(utf8_path CASE utf8_path
      SRC ${CMAKE_SOURCE_DIR}/tests/regression/cli/ok_kernel.yiri)
  endif()
endif()

if(TARGET yiri_runtime_vk AND TARGET yiric)
  add_executable(yiri_texture3d_test tests/texture3d_test.cpp)
  target_link_libraries(yiri_texture3d_test PRIVATE yiri_runtime_vk)
  set(_yiri_t3d_dxil OFF)
  if(TARGET yiri_runtime_dx12)
    target_link_libraries(yiri_texture3d_test PRIVATE yiri_runtime_dx12)
    target_compile_definitions(yiri_texture3d_test PRIVATE YIRI_TEX3D_DX12=1)
    set(_yiri_t3d_dxil ON)
  endif()
  yiri_apply_asan(yiri_texture3d_test)
  add_test(NAME texture3d
    COMMAND ${CMAKE_COMMAND}
      -D YIRIC=$<TARGET_FILE:yiric>
      -D EXE=$<TARGET_FILE:yiri_texture3d_test>
      -D SRC_DIR=${CMAKE_SOURCE_DIR}/tests/runtime
      -D OUT_DIR=${CMAKE_BINARY_DIR}/texture3d
      -D KERNELS=tex3d_write,tex3d_read,buffer_len
      -D DXIL=${_yiri_t3d_dxil}
      -P ${CMAKE_SOURCE_DIR}/cmake/YiriRuntimeKernels.cmake)
  set_tests_properties(texture3d PROPERTIES LABELS "runtime"
    SKIP_REGULAR_EXPRESSION "YIRI_RUNTIME_SKIP")
  yiri_asan_test(texture3d)
endif()

yiri_static_runtime(yiric yiri)
