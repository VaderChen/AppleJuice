#include "sdb_reader.h"
#define API __declspec(dllexport) __stdcall
#define SCALAR2(name,op) uint32_t API name(const uint8_t *p,uint32_t id){return (uint32_t)sdb_query(p,op,id,0,0).value;}
#define SCALAR3(name,op) uint32_t API name(const uint8_t *p,uint32_t id,uint32_t other){return (uint32_t)sdb_query(p,op,id,other,0).value;}
#define NUMBER(name,op,T) T API name(const uint8_t *p,uint32_t id,T fallback){return (T)sdb_query(p,op,id,0,fallback).value;}
SCALAR2(SdbGetFirstChild,SdbFirst)
SCALAR2(SdbGetTagFromTagID,SdbKind)
SCALAR2(SdbGetTagDataSize,SdbSize)
SCALAR3(SdbGetNextChild,SdbNext)
SCALAR3(SdbFindFirstTag,SdbFindFirst)
SCALAR3(SdbFindNextTag,SdbFindNext)
NUMBER(SdbReadBYTETag,SdbByte,uint8_t)
NUMBER(SdbReadWORDTag,SdbWord,uint16_t)
NUMBER(SdbReadDWORDTag,SdbDword,uint32_t)
NUMBER(SdbReadQWORDTag,SdbQword,uint64_t)
static const uint8_t *payload(const uint8_t *p,uint32_t id,enum SdbQuery op){
    SdbResult r=sdb_query(p,op,id,0,0);return r.value?p+r.offset:0;
}
const uint8_t *API SdbGetBinaryTagData(const uint8_t *p,uint32_t id){return payload(p,id,SdbBinary);}
const uint16_t *API SdbGetStringTagPtr(const uint8_t *p,uint32_t id){return (const uint16_t*)payload(p,id,SdbString);}
static int copy_tag(const uint8_t *p,uint32_t id,enum SdbQuery op,uint8_t *dest,uint32_t capacity){
    SdbResult r=sdb_query(p,op,id,0,0);
    if(!r.value || !dest || (op==SdbString?r.size/2:r.size)>capacity)return 0;
    for(uint32_t i=0;i<r.size;++i)dest[i]=p[r.offset+i];
    return 1;
}
int API SdbReadStringTag(const uint8_t *p,uint32_t id,uint16_t *dest,uint32_t capacity){
    return copy_tag(p,id,SdbString,(uint8_t*)dest,capacity);
}
int API SdbReadBinaryTag(const uint8_t *p,uint32_t id,uint8_t *dest,uint32_t capacity){
    return copy_tag(p,id,SdbBinary,dest,capacity);
}
int API SdbGetDatabaseID(const uint8_t *p,uint8_t *guid){return copy_tag(p,0,SdbDatabaseId,guid,16);}

__declspec(dllimport) int __stdcall CompareStringOrdinal(const uint16_t *,int,const uint16_t *,int,int);
typedef struct {const uint8_t *p;const uint16_t *name;} SdbNameContext;
static int match_name(void *context,uint32_t offset,uint32_t count){
    const SdbNameContext *match=(const SdbNameContext *)context;
    return CompareStringOrdinal((const uint16_t *)(match->p+offset),(int)count,match->name,-1,1)==2;
}
uint32_t API SdbFindFirstNamedTag(const uint8_t *p,uint32_t parent,uint32_t kind,uint32_t name_tag,const uint16_t *name){
    SdbNameContext context={p,name};
    return name?sdb_find_named(p,parent,kind,name_tag,&context,match_name):0;
}
typedef struct {
    uint32_t flags,major,minor;
    const uint16_t *description;
    uint8_t guid[16];
    uint32_t platform;
} SdbDatabaseInformation;
int API SdbGetDatabaseInformation(const uint8_t *p,SdbDatabaseInformation *out){
    if(!out)return 0;
    SdbInfoFields f=sdb_info_fields(p);
    for(unsigned i=0;i<sizeof(*out);++i)((uint8_t*)out)[i]=0;
    out->flags=f.guid.value?1:0;out->major=f.major;out->minor=f.minor;
    out->description=f.name.value?(const uint16_t*)(p+f.name.offset):0;
    for(unsigned i=0;i<16;++i)out->guid[i]=f.guid.value?p[f.guid.offset+i]:0;
    out->platform=f.platform;
    return f.major!=0;
}
