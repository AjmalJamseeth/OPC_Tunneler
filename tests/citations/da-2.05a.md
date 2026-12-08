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

## Behaviour (expected results)

Entries are added here by the sub-tasks that use them, each with section and page.
