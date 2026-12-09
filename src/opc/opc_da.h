// OPC Data Access 2.05a custom interface: definitions (ADR-0020).
//
// Transcribed from the OPC Data Access Custom Interface Specification 2.05A,
// Appendix B (IDL), section 5.1 (component categories) and section 6.8
// (quality flags). IOPCCommon and IOPCShutdown belong to the OPC Common
// definitions: their methods follow DA 2.05a sections 4.4.3 and 4.6.2, their
// identifiers the registration installed by the OPC Core Components.
// tests/opc checks every identifier and method count against that
// registration. Citations: tests/citations/da-2.05a.md.
//
// Plain C++ declarations, like the Windows SDK's COM headers: no MIDL step.
#pragma once

#include <windows.h>
#include <objidl.h>
#include <oaidl.h>

namespace spancom {
namespace opc {

// ---------------------------------------------------------------- Appendix B: types

enum OPCDATASOURCE { OPC_DS_CACHE = 1, OPC_DS_DEVICE = 2 };
enum OPCBROWSETYPE { OPC_BRANCH = 1, OPC_LEAF = 2, OPC_FLAT = 3 };
enum OPCNAMESPACETYPE { OPC_NS_HIERARCHIAL = 1, OPC_NS_FLAT = 2 };
enum OPCBROWSEDIRECTION { OPC_BROWSE_UP = 1, OPC_BROWSE_DOWN = 2, OPC_BROWSE_TO = 3 };
const DWORD OPC_READABLE = 1;
const DWORD OPC_WRITEABLE = 2;
enum OPCEUTYPE { OPC_NOENUM = 0, OPC_ANALOG = 1, OPC_ENUMERATED = 2 };
enum OPCSERVERSTATE {
    OPC_STATUS_RUNNING = 1,
    OPC_STATUS_FAILED = 2,
    OPC_STATUS_NOCONFIG = 3,
    OPC_STATUS_SUSPENDED = 4,
    OPC_STATUS_TEST = 5
};
enum OPCENUMSCOPE {
    OPC_ENUM_PRIVATE_CONNECTIONS = 1,
    OPC_ENUM_PUBLIC_CONNECTIONS = 2,
    OPC_ENUM_ALL_CONNECTIONS = 3,
    OPC_ENUM_PRIVATE = 4,
    OPC_ENUM_PUBLIC = 5,
    OPC_ENUM_ALL = 6
};

typedef DWORD OPCHANDLE;

struct OPCGROUPHEADER {
    DWORD dwSize;
    DWORD dwItemCount;
    OPCHANDLE hClientGroup;
    DWORD dwTransactionID;
    HRESULT hrStatus;
};
struct OPCITEMHEADER1 {
    OPCHANDLE hClient;
    DWORD dwValueOffset;
    WORD wQuality;
    WORD wReserved;
    FILETIME ftTimeStampItem;
};
struct OPCITEMHEADER2 {
    OPCHANDLE hClient;
    DWORD dwValueOffset;
    WORD wQuality;
    WORD wReserved;
};
struct OPCGROUPHEADERWRITE {
    DWORD dwItemCount;
    OPCHANDLE hClientGroup;
    DWORD dwTransactionID;
    HRESULT hrStatus;
};
struct OPCITEMHEADERWRITE {
    OPCHANDLE hClient;
    HRESULT dwError;
};
struct OPCITEMSTATE {
    OPCHANDLE hClient;
    FILETIME ftTimeStamp;
    WORD wQuality;
    WORD wReserved;
    VARIANT vDataValue;
};
struct OPCSERVERSTATUS {
    FILETIME ftStartTime;
    FILETIME ftCurrentTime;
    FILETIME ftLastUpdateTime;
    OPCSERVERSTATE dwServerState;
    DWORD dwGroupCount;
    DWORD dwBandWidth;
    WORD wMajorVersion;
    WORD wMinorVersion;
    WORD wBuildNumber;
    WORD wReserved;
    LPWSTR szVendorInfo;
};
struct OPCITEMDEF {
    LPWSTR szAccessPath;
    LPWSTR szItemID;
    BOOL bActive;
    OPCHANDLE hClient;
    DWORD dwBlobSize;
    BYTE* pBlob;
    VARTYPE vtRequestedDataType;
    WORD wReserved;
};
struct OPCITEMATTRIBUTES {
    LPWSTR szAccessPath;
    LPWSTR szItemID;
    BOOL bActive;
    OPCHANDLE hClient;
    OPCHANDLE hServer;
    DWORD dwAccessRights;
    DWORD dwBlobSize;
    BYTE* pBlob;
    VARTYPE vtRequestedDataType;
    VARTYPE vtCanonicalDataType;
    OPCEUTYPE dwEUType;
    VARIANT vEUInfo;
};
struct OPCITEMRESULT {
    OPCHANDLE hServer;
    VARTYPE vtCanonicalDataType;
    WORD wReserved;
    DWORD dwAccessRights;
    DWORD dwBlobSize;
    BYTE* pBlob;
};

// ---------------------------------------------------------------- quality flags (Appendix B; 6.8)

const WORD OPC_QUALITY_MASK = 0xC0;
const WORD OPC_STATUS_MASK = 0xFC;
const WORD OPC_LIMIT_MASK = 0x03;
const WORD OPC_QUALITY_BAD = 0x00;
const WORD OPC_QUALITY_UNCERTAIN = 0x40;
const WORD OPC_QUALITY_GOOD = 0xC0;
const WORD OPC_QUALITY_CONFIG_ERROR = 0x04;
const WORD OPC_QUALITY_NOT_CONNECTED = 0x08;
const WORD OPC_QUALITY_DEVICE_FAILURE = 0x0C;
const WORD OPC_QUALITY_SENSOR_FAILURE = 0x10;
const WORD OPC_QUALITY_LAST_KNOWN = 0x14;
const WORD OPC_QUALITY_COMM_FAILURE = 0x18;
const WORD OPC_QUALITY_OUT_OF_SERVICE = 0x1C;
const WORD OPC_QUALITY_LAST_USABLE = 0x44;
const WORD OPC_QUALITY_SENSOR_CAL = 0x50;
const WORD OPC_QUALITY_EGU_EXCEEDED = 0x54;
const WORD OPC_QUALITY_SUB_NORMAL = 0x58;
const WORD OPC_QUALITY_LOCAL_OVERRIDE = 0xD8;
const WORD OPC_LIMIT_OK = 0x00;
const WORD OPC_LIMIT_LOW = 0x01;
const WORD OPC_LIMIT_HIGH = 0x02;
const WORD OPC_LIMIT_CONST = 0x03;

// ---------------------------------------------------------------- identifiers

// Appendix B.
const IID IID_IOPCServer = {0x39c13a4d, 0x011e, 0x11d0, {0x96, 0x75, 0x00, 0x20, 0xaf, 0xd8, 0xad, 0xb3}};
const IID IID_IOPCServerPublicGroups = {0x39c13a4e, 0x011e, 0x11d0, {0x96, 0x75, 0x00, 0x20, 0xaf, 0xd8, 0xad, 0xb3}};
const IID IID_IOPCBrowseServerAddressSpace = {0x39c13a4f, 0x011e, 0x11d0, {0x96, 0x75, 0x00, 0x20, 0xaf, 0xd8, 0xad, 0xb3}};
const IID IID_IOPCGroupStateMgt = {0x39c13a50, 0x011e, 0x11d0, {0x96, 0x75, 0x00, 0x20, 0xaf, 0xd8, 0xad, 0xb3}};
const IID IID_IOPCPublicGroupStateMgt = {0x39c13a51, 0x011e, 0x11d0, {0x96, 0x75, 0x00, 0x20, 0xaf, 0xd8, 0xad, 0xb3}};
const IID IID_IOPCSyncIO = {0x39c13a52, 0x011e, 0x11d0, {0x96, 0x75, 0x00, 0x20, 0xaf, 0xd8, 0xad, 0xb3}};
const IID IID_IOPCAsyncIO = {0x39c13a53, 0x011e, 0x11d0, {0x96, 0x75, 0x00, 0x20, 0xaf, 0xd8, 0xad, 0xb3}};
const IID IID_IOPCItemMgt = {0x39c13a54, 0x011e, 0x11d0, {0x96, 0x75, 0x00, 0x20, 0xaf, 0xd8, 0xad, 0xb3}};
const IID IID_IEnumOPCItemAttributes = {0x39c13a55, 0x011e, 0x11d0, {0x96, 0x75, 0x00, 0x20, 0xaf, 0xd8, 0xad, 0xb3}};
const IID IID_IOPCDataCallback = {0x39c13a70, 0x011e, 0x11d0, {0x96, 0x75, 0x00, 0x20, 0xaf, 0xd8, 0xad, 0xb3}};
const IID IID_IOPCAsyncIO2 = {0x39c13a71, 0x011e, 0x11d0, {0x96, 0x75, 0x00, 0x20, 0xaf, 0xd8, 0xad, 0xb3}};
const IID IID_IOPCItemProperties = {0x39c13a72, 0x011e, 0x11d0, {0x96, 0x75, 0x00, 0x20, 0xaf, 0xd8, 0xad, 0xb3}};
// OPC Common, as registered by the OPC Core Components (ADR-0020).
const IID IID_IOPCCommon = {0xf31dfde2, 0x07b6, 0x11d2, {0xb2, 0xd8, 0x00, 0x60, 0x08, 0x3b, 0xa1, 0xfb}};
const IID IID_IOPCShutdown = {0xf31dfde1, 0x07b6, 0x11d2, {0xb2, 0xd8, 0x00, 0x60, 0x08, 0x3b, 0xa1, 0xfb}};
// Section 5.1.
const GUID CATID_OPCDAServer10 = {0x63d5f430, 0xcfe4, 0x11d1, {0xb2, 0xc8, 0x00, 0x60, 0x08, 0x3b, 0xa1, 0xfb}};
const GUID CATID_OPCDAServer20 = {0x63d5f432, 0xcfe4, 0x11d1, {0xb2, 0xc8, 0x00, 0x60, 0x08, 0x3b, 0xa1, 0xfb}};

// ---------------------------------------------------------------- interfaces (Appendix B)

struct __declspec(uuid("39c13a4d-011e-11d0-9675-0020afd8adb3")) IOPCServer : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE AddGroup(LPCWSTR szName, BOOL bActive,
                                               DWORD dwRequestedUpdateRate, OPCHANDLE hClientGroup,
                                               LONG* pTimeBias, FLOAT* pPercentDeadband,
                                               DWORD dwLCID, OPCHANDLE* phServerGroup,
                                               DWORD* pRevisedUpdateRate, REFIID riid,
                                               LPUNKNOWN* ppUnk) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetErrorString(HRESULT dwError, LCID dwLocale,
                                                     LPWSTR* ppString) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetGroupByName(LPCWSTR szName, REFIID riid,
                                                     LPUNKNOWN* ppUnk) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetStatus(OPCSERVERSTATUS** ppServerStatus) = 0;
    virtual HRESULT STDMETHODCALLTYPE RemoveGroup(OPCHANDLE hServerGroup, BOOL bForce) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateGroupEnumerator(OPCENUMSCOPE dwScope, REFIID riid,
                                                            LPUNKNOWN* ppUnk) = 0;
};

struct __declspec(uuid("39c13a4e-011e-11d0-9675-0020afd8adb3")) IOPCServerPublicGroups : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetPublicGroupByName(LPCWSTR szName, REFIID riid,
                                                           LPUNKNOWN* ppUnk) = 0;
    virtual HRESULT STDMETHODCALLTYPE RemovePublicGroup(OPCHANDLE hServerGroup, BOOL bForce) = 0;
};

