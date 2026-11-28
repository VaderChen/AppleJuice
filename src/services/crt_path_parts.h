#pragma once

#include "crt_mbc_contract.h"

/* 窄字元以原始位元組為單位，寬字元以 UTF-16 單位計數。宿主與常駐客體使用同一套拆組規則。 */
typedef __UINTPTR_TYPE__ CrtPathSize;
typedef struct {
    void *context;
    unsigned (*read)(void *, CrtPathSize, unsigned);
    void (*write)(void *, CrtPathSize, unsigned, unsigned);
    const unsigned char *types;
    unsigned unit;
} CrtPathAccess;

typedef struct { CrtPathSize data, capacity; } CrtPathBuffer;

static inline unsigned crt_path_read(const CrtPathAccess *access, CrtPathSize text, CrtPathSize index) {
    return access->read(access->context,text+index*access->unit,access->unit);
}
static inline void crt_path_write(const CrtPathAccess *access, CrtPathSize text, CrtPathSize index, unsigned value) {
    access->write(access->context,text+index*access->unit,access->unit,value);
}
static inline int crt_path_lead(const CrtPathAccess *access,unsigned ch) {
    return access->types && (access->types[ch]&CRT_MBC_LEAD);
}
static inline int crt_path_append(const CrtPathAccess *access,CrtPathBuffer dest,CrtPathSize *count,unsigned ch) {
    if(*count>=dest.capacity-1)return 0;
    crt_path_write(access,dest.data,(*count)++,ch);
    return 1;
}
static inline int crt_path_make(const CrtPathAccess *access,CrtPathBuffer dest,const CrtPathSize parts[4]) {
    if(!dest.data || !dest.capacity)return 22;
    CrtPathSize count=0;
    if(parts[0]){
        const unsigned letter=crt_path_read(access,parts[0],0);
        if(letter && (!crt_path_append(access,dest,&count,letter) || !crt_path_append(access,dest,&count,':')))goto too_short;
    }
    for(unsigned part=1;part<4;++part){
        if(!parts[part])continue;
        int needs_separator=0,trail=0;
        for(CrtPathSize i=0;;++i){
            const unsigned ch=crt_path_read(access,parts[part],i);
            if(!ch)break;
            if(part==3 && i==0 && ch!='.' && !crt_path_append(access,dest,&count,'.'))goto too_short;
            if(!crt_path_append(access,dest,&count,ch))goto too_short;
            if(part==1){
                needs_separator=trail || (ch!='/' && ch!='\\');
                trail=!trail && crt_path_lead(access,ch);
            }
        }
        if(needs_separator && !crt_path_append(access,dest,&count,'\\'))goto too_short;
    }
    crt_path_write(access,dest.data,count,0);
    return 0;
too_short:
    crt_path_write(access,dest.data,0,0);
    return 34;
}

static inline int crt_path_split(const CrtPathAccess *access,CrtPathSize path,const CrtPathBuffer outputs[4]) {
    int error=!path?22:0;
    for(unsigned i=0;i<4;++i)if((outputs[i].data==0)!=(outputs[i].capacity==0))error=22;
    if(!error){
        CrtPathSize start=0;
        if(crt_path_read(access,path,0) && crt_path_read(access,path,1)==':')start=2;
        CrtPathSize name=start,extension=0,end=start;
        for(;;++end){
            const unsigned ch=crt_path_read(access,path,end);
            if(!ch)break;
            if(crt_path_lead(access,ch)){
                if(crt_path_read(access,path,end+1))++end;
                continue;
            }
            if(ch=='/' || ch=='\\'){name=end+1;extension=0;}
            else if(ch=='.')extension=end+1;
        }
        const CrtPathSize dot=extension?extension-1:end;
        const CrtPathSize offsets[]={0,start,name,dot,end};
        for(unsigned i=0;i<4;++i){
            if(outputs[i].data && offsets[i+1]-offsets[i]>=outputs[i].capacity)error=34;
        }
        if(!error){
            for(unsigned i=0;i<4;++i){
                if(!outputs[i].data)continue;
                const CrtPathSize length=offsets[i+1]-offsets[i];
                for(CrtPathSize j=0;j<length;++j)
                    crt_path_write(access,outputs[i].data,j,crt_path_read(access,path,offsets[i]+j));
                crt_path_write(access,outputs[i].data,length,0);
            }
            return 0;
        }
    }
    for(unsigned i=0;i<4;++i)if(outputs[i].data && outputs[i].capacity)crt_path_write(access,outputs[i].data,0,0);
    return error;
}
