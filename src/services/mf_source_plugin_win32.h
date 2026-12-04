#pragma once

#include <mfidl.h>

// MinGW 的 mfidl.h 尚未宣告這兩個來源外掛介面，保留 Windows COM 的欄位順序與 ABI。
#ifndef __IMFSchemeHandler_INTERFACE_DEFINED__
#define __IMFSchemeHandler_INTERFACE_DEFINED__
DEFINE_GUID(IID_IMFSchemeHandler,0x6d4c7b74,0x52a0,0x4bb7,0xb0,0xdb,0x55,0xf2,0x9f,0x47,0xa6,0x68);
#ifdef __cplusplus
struct IMFSchemeHandler : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE BeginCreateObject(LPCWSTR, DWORD, IPropertyStore *, IUnknown **, IMFAsyncCallback *, IUnknown *) = 0;
    virtual HRESULT STDMETHODCALLTYPE EndCreateObject(IMFAsyncResult *, MF_OBJECT_TYPE *, IUnknown **) = 0;
    virtual HRESULT STDMETHODCALLTYPE CancelObjectCreation(IUnknown *) = 0;
};
#else
typedef struct IMFSchemeHandler IMFSchemeHandler;
typedef struct IMFSchemeHandlerVtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(IMFSchemeHandler *, REFIID, void **);
    ULONG (STDMETHODCALLTYPE *AddRef)(IMFSchemeHandler *);
    ULONG (STDMETHODCALLTYPE *Release)(IMFSchemeHandler *);
    HRESULT (STDMETHODCALLTYPE *BeginCreateObject)(IMFSchemeHandler *, LPCWSTR, DWORD, IPropertyStore *, IUnknown **, IMFAsyncCallback *, IUnknown *);
    HRESULT (STDMETHODCALLTYPE *EndCreateObject)(IMFSchemeHandler *, IMFAsyncResult *, MF_OBJECT_TYPE *, IUnknown **);
    HRESULT (STDMETHODCALLTYPE *CancelObjectCreation)(IMFSchemeHandler *, IUnknown *);
} IMFSchemeHandlerVtbl;
struct IMFSchemeHandler { const IMFSchemeHandlerVtbl *lpVtbl; };
#endif
#endif

#ifndef __IMFByteStreamHandler_INTERFACE_DEFINED__
#define __IMFByteStreamHandler_INTERFACE_DEFINED__
DEFINE_GUID(IID_IMFByteStreamHandler,0xbb420aa4,0x765b,0x4a1f,0x91,0xfe,0xd6,0xa8,0xa1,0x43,0x92,0x4c);
#ifdef __cplusplus
struct IMFByteStreamHandler : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE BeginCreateObject(IMFByteStream *, LPCWSTR, DWORD, IPropertyStore *, IUnknown **, IMFAsyncCallback *, IUnknown *) = 0;
    virtual HRESULT STDMETHODCALLTYPE EndCreateObject(IMFAsyncResult *, MF_OBJECT_TYPE *, IUnknown **) = 0;
    virtual HRESULT STDMETHODCALLTYPE CancelObjectCreation(IUnknown *) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetMaxNumberOfBytesRequiredForResolution(QWORD *) = 0;
};
#else
typedef struct IMFByteStreamHandler IMFByteStreamHandler;
typedef struct IMFByteStreamHandlerVtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(IMFByteStreamHandler *, REFIID, void **);
    ULONG (STDMETHODCALLTYPE *AddRef)(IMFByteStreamHandler *);
    ULONG (STDMETHODCALLTYPE *Release)(IMFByteStreamHandler *);
    HRESULT (STDMETHODCALLTYPE *BeginCreateObject)(IMFByteStreamHandler *, IMFByteStream *, LPCWSTR, DWORD, IPropertyStore *, IUnknown **, IMFAsyncCallback *, IUnknown *);
    HRESULT (STDMETHODCALLTYPE *EndCreateObject)(IMFByteStreamHandler *, IMFAsyncResult *, MF_OBJECT_TYPE *, IUnknown **);
    HRESULT (STDMETHODCALLTYPE *CancelObjectCreation)(IMFByteStreamHandler *, IUnknown *);
    HRESULT (STDMETHODCALLTYPE *GetMaxNumberOfBytesRequiredForResolution)(IMFByteStreamHandler *, QWORD *);
} IMFByteStreamHandlerVtbl;
struct IMFByteStreamHandler { const IMFByteStreamHandlerVtbl *lpVtbl; };
#endif
#endif