struct __declspec(uuid("39c13a4f-011e-11d0-9675-0020afd8adb3")) IOPCBrowseServerAddressSpace : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE QueryOrganization(OPCNAMESPACETYPE* pNameSpaceType) = 0;
    virtual HRESULT STDMETHODCALLTYPE ChangeBrowsePosition(OPCBROWSEDIRECTION dwBrowseDirection,
                                                           LPCWSTR szString) = 0;
    virtual HRESULT STDMETHODCALLTYPE BrowseOPCItemIDs(OPCBROWSETYPE dwBrowseFilterType,
                                                       LPCWSTR szFilterCriteria,
                                                       VARTYPE vtDataTypeFilter,
                                                       DWORD dwAccessRightsFilter,
                                                       LPENUMSTRING* ppIEnumString) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetItemID(LPWSTR szItemDataID, LPWSTR* szItemID) = 0;
    virtual HRESULT STDMETHODCALLTYPE BrowseAccessPaths(LPCWSTR szItemID,
                                                        LPENUMSTRING* ppIEnumString) = 0;
};

struct __declspec(uuid("39c13a50-011e-11d0-9675-0020afd8adb3")) IOPCGroupStateMgt : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetState(DWORD* pUpdateRate, BOOL* pActive, LPWSTR* ppName,
                                               LONG* pTimeBias, FLOAT* pPercentDeadband,
                                               DWORD* pLCID, OPCHANDLE* phClientGroup,
                                               OPCHANDLE* phServerGroup) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetState(DWORD* pRequestedUpdateRate,
                                               DWORD* pRevisedUpdateRate, BOOL* pActive,
                                               LONG* pTimeBias, FLOAT* pPercentDeadband,
                                               DWORD* pLCID, OPCHANDLE* phClientGroup) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetName(LPCWSTR szName) = 0;
    virtual HRESULT STDMETHODCALLTYPE CloneGroup(LPCWSTR szName, REFIID riid,
                                                 LPUNKNOWN* ppUnk) = 0;
};

