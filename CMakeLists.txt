# SpanCOM OPC Tunneler — one CMake project, two builds (Part 2, 6.3; Part 3, 5.2).
# Use the presets in CMakePresets.json; build.cmd builds and tests both.
cmake_minimum_required(VERSION 3.22)

project(SpanComOpcTunneler
  VERSION 0.1.0
  DESCRIPTION "SpanCOM OPC Tunneler"
  LANGUAGES C CXX)

if(NOT MSVC)
  message(FATAL_ERROR "SpanCOM OPC Tunneler is built with the Microsoft compiler only.")
endif()

set(SPANCOM_VARIANT "" CACHE STRING "Build variant: legacy or modern")
set_property(CACHE SPANCOM_VARIANT PROPERTY STRINGS legacy modern)
if(NOT SPANCOM_VARIANT STREQUAL "legacy" AND NOT SPANCOM_VARIANT STREQUAL "modern")
  message(FATAL_ERROR "Set SPANCOM_VARIANT to legacy or modern (use a preset).")
endif()

option(SPANCOM_ANALYZE "Run the compiler's static analysis (/analyze) as errors" OFF)
option(SPANCOM_ASAN "Build with AddressSanitizer (modern variant only)" OFF)

if(SPANCOM_VARIANT STREQUAL "legacy" AND NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
  message(FATAL_ERROR "The legacy variant is x86 only (use -A Win32).")
endif()
if(SPANCOM_VARIANT STREQUAL "modern" AND NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
  message(FATAL_ERROR "The modern variant is x64 (use -A x64).")
endif()
if(SPANCOM_ASAN AND SPANCOM_VARIANT STREQUAL "legacy")
  message(FATAL_ERROR "AddressSanitizer is used with the modern variant only.")
endif()

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(SpanComCompilerFlags)
include(SpanComMbedTls)

add_subdirectory(src)

enable_testing()
add_subdirectory(tests)
