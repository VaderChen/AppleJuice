#pragma once
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Storage_Streams
#include <windows.h>
#include <objbase.h>
#include <ctxtcall.h>
#include <roapi.h>
#include <winstring.h>
#include <shcore.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <windows.storage.streams.h>
#include <robuffer.h>
#include <stdint.h>

#ifndef RO_E_CLOSED
#define RO_E_CLOSED ((HRESULT)0x80000013)
#endif
#ifndef E_ILLEGAL_METHOD_CALL
#define E_ILLEGAL_METHOD_CALL ((HRESULT)0x8000000e)
#endif
#ifndef E_ILLEGAL_DELEGATE_ASSIGNMENT
#define E_ILLEGAL_DELEGATE_ASSIGNMENT ((HRESULT)0x80000018)
#endif

typedef IAsyncOperationWithProgress_IBuffer_UINT32 ReadOp;
typedef IAsyncOperationWithProgress_UINT32_UINT32 WriteOp;
typedef IAsyncOperation_boolean FlushOp;
typedef IAsyncOperationWithProgressCompletedHandler_IBuffer_UINT32 ReadDone;
typedef IAsyncOperationWithProgressCompletedHandler_UINT32_UINT32 WriteDone;
typedef IAsyncOperationCompletedHandler_boolean FlushDone;
typedef IAsyncOperationProgressHandler_IBuffer_UINT32 ReadProgress;
typedef IAsyncOperationProgressHandler_UINT32_UINT32 WriteProgress;
