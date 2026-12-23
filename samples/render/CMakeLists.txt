cmake_minimum_required(VERSION 3.20)
project(yiri_render_sample LANGUAGES CXX)

if(NOT TARGET yiri::runtime_vk)
  find_package(yiri CONFIG REQUIRED COMPONENTS runtime_vk)
endif()

if(TARGET yiric)
  set(_yiric $<TARGET_FILE:yiric>)
else()
  find_program(YIRIC_EXE yiric HINTS "${yiri_DIR}/../../../bin" "$ENV{HOME}/.yiri/bin" "$ENV{USERPROFILE}/.yiri/bin" REQUIRED)
  set(_yiric "${YIRIC_EXE}")
endif()

set(_kernels "${CMAKE_CURRENT_BINARY_DIR}/kernels")
set(_modules "${CMAKE_CURRENT_SOURCE_DIR}/layout.yiri" "${CMAKE_CURRENT_SOURCE_DIR}/optics.yiri")

foreach(_scene pool europa)
  file(MAKE_DIRECTORY "${_kernels}/${_scene}")
  foreach(_schedule megakernel wavefront)
    if(_schedule STREQUAL "wavefront")
      set(_flag auto)
    else()
      set(_flag megakernel)
    endif()
    add_custom_command(
      OUTPUT "${_kernels}/${_scene}/${_schedule}.yiri.json"
      COMMAND ${_yiric} "${CMAKE_CURRENT_SOURCE_DIR}/${_scene}.yiri" --schedule ${_flag} --fp-contract off --deny-warnings
              -o "${_kernels}/${_scene}/${_schedule}"
      DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/${_scene}.yiri" ${_modules} ${_yiric}
      VERBATIM)
    list(APPEND _manifests "${_kernels}/${_scene}/${_schedule}.yiri.json")
  endforeach()
endforeach()

add_executable(yiri_render main.cpp renderer.cpp accel.cpp scene.cpp europa.cpp landscape.cpp jupiter.cpp noise.cpp mesh.cpp image.cpp
  ${_manifests})
find_package(Threads REQUIRED)
target_link_libraries(yiri_render PRIVATE yiri::runtime_vk Threads::Threads)
target_compile_features(yiri_render PRIVATE cxx_std_20)
target_compile_definitions(yiri_render PRIVATE YIRI_RENDER_KERNELS="${_kernels}")
if(MSVC)
  if(NOT TARGET yiric)
    target_compile_options(yiri_render PRIVATE /source-charset:utf-8)
  endif()
  target_link_options(yiri_render PRIVATE /DELAYLOAD:vulkan-1.dll)
  target_link_libraries(yiri_render PRIVATE delayimp)
endif()
