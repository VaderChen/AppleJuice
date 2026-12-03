/* Shell 屬性袋的序號與公開屬性系統使用相同的客體 COM 呼叫慣例。 */
#define COBJMACROS
#define _PROPSYS_
#include <propsys.h>
#include <shlwapi.h>

/* 同一宣告先套用 SDK 原型，編譯時核對 Win32 stdcall 及 Win64 參數寬度。 */
#define BAG(name) __declspec(dllexport) __typeof__(PSPropertyBag_##name) GuestBag_##name; \
                  __declspec(dllexport) HRESULT WINAPI GuestBag_##name
#define KEY IPropertyBag *bag, LPCWSTR name
static HRESULT write_value(KEY, VARIANT *v){
    return bag && name ? IPropertyBag_Write(bag,name,v) : E_INVALIDARG;
}
static HRESULT bag_convert(VARIANT *out,VARTYPE type){
    if(type!=VT_EMPTY && type!=out->vt){
        if(out->vt==VT_BSTR && (type==VT_I1 || type==VT_I2 || type==VT_I4 || type==VT_INT ||
                                type==VT_UI1 || type==VT_UI2 || type==VT_UI4 || type==VT_UINT)){
            int number;
            if(StrToIntExW(out->bstrVal,STIF_SUPPORT_HEX,&number)){
                VariantClear(out);
                if(type==VT_I1 || type==VT_I2 || type==VT_I4 || type==VT_INT)
                    *out=(VARIANT){.vt=VT_INT,.intVal=number};
                else *out=(VARIANT){.vt=VT_UINT,.uintVal=(UINT)number};
            }
        }
        return VariantChangeType(out,out,0,type);
    }
    return S_OK;
}
BAG(ReadType)(KEY, VARIANT *out, VARTYPE type){
    if(!out || !bag || !name)return E_INVALIDARG;
    *out=(VARIANT){.vt=type};
    HRESULT hr=IPropertyBag_Read(bag,name,out,NULL);
    if(SUCCEEDED(hr))hr=bag_convert(out,type);
    if(FAILED(hr))VariantClear(out);
    return hr;
}

#define SCALAR(label,T,tag,field,read,write) \
    BAG(Read##label)(KEY,T *out){ \
        if(!out)return E_INVALIDARG; \
        VARIANT v;HRESULT hr=GuestBag_ReadType(bag,name,&v,tag); \
        if(SUCCEEDED(hr))*out=(read); \
        return hr; \
    } \
    BAG(Write##label)(KEY,T input){ \
        VARIANT v={.vt=tag,.field=(write)};return write_value(bag,name,&v); \
    }
SCALAR(BOOL,BOOL,VT_BOOL,boolVal,v.boolVal==VARIANT_TRUE,input?VARIANT_TRUE:VARIANT_FALSE)
SCALAR(SHORT,SHORT,VT_UI2,uiVal,(SHORT)v.uiVal,(USHORT)input)
SCALAR(LONG,LONG,VT_I4,lVal,v.lVal,input)
SCALAR(Int,INT,VT_I4,lVal,(INT)v.lVal,input)
SCALAR(DWORD,DWORD,VT_UI4,ulVal,v.ulVal,input)
SCALAR(ULONGLONG,ULONGLONG,VT_UI8,ullVal,v.ullVal,input)
#undef SCALAR
__declspec(dllexport) BOOL WINAPI BagReadBOOLOld(KEY,BOOL fallback){
    BOOL result;return SUCCEEDED(GuestBag_ReadBOOL(bag,name,&result))?result:fallback;
}
BAG(Delete)(KEY){
    VARIANT v={0};return write_value(bag,name,&v);
}
BAG(ReadBSTR)(KEY,BSTR *out){
    if(!out)return E_INVALIDARG;
    *out=NULL;
    VARIANT v;HRESULT hr=GuestBag_ReadType(bag,name,&v,VT_BSTR);
    if(SUCCEEDED(hr))*out=v.bstrVal;
    return hr;
}
BAG(WriteBSTR)(KEY,BSTR value){
    VARIANT v={.vt=VT_BSTR,.bstrVal=value};return write_value(bag,name,&v);
}
BAG(WriteStr)(KEY,LPCWSTR value){
    if(!bag || !name)return E_INVALIDARG;
    BSTR str=SysAllocString(value);
    if(!str)return E_OUTOFMEMORY;
    HRESULT hr=GuestBag_WriteBSTR(bag,name,str);
    SysFreeString(str);return hr;
}
BAG(ReadStr)(KEY,LPWSTR out,int capacity){
    if(!out || capacity<=0 || !bag || !name)return E_INVALIDARG;
    out[0]=0;
    BSTR str;
    if(FAILED(GuestBag_ReadBSTR(bag,name,&str)))return E_FAIL;
    int i=0;
    while(i+1<capacity && str && str[i]){out[i]=str[i];++i;}
    out[i]=0;SysFreeString(str);return S_OK;
}
BAG(ReadStrAlloc)(KEY,LPWSTR *out){
    if(!out)return E_INVALIDARG;
    *out=NULL;
    BSTR str;
    HRESULT hr=GuestBag_ReadBSTR(bag,name,&str);
    if(FAILED(hr))return hr;
    SIZE_T len=SysStringLen(str);
    if(len>=((SIZE_T)-1)/sizeof(WCHAR)){SysFreeString(str);return E_OUTOFMEMORY;}
    *out=CoTaskMemAlloc((len+1)*sizeof(WCHAR));
    if(*out){for(SIZE_T i=0;i<len;++i)(*out)[i]=str[i];(*out)[len]=0;}
    SysFreeString(str);return *out?S_OK:E_OUTOFMEMORY;
}
BAG(ReadUnknown)(KEY,REFIID iid,void **out){
    if(!out || !iid)return E_INVALIDARG;
    *out=NULL;
    VARIANT v;HRESULT hr=GuestBag_ReadType(bag,name,&v,VT_UNKNOWN);
    if(SUCCEEDED(hr)){
        hr=v.punkVal?IUnknown_QueryInterface(v.punkVal,iid,out):E_NOINTERFACE;
        VariantClear(&v);
    }
    return hr;
}
BAG(WriteUnknown)(KEY,IUnknown *unknown){
    VARIANT v={.vt=VT_UNKNOWN,.punkVal=unknown};return write_value(bag,name,&v);
}
BAG(ReadStream)(KEY,IStream **out){
    static const IID stream={0x0c,0,0,{0xc0,0,0,0,0,0,0,0x46}};
    return GuestBag_ReadUnknown(bag,name,&stream,(void**)out);
}
BAG(WriteStream)(KEY,IStream *value){return GuestBag_WriteUnknown(bag,name,(IUnknown*)value);}

