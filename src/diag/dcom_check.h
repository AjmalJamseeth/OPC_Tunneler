// DCOM-hardening checker (M-11, DGN-004, WP-4.7, ADR-0039). Reads the System
// log and one registry value; never writes either. Facts:
// tests/citations/kb5004442-dcom-hardening.md.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/error.h"
#include "diag/preflight.h"

namespace spancom {
namespace diag {

// One System-log record of the three hardening events.
struct DcomEvent {
    std::uint32_t id = 0;          // 10036, 10037 or 10038
    std::uint64_t time_utc = 0;    // FILETIME units
    std::vector<std::wstring> strings;  // the record's insertion strings
};

// The registry value RequireIntegrityActivationAuthenticationLevel.
struct DcomSetting {
    bool present = false;
    std::uint32_t value = 0;
};

// What is known about the computer for the analysis.
struct DcomContext {
    bool logs_events = true;  // false on Server 2008, 2008 R2, 2012 (and Vista, 7, 8)
    unsigned days = 7;
};

// The findings (area "DCOM") from the records and the setting.
std::vector<Finding> analyse_dcom(const std::vector<DcomEvent>& events, const DcomSetting& setting,
                                  const DcomContext& context);

// The three events from the source "DistributedCOM" in the System log, newer
// than since_utc, at most max_events (newest first).
Result<std::vector<DcomEvent>> read_dcom_events(std::uint64_t since_utc, std::size_t max_events = 1000);
DcomSetting read_dcom_setting();
// Whether this Windows version writes the events (6.3, Windows 8.1 /
// Server 2012 R2, and later).
bool system_logs_dcom_events();

// All of it, for the last days.
std::vector<Finding> check_dcom(unsigned days);

}  // namespace diag
}  // namespace spancom