struct __declspec(uuid("39c13a51-011e-11d0-9675-0020afd8adb3")) IOPCPublicGroupStateMgt : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetState(BOOL* pPublic) = 0;
    virtual HRESULT STDMETHODCALLTYPE MoveToPublic() = 0;
};

struct __declspec(uuid("39c13a52-011e-11d0-9675-0020afd8adb3")) IOPCSyncIO : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE Read(OPCDATASOURCE dwSource, DWORD dwCount,
                                           OPCHANDLE* phServer, OPCITEMSTATE** ppItemValues,
                                           HRESULT** ppErrors) = 0;
    virtual HRESULT STDMETHODCALLTYPE Write(DWORD dwCount, OPCHANDLE* phServer,
                                            VARIANT* pItemValues, HRESULT** ppErrors) = 0;
};

struct __declspec(uuid("39c13a53-011e-11d0-9675-0020afd8adb3")) IOPCAsyncIO : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE Read(DWORD dwConnection, OPCDATASOURCE dwSource,
                                           DWORD dwCount, OPCHANDLE* phServer,
                                           DWORD* pTransactionID, HRESULT** ppErrors) = 0;
    virtual HRESULT STDMETHODCALLTYPE Write(DWORD dwConnection, DWORD dwCount,
                                            OPCHANDLE* phServer, VARIANT* pItemValues,
                                            DWORD* pTransactionID, HRESULT** ppErrors) = 0;
    virtual HRESULT STDMETHODCALLTYPE Refresh(DWORD dwConnection, OPCDATASOURCE dwSource,
                                              DWORD* pTransactionID) = 0;
    virtual HRESULT STDMETHODCALLTYPE Cancel(DWORD dwTransactionID) = 0;
};

