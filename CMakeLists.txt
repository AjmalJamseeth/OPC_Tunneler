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

set(SPANCOM_VARIANT "" CACHE STRING "Build variant: legacy, modern, or com32 (the modern build's 32-bit parts, ADR-0026)")
set_property(CACHE SPANCOM_VARIANT PROPERTY STRINGS legacy modern com32)
if(NOT SPANCOM_VARIANT STREQUAL "legacy" AND NOT SPANCOM_VARIANT STREQUAL "modern"
   AND NOT SPANCOM_VARIANT STREQUAL "com32")
  message(FATAL_ERROR "Set SPANCOM_VARIANT to legacy, modern or com32 (use a preset).")
endif()

option(SPANCOM_ANALYZE "Run the compiler's static analysis (/analyze) as errors" OFF)
option(SPANCOM_ASAN "Build with AddressSanitizer (modern variant only)" OFF)

if(SPANCOM_VARIANT STREQUAL "legacy" AND NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
  message(FATAL_ERROR "The legacy variant is x86 only (use -A Win32).")
endif()
if(SPANCOM_VARIANT STREQUAL "modern" AND NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
  message(FATAL_ERROR "The modern variant is x64 (use -A x64).")
endif()
if(SPANCOM_VARIANT STREQUAL "com32" AND NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
  message(FATAL_ERROR "The com32 variant is x86 (use -A Win32).")
endif()
if(SPANCOM_ASAN AND SPANCOM_VARIANT STREQUAL "legacy")
  message(FATAL_ERROR "AddressSanitizer is used with the modern variant only.")
endif()

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(SpanComCompilerFlags)

if(SPANCOM_VARIANT STREQUAL "com32")
  # Only the modern build's 32-bit parts (WP-2.10, ADR-0026): the helper and
  # the 32-bit in-process test server. No TLS, no service.
  add_subdirectory(src/opc)
  add_subdirectory(src/com32)
  enable_testing()
  add_subdirectory(tests/com32)
  return()
endif()

include(SpanComMbedTls)

# Where both builds find the 32-bit parts: the modern build uses the helper,
# and the tests of both use the 32-bit in-process test server (built first by
# build.cmd).
set(SPANCOM_COM32_DIR "${PROJECT_SOURCE_DIR}/build/modern-com32" CACHE PATH
    "Build tree of the modern-com32 preset (WP-2.10)")

add_subdirectory(src)

enable_testing()
add_subdirectory(tests)
