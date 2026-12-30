#pragma once
/* 系統 WinRT 類別常駐客體的共用版面：網路連線資訊、HostName／EndpointPair、EAS 裝置資訊、
   密碼雜湊與 CryptographicBuffer、系統設定類（AnalyticsInfo、GlobalizationPreferences、AccessibilitySettings、
   ClosedCaptionProperties）、ThreadPool、Package、語音合成（SpeechSynthesizer）與 DispatcherQueue。 */
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Networking
#define WIDL_using_Windows_Networking_Connectivity
#define WIDL_using_Windows_Security_ExchangeActiveSyncProvisioning
#define WIDL_using_Windows_Storage_Streams
#define WIDL_using_Windows_Security_Cryptography
#define WIDL_using_Windows_System_Profile
#define WIDL_using_Windows_System_UserProfile
#define WIDL_using_Windows_System_Threading
#define WIDL_using_Windows_UI_ViewManagement
#define WIDL_using_Windows_Media_ClosedCaptioning
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <objbase.h>
#include <roapi.h>
#include <winstring.h>
#include <iphlpapi.h>
#include <netioapi.h>
#include <winhttp.h>
#include <bcrypt.h>
#include <shlwapi.h>
#include <windows.networking.connectivity.h>
#include <windows.security.exchangeactivesyncprovisioning.h>
#include <windows.storage.streams.h>
#include <robuffer.h>
#include <windows.security.cryptography.h>
#include <windows.system.profile.h>
#include <windows.system.userprofile.h>
#include <windows.system.threading.h>
#include <windows.system.h> /* DispatcherQueue（只用完整 ABI 名稱，不開 WIDL_using_Windows_System） */
#include <dxgi1_3.h>
#include <windows.graphics.directx.direct3d11.h>
#include <windows.ui.viewmanagement.h>
#include <windows.media.closedcaptioning.h>
#include <stdint.h>

#ifndef E_BOUNDS
#define E_BOUNDS ((HRESULT)0x8000000b)
#endif
#ifndef E_ILLEGAL_METHOD_CALL
#define E_ILLEGAL_METHOD_CALL ((HRESULT)0x8000000e)
#endif
#ifndef E_ILLEGAL_STATE_CHANGE
#define E_ILLEGAL_STATE_CHANGE ((HRESULT)0x8000000d)
#endif
#ifndef APPMODEL_ERROR_NO_PACKAGE
#define APPMODEL_ERROR_NO_PACKAGE 15700L
#endif
#ifndef E_ILLEGAL_DELEGATE_ASSIGNMENT
#define E_ILLEGAL_DELEGATE_ASSIGNMENT ((HRESULT)0x80000018)
#endif

/* Windows SDK 有、但工具鏈標頭沒有的介面（依 SDK 的 IID 與方法順序）。 */
typedef struct IEasClientDeviceInformation2 IEasClientDeviceInformation2;
typedef struct IEasClientDeviceInformation2Vtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(IEasClientDeviceInformation2 *, REFIID, void **);
    ULONG (STDMETHODCALLTYPE *AddRef)(IEasClientDeviceInformation2 *);
    ULONG (STDMETHODCALLTYPE *Release)(IEasClientDeviceInformation2 *);
    HRESULT (STDMETHODCALLTYPE *GetIids)(IEasClientDeviceInformation2 *, ULONG *, IID **);
    HRESULT (STDMETHODCALLTYPE *GetRuntimeClassName)(IEasClientDeviceInformation2 *, HSTRING *);
    HRESULT (STDMETHODCALLTYPE *GetTrustLevel)(IEasClientDeviceInformation2 *, TrustLevel *);
    HRESULT (STDMETHODCALLTYPE *get_SystemHardwareVersion)(IEasClientDeviceInformation2 *, HSTRING *);
    HRESULT (STDMETHODCALLTYPE *get_SystemFirmwareVersion)(IEasClientDeviceInformation2 *, HSTRING *);
} IEasClientDeviceInformation2Vtbl;
struct IEasClientDeviceInformation2 {
    const IEasClientDeviceInformation2Vtbl *lpVtbl;
};
typedef struct IConnectionCost2 IConnectionCost2;
typedef struct IConnectionCost2Vtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(IConnectionCost2 *, REFIID, void **);
    ULONG (STDMETHODCALLTYPE *AddRef)(IConnectionCost2 *);
    ULONG (STDMETHODCALLTYPE *Release)(IConnectionCost2 *);
    HRESULT (STDMETHODCALLTYPE *GetIids)(IConnectionCost2 *, ULONG *, IID **);
    HRESULT (STDMETHODCALLTYPE *GetRuntimeClassName)(IConnectionCost2 *, HSTRING *);
    HRESULT (STDMETHODCALLTYPE *GetTrustLevel)(IConnectionCost2 *, TrustLevel *);
    HRESULT (STDMETHODCALLTYPE *get_BackgroundDataUsageRestricted)(IConnectionCost2 *, boolean *);
} IConnectionCost2Vtbl;
struct IConnectionCost2 {
    const IConnectionCost2Vtbl *lpVtbl;
};

