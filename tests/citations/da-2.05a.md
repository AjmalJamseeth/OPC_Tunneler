# Citation: OPC Data Access 2.05a (WP-2.1 onward)

**Source:** *OPC Data Access Custom Interface Specification*, version 2.05A, 28 June 2002, 194 pages. This is the owner's copy, outside the repository (`D:\Dev\OPC_Specs\OPC-DA specifications 2.05A.pdf`); it must not be committed. It is read, not copied. Page numbers are the document's own.

## Definitions (`src/opc/opc_da.h`, `src/opc/opc_error.h`; ADR-0020)

| Place | Pages | What it establishes |
|---|---|---|
| Appendix B, "Data Access IDL Specification": the type definitions | 172–175 | The enumerations (data source, browse type, name-space type, browse direction, EU type, server state, enumeration scope) and their values; access-right masks; OPCHANDLE; the structures OPCGROUPHEADER, OPCITEMHEADER1/2, OPCGROUPHEADERWRITE, OPCITEMHEADERWRITE, OPCITEMSTATE, OPCSERVERSTATUS, OPCITEMDEF, OPCITEMATTRIBUTES and OPCITEMRESULT, with member order and types |
| Appendix B: quality flag definitions | 174–175 | Quality, status and limit masks and their values (also described in section 6.8, pages 162–165) |
| Appendix B: interface definitions | 175–184 | The twelve DA interfaces: identifier (uuid), method order, parameter order and types. IOPCServer, IOPCServerPublicGroups, IOPCBrowseServerAddressSpace, IOPCGroupStateMgt, IOPCPublicGroupStateMgt, IOPCSyncIO, IOPCAsyncIO, IOPCItemMgt, IEnumOPCItemAttributes, IOPCDataCallback, IOPCAsyncIO2, IOPCItemProperties |
| Section 4.4.3, IOPCCommon | 30–31 | The five IOPCCommon methods and their parameters, in the order listed. The interface belongs to the OPC Common definitions; its identifier is taken from the Core Components registration (below) |
| Section 4.6.2, IOPCShutdown | 140 | The single IOPCShutdown method and its parameter. Identifier as for IOPCCommon |
| Section 5.1, Component Categories | 148 | CATID_OPCDAServer10 and CATID_OPCDAServer20 |
| Appendix A, OPCERROR.H | 168–171 | The OPC_E_ and OPC_S_ codes and their values |

**Independent check:** `opc.definitions_match_registration` compares each interface with the registration the OPC Core Components made on the build laptop (`HKEY_CLASSES_ROOT\Interface\{IID}`): name, and number of methods (`NumMethods`). On 9 December 2026 all fourteen interfaces matched. The method order is checked by every call through the Core Components' proxy, which dispatches by method position: the tests against the out-of-process test simulation server (WP-2.1, sub-tasks 3 and 4).

**Extraction note:** the PDF's text was read with two extraction modes, column layout and reading order. Page breaks displace lines in the reading-order mode, and the column layout mixes up aligned columns, so every transcribed block was checked in both.

## Interface set and registration (WP-2.2)

| Place | Pages | What it establishes |
|---|---|---|
| 4.2.1 Version Interoperability, table "Data Access Server — Required Interfaces" | 17 | For a version 2.0 server object: IOPCServer, IOPCCommon, IConnectionPointContainer and IOPCItemProperties required; IOPCServerPublicGroups and IOPCBrowseServerAddressSpace optional. For the group object: IOPCItemMgt, IOPCGroupStateMgt, IOPCSyncIO, IOPCAsyncIO2 and IConnectionPointContainer required; IOPCPublicGroupStateMgt optional; IOPCAsyncIO and IDataObject version 1.0 only. (Read in reading order: the column layout mixes the group rows) |
| 4.4.1 OPCServer Overview | 29 | The interfaces of the server object, and that a group enumerator is obtained through CreateGroupEnumerator, not QueryInterface |
| 5.1 Component Categories | 148 | A server creates the categories it uses, registers for them, and is removed from them when unregistered |
| 5.2 Registry Entries for Custom Interface | 148–149 | Minimum entries: ProgID key with description, `CLSID` and `OPC` subkeys (`OPC\Vendor` optional); CLSID key with description and `ProgID`; at least one of `InprocServer32`, `LocalServer32`, `InprocHandler32` |

## Behaviour (expected results)

Entries are added here by the sub-tasks that use them, each with section and page.

