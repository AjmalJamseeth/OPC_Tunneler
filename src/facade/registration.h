// COM registration of the facade's OPC servers (M-06, WP-2.2; TUN-004,
// SEC-009). One registration per remote server made available locally.
//
// Entries, as DA 2.05a 5.1 and 5.2 require (tests/citations/da-2.05a.md):
//   <ProgID>                        = description
//   <ProgID>\CLSID                  = {class}
//   <ProgID>\OPC                    (flag key), OPC\Vendor = product name
//   CLSID\{class}                   = description; AppID = {product AppID}
//   CLSID\{class}\ProgID            = <ProgID>
//   CLSID\{class}\LocalServer32     = the program and its arguments
//   CLSID\{class}\Implemented Categories\{CATID_OPCDAServer20}
//   AppID\{product AppID}           LocalService = service name (service
//                                   mode); Launch- and AccessPermission
//                                   allowing local activation and local
//                                   calls only (SEC-009)
// The scope decides where: the current user's classes (console and tests,
// no administrator rights) or the machine's (the service; administrators).
#pragma once

#include <windows.h>

#include <string>

#include "core/error.h"

namespace spancom {
namespace facade {

enum class Scope { current_user, machine };

// The product's AppID, shared by every facade class.
// {8D2B6C41-5A0E-4F3B-9C7D-2E61A4F09B37}
const GUID kAppId = {0x8d2b6c41, 0x5a0e, 0x4f3b, {0x9c, 0x7d, 0x2e, 0x61, 0xa4, 0xf0, 0x9b, 0x37}};

struct ClassRegistration {
    std::wstring prog_id;        // the local ProgID (the remote one, or an alias)
    std::wstring description;    // shown to users as the server's name
    std::wstring local_server;   // LocalServer32: quoted program path and arguments
    std::wstring service_name;   // machine scope: AppID LocalService; empty for none
};

// The class identifier for a ProgID on this node: the same on every start
// and reinstall, different per node and ProgID.
GUID class_id_for(const std::string& node, const std::wstring& prog_id);

Error register_class(Scope scope, const GUID& clsid, const ClassRegistration& r);
// Removes the class and its ProgID. The shared AppID stays (other classes
// use it); remove_app_id() removes it when the last class has gone.
Error unregister_class(Scope scope, const GUID& clsid, const std::wstring& prog_id);
Error remove_app_id(Scope scope);

std::wstring guid_text(const GUID& g);

}  // namespace facade
}  // namespace spancom