/* Windows.Security.Cryptography.Core 雜湊家族與 Windows.ApplicationModel.Package 靜態介面：工具鏈標頭沒有，依 SDK 定義。 */
#define INSPECTABLE_SLOTS(T)                                                                                           \
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(T *, REFIID, void **);                                                 \
    ULONG (STDMETHODCALLTYPE *AddRef)(T *);                                                                            \
    ULONG (STDMETHODCALLTYPE *Release)(T *);                                                                           \
    HRESULT (STDMETHODCALLTYPE *GetIids)(T *, ULONG *, IID **);                                                        \
    HRESULT (STDMETHODCALLTYPE *GetRuntimeClassName)(T *, HSTRING *);                                                  \
    HRESULT (STDMETHODCALLTYPE *GetTrustLevel)(T *, TrustLevel *);
typedef struct IHashComputation IHashComputation;
typedef struct IHashComputationVtbl {
    INSPECTABLE_SLOTS(IHashComputation)
    HRESULT (STDMETHODCALLTYPE *Append)(IHashComputation *, IBuffer *);
    HRESULT (STDMETHODCALLTYPE *GetValueAndReset)(IHashComputation *, IBuffer **);
} IHashComputationVtbl;
struct IHashComputation {
    const IHashComputationVtbl *lpVtbl;
};
typedef struct IHashAlgorithmProvider IHashAlgorithmProvider;
typedef struct IHashAlgorithmProviderVtbl {
    INSPECTABLE_SLOTS(IHashAlgorithmProvider)
    HRESULT (STDMETHODCALLTYPE *get_AlgorithmName)(IHashAlgorithmProvider *, HSTRING *);
    HRESULT (STDMETHODCALLTYPE *get_HashLength)(IHashAlgorithmProvider *, UINT32 *);
    HRESULT (STDMETHODCALLTYPE *HashData)(IHashAlgorithmProvider *, IBuffer *, IBuffer **);
    HRESULT (STDMETHODCALLTYPE *CreateHash)(IHashAlgorithmProvider *, IHashComputation **);
} IHashAlgorithmProviderVtbl;
struct IHashAlgorithmProvider {
    const IHashAlgorithmProviderVtbl *lpVtbl;
};
typedef struct IHashAlgorithmProviderStatics IHashAlgorithmProviderStatics;
typedef struct IHashAlgorithmProviderStaticsVtbl {
    INSPECTABLE_SLOTS(IHashAlgorithmProviderStatics)
    HRESULT (STDMETHODCALLTYPE *OpenAlgorithm)(IHashAlgorithmProviderStatics *, HSTRING, IHashAlgorithmProvider **);
} IHashAlgorithmProviderStaticsVtbl;
struct IHashAlgorithmProviderStatics {
    const IHashAlgorithmProviderStaticsVtbl *lpVtbl;
};
typedef struct IHashAlgorithmNamesStatics IHashAlgorithmNamesStatics;
typedef struct IHashAlgorithmNamesStaticsVtbl {
    INSPECTABLE_SLOTS(IHashAlgorithmNamesStatics)
    HRESULT (STDMETHODCALLTYPE *get_Md5)(IHashAlgorithmNamesStatics *, HSTRING *);
    HRESULT (STDMETHODCALLTYPE *get_Sha1)(IHashAlgorithmNamesStatics *, HSTRING *);
    HRESULT (STDMETHODCALLTYPE *get_Sha256)(IHashAlgorithmNamesStatics *, HSTRING *);
    HRESULT (STDMETHODCALLTYPE *get_Sha384)(IHashAlgorithmNamesStatics *, HSTRING *);
    HRESULT (STDMETHODCALLTYPE *get_Sha512)(IHashAlgorithmNamesStatics *, HSTRING *);
} IHashAlgorithmNamesStaticsVtbl;
struct IHashAlgorithmNamesStatics {
    const IHashAlgorithmNamesStaticsVtbl *lpVtbl;
};
typedef struct IPackageStatics IPackageStatics;
typedef struct IPackageStaticsVtbl {
    INSPECTABLE_SLOTS(IPackageStatics)
    HRESULT (STDMETHODCALLTYPE *get_Current)(IPackageStatics *, IInspectable **);
} IPackageStaticsVtbl;
struct IPackageStatics {
    const IPackageStaticsVtbl *lpVtbl;
};

