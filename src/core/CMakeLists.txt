# M-02 core library. WP-0.1 holds only the version information.
add_library(spancom_core STATIC
  version.cpp
  version.h
)
target_include_directories(spancom_core PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(spancom_core PRIVATE spancom_build_flags)
target_compile_definitions(spancom_core PRIVATE
  SPANCOM_VERSION_STRING="${PROJECT_VERSION}")
