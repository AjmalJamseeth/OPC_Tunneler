// Stub (WP-1.3 sub-task 2): tests must fail until sub-task 3.
#include "security/identity.h"

namespace spancom {
namespace security {

NodeIdentity::NodeIdentity() {}
NodeIdentity::~NodeIdentity() {}
void NodeIdentity::PkDeleter::operator()(mbedtls_pk_context*) const {}
void NodeIdentity::CrtDeleter::operator()(mbedtls_x509_crt*) const {}
Result<std::shared_ptr<NodeIdentity>> NodeIdentity::create(const std::string&) {
    return Error(ErrorCode::internal, "stub");
}
Result<std::shared_ptr<NodeIdentity>> NodeIdentity::load(const std::wstring&) {
    return Error(ErrorCode::internal, "stub");
}
Error NodeIdentity::save(const std::wstring&, const std::string&) const {
    return Error(ErrorCode::internal, "stub");
}
std::string NodeIdentity::subject() const { return std::string(); }

}  // namespace security
}  // namespace spancom
