#pragma once
#include <windows.h>
#include <propsys.h>

/* MS-PROPSTORE 封包是緊密排列的小端序資料。欄位可能在奇數位址。 */
typedef struct {
    const BYTE *format,*name,*value;
    DWORD id,name_bytes,value_bytes;
} StoredProperty;
typedef HRESULT (*VisitStoredProperty)(const StoredProperty *,void *);

static DWORD prop_u32(const BYTE *p)
{
    return (DWORD)p[0]|(DWORD)p[1]<<8|(DWORD)p[2]<<16|(DWORD)p[3]<<24;
}
static WORD prop_u16(const BYTE *p){return (WORD)((WORD)p[0]|(WORD)p[1]<<8);}
static BOOL prop_bytes_equal(const BYTE *a,const BYTE *b,DWORD length)
{
    for(DWORD i=0;i<length;++i)if(a[i]!=b[i])return FALSE;
    return TRUE;
}
static const BYTE prop_named_format[16]={5,0xd5,0xcd,0xd5,0x9c,0x2e,0x1b,0x10,0x93,0x97,8,0,0x2b,0x2c,0xf9,0xae};

static HRESULT visit_property_packet(const BYTE *packet,DWORD bytes,VisitStoredProperty visit,void *context)
{
    if(!bytes)return S_OK;
    if(!packet)return E_POINTER;
    if(bytes<4)return STG_E_INVALIDHEADER;
    /* 串流含 Store Size。已有獨立長度的屬性儲存緩衝區也可直接從第一個 Storage Size 開始。 */
    if(bytes>=8 && prop_u32(packet)==bytes-4 && prop_u32(packet+4)!=0x53505331){
        packet+=4;bytes-=4;
    }
    while(bytes>=4){
        const DWORD section=prop_u32(packet);
        if(!section)return bytes==4?S_OK:STG_E_INVALIDHEADER;
        if(section<28 || section>bytes-4 || prop_u32(packet+4)!=0x53505331)return STG_E_INVALIDHEADER;
        StoredProperty entry={0};entry.format=packet+8;
        const BOOL named=prop_bytes_equal(entry.format,prop_named_format,16);
        DWORD pos=24;
        while(pos<=section-4){
            const BYTE *p=packet+pos;
            const DWORD size=prop_u32(p);
            if(!size)break;
            if(size<13 || size>section-pos-4 || p[8])return STG_E_INVALIDHEADER;
            DWORD head=9;
            if(named){
                entry.name_bytes=prop_u32(p+4);
                if(entry.name_bytes<2 || (entry.name_bytes&1) || entry.name_bytes>size-head-4)return STG_E_INVALIDHEADER;
                entry.name=p+head;
                const DWORD last=entry.name_bytes-2;
                if(prop_u16(entry.name+last))return STG_E_INVALIDHEADER;
                for(DWORD i=0;i<last;i+=2)if(!prop_u16(entry.name+i))return STG_E_INVALIDHEADER;
                head+=entry.name_bytes;
            }else entry.id=prop_u32(p+4);
            entry.value=p+head;entry.value_bytes=size-head;
            HRESULT hr=visit(&entry,context);
            if(FAILED(hr))return hr;
            pos+=size;
        }
        if(pos!=section-4 || prop_u32(packet+pos))return STG_E_INVALIDHEADER;
        packet+=section;bytes-=section;
    }
    return STG_E_INVALIDHEADER;
}
