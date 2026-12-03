#pragma once
/* PDB 的客體表示為表頭、照 TAGID 排序的 (TAGID, 父 TAGID)，接著是原始檔案。
 * x86、x64 常駐常式與宿主回退以相同界限驗證索引與回傳的資料區段。 */
#include <stdint.h>
enum { SDB_MAGIC=0x31424453, SDB_LIMIT=64*1024*1024, SDB_INDEX_LIMIT=1000000, SDB_HEADER=16 };
enum SdbQuery { SdbFirst,SdbNext,SdbFindFirst,SdbFindNext,SdbKind,SdbSize,SdbByte,SdbWord,SdbDword,
                SdbQword,SdbString,SdbBinary,SdbDatabaseId };
#define SDB_WORD_ALIGNED UINT32_C(0x80000000)
typedef struct { const uint8_t *index,*file; uint32_t count,size,strings,aligned; } SdbView;
typedef struct { uint32_t id,parent,type,data,size; } SdbNode;
typedef struct { uint64_t value; uint32_t offset,size; } SdbResult;
static inline uint32_t sdb_u32(const uint8_t *p){
    return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);
}
/* 檔案中的 DWORD 長度不含補位。第 2 版起 BYTE 與奇數長 BINARY 的下一個 TAG 對齊 WORD。 */
static inline uint32_t sdb_padding(uint32_t type,uint32_t size){
    return (type==2 || type==9)?size&1U:0;
}
static inline uint32_t sdb_next_offset(const SdbView *v,const SdbNode *n){
    return n->data+n->size+(v->aligned?sdb_padding(n->type>>12,n->size):0);
}
static inline uint32_t sdb_extent(const uint8_t *p){
    if(!p || sdb_u32(p)!=SDB_MAGIC)return 0;
    uint32_t n=sdb_u32(p+4),size=sdb_u32(p+8);
    return n<=SDB_INDEX_LIMIT && size>=12 && size<=SDB_LIMIT?SDB_HEADER+8*n+size:0;
}
static inline int sdb_node(const SdbView *v,uint32_t id,SdbNode *out){
    uint32_t low=0,high=v->count;
    if(id<12 || id>v->size-2)return 0;
    while(low<high){
        uint32_t mid=low+(high-low)/2;
        if(sdb_u32(v->index+8*mid)<id)low=mid+1;else high=mid;
    }
    if(low==v->count || sdb_u32(v->index+8*low)!=id)return 0;
    const uint8_t *p=v->file+id;
    uint32_t type=p[0]|((uint32_t)p[1]<<8),n=type>>12,data=id+2,size;
    switch(n){
        case 1:size=0;break;case 2:size=1;break;case 3:size=2;break;
        case 4:case 6:size=4;break;case 5:size=8;break;
        case 7:case 8:case 9:
            if(v->size-data<4)return 0;
            size=sdb_u32(p+2);data+=4;break;
        default:return 0;
    }
    if(size>v->size-data)return 0;
    out->id=id;out->parent=sdb_u32(v->index+8*low+4);out->type=type;out->data=data;out->size=size;
    return 1;
}
static inline uint32_t sdb_child(const SdbView *v,uint32_t parent,uint32_t prev,uint32_t match){
    uint32_t at=12,end=v->size;
    SdbNode n;
    if(parent){
        if(!sdb_node(v,parent,&n) || (n.type>>12)!=7)return 0;
        at=n.data;end=at+n.size;
    }
    if(prev){
        if(!sdb_node(v,prev,&n) || n.parent!=parent)return 0;
        at=sdb_next_offset(v,&n);
    }
    while(at<end){
        if(!sdb_node(v,at,&n) || n.parent!=parent || sdb_next_offset(v,&n)>end)return 0;
        if(!match || match==n.type)return at;
        at=sdb_next_offset(v,&n);
    }
    return 0;
}
static inline SdbResult sdb_query(const uint8_t *p,enum SdbQuery op,uint32_t id,uint32_t aux,uint64_t fallback){
    SdbResult r={fallback,0,0};
    if(!sdb_extent(p))return r;
    uint32_t count=sdb_u32(p+4);
    const uint32_t table=sdb_u32(p+12);
    SdbView v={p+SDB_HEADER,p+SDB_HEADER+8*count,count,sdb_u32(p+8),table&~SDB_WORD_ALIGNED,table&SDB_WORD_ALIGNED};
    SdbNode n;
    if(op==SdbFirst || op==SdbNext || op==SdbFindFirst || op==SdbFindNext){
        uint32_t prev=(op==SdbNext || op==SdbFindNext)?aux:0,match=0;
        if(op==SdbFindFirst){match=aux&65535;if(!match)return r;}
        if(op==SdbNext && !prev)return r;
        if(op==SdbFindNext){if(!sdb_node(&v,prev,&n))return r;match=n.type;}
        r.value=sdb_child(&v,id,prev,match);return r;
    }
    if(op==SdbDatabaseId){
        uint32_t root=sdb_child(&v,0,0,0x7001);
        if(!root)return r;
        id=sdb_child(&v,root,0,0x9007);
    }
    if(!sdb_node(&v,id,&n))return r;
    uint32_t kind=n.type>>12;
    if(op==SdbKind)r.value=n.type;
    else if(op==SdbSize)r.value=n.size;
    else if(op>=SdbByte && op<=SdbQword){
        if(kind==(uint32_t)(op-SdbByte+2)){
            const uint8_t *q=v.file+n.data;
            r.value=q[0];
            if(n.size>=2)r.value|=(uint32_t)q[1]<<8;
            if(n.size>=4)r.value=sdb_u32(q);
            if(n.size==8)r.value|=(uint64_t)sdb_u32(q+4)<<32;
        }
    }else {
        if(op==SdbString){
            if(kind==6){
                uint32_t ref=sdb_u32(v.file+n.data);
                if(!v.strings || ref>v.size || v.strings>v.size-ref ||
                   !sdb_node(&v,v.strings+ref,&n) || n.parent!=v.strings || n.type!=0x8801)return r;
            }else if(kind!=8)return r;
            if(n.size<2 || (n.size&1) || v.file[n.data+n.size-1] || v.file[n.data+n.size-2])return r;
        }else if(kind!=9)return r;
        if(op==SdbDatabaseId){
            if(n.size!=16)return r;
            unsigned nonzero=0;for(unsigned i=0;i<16;++i)nonzero|=v.file[n.data+i];
            if(!nonzero)return r;
        }
        r.offset=SDB_HEADER+8*count+n.data;r.size=n.size;r.value=1;
    }
    return r;
}