struct __declspec(uuid("39c13a54-011e-11d0-9675-0020afd8adb3")) IOPCItemMgt : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE AddItems(DWORD dwCount, OPCITEMDEF* pItemArray,
                                               OPCITEMRESULT** ppAddResults,
                                               HRESULT** ppErrors) = 0;
    virtual HRESULT STDMETHODCALLTYPE ValidateItems(DWORD dwCount, OPCITEMDEF* pItemArray,
                                                    BOOL bBlobUpdate,
                                                    OPCITEMRESULT** ppValidationResults,
                                                    HRESULT** ppErrors) = 0;
    virtual HRESULT STDMETHODCALLTYPE RemoveItems(DWORD dwCount, OPCHANDLE* phServer,
                                                  HRESULT** ppErrors) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetActiveState(DWORD dwCount, OPCHANDLE* phServer,
                                                     BOOL bActive, HRESULT** ppErrors) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetClientHandles(DWORD dwCount, OPCHANDLE* phServer,
                                                       OPCHANDLE* phClient,
                                                       HRESULT** ppErrors) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDatatypes(DWORD dwCount, OPCHANDLE* phServer,
                                                   VARTYPE* pRequestedDatatypes,
                                                   HRESULT** ppErrors) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateEnumerator(REFIID riid, LPUNKNOWN* ppUnk) = 0;
};

struct __declspec(uuid("39c13a55-011e-11d0-9675-0020afd8adb3")) IEnumOPCItemAttributes : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE Next(ULONG celt, OPCITEMATTRIBUTES** ppItemArray,
                                           ULONG* pceltFetched) = 0;
    virtual HRESULT STDMETHODCALLTYPE Skip(ULONG celt) = 0;
    virtual HRESULT STDMETHODCALLTYPE Reset() = 0;
    virtual HRESULT STDMETHODCALLTYPE Clone(IEnumOPCItemAttributes** ppEnumItemAttributes) = 0;
};

struct __declspec(uuid("39c13a70-011e-11d0-9675-0020afd8adb3")) IOPCDataCallback : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE OnDataChange(DWORD dwTransid, OPCHANDLE hGroup,
                                                   HRESULT hrMasterquality,
                                                   HRESULT hrMastererror, DWORD dwCount,
                                                   OPCHANDLE* phClientItems, VARIANT* pvValues,
                                                   WORD* pwQualities, FILETIME* pftTimeStamps,
                                                   HRESULT* pErrors) = 0;
    virtual HRESULT STDMETHODCALLTYPE OnReadComplete(DWORD dwTransid, OPCHANDLE hGroup,
                                                     HRESULT hrMasterquality,
                                                     HRESULT hrMastererror, DWORD dwCount,
                                                     OPCHANDLE* phClientItems, VARIANT* pvValues,
                                                     WORD* pwQualities, FILETIME* pftTimeStamps,
                                                     HRESULT* pErrors) = 0;
    virtual HRESULT STDMETHODCALLTYPE OnWriteComplete(DWORD dwTransid, OPCHANDLE hGroup,
                                                      HRESULT hrMastererr, DWORD dwCount,
                                                      OPCHANDLE* pClienthandles,
                                                      HRESULT* pErrors) = 0;
    virtual HRESULT STDMETHODCALLTYPE OnCancelComplete(DWORD dwTransid, OPCHANDLE hGroup) = 0;
};

