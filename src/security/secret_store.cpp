#include "security/secret_store.h"

#include <windows.h>
#include <aclapi.h>
#include <sddl.h>
#include <wincrypt.h>

#include <cstring>
#include <memory>
#include <vector>

#include "core/config_store.h"
#include "core/text.h"
#include "core/unique_handle.h"

namespace spancom {
namespace security {

const char* const kSidLocalSystem = "S-1-5-18";
const char* const kSidLocalService = "S-1-5-19";
const char* const kSidNetworkService = "S-1-5-20";

namespace {

// File header, so that a file that is not a secret file is recognised.
const char kMagic[8] = {'S', 'P', 'C', 'S', 'E', 'C', '0', '1'};

// Product-specific extra value for the data-protection service: another
// program on the same computer that calls it without this value cannot
// decrypt the secret.
const char kEntropy[] = "SpanCOM OPC Tunneler / node secret / v1";

// Frees memory returned by Windows with LocalAlloc.
struct LocalFreeDeleter {
    void operator()(void* p) const { LocalFree(p); }
};

DATA_BLOB blob_of(const std::string& s) {
    DATA_BLOB b;
    b.cbData = static_cast<DWORD>(s.size());
    b.pbData = reinterpret_cast<BYTE*>(const_cast<char*>(s.data()));
    return b;
}

}  // namespace

Result<std::string> protect(const std::string& secret) {
    DATA_BLOB in = blob_of(secret);
    const std::string entropy_text(kEntropy);
    DATA_BLOB entropy = blob_of(entropy_text);
    DATA_BLOB out = {};
    if (!CryptProtectData(&in, L"SpanCOM OPC Tunneler secret", &entropy, nullptr, nullptr,
                          CRYPTPROTECT_LOCAL_MACHINE | CRYPTPROTECT_UI_FORBIDDEN, &out)) {
        return last_os_error(ErrorCode::internal, "cannot protect the secret");
    }
    std::unique_ptr<void, LocalFreeDeleter> owned(out.pbData);
    std::string result(kMagic, sizeof kMagic);
    result.append(reinterpret_cast<const char*>(out.pbData), out.cbData);
    return result;
}

Result<std::string> unprotect(const std::string& blob) {
    if (blob.size() <= sizeof kMagic || std::memcmp(blob.data(), kMagic, sizeof kMagic) != 0) {
        return Error(ErrorCode::validation_error, "not a protected secret");
    }
    const std::string body = blob.substr(sizeof kMagic);
    DATA_BLOB in = blob_of(body);
    const std::string entropy_text(kEntropy);
    DATA_BLOB entropy = blob_of(entropy_text);
    DATA_BLOB out = {};
    if (!CryptUnprotectData(&in, nullptr, &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN,
                            &out)) {
        return last_os_error(ErrorCode::validation_error,
                             "the secret cannot be decrypted (changed, damaged, or from another "
                             "computer)");
    }
    std::unique_ptr<void, LocalFreeDeleter> owned(out.pbData);
    std::string secret(reinterpret_cast<const char*>(out.pbData), out.cbData);
    SecureZeroMemory(out.pbData, out.cbData);
    // Moved, not copied: Result takes its value by value, and under C++14 a
    // plain "return secret;" would copy it, leaving an un-wiped copy of the
    // key in freed memory (review note R-15).
    return Result<std::string>(std::move(secret));
}

Result<std::string> current_account_sid() {
    HANDLE raw = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &raw)) {
        return last_os_error(ErrorCode::internal, "cannot open the process token");
    }
    UniqueHandle token(raw);
    DWORD size = 0;
    GetTokenInformation(token.get(), TokenUser, nullptr, 0, &size);
    std::string buf(size == 0 ? 1 : size, '\0');
    if (!GetTokenInformation(token.get(), TokenUser, &buf[0], size, &size)) {
        return last_os_error(ErrorCode::internal, "cannot read the process account");
    }
    const TOKEN_USER* user = reinterpret_cast<const TOKEN_USER*>(buf.data());
    LPWSTR text = nullptr;
    if (!ConvertSidToStringSidW(user->User.Sid, &text)) {
        return last_os_error(ErrorCode::internal, "cannot convert the account identifier");
    }
    std::unique_ptr<void, LocalFreeDeleter> owned(text);
    return to_utf8(text);
}

