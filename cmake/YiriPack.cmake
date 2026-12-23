include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

function(yiri_add_pack)
  foreach(_library yiri_manifest yiri_runtime_vk yiri_runtime_dx12)
    if(TARGET ${_library})
      set_target_properties(${_library} PROPERTIES POSITION_INDEPENDENT_CODE ON)
      if(WIN32)
        set_target_properties(${_library} PROPERTIES DEBUG_POSTFIX d)
      endif()
    endif()
  endforeach()

  install(TARGETS yiric yiri
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    COMPONENT runtime
  )

  install(TARGETS yiri_manifest
    EXPORT yiriTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR} COMPONENT devel
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR} COMPONENT devel
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR} COMPONENT devel
    INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
  )

  install(FILES
    cpp/include/yiri/manifest.hpp
    cpp/include/yiri/runtime.hpp
    cpp/include/yiri/image_formats.inc
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/yiri
    COMPONENT devel
  )

  set(YIRI_EXPORT_VK 0)
  if(TARGET yiri_runtime_vk)
    set(YIRI_EXPORT_VK 1)
    install(TARGETS yiri_runtime_vk
      EXPORT yiriTargets
      ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR} COMPONENT devel
      LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR} COMPONENT devel
      INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
    )
    install(FILES cpp/include/yiri/runtime_vk.hpp
      DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/yiri
      COMPONENT devel
    )
  endif()

  if(TARGET yiri_runtime_dx12)
    install(TARGETS yiri_runtime_dx12
      EXPORT yiriTargets
      ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR} COMPONENT devel
      LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR} COMPONENT devel
      INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
    )
    install(FILES cpp/include/yiri/runtime_dx12.hpp
      DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/yiri
      COMPONENT devel
    )
  endif()

  install(FILES
    schema/yiri-manifest-v1.schema.json
    DESTINATION ${CMAKE_INSTALL_DATADIR}/yiri/schema
    COMPONENT devel
  )

  install(FILES
    README.md README.ko.md README.ja.md
    CHANGELOG.md CHANGELOG.ko.md CHANGELOG.ja.md
    LICENSE NOTICE.md VERSION AGENTS.md
    DESTINATION ${CMAKE_INSTALL_DOCDIR}
    COMPONENT devel
  )
  install(DIRECTORY docs examples samples schema
    DESTINATION ${CMAKE_INSTALL_DOCDIR}
    COMPONENT devel
  )
  install(DIRECTORY bench/kernels
    DESTINATION ${CMAKE_INSTALL_DOCDIR}/bench
    COMPONENT devel
  )
  install(FILES
    lib/yiri-Denoiser/README.md lib/yiri-Denoiser/README.ko.md lib/yiri-Denoiser/README.ja.md
    DESTINATION ${CMAKE_INSTALL_DOCDIR}/lib/yiri-Denoiser
    COMPONENT devel
  )
  install(DIRECTORY tools/vscode-yiri
    DESTINATION ${CMAKE_INSTALL_DOCDIR}/tools
    COMPONENT devel
    PATTERN "out" EXCLUDE
    PATTERN "*.vsix" EXCLUDE
  )

  install(EXPORT yiriTargets
    FILE yiri-targets.cmake
    NAMESPACE yiri::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/yiri
    COMPONENT devel
  )

  configure_package_config_file(
    ${CMAKE_SOURCE_DIR}/cmake/yiri-config.cmake.in
    ${CMAKE_BINARY_DIR}/yiri-config.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/yiri
  )

  write_basic_package_version_file(
    ${CMAKE_BINARY_DIR}/yiri-config-version.cmake
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion
  )

  install(FILES
    ${CMAKE_BINARY_DIR}/yiri-config.cmake
    ${CMAKE_BINARY_DIR}/yiri-config-version.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/yiri
    COMPONENT devel
  )
endfunction()
