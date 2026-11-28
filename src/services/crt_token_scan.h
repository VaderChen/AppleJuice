#pragma once
#include "crt_mbc_contract.h"

/* CRT 私有 TEB 區段。每個模組分別保留窄字元、UTF-16 及多位元組游標。 */
#define CRT_TOKEN_X86_OFFSET 0x3b00
#define CRT_TOKEN_X64_OFFSET 0x4b00
enum CrtTokenKind { CrtTokenByte, CrtTokenWide, CrtTokenMbc };
#ifdef __cplusplus
inline constexpr
#else
static inline
#endif
unsigned crt_token_offset(unsigned pointer_bytes,unsigned owner,enum CrtTokenKind kind){
    return (pointer_bytes==4?CRT_TOKEN_X86_OFFSET:CRT_TOKEN_X64_OFFSET)
        +(3*owner+(unsigned)kind)*pointer_bytes;
}

typedef __UINTPTR_TYPE__ CrtTokenAddress;
typedef struct {
    void* memory;
    unsigned (*read)(void*,CrtTokenAddress,unsigned);
    void (*write)(void*,CrtTokenAddress,unsigned,unsigned);
    unsigned width;
    const unsigned char* lead;
} CrtTokenAccess;
typedef struct {unsigned value,bytes;} CrtTokenUnit;
typedef struct {CrtTokenAddress token,next;} CrtTokenResult;

static inline CrtTokenUnit crt_token_unit(const CrtTokenAccess* a,CrtTokenAddress at){
    CrtTokenUnit u={a->read(a->memory,at,a->width),a->width};
    if(a->lead && (a->lead[u.value]&CRT_MBC_LEAD)){
        const unsigned tail=a->read(a->memory,at+1,1);
        if(tail){u.value=(u.value<<8)|tail;u.bytes=2;}
    }
    return u;
}
static inline int crt_token_matches(const CrtTokenAccess* a,CrtTokenAddress delimiters,unsigned value){
    for(;;){
        const CrtTokenUnit d=crt_token_unit(a,delimiters);
        if(!d.value || d.value==value)return d.value==value;
        delimiters+=d.bytes;
    }
}
static inline CrtTokenResult crt_token_scan(const CrtTokenAccess* a,CrtTokenAddress at,CrtTokenAddress delimiters){
    CrtTokenResult result={0,at};
    unsigned bits[8]={0};
    const int single=a->width==1 && !a->lead;
    if(single){
        for(CrtTokenAddress p=delimiters;;++p){
            const unsigned c=a->read(a->memory,p,1);
            if(!c)break;
            bits[c>>5]|=1U<<(c&31);
        }
    }
    for(;;){
        const CrtTokenUnit u=crt_token_unit(a,at);
        if(!u.value)break;
        const int matches=single?((bits[u.value>>5]>>(u.value&31))&1U)!=0:crt_token_matches(a,delimiters,u.value);
        if(!matches && !result.token)result.token=at;
        if(matches && result.token){
            a->write(a->memory,at,a->width,0);
            if(u.bytes!=a->width)a->write(a->memory,at+1,1,0);
            at+=u.bytes;
            break;
        }
        at+=u.bytes;
    }
    result.next=at;
    return result;
}