struct __declspec(uuid("39c13a71-011e-11d0-9675-0020afd8adb3")) IOPCAsyncIO2 : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE Read(DWORD dwCount, OPCHANDLE* phServer,
                                           DWORD dwTransactionID, DWORD* pdwCancelID,
                                           HRESULT** ppErrors) = 0;
    virtual HRESULT STDMETHODCALLTYPE Write(DWORD dwCount, OPCHANDLE* phServer,
                                            VARIANT* pItemValues, DWORD dwTransactionID,
                                            DWORD* pdwCancelID, HRESULT** ppErrors) = 0;
    virtual HRESULT STDMETHODCALLTYPE Refresh2(OPCDATASOURCE dwSource, DWORD dwTransactionID,
                                               DWORD* pdwCancelID) = 0;
    virtual HRESULT STDMETHODCALLTYPE Cancel2(DWORD dwCancelID) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetEnable(BOOL bEnable) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetEnable(BOOL* pbEnable) = 0;
};

struct __declspec(uuid("39c13a72-011e-11d0-9675-0020afd8adb3")) IOPCItemProperties : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE QueryAvailableProperties(LPWSTR szItemID, DWORD* pdwCount,
                                                               DWORD** ppPropertyIDs,
                                                               LPWSTR** ppDescriptions,
                                                               VARTYPE** ppvtDataTypes) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetItemProperties(LPWSTR szItemID, DWORD dwCount,
                                                        DWORD* pdwPropertyIDs, VARIANT** ppvData,
                                                        HRESULT** ppErrors) = 0;
    virtual HRESULT STDMETHODCALLTYPE LookupItemIDs(LPWSTR szItemID, DWORD dwCount,
                                                    DWORD* pdwPropertyIDs,
                                                    LPWSTR** ppszNewItemIDs,
                                                    HRESULT** ppErrors) = 0;
};

// ---------------------------------------------------------------- OPC Common (4.4.3, 4.6.2)

struct __declspec(uuid("f31dfde2-07b6-11d2-b2d8-0060083ba1fb")) IOPCCommon : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE SetLocaleID(LCID dwLcid) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetLocaleID(LCID* pdwLcid) = 0;
    virtual HRESULT STDMETHODCALLTYPE QueryAvailableLocaleIDs(DWORD* pdwCount,
                                                              LCID** ppdwLcid) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetErrorString(HRESULT dwError, LPWSTR* ppString) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetClientName(LPCWSTR szName) = 0;
};

struct __declspec(uuid("f31dfde1-07b6-11d2-b2d8-0060083ba1fb")) IOPCShutdown : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE ShutdownRequest(LPWSTR szReason) = 0;
};

// Methods per interface, IUnknown's three included, as the registration of
// the OPC Core Components states them (NumMethods). Checked by tests/opc.
template <typename I>
struct MethodCount;
template <> struct MethodCount<IOPCServer> { static const int value = 9; };
template <> struct MethodCount<IOPCServerPublicGroups> { static const int value = 5; };
template <> struct MethodCount<IOPCBrowseServerAddressSpace> { static const int value = 8; };
template <> struct MethodCount<IOPCGroupStateMgt> { static const int value = 7; };
template <> struct MethodCount<IOPCPublicGroupStateMgt> { static const int value = 5; };
template <> struct MethodCount<IOPCSyncIO> { static const int value = 5; };
template <> struct MethodCount<IOPCAsyncIO> { static const int value = 7; };
template <> struct MethodCount<IOPCItemMgt> { static const int value = 10; };
template <> struct MethodCount<IEnumOPCItemAttributes> { static const int value = 7; };
template <> struct MethodCount<IOPCDataCallback> { static const int value = 7; };
template <> struct MethodCount<IOPCAsyncIO2> { static const int value = 9; };
template <> struct MethodCount<IOPCItemProperties> { static const int value = 6; };
template <> struct MethodCount<IOPCCommon> { static const int value = 8; };
template <> struct MethodCount<IOPCShutdown> { static const int value = 4; };

}  // namespace opc
}  // namespace spancom
