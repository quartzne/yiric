function(yiri_apply_bootstrap_cxx_flags tgt)
  if(MSVC)
    target_compile_options(${tgt} PRIVATE /W3 /EHsc /wd4101 /utf-8)
  else()
    target_compile_options(${tgt} PRIVATE -Wno-parentheses-equality -Wno-unused-value)
  endif()
endfunction()

function(yiri_set_bin_dir tgt)
  set_target_properties(${tgt} PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO "${CMAKE_BINARY_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL "${CMAKE_BINARY_DIR}"
  )
endfunction()

function(yiri_big_stack tgt)
  if(MINGW)
    target_link_options(${tgt} PRIVATE "LINKER:--stack,67108864")
  elseif(WIN32)
    target_link_options(${tgt} PRIVATE "LINKER:/STACK:67108864")
  elseif(APPLE)
    target_link_options(${tgt} PRIVATE "LINKER:-stack_size,0x4000000")
  else()
    target_sources(${tgt} PRIVATE "${CMAKE_SOURCE_DIR}/cpp/src/big_stack.cpp")
  endif()
endfunction()

function(yiri_add_bootstrap)
  add_library(yiri_host_rt STATIC cpp/src/host_rt.cpp)
  target_include_directories(yiri_host_rt PUBLIC cpp/include)

  add_library(yiri_seed_core STATIC
    cpp/src/lexparse.cpp
    cpp/src/host_emit.cpp
    cpp/src/driver.cpp
    cpp/src/ty.cpp
  )
  target_include_directories(yiri_seed_core PUBLIC cpp/include)
  target_link_libraries(yiri_seed_core PUBLIC yiri_host_rt)
  yiri_apply_asan(yiri_seed_core)

  add_executable(yiric_seed cpp/src/main.cpp)
  target_link_libraries(yiric_seed PRIVATE yiri_seed_core)
  yiri_apply_bootstrap_cxx_flags(yiric_seed)
  yiri_apply_asan(yiric_seed)
  yiri_set_bin_dir(yiric_seed)

  set(YIRI_COMPILER_MAIN "${CMAKE_SOURCE_DIR}/selfhost/compiler/main.yiri")
  file(GLOB YIRI_COMPILER_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_SOURCE_DIR}/selfhost/compiler/*.yiri")

  add_custom_command(
    OUTPUT "${YIRI_BOOTSTRAP_DIR}/stage1.cpp"
    COMMAND yiric_seed "${YIRI_COMPILER_MAIN}" --target cpp
            -o "${YIRI_BOOTSTRAP_DIR}/stage1.cpp"
    DEPENDS yiric_seed ${YIRI_COMPILER_SOURCES}
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    VERBATIM
  )
  set_source_files_properties("${YIRI_BOOTSTRAP_DIR}/stage1.cpp" PROPERTIES GENERATED TRUE)

  add_executable(yiric_stage1 "${YIRI_BOOTSTRAP_DIR}/stage1.cpp"
    "${CMAKE_SOURCE_DIR}/cpp/src/yiric_end.cpp" "${CMAKE_SOURCE_DIR}/cpp/src/pool_alloc.cpp")
  target_include_directories(yiric_stage1 PRIVATE "${CMAKE_SOURCE_DIR}/cpp/include")
  target_link_libraries(yiric_stage1 PRIVATE yiri_host_rt)
  yiri_apply_bootstrap_cxx_flags(yiric_stage1)
  yiri_big_stack(yiric_stage1)
  yiri_set_bin_dir(yiric_stage1)

  add_custom_command(
    OUTPUT "${YIRI_BOOTSTRAP_DIR}/stage2.cpp"
    COMMAND yiric_stage1 "${YIRI_COMPILER_MAIN}" --target cpp
            -o "${YIRI_BOOTSTRAP_DIR}/stage2.cpp"
    DEPENDS yiric_stage1 ${YIRI_COMPILER_SOURCES}
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    VERBATIM
  )
  set_source_files_properties("${YIRI_BOOTSTRAP_DIR}/stage2.cpp" PROPERTIES GENERATED TRUE)

  add_custom_command(
    OUTPUT "${YIRI_BOOTSTRAP_DIR}/fixed_point.stamp"
    COMMAND ${CMAKE_COMMAND} -E compare_files
            "${YIRI_BOOTSTRAP_DIR}/stage1.cpp"
            "${YIRI_BOOTSTRAP_DIR}/stage2.cpp"
    COMMAND ${CMAKE_COMMAND} -E touch "${YIRI_BOOTSTRAP_DIR}/fixed_point.stamp"
    DEPENDS "${YIRI_BOOTSTRAP_DIR}/stage1.cpp" "${YIRI_BOOTSTRAP_DIR}/stage2.cpp"
    VERBATIM
  )

  add_custom_target(bootstrap_fixed_point DEPENDS "${YIRI_BOOTSTRAP_DIR}/fixed_point.stamp")

  add_executable(yiric "${YIRI_BOOTSTRAP_DIR}/stage2.cpp"
    "${CMAKE_SOURCE_DIR}/cpp/src/yiric_end.cpp" "${CMAKE_SOURCE_DIR}/cpp/src/pool_alloc.cpp")
  add_dependencies(yiric bootstrap_fixed_point)
  target_include_directories(yiric PRIVATE "${CMAKE_SOURCE_DIR}/cpp/include")
  target_link_libraries(yiric PRIVATE yiri_host_rt)
  yiri_apply_bootstrap_cxx_flags(yiric)
  yiri_big_stack(yiric)
  yiri_apply_asan(yiric)
  set_target_properties(yiric PROPERTIES OUTPUT_NAME yiric)
  yiri_set_bin_dir(yiric)
endfunction()
