# Compiler and linker settings shared by every target (Part 3, 5.2; CLAUDE.md
# coding rules). Applied through the interface target spancom_build_flags.

set(CMAKE_CXX_STANDARD 14)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Static C and C++ run-time in every configuration (PLT-004).
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_library(spancom_build_flags INTERFACE)

target_compile_options(spancom_build_flags INTERFACE
  /W4           # high warning level
  /WX           # warnings are errors
  /permissive-  # standard conformance
  /utf-8        # source and execution character set
  /Zc:__cplusplus
  /Zc:inline
  /EHsc         # C++ exceptions inside the process only; never across COM
  /sdl          # additional security checks
  /guard:cf     # control-flow guard
  /Zi           # debug information in a separate file, also for release
)

target_link_options(spancom_build_flags INTERFACE
  /WX
  /DEBUG
  /GUARD:CF
  /DYNAMICBASE
  /NXCOMPAT
  $<$<NOT:$<CONFIG:Debug>>:/OPT:REF>
  $<$<NOT:$<CONFIG:Debug>>:/OPT:ICF>
)

target_compile_definitions(spancom_build_flags INTERFACE
  UNICODE
  _UNICODE
  WIN32_LEAN_AND_MEAN
  NOMINMAX
  SPANCOM_VARIANT_NAME="${SPANCOM_VARIANT}"
)

if(SPANCOM_VARIANT STREQUAL "legacy")
  # Oldest firm target: Windows Server 2008 SP2 / Vista SP2 (Part 2, D3).
  # The headers then hide every function newer than that system.
  target_compile_definitions(spancom_build_flags INTERFACE
    _WIN32_WINNT=0x0600
    WINVER=0x0600
    NTDDI_VERSION=0x06000200
    SPANCOM_LEGACY=1)
  target_link_options(spancom_build_flags INTERFACE /SAFESEH)
  set(SPANCOM_SUBSYSTEM_VERSION "6.00")
else()
  target_compile_definitions(spancom_build_flags INTERFACE
    _WIN32_WINNT=0x0A00
    WINVER=0x0A00
    NTDDI_VERSION=0x0A000000
    SPANCOM_MODERN=1)
  if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    target_link_options(spancom_build_flags INTERFACE /CETCOMPAT)
  else()
    # com32 (x86): the same safe exception handlers as the legacy build.
    target_link_options(spancom_build_flags INTERFACE /SAFESEH)
  endif()
  set(SPANCOM_SUBSYSTEM_VERSION "6.00")
endif()

if(SPANCOM_ANALYZE)
  # Static analysis; with /WX its warnings are errors.
  target_compile_options(spancom_build_flags INTERFACE /analyze)
  if(MSVC_VERSION GREATER_EQUAL 1920)
    # Not known to v141: do not analyse system headers.
    target_compile_options(spancom_build_flags INTERFACE /analyze:external-)
  endif()
endif()

if(SPANCOM_ASAN)
  target_compile_options(spancom_build_flags INTERFACE /fsanitize=address)
  target_compile_definitions(spancom_build_flags INTERFACE SPANCOM_ASAN=1)
  # Incompatible with AddressSanitizer.
  target_link_options(spancom_build_flags INTERFACE /INCREMENTAL:NO)
endif()

# Helper: give a console executable the sub-system version of the oldest
# target. With SHIPPED, register it for the run-time import checks.
function(spancom_console_executable target)
  cmake_parse_arguments(arg "SHIPPED" "" "" ${ARGN})
  target_link_options(${target} PRIVATE
    "/SUBSYSTEM:CONSOLE,${SPANCOM_SUBSYSTEM_VERSION}")
  if(arg_SHIPPED)
    set_property(GLOBAL APPEND PROPERTY SPANCOM_SHIPPED_TARGETS ${target})
  endif()
endfunction()

# The same for a windowed executable (the configuration tool, WP-4.2).
function(spancom_gui_executable target)
  cmake_parse_arguments(arg "SHIPPED" "" "" ${ARGN})
  target_link_options(${target} PRIVATE
    "/SUBSYSTEM:WINDOWS,${SPANCOM_SUBSYSTEM_VERSION}")
  if(arg_SHIPPED)
    set_property(GLOBAL APPEND PROPERTY SPANCOM_SHIPPED_TARGETS ${target})
  endif()
endfunction()