Error write_secret_file(const std::wstring& path, const std::string& secret,
                        const std::string& reader_sid) {
    for (char c : reader_sid) {
        const bool ok = (c >= '0' && c <= '9') || c == 'S' || c == '-';
        if (!ok) {
            return Error(ErrorCode::invalid_argument, "reader account is not a SID: " + reader_sid);
        }
    }
    Result<std::string> blob = protect(secret);
    if (!blob.ok()) {
        return blob.error();
    }
    // Protected list (P): nothing inherited from the folder. SYSTEM and
    // Administrators: full control (FA). The service account: read (FR).
    std::wstring sddl = L"D:P(A;;FA;;;SY)(A;;FA;;;BA)";
    // SYSTEM and Administrators already have full control: no second entry.
    if (!reader_sid.empty() && reader_sid != kSidLocalSystem && reader_sid != "S-1-5-32-544") {
        sddl += L"(A;;FR;;;" + from_utf8(reader_sid) + L")";
    }
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &sd,
                                                              nullptr)) {
        return last_os_error(ErrorCode::internal, "cannot build the access list");
    }
    std::unique_ptr<void, LocalFreeDeleter> owned_sd(sd);
    SECURITY_ATTRIBUTES sa = {};
    sa.nLength = sizeof sa;
    sa.lpSecurityDescriptor = sd;
    sa.bInheritHandle = FALSE;

    const std::wstring temp = path + L".tmp";
    DeleteFileW(temp.c_str());  // a left-over temporary file may deny writing
    // The creator gets the requested access to a new file whatever its access
    // list says, and nobody else does. The rename is therefore made through
    // this handle: after creation the access list no longer lets this
    // process (when it is not SYSTEM or elevated) rename the file by name.
    UniqueHandle file(CreateFileW(temp.c_str(), GENERIC_WRITE | DELETE, 0, &sa, CREATE_NEW,
                                  FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!file.valid()) {
        return last_os_error(ErrorCode::io_error, "cannot create the secret file " + to_utf8(temp));
    }
    DWORD put = 0;
    const std::string& bytes = blob.value();
    if (!WriteFile(file.get(), bytes.data(), static_cast<DWORD>(bytes.size()), &put, nullptr) ||
        put != bytes.size() || !FlushFileBuffers(file.get())) {
        const Error e = last_os_error(ErrorCode::io_error, "cannot write " + to_utf8(temp));
        FILE_DISPOSITION_INFO del = {};
        del.DeleteFile = TRUE;
        SetFileInformationByHandle(file.get(), FileDispositionInfo, &del, sizeof del);
        return e;
    }
    // FILE_RENAME_INFO ends in a variable-length file name.
    const std::size_t name_bytes = path.size() * sizeof(wchar_t);
    std::vector<unsigned char> info(sizeof(FILE_RENAME_INFO) + name_bytes);
    FILE_RENAME_INFO* rename = reinterpret_cast<FILE_RENAME_INFO*>(info.data());
    rename->ReplaceIfExists = TRUE;
    rename->RootDirectory = nullptr;
    rename->FileNameLength = static_cast<DWORD>(name_bytes);
    std::memcpy(rename->FileName, path.c_str(), name_bytes);
    if (!SetFileInformationByHandle(file.get(), FileRenameInfo, rename,
                                    static_cast<DWORD>(info.size()))) {
        const Error e = last_os_error(ErrorCode::io_error, "cannot replace " + to_utf8(path));
        FILE_DISPOSITION_INFO del = {};
        del.DeleteFile = TRUE;
        SetFileInformationByHandle(file.get(), FileDispositionInfo, &del, sizeof del);
        return e;
    }
    return Error::success();
}

Result<std::string> read_secret_file(const std::wstring& path) {
    Result<std::string> bytes = config::read_file(path, kMaxSecretFileBytes);
    if (!bytes.ok()) {
        return bytes.error();
    }
    Result<std::string> secret = unprotect(bytes.value());
    if (!secret.ok()) {
        return Error(secret.error().code(), to_utf8(path) + ": " + secret.error().message(),
                     secret.error().os_error());
    }
    return secret;
}

Result<std::string> file_access_list(const std::wstring& path) {
    PSECURITY_DESCRIPTOR sd = nullptr;
    const DWORD rc = GetNamedSecurityInfoW(path.c_str(), SE_FILE_OBJECT,
                                           DACL_SECURITY_INFORMATION, nullptr, nullptr, nullptr,
                                           nullptr, &sd);
    if (rc != ERROR_SUCCESS) {
        return Error(ErrorCode::io_error, "cannot read the access list of " + to_utf8(path), rc);
    }
    std::unique_ptr<void, LocalFreeDeleter> owned_sd(sd);
    LPWSTR text = nullptr;
    if (!ConvertSecurityDescriptorToStringSecurityDescriptorW(
            sd, SDDL_REVISION_1, DACL_SECURITY_INFORMATION, &text, nullptr)) {
        return last_os_error(ErrorCode::internal, "cannot format the access list");
    }
    std::unique_ptr<void, LocalFreeDeleter> owned_text(text);
    return to_utf8(text);
}

}  // namespace security
}  // namespace spancom
