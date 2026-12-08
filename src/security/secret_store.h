// Secrets at rest (M-09, SEC-010; Part 2, 5.9 "Secrets at rest").
//
// A secret file holds the secret encrypted with the Windows data-protection
// service under the machine scope and a product-specific extra value, so a
// copy is useless on another computer. Its access list is protected (nothing
// inherited) and grants: SYSTEM and Administrators full control, and read
// access to one named account (the service account). Nobody else, in
// particular not Users, Authenticated Users or Everyone.
#pragma once

#include <cstddef>
#include <string>

#include "core/error.h"

namespace spancom {
namespace security {

const std::size_t kMaxSecretFileBytes = 64u * 1024u;

// Encrypts with the data-protection service (machine scope).
Result<std::string> protect(const std::string& secret);
// Decrypts; fails if the data was changed or comes from another computer.
Result<std::string> unprotect(const std::string& blob);

// The security identifier (text form, "S-1-5-…") of the account this process
// runs as.
Result<std::string> current_account_sid();

// Well-known accounts, as SID text.
extern const char* const kSidLocalSystem;    // "S-1-5-18"
extern const char* const kSidLocalService;   // "S-1-5-19"
extern const char* const kSidNetworkService; // "S-1-5-20"

// Writes a protected secret file atomically (temporary file, then rename).
// reader_sid: the account that may read it besides SYSTEM and
// Administrators; empty for none.
Error write_secret_file(const std::wstring& path, const std::string& secret,
                        const std::string& reader_sid);

// Reads and decrypts a secret file.
Result<std::string> read_secret_file(const std::wstring& path);

// The file's access list in SDDL text form, for checks and diagnostics.
Result<std::string> file_access_list(const std::wstring& path);

}  // namespace security
}  // namespace spancom
