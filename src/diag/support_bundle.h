// Support bundle (M-11, DGN-005, WP-4.8, ADR-0040): one ZIP file with the
// configuration, logs, versions and checks; never the identity folder, crash
// dumps or buffers; 64-digit hexadecimal runs removed except known
// fingerprints.
#pragma once

#include <cstdint>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "core/error.h"

namespace spancom {
namespace diag {

std::uint32_t crc32(const std::string& bytes);

// A ZIP file with stored (uncompressed) entries.
class ZipWriter {
public:
    ZipWriter();
    ~ZipWriter();
    ZipWriter(const ZipWriter&) = delete;
    ZipWriter& operator=(const ZipWriter&) = delete;
    Error open(const std::wstring& path);
    // name: with forward slashes, for example "logs/spancom.log".
    Error add(const std::string& name, const std::string& bytes);
    Error close();  // writes the central directory

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Every run of exactly 64 hexadecimal digits becomes "<removed>", except
// those in keep (lower case).
std::string redact(const std::string& text, const std::set<std::string>& keep);

struct BundleReport {
    std::wstring path;                  // the ZIP written
    std::vector<std::string> entries;   // names in the ZIP
    std::vector<std::string> left_out;  // "identity/node.key (812 bytes)", ...
};

// zip_path empty: data\support\spancom-support-<node>-<date>-<time>.zip.
Result<BundleReport> write_support_bundle(const std::wstring& data_root, const std::wstring& zip_path,
                                          const std::wstring& service_name);

}  // namespace diag
}  // namespace spancom
