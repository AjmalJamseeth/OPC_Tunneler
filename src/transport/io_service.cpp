// Stub (WP-1.2 sub-task 2): tests must fail until sub-task 4.
#include "transport/io_service.h"

namespace spancom {
namespace transport {

WinsockScope::WinsockScope() : ok_(false) {}
WinsockScope::~WinsockScope() {}
IoOperation::IoOperation() : overlapped() {}
IoService::IoService() : outstanding_(0), running_(false) {}
IoService::~IoService() {}
Error IoService::start(unsigned) { return Error(ErrorCode::internal, "stub"); }
void IoService::stop(unsigned) {}
Error IoService::attach(std::uintptr_t) { return Error(ErrorCode::internal, "stub"); }
void IoService::post(std::function<void()>) {}
void IoService::worker() {}

}  // namespace transport
}  // namespace spancom
