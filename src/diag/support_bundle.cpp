#include "diag/support_bundle.h"

namespace spancom {
namespace diag {

std::uint32_t crc32(const std::string& bytes) {
    (void)bytes;
    return 0;  // WP-4.8 sub-task 3
}

struct ZipWriter::Impl {};
ZipWriter::ZipWriter() : impl_(nullptr) {}
ZipWriter::~ZipWriter() {}
Error ZipWriter::open(const std::wstring& path) {
    (void)path;
    return Error(ErrorCode::internal, "not yet");
}
Error ZipWriter::add(const std::string& name, const std::string& bytes) {
    (void)name;
    (void)bytes;
    return Error(ErrorCode::internal, "not yet");
}
Error ZipWriter::close() { return Error(ErrorCode::internal, "not yet"); }

std::string redact(const std::string& text, const std::set<std::string>& keep) {
    (void)keep;
    return text;  // sub-task 3
}

Result<BundleReport> write_support_bundle(const std::wstring& data_root, const std::wstring& zip_path,
                                          const std::wstring& service_name) {
    (void)data_root;
    (void)zip_path;
    (void)service_name;
    return Error(ErrorCode::internal, "not yet");  // sub-task 4
}

}  // namespace diag
}  // namespace spancom
