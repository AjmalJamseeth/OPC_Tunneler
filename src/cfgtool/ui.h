// Configuration tool, windows (M-13, WP-4.2; Part 2, 7.1). Plain Win32 with
// common controls version 5, as present on the oldest target.
#pragma once

#include <string>

#include <windows.h>

namespace spancom {
namespace cfgtool {

struct ToolOptions {
    std::wstring root;          // data root; empty for the default
    std::wstring service_name;  // empty for the product's service name
    bool self_test = false;     // build every tab hidden, then end (0: all built)
};

// Runs the tool until its window is closed; returns the process exit code.
int run_tool(HINSTANCE instance, const ToolOptions& options);

}  // namespace cfgtool
}  // namespace spancom