BAG(ReadGUID)(KEY,GUID *out){
    if(!out)return E_INVALIDARG;
    VARIANT v;HRESULT hr=GuestBag_ReadType(bag,name,&v,VT_EMPTY);
    if(FAILED(hr))return hr;
    if(v.vt==VT_BSTR){
        hr=v.bstrVal && v.bstrVal[0]==L'{' && SUCCEEDED(IIDFromString(v.bstrVal,out))?S_OK:E_FAIL;
    }else if(v.vt==(VT_UI1|VT_ARRAY) && v.parray && v.parray->cDims==1 &&
             v.parray->cbElements==1 && v.parray->rgsabound[0].cElements>=sizeof(*out)){
        void *data;
        hr=SafeArrayAccessData(v.parray,&data);
        if(SUCCEEDED(hr)){__builtin_memcpy(out,data,sizeof(*out));SafeArrayUnaccessData(v.parray);}
    }else hr=DISP_E_TYPEMISMATCH;
    VariantClear(&v);return hr;
}
BAG(WriteGUID)(KEY,const GUID *value){
    WCHAR str[39];
    if(!value)return E_INVALIDARG;
    return StringFromGUID2(value,str,39)?GuestBag_WriteStr(bag,name,str):E_FAIL;
}
BAG(ReadPropertyKey)(KEY,PROPERTYKEY *out){
    if(!out)return E_INVALIDARG;
    BSTR str;HRESULT hr=GuestBag_ReadBSTR(bag,name,&str);
    if(SUCCEEDED(hr)){hr=PSPropertyKeyFromString(str,out);SysFreeString(str);}
    return hr;
}
BAG(WritePropertyKey)(KEY,REFPROPERTYKEY value){
    if(!value)return E_INVALIDARG;
    WCHAR str[64];HRESULT hr=PSStringFromPropertyKey(value,str,64);
    return FAILED(hr)?hr:GuestBag_WriteStr(bag,name,str);
}

/* POINTS 的兩個分量亦儲存為 LONG。先核對最長子鍵，避免寫到一半才發現名稱過長。 */
static HRESULT coordinates(KEY,LONG *values,UINT count,BOOL write){
    if(!bag || !name)return E_INVALIDARG;
    static const WCHAR *const point[]={L".x",L".y"};
    static const WCHAR *const rect[]={L".left",L".top",L".right",L".bottom"};
    WCHAR key[MAX_PATH];UINT len=0;
    while(len<MAX_PATH && name[len]){key[len]=name[len];++len;}
    if(len+(count==4?8:3)>MAX_PATH)return E_FAIL;
    for(UINT i=0;i<count;++i){
        const WCHAR *suffix=count==4?rect[i]:point[i];
        UINT j=0;do{key[len+j]=suffix[j];}while(suffix[j++]);
        HRESULT hr=write?GuestBag_WriteLONG(bag,key,values[i]):GuestBag_ReadLONG(bag,key,&values[i]);
        if(FAILED(hr))return hr;
    }
    return S_OK;
}
#define POINT_ACCESS(T) \
    BAG(Read##T)(KEY,T *out){ \
        if(!out)return E_INVALIDARG; \
        LONG v[2];HRESULT hr=coordinates(bag,name,v,2,FALSE); \
        if(SUCCEEDED(hr))*out=(T){v[0],v[1]};return hr; \
    } \
    BAG(Write##T)(KEY,const T *p){ \
        if(!p)return E_INVALIDARG; \
        LONG v[]={p->x,p->y};return coordinates(bag,name,v,2,TRUE); \
    }
POINT_ACCESS(POINTL)
POINT_ACCESS(POINTS)
BAG(ReadRECTL)(KEY,RECTL *out){
    if(!out)return E_INVALIDARG;
    LONG v[4];HRESULT hr=coordinates(bag,name,v,4,FALSE);
    if(SUCCEEDED(hr))*out=(RECTL){v[0],v[1],v[2],v[3]};
    return hr;
}
BAG(WriteRECTL)(KEY,const RECTL *r){
    if(!r)return E_INVALIDARG;
    LONG v[]={r->left,r->top,r->right,r->bottom};return coordinates(bag,name,v,4,TRUE);
}

#include "guest_propsys_bag_storage.inc"
#include "guest_shell_browser_services.inc"
#include "guest_shell_folder_bind.inc"
#include "guest_shell_compat_flags.inc"
#include "guest_shell_context_menu.inc"
#include "guest_shell_property_storage.inc"
#include "guest_shell_data_array.inc"
#include "guest_shell_data_object.inc"
#include "guest_shell_connection_events.inc"