typedef int (*SdbNameMatch)(void *context,uint32_t offset,uint32_t units);
static inline uint32_t sdb_find_named(const uint8_t *p,uint32_t parent,uint32_t kind,uint32_t name_tag,
                                     void *context,SdbNameMatch match){
    uint32_t id=(uint32_t)sdb_query(p,SdbFindFirst,parent,kind,0).value;
    while(id){
        uint32_t child=(uint32_t)sdb_query(p,SdbFindFirst,id,name_tag,0).value;
        SdbResult text=sdb_query(p,SdbString,child,0,0);
        if(text.value){
            uint32_t units=0;
            while(units<text.size/2 && (p[text.offset+2*units] || p[text.offset+2*units+1]))++units;
            if(match(context,text.offset,units))return id;
        }
        id=(uint32_t)sdb_query(p,SdbFindNext,parent,id,0).value;
    }
    return 0;
}
typedef struct {uint32_t major,minor,platform;SdbResult name,guid;} SdbInfoFields;
static inline SdbInfoFields sdb_info_fields(const uint8_t *p){
    SdbInfoFields fields={0,0,0,{0,0,0},{0,0,0}};
    if(!sdb_extent(p))return fields;
    const uint8_t *file=p+SDB_HEADER+8*sdb_u32(p+4);
    fields.major=sdb_u32(file);fields.minor=sdb_u32(file+4);
    uint32_t root=(uint32_t)sdb_query(p,SdbFindFirst,0,0x7001,0).value;
    if(root){
        uint32_t name=(uint32_t)sdb_query(p,SdbFindFirst,root,0x6001,0).value;
        fields.name=sdb_query(p,SdbString,name,0,0);
        fields.guid=sdb_query(p,SdbDatabaseId,0,0,0);
        uint32_t platform=(uint32_t)sdb_query(p,SdbFindFirst,root,0x4021,0).value;
        fields.platform=(uint32_t)sdb_query(p,SdbDword,platform,0,0).value;
    }
    return fields;
}
