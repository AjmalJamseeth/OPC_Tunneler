#include "core/config_store.h"

#include <windows.h>

#include "core/text.h"
#include "core/unique_handle.h"

namespace spancom {
namespace config {

namespace {

const std::size_t kMaxConfigBytes = 4u * 1024u * 1024u;

WriteHook g_write_hook = nullptr;

ErrorCode code_for_os_error(DWORD e) {
    switch (e) {
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND: return ErrorCode::not_found;
    case ERROR_ACCESS_DENIED:
    case ERROR_SHARING_VIOLATION: return ErrorCode::access_denied;
    default: return ErrorCode::io_error;
    }
}

Error os_error(const std::string& what, const std::wstring& path) {
    const DWORD e = GetLastError();
    return Error(code_for_os_error(e), what + " " + to_utf8(path), e);
}

// Reads and validates one file; the message of a refusal names the file.
Error load_one(const std::wstring& path, Config* out) {
    Result<std::string> bytes = read_file(path, kMaxConfigBytes);
    if (!bytes.ok()) {
        return bytes.error();
    }
    ConfigError ce;
    if (!parse(bytes.value(), out, &ce)) {
        return Error(ce.newer_version ? ErrorCode::unsupported_version
                                      : ErrorCode::validation_error,
                     to_utf8(path) + ": " + ce.to_string());
    }
    return Error::success();
}

}  // namespace

Result<std::string> read_file(const std::wstring& path, std::size_t max_bytes) {
    UniqueHandle file(CreateFileW(path.c_str(), GENERIC_READ,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                  OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!file.valid()) {
        return os_error("cannot open", path);
    }
    LARGE_INTEGER size = {};
    if (!GetFileSizeEx(file.get(), &size)) {
        return os_error("cannot read the size of", path);
    }
    if (static_cast<unsigned long long>(size.QuadPart) > max_bytes) {
        return Error(ErrorCode::too_large, to_utf8(path) + " is " +
                                               std::to_string(size.QuadPart) +
                                               " bytes; the limit is " +
                                               std::to_string(max_bytes));
    }
    std::string bytes(static_cast<std::size_t>(size.QuadPart), '\0');
    std::size_t done = 0;
    while (done < bytes.size()) {
        DWORD got = 0;
        if (!ReadFile(file.get(), &bytes[done], static_cast<DWORD>(bytes.size() - done), &got,
                      nullptr)) {
            return os_error("cannot read", path);
        }
        if (got == 0) {
            break;  // the file became shorter while reading
        }
        done += got;
    }
    bytes.resize(done);
    return bytes;
}

Error write_file_atomic(const std::wstring& path, const std::string& bytes,
                        const std::wstring& backup_path) {
    const std::wstring temp = path + L".tmp";
    {
        UniqueHandle file(CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                      FILE_ATTRIBUTE_NORMAL, nullptr));
        if (!file.valid()) {
            return os_error("cannot create", temp);
        }
        std::size_t done = 0;
        while (done < bytes.size()) {
            DWORD put = 0;
            const DWORD chunk = static_cast<DWORD>(
                (bytes.size() - done) < kWriteChunkBytes ? (bytes.size() - done)
                                                         : kWriteChunkBytes);
            if (!WriteFile(file.get(), bytes.data() + done, chunk, &put, nullptr) || put == 0) {
                const Error e = os_error("cannot write", temp);
                file.reset();
                DeleteFileW(temp.c_str());
                return e;
            }
            done += put;
            if (g_write_hook != nullptr) {
                g_write_hook(done);
            }
        }
        // On disk before the rename, so that a power cut cannot leave the
        // new name pointing at data that was never written.
        if (!FlushFileBuffers(file.get())) {
            const Error e = os_error("cannot flush", temp);
            file.reset();
            DeleteFileW(temp.c_str());
            return e;
        }
    }
    if (!backup_path.empty() && GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) {
        // The backup is a convenience for start-up; a failure here does not
        // stop the save, and config.json itself is not touched yet.
        CopyFileW(path.c_str(), backup_path.c_str(), FALSE);
    }
    // One rename: config.json is either the old or the new file.
    if (!MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const Error e = os_error("cannot replace", path);
        DeleteFileW(temp.c_str());
        return e;
    }
    return Error::success();
}

void set_write_hook_for_tests(WriteHook hook) { g_write_hook = hook; }

Store::Store(std::wstring path) : path_(std::move(path)), has_active_(false), next_id_(1) {}

LoadReport Store::load() {
    LoadReport report;
    Config fresh;
    report.error = load_one(path_, &fresh);
    if (report.error.ok()) {
        activate(fresh);
        report.changed = true;
        notify(fresh);
        return report;
    }
    if (has_active()) {
        return report;  // the last good configuration stays active
    }
    // Start-up: nothing is active yet, so try the previous configuration.
    Config backup;
    if (load_one(backup_path(), &backup).ok()) {
        activate(backup);
        report.changed = true;
        report.used_backup = true;
        notify(backup);
    }
    return report;
}

Error Store::save(const Config& config) {
    ConfigError ce;
    if (!validate(config, &ce)) {
        return Error(ErrorCode::validation_error, "configuration not saved: " + ce.to_string());
    }
    const std::string text = to_json(config);
    // Read the text back through the same rules: never write a file that
    // could not be loaded again.
    Config back;
    if (!parse(text, &back, &ce) || back != config) {
        return Error(ErrorCode::internal,
                     "configuration not saved: the written form does not read back (" +
                         ce.to_string() + ")");
    }
    {
        std::lock_guard<std::mutex> lock(save_mutex_);
        const Error e = write_file_atomic(path_, text, backup_path());
        if (!e.ok()) {
            return e;
        }
        activate(config);
    }
    notify(config);
    return Error::success();
}

bool Store::has_active() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return has_active_;
}

Config Store::active() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return active_;
}

int Store::subscribe(Subscriber subscriber) {
    std::lock_guard<std::mutex> lock(mutex_);
    const int id = next_id_++;
    subscribers_.push_back(std::make_pair(id, std::make_shared<Subscriber>(std::move(subscriber))));
    return id;
}

void Store::unsubscribe(int id) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto it = subscribers_.begin(); it != subscribers_.end(); ++it) {
        if (it->first == id) {
            subscribers_.erase(it);
            return;
        }
    }
}

void Store::activate(const Config& config) {
    std::lock_guard<std::mutex> lock(mutex_);
    active_ = config;
    has_active_ = true;
}

void Store::notify(const Config& config) {
    std::vector<std::shared_ptr<Subscriber>> copy;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& s : subscribers_) {
            copy.push_back(s.second);
        }
    }
    for (const auto& s : copy) {
        (*s)(config);
    }
}

}  // namespace config
}  // namespace spancom
