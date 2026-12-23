cmake_minimum_required(VERSION 3.20)
file(STRINGS "${CMAKE_SOURCE_DIR}/VERSION" YIRI_VERSION LIMIT_COUNT 1)
project(yiri VERSION ${YIRI_VERSION} LANGUAGES CXX)
set(YIRI_LANGUAGE_VERSION "1")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
if(MSVC)
  add_compile_options(/utf-8)
endif()

option(YIRI_BUILD_BENCH "Build GPU bench runner" ON)
option(YIRI_BUILD_VIEW "Build the live Vulkan viewer (Windows)" ON)
option(YIRI_BUILD_RUNTIME "Build Vulkan/D3D12 reference runtimes" ON)
option(YIRI_ASAN "Build with AddressSanitizer" OFF)
option(YIRI_UBSAN "Build with UndefinedBehaviorSanitizer (non-MSVC)" OFF)
option(YIRI_BUILD_JIT "Build host-profile interpreter yiri_jit (experimental)" OFF)

include(cmake/YiriSanitize.cmake)
if(YIRI_ASAN)
  yiri_enable_asan()
endif()
if(YIRI_UBSAN)
  yiri_enable_ubsan()
endif()

set(YIRI_BOOTSTRAP_DIR "${CMAKE_BINARY_DIR}/bootstrap")
file(MAKE_DIRECTORY "${YIRI_BOOTSTRAP_DIR}")

include(cmake/YiriBootstrap.cmake)
include(cmake/YiriConformance.cmake)
include(cmake/YiriInventory.cmake)
include(cmake/YiriPack.cmake)
include(cmake/YiriStaticRuntime.cmake)
include(cmake/YiriUtf8.cmake)

enable_testing()

find_program(YIRI_NODE_EXE NAMES node nodejs)

yiri_add_bootstrap()
yiri_add_conformance()
add_subdirectory(cpp)
yiri_add_pack()
yiri_embed_utf8_manifests()

yiri_gate_inventory()
