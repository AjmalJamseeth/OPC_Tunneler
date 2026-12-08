// Configuration store (M-02, CFG-001): load, keep the last good configuration
// active, save atomically, notify subscribers.
//
// Files, next to each other:
//   config.json       the configuration
//   config.json.bak   the previous configuration, kept by every save
//   config.json.tmp   written during a save; never read; overwritten next time
//
// Save: the text is checked by reading it back through the validator, written
// to the .tmp file and flushed to disk; the current file is copied to .bak;
// then the .tmp file is renamed over config.json in one step (MoveFileEx with
// replace and write-through). A process killed at any moment leaves
// config.json either the old or the new file, never a mixture.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "core/config.h"
#include "core/error.h"

namespace spancom {
namespace config {

// Outcome of a load, for the log and the tools.
struct LoadReport {
    bool changed = false;          // a new configuration became active
    bool used_backup = false;      // config.json was refused; .bak is active
    Error error;                   // why config.json was refused (or ok)
};

class Store {
public:
    typedef std::function<void(const Config&)> Subscriber;

    explicit Store(std::wstring path);

    const std::wstring& path() const { return path_; }
    std::wstring backup_path() const { return path_ + L".bak"; }
    std::wstring temp_path() const { return path_ + L".tmp"; }

    // Reads and validates the file. Valid: it becomes active and subscribers
    // are told. Invalid: the active configuration stays; if there is none yet
    // (start-up), the backup is tried. The returned error names the file,
    // line, column, field and reason.
    LoadReport load();

    // Validates and saves atomically; on success it becomes active and
    // subscribers are told. On failure the file and the active configuration
    // are unchanged.
    Error save(const Config& config);

    bool has_active() const;
    // A copy of the active configuration; a default one when none is active.
    Config active() const;

    // Subscribers are called after the store's lock is released, on the
    // thread that loaded or saved. Returns a number for unsubscribe.
    int subscribe(Subscriber subscriber);
    void unsubscribe(int id);

private:
    void activate(const Config& config);

    void notify(const Config& config);

    std::wstring path_;
    std::mutex save_mutex_;  // one save at a time (they share the .tmp file)
    mutable std::mutex mutex_;
    bool has_active_;
    Config active_;
    int next_id_;
    std::vector<std::pair<int, std::shared_ptr<Subscriber>>> subscribers_;
};

// Reads a whole file (at most max_bytes) as bytes.
Result<std::string> read_file(const std::wstring& path, std::size_t max_bytes);

// Writes bytes to path atomically as described above, keeping the old file as
// backup_path when backup_path is not empty. The data is written in chunks of
// kWriteChunkBytes.
Error write_file_atomic(const std::wstring& path, const std::string& bytes,
                        const std::wstring& backup_path);

const std::size_t kWriteChunkBytes = 64u * 1024u;

// Test hook: when set, called after each chunk written by write_file_atomic
// with the number of bytes written so far. The kill test uses it to slow the
// write down so that a kill lands inside it. Null in the product.
typedef void (*WriteHook)(std::size_t bytes_written);
void set_write_hook_for_tests(WriteHook hook);

}  // namespace config
}  // namespace spancom
