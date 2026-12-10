// The modern build's 32-bit helper, seen from the connector (WP-2.10,
// TUN-007, ADR-0026). A 64-bit service cannot load a 32-bit in-process OPC
// server; the helper spancom-com32.exe loads it in its own process and offers
// its class factory under a private class identifier. Used only by the 64-bit
// build, and only for servers that cannot be loaded into the service.
#pragma once

#include <windows.h>

#include <cstdint>
#include <memory>
#include <string>

namespace spancom {
namespace connector {

class Com32Helper {
public:
    // Starts the helper for the class and waits until it offers the class
    // factory (at most timeout_ms). On failure, the helper's exit code or the
    // reason.
    static HRESULT start(const std::wstring& helper_path, const CLSID& clsid, std::uint32_t timeout_ms,
                         std::unique_ptr<Com32Helper>* out);
    ~Com32Helper();  // tells the helper to stop and waits a moment for it
    Com32Helper(const Com32Helper&) = delete;
    Com32Helper& operator=(const Com32Helper&) = delete;

    // The private class identifier to create the server object with
    // (CLSCTX_LOCAL_SERVER).
    const CLSID& token() const { return token_; }

private:
    Com32Helper() : process_(nullptr), stop_(nullptr), token_() {}
    HANDLE process_ = nullptr;
    HANDLE stop_ = nullptr;
    CLSID token_ = {};
};

// The helper next to the running program, or an empty string when there is
// none (or in the 32-bit build, which needs none).
std::wstring default_com32_helper();

// Whether the failure to create a server in this process means a 32-bit
// in-process server that the helper can host: the class (from the ProgID,
// looked up in the 32-bit registry view where needed) is registered there as
// an in-process server. Sets *clsid.
bool needs_com32_helper(HRESULT create_result, const std::wstring& prog_id, CLSID* clsid);

}  // namespace connector
}  // namespace spancom