| Place | Pages | Expected result used by | What the test expects |
|---|---|---|---|
| 4.4.4.1 IOPCServer::AddGroup, return codes | 31–32 | `opc.sim_groups_items_sync_io` | A server that revises the requested update rate returns OPC_S_UNSUPPORTEDRATE with the revised rate; a duplicate group name gives OPC_E_DUPLICATENAME |
| 4.5.2.1 IOPCItemMgt::AddItems, return codes | 75–76 | same | S_FALSE when some items fail; the item not in the address space reports OPC_E_UNKNOWNITEMID; the others are added |
| 4.5.5.1 IOPCSyncIO::Read, return codes and comments | 93–94 | same | S_FALSE when an item fails; an invalid handle fails only that item, with OPC_E_INVALIDHANDLE |
| 4.5.5.2 IOPCSyncIO::Write, return codes | 96–97 | same | S_FALSE when an item fails; OPC_E_BADRIGHTS for an item that cannot be written |
| 4.3.3 Subscription via IOPCDataCallback | 26 | `opc.sim_subscription_async_shutdown` | Active items of an active group, with callbacks enabled, are reported through OnDataChange when value or quality changed; the first callback after connecting carries every active item |
| 4.4.4.6 IOPCServer::CreateGroupEnumerator, parameters and return codes | 38–39 | `opc.sim_enumerators_clone_setname`, `facade.tc313_public_groups`, `facade.enumerators_clone_equal_to_direct` | The scopes for private, public and all groups; IID_IEnumUnknown or IID_IEnumString; S_FALSE when nothing satisfies the request, with an empty enumerator returned all the same; E_NOINTERFACE for another interface |
| 4.5.2.7 IOPCItemMgt::CreateEnumerator | 83 | same | Only IID_IEnumOPCItemAttributes; a bad riid gives E_INVALIDARG; S_FALSE when the group has no items, and NULL for any result other than S_OK |
| 4.5.8 IEnumOPCItemAttributes, 4.5.8.1–4.5.8.4 | 114–117 | same | Next returns OPCITEMATTRIBUTES the client frees (item ID, access path, blob, EU information); Skip, Reset and Clone (the clone starts in the same state) |
| 6.7.4 OPCITEMATTRIBUTES | 158–159 | same | Access path, item ID, active, client and server handles, access rights, blob, requested type (the canonical type when the request was rejected), canonical type, EU type (0: none, with VT_EMPTY) and EU information |
| 4.5.3.3 IOPCGroupStateMgt::SetName | 88 | same | The name must be unique for the client: OPC_E_DUPLICATENAME otherwise |
| 4.5.3.4 IOPCGroupStateMgt::CloneGroup | 89–90 | same | A private copy with a unique name (generated when the name is empty); the same update rate, items, group and item client handles and requested types; initially inactive; a new server handle; no sink connected; independent of the original; OPC_E_DUPLICATENAME for a name in use |
| 4.6.1.1 IOPCDataCallback::OnDataChange, dwTransid | 133 | same | 0 for changes; for a Refresh2, the client's transaction ID |
| 4.5.6.1 IOPCAsyncIO2::Read, return codes | 100–101 | same | CONNECT_E_NOCONNECTION when no callback is connected; otherwise the result arrives through OnReadComplete with the client's transaction ID |
| 4.5.6.2 IOPCAsyncIO2::Write | 102–103 | same | The result arrives through OnWriteComplete with the client's transaction ID |
| 4.5.6.3 IOPCAsyncIO2::Refresh2 | 103–104 | same | OnDataChange for every active item with the client's transaction ID; E_FAIL for an inactive group or a group without active items |
| 4.4.8.3 IOPCBrowseServerAddressSpace::BrowseOPCItemIDs, return codes | 63 | WP-3.1 (browse rule: a browse left empty by the rule) | S_FALSE when there is nothing to enumerate; an empty enumerator is still returned |
| 4.5.6.3 IOPCAsyncIO2::Refresh2, comments: the initial callback | 106 | WP-2.10 (`facade.initial_callback_after_late_advise`) | Connecting a callback (Advise) gives an initial OnDataChange with the group's values and transaction 0; Refresh2 behaves the same, with the client's transaction ID |
| 4.5.6.4 IOPCAsyncIO2::Cancel2, return codes and comments | 108 | WP-2.13, review M-05 (`facade.async_completion_once_and_cancel_ids_released`) | E_FAIL when the cancel ID is not valid or the transaction can no longer be cancelled; after a failed cancel, the call's own completion may come or may already have come |
| 4.4.5 IConnectionPointContainer on OPCServer; 4.6.2 IOPCShutdown | 40; 140 | same | The client connects IOPCShutdown through the server's connection point and receives ShutdownRequest with a reason |

These behaviours are implemented by the test simulation server (`tests/opcsim`) and are checked on it through the real proxy. The connector tests that follow use them as the expected reactions of a conforming server.
