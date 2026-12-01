/* 讀取個別屬性時只巡覽封包，自有屬性值編解碼器負責建立客體結果。 */
#define COBJMACROS
#include "guest_propsys_packet.h"
#include <propvarutil.h>

typedef struct {
    const PROPERTYKEY *key;
    LPCWSTR name;
    const BYTE *value;
    DWORD bytes;
} PropertyLookup;

static HRESULT find_stored_property(const StoredProperty *entry,void *context)
{
    PropertyLookup *lookup=context;
    if(lookup->key){
        if(entry->name || entry->id!=lookup->key->pid ||
           !prop_bytes_equal(entry->format,(const BYTE *)&lookup->key->fmtid,16))return S_OK;
    }else{
        if(!entry->name)return S_OK;
        for(DWORD i=0;i<entry->name_bytes/2;++i)
            if(prop_u16(entry->name+2*i)!=lookup->name[i])return S_OK;
    }
    if(lookup->value)return STG_E_INVALIDHEADER;
    lookup->value=entry->value;lookup->bytes=entry->value_bytes;
    return S_OK;
}
static HRESULT read_stored_property(PCUSERIALIZEDPROPSTORAGE packet,DWORD size,PropertyLookup *lookup,PROPVARIANT *value)
{
    if(!value)return E_POINTER;
    *value=(PROPVARIANT){0};
    if(!lookup->key && !lookup->name)return E_POINTER;
    HRESULT hr=visit_property_packet((const BYTE *)packet,size,find_stored_property,lookup);
    if(FAILED(hr) || !lookup->value)return hr;
    return StgDeserializePropVariant((const SERIALIZEDPROPERTYVALUE *)lookup->value,lookup->bytes,value);
}
__declspec(dllexport) HRESULT WINAPI GuestPSGetPropertyFromPropertyStorage(
        PCUSERIALIZEDPROPSTORAGE packet,DWORD size,REFPROPERTYKEY key,PROPVARIANT *value)
{
    PropertyLookup lookup={.key=key};
    return read_stored_property(packet,size,&lookup,value);
}
__declspec(dllexport) HRESULT WINAPI GuestPSGetNamedPropertyFromPropertyStorage(
        PCUSERIALIZEDPROPSTORAGE packet,DWORD size,LPCWSTR name,PROPVARIANT *value)
{
    PropertyLookup lookup={.name=name};
    return read_stored_property(packet,size,&lookup,value);
}
