#include "diag/dcom_check.h"

namespace spancom {
namespace diag {

std::vector<Finding> analyse_dcom(const std::vector<DcomEvent>& events, const DcomSetting& setting,
                                  const DcomContext& context) {
    (void)events;
    (void)setting;
    (void)context;
    return std::vector<Finding>();  // WP-4.7 sub-task 3
}

Result<std::vector<DcomEvent>> read_dcom_events(std::uint64_t since_utc, std::size_t max_events) {
    (void)since_utc;
    (void)max_events;
    return Error(ErrorCode::internal, "not yet");  // sub-task 3
}

DcomSetting read_dcom_setting() { return DcomSetting(); }
bool system_logs_dcom_events() { return true; }
std::vector<Finding> check_dcom(unsigned days) {
    (void)days;
    return std::vector<Finding>();
}

}  // namespace diag
}  // namespace spancom
