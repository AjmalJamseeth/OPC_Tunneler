#include "codec/session.h"

namespace spancom {
namespace codec {

namespace {

// Smallest encoded sizes, for the count checks before allocating.
const std::size_t kHandleBytes = 4;
const std::size_t kTypeBytes = 2;
const std::size_t kItemDefMinBytes = 4 + 4 + 1 + 4 + 2 + 4;  // two strings, flag, handle, type, blob
const std::size_t kItemResultMinBytes = 4 + 4 + 2 + 4 + 4;
const std::size_t kItemValueMinBytes = 4 + 4 + 2 + 8 + 2;    // ..., value type at least
const std::size_t kValueMinBytes = 2;

void put_bool(Writer& w, bool b) { w.u8(b ? 1 : 0); }
bool get_bool(Reader& r, bool* b) {
    std::uint8_t v = 0;
    if (!r.u8(&v)) return false;
    if (v > 1) return r.fail("format.bool", "a flag must be 0 or 1");
    *b = v == 1;
    return true;
}

// A string with a length limit in UTF-16 code units. The null-string marker
// is refused: the session messages never write it (a NULL from COM is sent
// as an empty string), and accepting it would give one message two
// encodings (found by the fuzzer, WP-2.1).
bool get_text(Reader& r, std::wstring* out, std::size_t max_chars, const char* what) {
    bool is_null = false;
    if (!r.string(out, &is_null)) return false;
    if (is_null) {
        return r.fail("format.null", std::string(what) + ": a null string is not allowed here");
    }
    if (out->size() > max_chars) {
        return r.fail("limit.string", std::string(what) + ": " + std::to_string(out->size()) +
                                          " characters exceed " + std::to_string(max_chars));
    }
    return true;
}

bool get_blob(Reader& r, std::string* out) {
    if (!r.bytes(out)) return false;
    if (out->size() > kMaxBlobBytes) {
        return r.fail("limit.bytes", "item blob of " + std::to_string(out->size()) + " bytes");
    }
    return true;
}

void put_status(Writer& w, const ServerStatus& s) {
    w.u64(s.start_time);
    w.u64(s.current_time);
    w.u64(s.last_update_time);
    w.u32(s.state);
    w.u32(s.group_count);
    w.u32(s.band_width);
    w.u16(s.major);
    w.u16(s.minor);
    w.u16(s.build);
    w.string(s.vendor_info);
}
bool get_status(Reader& r, ServerStatus* s) {
    return r.u64(&s->start_time) && r.u64(&s->current_time) && r.u64(&s->last_update_time) &&
           r.u32(&s->state) && r.u32(&s->group_count) && r.u32(&s->band_width) &&
           r.u16(&s->major) && r.u16(&s->minor) && r.u16(&s->build) &&
           get_text(r, &s->vendor_info, kMaxItemIdChars, "vendor info");
}

void put_handles(Writer& w, const std::vector<std::uint32_t>& h) {
    w.u32(static_cast<std::uint32_t>(h.size()));
    for (std::uint32_t x : h) w.u32(x);
}
bool get_handles(Reader& r, std::vector<std::uint32_t>* h, const char* what) {
    std::uint32_t n = 0;
    if (!r.count(&n, kHandleBytes, what)) return false;
    h->resize(n);
    for (std::uint32_t i = 0; i < n; ++i) {
        if (!r.u32(&(*h)[i])) return false;
    }
    return true;
}

void put_values(Writer& w, const std::vector<Value>& v) {
    w.u32(static_cast<std::uint32_t>(v.size()));
    for (const Value& x : v) encode_value(w, x);
}
bool get_values(Reader& r, std::vector<Value>* v, std::size_t expected) {
    std::uint32_t n = 0;
    if (!r.count(&n, kValueMinBytes, "values")) return false;
    if (n != expected) {
        return r.fail("format.count", "values and handles differ in number");
    }
    v->resize(n);
    for (std::uint32_t i = 0; i < n; ++i) {
        if (!decode_value(r, &(*v)[i])) return false;
    }
    return true;
}

void put_item_value(Writer& w, const ItemValue& v) {
    w.u32(v.client);
    w.u32(v.error);
    w.u16(v.quality);
    w.u64(v.timestamp);
    encode_value(w, v.value);
}
bool get_item_value(Reader& r, ItemValue* v) {
    return r.u32(&v->client) && r.u32(&v->error) && r.u16(&v->quality) && r.u64(&v->timestamp) &&
           decode_value(r, &v->value);
}
void put_item_values(Writer& w, const std::vector<ItemValue>& items) {
    w.u32(static_cast<std::uint32_t>(items.size()));
    for (const ItemValue& v : items) put_item_value(w, v);
}
bool get_item_values(Reader& r, std::vector<ItemValue>* items) {
    std::uint32_t n = 0;
    if (!r.count(&n, kItemValueMinBytes, "item values")) return false;
    items->resize(n);
    for (std::uint32_t i = 0; i < n; ++i) {
        if (!get_item_value(r, &(*items)[i])) return false;
    }
    return true;
}

template <typename T, typename F>
bool decode_with(const std::string& payload, T* m, CodecError* e, const Limits& l, F body) {
    Reader r(payload.data(), payload.size(), l);
    *m = T();
    const bool ok = body(r, m) && r.expect_end();
    if (e != nullptr) *e = r.error();
    return ok;
}

}  // namespace

// ---------------------------------------------------------------- session

std::string encode(const Open& m) {
    Writer w;
    w.string(m.exposure);
    w.string(m.client_name);
    w.u32(m.lcid);
    return w.take();
}
bool decode(const std::string& p, Open* m, CodecError* e, const Limits& l) {
    return decode_with(p, m, e, l, [](Reader& r, Open* x) {
        return get_text(r, &x->exposure, kMaxExposureBytes, "exposure") &&
               get_text(r, &x->client_name, kMaxExposureBytes, "client name") && r.u32(&x->lcid);
    });
}

std::string encode(const OpenAck& m) {
    Writer w;
    w.u32(m.result);
    put_status(w, m.status);
    w.u32(m.interfaces);
    return w.take();
}
bool decode(const std::string& p, OpenAck* m, CodecError* e, const Limits& l) {
    return decode_with(p, m, e, l, [](Reader& r, OpenAck* x) {
        return r.u32(&x->result) && get_status(r, &x->status) && r.u32(&x->interfaces);
    });
}

std::string encode(const CloseSession& m) {
    Writer w;
    w.u32(m.reason);
    return w.take();
}
bool decode(const std::string& p, CloseSession* m, CodecError* e, const Limits& l) {
    return decode_with(p, m, e, l, [](Reader& r, CloseSession* x) { return r.u32(&x->reason); });
}

std::string encode(const StatusResult& m) {
    Writer w;
    w.u32(m.result);
    put_status(w, m.status);
    return w.take();
}
bool decode(const std::string& p, StatusResult* m, CodecError* e, const Limits& l) {
    return decode_with(p, m, e, l, [](Reader& r, StatusResult* x) {
        return r.u32(&x->result) && get_status(r, &x->status);
    });
}

std::string encode(const ShutdownNotice& m) {
    Writer w;
    w.string(m.reason);
    return w.take();
}
bool decode(const std::string& p, ShutdownNotice* m, CodecError* e, const Limits& l) {
    return decode_with(p, m, e, l, [](Reader& r, ShutdownNotice* x) {
        return get_text(r, &x->reason, kMaxItemIdChars, "reason");
    });
}

// ---------------------------------------------------------------- group

std::string encode(const AddGroup& m) {
    Writer w;
    w.string(m.name);
    put_bool(w, m.active);
    w.u32(m.update_rate);
    w.u32(m.client_group);
    put_bool(w, m.has_time_bias);
    w.i32(m.time_bias);
    put_bool(w, m.has_deadband);
    w.f32(m.deadband);
    w.u32(m.lcid);
    return w.take();
}
bool decode(const std::string& p, AddGroup* m, CodecError* e, const Limits& l) {
    return decode_with(p, m, e, l, [](Reader& r, AddGroup* x) {
        return get_text(r, &x->name, kMaxGroupNameChars, "group name") &&
               get_bool(r, &x->active) && r.u32(&x->update_rate) && r.u32(&x->client_group) &&
               get_bool(r, &x->has_time_bias) && r.i32(&x->time_bias) &&
               get_bool(r, &x->has_deadband) && r.f32(&x->deadband) && r.u32(&x->lcid);
    });
}

std::string encode(const AddGroupResult& m) {
    Writer w;
    w.u32(m.result);
    w.u32(m.server_group);
    w.u32(m.revised_rate);
    return w.take();
}
bool decode(const std::string& p, AddGroupResult* m, CodecError* e, const Limits& l) {
    return decode_with(p, m, e, l, [](Reader& r, AddGroupResult* x) {
        return r.u32(&x->result) && r.u32(&x->server_group) && r.u32(&x->revised_rate);
    });
}

std::string encode(const SetGroupState& m) {
    Writer w;
    w.u32(m.server_group);
    put_bool(w, m.has_update_rate);
    w.u32(m.update_rate);
    put_bool(w, m.has_active);
    put_bool(w, m.active);
    put_bool(w, m.has_time_bias);
    w.i32(m.time_bias);
    put_bool(w, m.has_deadband);
    w.f32(m.deadband);
    put_bool(w, m.has_lcid);
    w.u32(m.lcid);
    put_bool(w, m.has_client_group);
    w.u32(m.client_group);
    return w.take();
}
bool decode(const std::string& p, SetGroupState* m, CodecError* e, const Limits& l) {
    return decode_with(p, m, e, l, [](Reader& r, SetGroupState* x) {
        return r.u32(&x->server_group) && get_bool(r, &x->has_update_rate) &&
               r.u32(&x->update_rate) && get_bool(r, &x->has_active) && get_bool(r, &x->active) &&
               get_bool(r, &x->has_time_bias) && r.i32(&x->time_bias) &&
               get_bool(r, &x->has_deadband) && r.f32(&x->deadband) && get_bool(r, &x->has_lcid) &&
               r.u32(&x->lcid) && get_bool(r, &x->has_client_group) && r.u32(&x->client_group);
    });
}

std::string encode(const SetGroupStateResult& m) {
    Writer w;
    w.u32(m.result);
    w.u32(m.revised_rate);
    return w.take();
}
bool decode(const std::string& p, SetGroupStateResult* m, CodecError* e, const Limits& l) {
    return decode_with(p, m, e, l, [](Reader& r, SetGroupStateResult* x) {
        return r.u32(&x->result) && r.u32(&x->revised_rate);
    });
}

std::string encode(const RemoveGroup& m) {
    Writer w;
    w.u32(m.server_group);
    put_bool(w, m.force);
    return w.take();
}
bool decode(const std::string& p, RemoveGroup* m, CodecError* e, const Limits& l) {
    return decode_with(p, m, e, l, [](Reader& r, RemoveGroup* x) {
        return r.u32(&x->server_group) && get_bool(r, &x->force);
    });
}

std::string encode(const ResultOnly& m) {
    Writer w;
    w.u32(m.result);
    return w.take();
}
bool decode(const std::string& p, ResultOnly* m, CodecError* e, const Limits& l) {
    return decode_with(p, m, e, l, [](Reader& r, ResultOnly* x) { return r.u32(&x->result); });
}

// ---------------------------------------------------------------- items

std::string encode(const AddItems& m) {
    Writer w;
    w.u32(m.server_group);
    w.u32(static_cast<std::uint32_t>(m.items.size()));
    for (const ItemDef& d : m.items) {
        w.string(d.access_path);
        w.string(d.item_id);
        put_bool(w, d.active);
        w.u32(d.client);
        w.u16(d.requested_type);
        w.bytes(d.blob);
    }
    return w.take();
}
bool decode(const std::string& p, AddItems* m, CodecError* e, const Limits& l) {
    return decode_with(p, m, e, l, [](Reader& r, AddItems* x) {
        std::uint32_t n = 0;
        if (!r.u32(&x->server_group) || !r.count(&n, kItemDefMinBytes, "items")) return false;
        x->items.resize(n);
        for (ItemDef& d : x->items) {
            if (!get_text(r, &d.access_path, kMaxItemIdChars, "access path") ||
                !get_text(r, &d.item_id, kMaxItemIdChars, "item ID") || !get_bool(r, &d.active) ||
                !r.u32(&d.client) || !r.u16(&d.requested_type) || !get_blob(r, &d.blob)) {
                return false;
            }
        }
        return true;
    });
}

std::string encode(const ValidateItems& m) {
    std::string out = encode(m.items);
    out.push_back(static_cast<char>(m.blob_update ? 1 : 0));
    return out;
}
bool decode(const std::string& p, ValidateItems* m, CodecError* e, const Limits& l) {
    *m = ValidateItems();
    if (p.empty()) {
        Reader r(p.data(), 0, l);
        r.fail("format.truncated", "an empty VALIDATE_ITEMS");
        if (e != nullptr) *e = r.error();
        return false;
    }
    const unsigned char flag = static_cast<unsigned char>(p[p.size() - 1]);
    if (flag > 1) {
        Reader r(p.data(), p.size(), l);
        r.fail("format.bool", "a flag must be 0 or 1");
        if (e != nullptr) *e = r.error();
        return false;
    }
    m->blob_update = flag == 1;
    return decode(p.substr(0, p.size() - 1), &m->items, e, l);
}

std::string encode(const AddItemsResult& m) {
    Writer w;
    w.u32(m.result);
    w.u32(static_cast<std::uint32_t>(m.items.size()));
    for (const ItemResult& i : m.items) {
        w.u32(i.error);
        w.u32(i.server);
        w.u16(i.canonical_type);
        w.u32(i.access_rights);
        w.bytes(i.blob);
    }
    return w.take();
}
bool decode(const std::string& p, AddItemsResult* m, CodecError* e, const Limits& l) {
    return decode_with(p, m, e, l, [](Reader& r, AddItemsResult* x) {
        std::uint32_t n = 0;
        if (!r.u32(&x->result) || !r.count(&n, kItemResultMinBytes, "item results")) return false;
        x->items.resize(n);
        for (ItemResult& i : x->items) {
            if (!r.u32(&i.error) || !r.u32(&i.server) || !r.u16(&i.canonical_type) ||
                !r.u32(&i.access_rights) || !get_blob(r, &i.blob)) {
                return false;
            }
        }
        return true;
    });
}

std::string encode(const ItemHandles& m) {
    Writer w;
    w.u32(m.server_group);
    put_bool(w, m.active);
    put_handles(w, m.handles);
    return w.take();
}
bool decode(const std::string& p, ItemHandles* m, CodecError* e, const Limits& l) {
    return decode_with(p, m, e, l, [](Reader& r, ItemHandles* x) {
        return r.u32(&x->server_group) && get_bool(r, &x->active) &&
               get_handles(r, &x->handles, "handles");
    });
}

std::string encode(const SetDatatypes& m) {
    Writer w;
    w.u32(m.server_group);
    put_handles(w, m.handles);
    for (std::size_t i = 0; i < m.handles.size(); ++i) {
        w.u16(i < m.types.size() ? m.types[i] : 0);
    }
    return w.take();
}
bool decode(const std::string& p, SetDatatypes* m, CodecError* e, const Limits& l) {
    return decode_with(p, m, e, l, [](Reader& r, SetDatatypes* x) {
        if (!r.u32(&x->server_group) || !get_handles(r, &x->handles, "handles")) return false;
        if (static_cast<std::uint64_t>(x->handles.size()) * kTypeBytes > r.remaining()) {
            return r.fail("format.truncated", "item types missing");
        }
        x->types.resize(x->handles.size());
        for (std::uint16_t& t : x->types) {
            if (!r.u16(&t)) return false;
        }
        return true;
    });
}

std::string encode(const ItemErrors& m) {
    Writer w;
    w.u32(m.result);
    put_handles(w, m.errors);
    return w.take();
}
bool decode(const std::string& p, ItemErrors* m, CodecError* e, const Limits& l) {
    return decode_with(p, m, e, l, [](Reader& r, ItemErrors* x) {
        return r.u32(&x->result) && get_handles(r, &x->errors, "item errors");
    });
}

// ---------------------------------------------------------------- input/output

std::string encode(const Read& m) {
    Writer w;
    w.u32(m.server_group);
    w.u8(m.source);
    put_handles(w, m.handles);
    return w.take();
}
bool decode(const std::string& p, Read* m, CodecError* e, const Limits& l) {
    return decode_with(p, m, e, l, [](Reader& r, Read* x) {
        return r.u32(&x->server_group) && r.u8(&x->source) && get_handles(r, &x->handles, "handles");
    });
}

std::string encode(const ReadResult& m) {
    Writer w;
    w.u32(m.result);
    put_item_values(w, m.items);
    return w.take();
}
bool decode(const std::string& p, ReadResult* m, CodecError* e, const Limits& l) {
    return decode_with(p, m, e, l, [](Reader& r, ReadResult* x) {
        return r.u32(&x->result) && get_item_values(r, &x->items);
    });
}

std::string encode(const Write& m) {
    Writer w;
    w.u32(m.server_group);
    put_handles(w, m.handles);
    put_values(w, m.values);
    w.string(m.account);
    return w.take();
}
bool decode(const std::string& p, Write* m, CodecError* e, const Limits& l) {
    return decode_with(p, m, e, l, [](Reader& r, Write* x) {
        return r.u32(&x->server_group) && get_handles(r, &x->handles, "handles") &&
               get_values(r, &x->values, x->handles.size()) &&
               get_text(r, &x->account, kMaxAccountBytes, "account");
    });
}

std::string encode(const AsyncRead& m) {
    Writer w;
    w.u32(m.server_group);
    w.u32(m.transaction);
    put_handles(w, m.handles);
    return w.take();
}
bool decode(const std::string& p, AsyncRead* m, CodecError* e, const Limits& l) {
    return decode_with(p, m, e, l, [](Reader& r, AsyncRead* x) {
        return r.u32(&x->server_group) && r.u32(&x->transaction) &&
               get_handles(r, &x->handles, "handles");
    });
}

std::string encode(const AsyncWrite& m) {
    Writer w;
    w.u32(m.server_group);
    w.u32(m.transaction);
    put_handles(w, m.handles);
    put_values(w, m.values);
    w.string(m.account);
    return w.take();
}
bool decode(const std::string& p, AsyncWrite* m, CodecError* e, const Limits& l) {
    return decode_with(p, m, e, l, [](Reader& r, AsyncWrite* x) {
        return r.u32(&x->server_group) && r.u32(&x->transaction) &&
               get_handles(r, &x->handles, "handles") &&
               get_values(r, &x->values, x->handles.size()) &&
               get_text(r, &x->account, kMaxAccountBytes, "account");
    });
}

std::string encode(const Refresh& m) {
    Writer w;
    w.u32(m.server_group);
    w.u32(m.transaction);
    w.u8(m.source);
    return w.take();
}
bool decode(const std::string& p, Refresh* m, CodecError* e, const Limits& l) {
    return decode_with(p, m, e, l, [](Reader& r, Refresh* x) {
        return r.u32(&x->server_group) && r.u32(&x->transaction) && r.u8(&x->source);
    });
}

std::string encode(const Cancel& m) {
    Writer w;
    w.u32(m.server_group);
    w.u32(m.transaction);
    return w.take();
}
bool decode(const std::string& p, Cancel* m, CodecError* e, const Limits& l) {
    return decode_with(p, m, e, l, [](Reader& r, Cancel* x) {
        return r.u32(&x->server_group) && r.u32(&x->transaction);
    });
}

std::string encode(const ItemValues& m) {
    Writer w;
    w.u32(m.client_group);
    w.u32(m.transaction);
    w.u32(m.master_quality);
    w.u32(m.master_error);
    put_item_values(w, m.items);
    return w.take();
}
bool decode(const std::string& p, ItemValues* m, CodecError* e, const Limits& l) {
    return decode_with(p, m, e, l, [](Reader& r, ItemValues* x) {
        return r.u32(&x->client_group) && r.u32(&x->transaction) && r.u32(&x->master_quality) &&
               r.u32(&x->master_error) && get_item_values(r, &x->items);
    });
}

std::string encode(const WriteComplete& m) {
    Writer w;
    w.u32(m.client_group);
    w.u32(m.transaction);
    w.u32(m.master_error);
    put_handles(w, m.clients);
    for (std::size_t i = 0; i < m.clients.size(); ++i) {
        w.u32(i < m.errors.size() ? m.errors[i] : 0);
    }
    return w.take();
}
bool decode(const std::string& p, WriteComplete* m, CodecError* e, const Limits& l) {
    return decode_with(p, m, e, l, [](Reader& r, WriteComplete* x) {
        if (!r.u32(&x->client_group) || !r.u32(&x->transaction) || !r.u32(&x->master_error) ||
            !get_handles(r, &x->clients, "client handles")) {
            return false;
        }
        if (static_cast<std::uint64_t>(x->clients.size()) * kHandleBytes > r.remaining()) {
            return r.fail("format.truncated", "item errors missing");
        }
        x->errors.resize(x->clients.size());
        for (std::uint32_t& err : x->errors) {
            if (!r.u32(&err)) return false;
        }
        return true;
    });
}

std::string encode(const CancelComplete& m) {
    Writer w;
    w.u32(m.client_group);
    w.u32(m.transaction);
    return w.take();
}
bool decode(const std::string& p, CancelComplete* m, CodecError* e, const Limits& l) {
    return decode_with(p, m, e, l, [](Reader& r, CancelComplete* x) {
        return r.u32(&x->client_group) && r.u32(&x->transaction);
    });
}

// ---------------------------------------------------------------- browse, properties

namespace {
const std::size_t kStringMinBytes = 4;
const std::size_t kPropertyMinBytes = 4 + 4 + 2 + 2 + 4 + 4;
}  // namespace

std::string encode(const Browse& m) {
    Writer w;
    w.u8(m.op);
    w.u32(m.kind);
    w.string(m.text);
    w.u16(m.data_type);
    w.u32(m.access_rights);
    return w.take();
}
bool decode(const std::string& p, Browse* m, CodecError* e, const Limits& l) {
    return decode_with(p, m, e, l, [](Reader& r, Browse* x) {
        if (!r.u8(&x->op)) return false;
        if (x->op < kBrowseOrganization || x->op > kBrowseAccessPaths) {
            return r.fail("format.value", "unknown browse operation " + std::to_string(x->op));
        }
        return r.u32(&x->kind) && get_text(r, &x->text, kMaxItemIdChars, "browse text") &&
               r.u16(&x->data_type) && r.u32(&x->access_rights);
    });
}

std::string encode(const BrowseResult& m) {
    Writer w;
    w.u32(m.result);
    w.u32(m.value);
    w.string(m.item_id);
    w.u32(static_cast<std::uint32_t>(m.strings.size()));
    for (const std::wstring& x : m.strings) w.string(x);
    return w.take();
}
bool decode(const std::string& p, BrowseResult* m, CodecError* e, const Limits& l) {
    return decode_with(p, m, e, l, [](Reader& r, BrowseResult* x) {
        std::uint32_t n = 0;
        if (!r.u32(&x->result) || !r.u32(&x->value) ||
            !get_text(r, &x->item_id, kMaxItemIdChars, "item ID") ||
            !r.count(&n, kStringMinBytes, "browse strings")) {
            return false;
        }
        x->strings.resize(n);
        for (std::wstring& str : x->strings) {
            if (!get_text(r, &str, kMaxItemIdChars, "browse string")) return false;
        }
        return true;
    });
}

std::string encode(const GetProperties& m) {
    Writer w;
    w.u8(m.op);
    w.string(m.item_id);
    put_handles(w, m.ids);
    return w.take();
}
bool decode(const std::string& p, GetProperties* m, CodecError* e, const Limits& l) {
    return decode_with(p, m, e, l, [](Reader& r, GetProperties* x) {
        if (!r.u8(&x->op)) return false;
        if (x->op < kPropertiesQuery || x->op > kPropertiesLookup) {
            return r.fail("format.value", "unknown properties operation " + std::to_string(x->op));
        }
        return get_text(r, &x->item_id, kMaxItemIdChars, "item ID") &&
               get_handles(r, &x->ids, "property IDs");
    });
}

std::string encode(const Properties& m) {
    Writer w;
    w.u32(m.result);
    w.u32(static_cast<std::uint32_t>(m.items.size()));
    for (const PropertyEntry& x : m.items) {
        w.u32(x.id);
        w.string(x.description);
        w.u16(x.data_type);
        encode_value(w, x.value);
        w.string(x.item_id);
        w.u32(x.error);
    }
    return w.take();
}
bool decode(const std::string& p, Properties* m, CodecError* e, const Limits& l) {
    return decode_with(p, m, e, l, [](Reader& r, Properties* x) {
        std::uint32_t n = 0;
        if (!r.u32(&x->result) || !r.count(&n, kPropertyMinBytes, "properties")) return false;
        x->items.resize(n);
        for (PropertyEntry& y : x->items) {
            if (!r.u32(&y.id) || !get_text(r, &y.description, kMaxItemIdChars, "description") ||
                !r.u16(&y.data_type) || !decode_value(r, &y.value) ||
                !get_text(r, &y.item_id, kMaxItemIdChars, "item ID") || !r.u32(&y.error)) {
                return false;
            }
        }
        return true;
    });
}

std::string encode(const ServerList& m) {
    Writer w;
    w.u32(m.result);
    w.u32(static_cast<std::uint32_t>(m.servers.size()));
    for (const ServerEntry& x : m.servers) {
        w.string(x.prog_id);
        w.string(x.description);
        w.string(x.clsid);
        w.u32(x.versions);
        put_bool(w, x.exposed);
    }
    return w.take();
}
bool decode(const std::string& p, ServerList* m, CodecError* e, const Limits& l) {
    return decode_with(p, m, e, l, [](Reader& r, ServerList* x) {
        std::uint32_t n = 0;
        if (!r.u32(&x->result) || !r.count(&n, 4 + 4 + 4 + 4 + 1, "servers")) return false;
        x->servers.resize(n);
        for (ServerEntry& y : x->servers) {
            if (!get_text(r, &y.prog_id, kMaxItemIdChars, "ProgID") ||
                !get_text(r, &y.description, kMaxItemIdChars, "description") ||
                !get_text(r, &y.clsid, kMaxItemIdChars, "class") || !r.u32(&y.versions) ||
                !get_bool(r, &y.exposed)) {
                return false;
            }
        }
        return true;
    });
}

std::string encode(const ItemAttributesRequest& m) {
    Writer w;
    w.u32(m.server_group);
    return w.take();
}
bool decode(const std::string& p, ItemAttributesRequest* m, CodecError* e, const Limits& l) {
    return decode_with(p, m, e, l,
                       [](Reader& r, ItemAttributesRequest* x) { return r.u32(&x->server_group); });
}

std::string encode(const ItemAttributesResult& m) {
    Writer w;
    w.u32(m.result);
    w.u32(static_cast<std::uint32_t>(m.items.size()));
    for (const ItemAttribute& a : m.items) {
        w.string(a.access_path);
        w.string(a.item_id);
        put_bool(w, a.active);
        w.u32(a.client);
        w.u32(a.access_rights);
        w.bytes(a.blob);
        w.u16(a.requested_type);
        w.u16(a.canonical_type);
        w.u32(a.eu_type);
        encode_value(w, a.eu_info);
    }
    return w.take();
}
bool decode(const std::string& p, ItemAttributesResult* m, CodecError* e, const Limits& l) {
    return decode_with(p, m, e, l, [](Reader& r, ItemAttributesResult* x) {
        // two strings, flag, handle, rights, blob, two types, EU type, value
        const std::size_t kMin = 4 + 4 + 1 + 4 + 4 + 4 + 2 + 2 + 4 + kValueMinBytes;
        std::uint32_t n = 0;
        if (!r.u32(&x->result) || !r.count(&n, kMin, "item attributes")) return false;
        x->items.resize(n);
        for (ItemAttribute& a : x->items) {
            if (!get_text(r, &a.access_path, kMaxItemIdChars, "access path") ||
                !get_text(r, &a.item_id, kMaxItemIdChars, "item ID") || !get_bool(r, &a.active) ||
                !r.u32(&a.client) || !r.u32(&a.access_rights) || !get_blob(r, &a.blob) ||
                !r.u16(&a.requested_type) || !r.u16(&a.canonical_type) || !r.u32(&a.eu_type) ||
                !decode_value(r, &a.eu_info)) {
                return false;
            }
        }
        return true;
    });
}

}  // namespace codec
}  // namespace spancom
