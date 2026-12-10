// AJTP session messages (WP-2.1; Part 2, 5.5; ADR-0012 continued): the OPC
// DA calls carried between the facade (M-06) and the connector (M-07).
//
// Every client session has its own channel. Requests (OPEN, GET_STATUS, the
// group and item requests, READ, WRITE) get exactly one response; the
// request identifier in front of each is added and removed by the channel
// layer (link/mux.h), so it is not part of these bodies. ASYNC_READ,
// ASYNC_WRITE, REFRESH and CANCEL are messages: their results arrive as
// READ_COMPLETE, WRITE_COMPLETE, DATA_CHANGE and CANCEL_COMPLETE.
//
// Handles: groups and items are named by the connector's own handles
// (server_group, server handles), which it maps to the real server's; they
// count from 1 in every connector session, so a handle is valid only in the
// session (and link generation) it came from (review C-03, O-02). The real
// server reports with the client handles the facade chose (client_group,
// client handles), which the connector passes to it unchanged.
//
// Results are HRESULTs as the real server returned them (u32), or a tunnel
// error code (codec/tunnel_errors.h). Times are FILETIME values (u64).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "codec/value.h"
#include "codec/wire.h"

namespace spancom {
namespace codec {

// Field limits of the session messages.
const std::size_t kMaxExposureBytes = 256;     // UTF-16 code units, as text
const std::size_t kMaxAccountBytes = 512;      // the calling Windows account (ADR-0030)
const std::size_t kMaxItemIdChars = 4096;
const std::size_t kMaxBlobBytes = 64 * 1024;
const std::size_t kMaxGroupNameChars = 256;

struct ServerStatus {
    std::uint64_t start_time = 0;
    std::uint64_t current_time = 0;
    std::uint64_t last_update_time = 0;
    std::uint32_t state = 0;  // OPCSERVERSTATE
    std::uint32_t group_count = 0;
    std::uint32_t band_width = 0;
    std::uint16_t major = 0;
    std::uint16_t minor = 0;
    std::uint16_t build = 0;
    std::wstring vendor_info;
};

// OPEN (request): the exposure to open, the client's name and locale.
struct Open {
    std::wstring exposure;
    std::wstring client_name;
    std::uint32_t lcid = 0;
};
// Optional interfaces of the real server (DA 2.05a 4.2.1), in OPEN_ACK.
const std::uint32_t kInterfaceBrowse = 0x1;  // IOPCBrowseServerAddressSpace

// OPEN_ACK (response): the result, the real server's status on success, and
// which of its optional interfaces it has.
struct OpenAck {
    std::uint32_t result = 0;
    ServerStatus status;
    std::uint32_t interfaces = 0;
};
// CLOSE_SESSION (message): the facade ends the session; the connector
// releases the real server's objects.
struct CloseSession {
    std::uint32_t reason = 0;
};
// GET_STATUS (request, empty body) and STATUS (response).
struct StatusResult {
    std::uint32_t result = 0;
    ServerStatus status;
};
// SHUTDOWN_NOTICE (message, connector to facade): the real server sent
// IOPCShutdown, or went away.
struct ShutdownNotice {
    std::wstring reason;
};

// ADD_GROUP (request).
struct AddGroup {
    std::wstring name;
    bool active = true;
    std::uint32_t update_rate = 0;
    std::uint32_t client_group = 0;
    bool has_time_bias = false;
    std::int32_t time_bias = 0;
    bool has_deadband = false;
    float deadband = 0.0f;
    std::uint32_t lcid = 0;
};
// ADD_GROUP_RESULT (response).
struct AddGroupResult {
    std::uint32_t result = 0;
    std::uint32_t server_group = 0;
    std::uint32_t revised_rate = 0;
};
// SET_GROUP_STATE (request): only the fields marked present change.
struct SetGroupState {
    std::uint32_t server_group = 0;
    bool has_update_rate = false;
    std::uint32_t update_rate = 0;
    bool has_active = false;
    bool active = false;
    bool has_time_bias = false;
    std::int32_t time_bias = 0;
    bool has_deadband = false;
    float deadband = 0.0f;
    bool has_lcid = false;
    std::uint32_t lcid = 0;
    bool has_client_group = false;
    std::uint32_t client_group = 0;
};
// SET_GROUP_STATE_RESULT (response).
struct SetGroupStateResult {
    std::uint32_t result = 0;
    std::uint32_t revised_rate = 0;
};
// REMOVE_GROUP (request); REMOVE_GROUP_RESULT is a ResultOnly.
struct RemoveGroup {
    std::uint32_t server_group = 0;
    bool force = false;
};
struct ResultOnly {
    std::uint32_t result = 0;
};

struct ItemDef {
    std::wstring access_path;
    std::wstring item_id;
    bool active = true;
    std::uint32_t client = 0;
    std::uint16_t requested_type = 0;  // VARTYPE; 0 (VT_EMPTY): canonical
    std::string blob;
};
// ADD_ITEMS (request).
struct AddItems {
    std::uint32_t server_group = 0;
    std::vector<ItemDef> items;
};
struct ItemResult {
    std::uint32_t error = 0;
    std::uint32_t server = 0;
    std::uint16_t canonical_type = 0;
    std::uint32_t access_rights = 0;
    std::string blob;
};
// VALIDATE_ITEMS (request): the items, and whether updated blobs are wanted.
// Its response is an AddItemsResult (VALIDATE_ITEMS_RESULT).
struct ValidateItems {
    AddItems items;
    bool blob_update = false;
};
// ADD_ITEMS_RESULT (response): one entry per requested item, in order.
struct AddItemsResult {
    std::uint32_t result = 0;
    std::vector<ItemResult> items;
};
// REMOVE_ITEMS (request): handles; SET_ACTIVE: handles and the flag.
struct ItemHandles {
    std::uint32_t server_group = 0;
    bool active = false;  // SET_ACTIVE only
    std::vector<std::uint32_t> handles;
};
// SET_DATATYPE (request).
struct SetDatatypes {
    std::uint32_t server_group = 0;
    std::vector<std::uint32_t> handles;
    std::vector<std::uint16_t> types;  // same length as handles
};
// The results of REMOVE_ITEMS, SET_ACTIVE, SET_DATATYPE and WRITE: the
// overall result and one error per item, in order.
struct ItemErrors {
    std::uint32_t result = 0;
    std::vector<std::uint32_t> errors;
};

// READ (request).
struct Read {
    std::uint32_t server_group = 0;
    std::uint8_t source = 0;  // OPCDATASOURCE
    std::vector<std::uint32_t> handles;
};
struct ItemValue {
    std::uint32_t client = 0;
    std::uint32_t error = 0;
    std::uint16_t quality = 0;
    std::uint64_t timestamp = 0;
    Value value;
};
// READ_RESULT (response).
struct ReadResult {
    std::uint32_t result = 0;
    std::vector<ItemValue> items;
};
// WRITE (request); its result is ItemErrors.
struct Write {
    std::uint32_t server_group = 0;
    std::vector<std::uint32_t> handles;
    std::vector<Value> values;  // same length as handles
    std::wstring account;       // the calling client's Windows account (SEC-008, ADR-0030)
};

// ASYNC_READ (message).
struct AsyncRead {
    std::uint32_t server_group = 0;
    std::uint32_t transaction = 0;
    std::vector<std::uint32_t> handles;
};
// ASYNC_WRITE (message).
struct AsyncWrite {
    std::uint32_t server_group = 0;
    std::uint32_t transaction = 0;
    std::vector<std::uint32_t> handles;
    std::vector<Value> values;
    std::wstring account;  // as in Write (ADR-0030)
};
// REFRESH (message).
struct Refresh {
    std::uint32_t server_group = 0;
    std::uint32_t transaction = 0;
    std::uint8_t source = 0;
};
// CANCEL (message).
struct Cancel {
    std::uint32_t server_group = 0;
    std::uint32_t transaction = 0;
};
// DATA_CHANGE and READ_COMPLETE (messages, connector to facade).
struct ItemValues {
    std::uint32_t client_group = 0;
    std::uint32_t transaction = 0;
    std::uint32_t master_quality = 0;
    std::uint32_t master_error = 0;
    std::vector<ItemValue> items;
};
// WRITE_COMPLETE (message).
struct WriteComplete {
    std::uint32_t client_group = 0;
    std::uint32_t transaction = 0;
    std::uint32_t master_error = 0;
    std::vector<std::uint32_t> clients;
    std::vector<std::uint32_t> errors;  // same length as clients
};
// BROWSE (request): one IOPCBrowseServerAddressSpace call (DA 4.4.8).
const std::uint8_t kBrowseOrganization = 1;   // QueryOrganization
const std::uint8_t kBrowseChangePosition = 2; // kind: direction; text: name
const std::uint8_t kBrowseItemIds = 3;        // kind: browse type; text: filter; type, rights
const std::uint8_t kBrowseGetItemId = 4;      // text: item data ID
const std::uint8_t kBrowseAccessPaths = 5;    // text: item ID
struct Browse {
    std::uint8_t op = 0;
    std::uint32_t kind = 0;
    std::wstring text;
    std::uint16_t data_type = 0;
    std::uint32_t access_rights = 0;
};
// BROWSE_RESULT (response).
struct BrowseResult {
    std::uint32_t result = 0;
    std::uint32_t value = 0;            // the name-space type (organization)
    std::wstring item_id;               // GetItemID
    std::vector<std::wstring> strings;  // BrowseOPCItemIDs, BrowseAccessPaths
};
// GET_PROPERTIES (request): one IOPCItemProperties call (DA 4.4.6).
const std::uint8_t kPropertiesQuery = 1;   // QueryAvailableProperties
const std::uint8_t kPropertiesGet = 2;     // GetItemProperties
const std::uint8_t kPropertiesLookup = 3;  // LookupItemIDs
struct GetProperties {
    std::uint8_t op = 0;
    std::wstring item_id;
    std::vector<std::uint32_t> ids;  // Get and Lookup
};
struct PropertyEntry {
    std::uint32_t id = 0;
    std::wstring description;  // Query
    std::uint16_t data_type = 0;
    Value value;               // Get
    std::wstring item_id;      // Lookup
    std::uint32_t error = 0;   // Get and Lookup
};
// PROPERTIES (response).
struct Properties {
    std::uint32_t result = 0;
    std::vector<PropertyEntry> items;
};

// LIST_SERVERS (request, empty body; on any channel) and SERVER_LIST
// (response): the DA servers installed on the server-side node (TUN-005).
struct ServerEntry {
    std::wstring prog_id;
    std::wstring description;
    std::wstring clsid;
    std::uint32_t versions = 0;  // bit 0: DA 1.0, bit 1: DA 2.0
    bool exposed = false;        // exposed on this link
};
struct ServerList {
    std::uint32_t result = 0;
    std::vector<ServerEntry> servers;
};

// ITEM_ATTRIBUTES (request) and ITEM_ATTRIBUTES_RESULT (response): the
// attributes of a group's items from the real server's item enumerator
// (DA 2.05a 4.5.2.7, 6.7.4; ADR-0024). "client" is the client handle the real
// server holds, which is the facade's item handle.
struct ItemAttributesRequest {
    std::uint32_t server_group = 0;
};
struct ItemAttribute {
    std::wstring access_path;
    std::wstring item_id;
    bool active = false;
    std::uint32_t client = 0;
    std::uint32_t access_rights = 0;
    std::string blob;
    std::uint16_t requested_type = 0;
    std::uint16_t canonical_type = 0;
    std::uint32_t eu_type = 0;
    Value eu_info;
};
struct ItemAttributesResult {
    std::uint32_t result = 0;  // S_OK, or S_FALSE with no items
    std::vector<ItemAttribute> items;
};

// CANCEL_COMPLETE (message).
struct CancelComplete {
    std::uint32_t client_group = 0;
    std::uint32_t transaction = 0;
};

#define SPANCOM_SESSION_CODEC(T)                                                   \
    std::string encode(const T& m);                                                \
    bool decode(const std::string& payload, T* m, CodecError* e, const Limits& l = Limits());
SPANCOM_SESSION_CODEC(Open)
SPANCOM_SESSION_CODEC(OpenAck)
SPANCOM_SESSION_CODEC(CloseSession)
SPANCOM_SESSION_CODEC(StatusResult)
SPANCOM_SESSION_CODEC(ShutdownNotice)
SPANCOM_SESSION_CODEC(AddGroup)
SPANCOM_SESSION_CODEC(AddGroupResult)
SPANCOM_SESSION_CODEC(SetGroupState)
SPANCOM_SESSION_CODEC(SetGroupStateResult)
SPANCOM_SESSION_CODEC(RemoveGroup)
SPANCOM_SESSION_CODEC(ResultOnly)
SPANCOM_SESSION_CODEC(AddItems)
SPANCOM_SESSION_CODEC(AddItemsResult)
SPANCOM_SESSION_CODEC(ValidateItems)
SPANCOM_SESSION_CODEC(ItemHandles)
SPANCOM_SESSION_CODEC(SetDatatypes)
SPANCOM_SESSION_CODEC(ItemErrors)
SPANCOM_SESSION_CODEC(Read)
SPANCOM_SESSION_CODEC(ReadResult)
SPANCOM_SESSION_CODEC(Write)
SPANCOM_SESSION_CODEC(AsyncRead)
SPANCOM_SESSION_CODEC(AsyncWrite)
SPANCOM_SESSION_CODEC(Refresh)
SPANCOM_SESSION_CODEC(Cancel)
SPANCOM_SESSION_CODEC(ItemValues)
SPANCOM_SESSION_CODEC(WriteComplete)
SPANCOM_SESSION_CODEC(CancelComplete)
SPANCOM_SESSION_CODEC(Browse)
SPANCOM_SESSION_CODEC(BrowseResult)
SPANCOM_SESSION_CODEC(GetProperties)
SPANCOM_SESSION_CODEC(Properties)
SPANCOM_SESSION_CODEC(ServerList)
SPANCOM_SESSION_CODEC(ItemAttributesRequest)
SPANCOM_SESSION_CODEC(ItemAttributesResult)
#undef SPANCOM_SESSION_CODEC

}  // namespace codec
}  // namespace spancom