/* 參數化介面共用同一 ABI；IID 依 WinRT pinterface 簽章（UUID v5）計算。 */
typedef struct VectorViewVtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(void *, REFIID, void **);
    ULONG (STDMETHODCALLTYPE *AddRef)(void *);
    ULONG (STDMETHODCALLTYPE *Release)(void *);
    HRESULT (STDMETHODCALLTYPE *GetIids)(void *, ULONG *, IID **);
    HRESULT (STDMETHODCALLTYPE *GetRuntimeClassName)(void *, HSTRING *);
    HRESULT (STDMETHODCALLTYPE *GetTrustLevel)(void *, TrustLevel *);
    HRESULT (STDMETHODCALLTYPE *GetAt)(void *, UINT32, void **);
    HRESULT (STDMETHODCALLTYPE *get_Size)(void *, UINT32 *);
    HRESULT (STDMETHODCALLTYPE *IndexOf)(void *, void *, UINT32 *, boolean *);
    HRESULT (STDMETHODCALLTYPE *GetMany)(void *, UINT32, UINT32, void **, UINT32 *);
} VectorViewVtbl;
typedef struct IterableVtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(void *, REFIID, void **);
    ULONG (STDMETHODCALLTYPE *AddRef)(void *);
    ULONG (STDMETHODCALLTYPE *Release)(void *);
    HRESULT (STDMETHODCALLTYPE *GetIids)(void *, ULONG *, IID **);
    HRESULT (STDMETHODCALLTYPE *GetRuntimeClassName)(void *, HSTRING *);
    HRESULT (STDMETHODCALLTYPE *GetTrustLevel)(void *, TrustLevel *);
    HRESULT (STDMETHODCALLTYPE *First)(void *, void **);
} IterableVtbl;
typedef struct IteratorVtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(void *, REFIID, void **);
    ULONG (STDMETHODCALLTYPE *AddRef)(void *);
    ULONG (STDMETHODCALLTYPE *Release)(void *);
    HRESULT (STDMETHODCALLTYPE *GetIids)(void *, ULONG *, IID **);
    HRESULT (STDMETHODCALLTYPE *GetRuntimeClassName)(void *, HSTRING *);
    HRESULT (STDMETHODCALLTYPE *GetTrustLevel)(void *, TrustLevel *);
    HRESULT (STDMETHODCALLTYPE *get_Current)(void *, void **);
    HRESULT (STDMETHODCALLTYPE *get_HasCurrent)(void *, boolean *);
    HRESULT (STDMETHODCALLTYPE *MoveNext)(void *, boolean *);
    HRESULT (STDMETHODCALLTYPE *GetMany)(void *, UINT32, void **, UINT32 *);
} IteratorVtbl;
typedef struct AsyncOperationVtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(void *, REFIID, void **);
    ULONG (STDMETHODCALLTYPE *AddRef)(void *);
    ULONG (STDMETHODCALLTYPE *Release)(void *);
    HRESULT (STDMETHODCALLTYPE *GetIids)(void *, ULONG *, IID **);
    HRESULT (STDMETHODCALLTYPE *GetRuntimeClassName)(void *, HSTRING *);
    HRESULT (STDMETHODCALLTYPE *GetTrustLevel)(void *, TrustLevel *);
    HRESULT (STDMETHODCALLTYPE *put_Completed)(void *, IUnknown *);
    HRESULT (STDMETHODCALLTYPE *get_Completed)(void *, IUnknown **);
    HRESULT (STDMETHODCALLTYPE *GetResults)(void *, void **);
} AsyncOperationVtbl;
typedef struct AsyncHandlerVtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(void *, REFIID, void **);
    ULONG (STDMETHODCALLTYPE *AddRef)(void *);
    ULONG (STDMETHODCALLTYPE *Release)(void *);
    HRESULT (STDMETHODCALLTYPE *Invoke)(void *, void *, AsyncStatus);
} AsyncHandlerVtbl;
typedef struct ReferenceVtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(void *, REFIID, void **);
    ULONG (STDMETHODCALLTYPE *AddRef)(void *);
    ULONG (STDMETHODCALLTYPE *Release)(void *);
    HRESULT (STDMETHODCALLTYPE *GetIids)(void *, ULONG *, IID **);
    HRESULT (STDMETHODCALLTYPE *GetRuntimeClassName)(void *, HSTRING *);
    HRESULT (STDMETHODCALLTYPE *GetTrustLevel)(void *, TrustLevel *);
    HRESULT (STDMETHODCALLTYPE *get_Value)(void *, BYTE *);
} ReferenceVtbl;
