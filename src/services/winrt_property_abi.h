/* 客體工廠與 C++/CX 投影共用相同的 WinRT 型別、參數化 IID 及生命週期。 */
#pragma once
#include <windows.foundation.h>
#include <roapi.h>
#include <winstring.h>
typedef __x_ABI_CWindows_CFoundation_CIPropertyValue PvValue;
typedef __x_ABI_CWindows_CFoundation_CIPropertyValueVtbl PvValueVtbl;
typedef __x_ABI_CWindows_CFoundation_CIPropertyValueStatics PvStatics;
typedef __x_ABI_CWindows_CFoundation_CIPropertyValueStaticsVtbl PvStaticsVtbl;
typedef __x_ABI_CWindows_CFoundation_CPropertyType PvKind;
typedef __x_ABI_CWindows_CFoundation_CDateTime PvDateTime;
typedef __x_ABI_CWindows_CFoundation_CTimeSpan PvTimeSpan;
typedef __x_ABI_CWindows_CFoundation_CPoint PvPoint;
typedef __x_ABI_CWindows_CFoundation_CSize PvSize;
typedef __x_ABI_CWindows_CFoundation_CRect PvRect;

static const GUID pv_statics_iid = {0x629bdbc8,0xd932,0x4ff4,{0x96,0xb9,0x8d,0x96,0xc5,0xc1,0xe8,0x58}};
static const WCHAR pv_class_name[] = L"Windows.Foundation.PropertyValue";
enum { PvArray = 1024 };
#include "winrt_property_iids.h"

static inline void pv_drop_elements(unsigned kind, UINT32 count, void *data) {
    if (kind == PropertyType_String) {
        HSTRING *strings = data;
        for (UINT32 i = 0; i < count; ++i) WindowsDeleteString(strings[i]);
    } else if (kind == PropertyType_Inspectable) {
        IInspectable **objects = data;
        for (UINT32 i = 0; i < count; ++i)
            if (objects[i]) IInspectable_Release(objects[i]);
    }
}
