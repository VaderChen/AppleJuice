/* Windows ASN.1 執行階段。PDU 函式表、編解碼游標與資料全在客體內。 */
#include <windows.h>
#include <msber.h>
#include <stdint.h>

typedef ASN1uint32_t U32;
typedef ASN1octet_t Octet;
typedef struct Encoder Encoder;
typedef struct SetBlock SetBlock;
typedef struct Decoder Decoder;
typedef struct ArenaPart ArenaPart;
struct Encoder {
    struct ASN1encoding_s pub;
    Encoder *parent, *children, *next;
    SetBlock *blocks,*element_of;
    Octet *owned;
    int detached;
};
struct ArenaPart { ArenaPart *next; void *ptr; U32 size; int outside; };
struct Decoder {
    struct ASN1decoding_s pub;
    Decoder *parent, *children, *next;
    Octet *owned, *arena;
    U32 owned_size, arena_size, required;
    ArenaPart *parts;
};

#define ENC_MAGIC 0x44434e45u
#define DEC_MAGIC 0x44434544u
#define PUBLIC(name) WINAPI aj_##name
static void *alloc_zero(SIZE_T size){return HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,size?size:1);}
static void release_mem(void *p){if(p)HeapFree(GetProcessHeap(),0,p);}
static void bytes_copy(void *out,const void *in,U32 len){
    Octet *d=out;const Octet *s=in;
    for(U32 i=0;i<len;++i)d[i]=s[i];
}
static void zero_bytes(void *out,U32 len){Octet *d=out;for(U32 i=0;i<len;++i)d[i]=0;}
static Encoder *writer(ASN1encoding_t e){return e && e->magic==ENC_MAGIC?(Encoder *)e:NULL;}
static Decoder *reader(ASN1decoding_t d){return d && d->magic==DEC_MAGIC?(Decoder *)d:NULL;}
static Decoder *root_of(Decoder *d){while(d->parent)d=d->parent;return d;}
static int ber_rule(ASN1encodingrule_e rule){return (rule & ASN1_BER_RULE)!=0;}
static int per_rule(ASN1encodingrule_e rule){return (rule & ASN1_PER_RULE)!=0;}
static int concrete_rule(ASN1encodingrule_e rule){
    return rule==ASN1_BER_RULE_BER || rule==ASN1_BER_RULE_CER || rule==ASN1_BER_RULE_DER ||
           rule==ASN1_PER_RULE_ALIGNED || rule==ASN1_PER_RULE_UNALIGNED;
}
ASN1error_e PUBLIC(ASN1EncSetError)(ASN1encoding_t e,ASN1error_e status){
    Encoder *at=writer(e);
    if(!at)return ASN1_ERR_BADARGS;
    for(;at;at=at->parent)at->pub.err=status;
    return status;
}
ASN1error_e PUBLIC(ASN1DecSetError)(ASN1decoding_t d,ASN1error_e status){
    Decoder *at=reader(d);
    if(!at)return ASN1_ERR_BADARGS;
    for(;at;at=at->parent)at->pub.err=status;
    return status;
}
static int enc_fail(ASN1encoding_t e,ASN1error_e status){aj_ASN1EncSetError(e,status);return 0;}
static int dec_fail(ASN1decoding_t d,ASN1error_e status){aj_ASN1DecSetError(d,status);return 0;}

ASN1module_t PUBLIC(ASN1_CreateModule)(U32 version,ASN1encodingrule_e rule,U32 flags,U32 count,
        const ASN1GenericFun_t enc[],const ASN1GenericFun_t dec[],const ASN1FreeFun_t frees[],const U32 sizes[],ASN1magic_t name){
    (void)version;
    if(!enc || !dec || !frees || !sizes)return NULL;
    ASN1module_t m=alloc_zero(sizeof(*m));
    if(!m)return NULL;
    m->nModuleName=name;m->eRule=rule;m->dwFlags=flags;m->cPDUs=count;
    m->apfnFreeMemory=frees;m->acbStructSize=sizes;
    if(ber_rule(rule)){m->BER.apfnEncoder=(const ASN1BerEncFun_t *)enc;m->BER.apfnDecoder=(const ASN1BerDecFun_t *)dec;}
    else if(per_rule(rule)){m->PER.apfnEncoder=(const ASN1PerEncFun_t *)enc;m->PER.apfnDecoder=(const ASN1PerDecFun_t *)dec;}
    return m;
}
void PUBLIC(ASN1_CloseModule)(ASN1module_t m){release_mem(m);}

ASN1error_e PUBLIC(ASN1_CreateEncoder)(ASN1module_t m,ASN1encoding_t *out,Octet *buf,U32 size,ASN1encoding_t ancestor){
    if(!out)return ASN1_ERR_BADARGS;
    *out=NULL;
    Encoder *parent=writer(ancestor);
    if(!m || (ancestor && !parent))return ASN1_ERR_BADARGS;
    Encoder *e=alloc_zero(sizeof(*e));
    if(!e)return ASN1_ERR_MEMORY;
    e->pub.magic=ENC_MAGIC;e->pub.module=m;e->pub.eRule=parent?parent->pub.eRule:m->eRule;e->pub.dwFlags=m->dwFlags;
    if(buf && size){e->pub.buf=e->pub.pos=buf;e->pub.size=size;e->pub.dwFlags|=ASN1ENCODE_SETBUFFER;}
    if(parent){e->parent=parent;e->next=parent->children;parent->children=e;}
    *out=&e->pub;return ASN1_SUCCESS;
}
static void release_encoder_blocks(Encoder *e);
static void close_encoder(Encoder *e,int free_output){
    if(!e)return;
    release_encoder_blocks(e);
    if(e->parent){
        Encoder **slot=&e->parent->children;
        while(*slot && *slot!=e)slot=&(*slot)->next;
        if(*slot)*slot=e->next;
    }
    while(e->children)close_encoder(e->children,1);
    if(free_output && !e->detached)release_mem(e->owned);
    e->pub.magic=0;release_mem(e);
}
void PUBLIC(ASN1_CloseEncoder)(ASN1encoding_t e){close_encoder(writer(e),0);}
void PUBLIC(ASN1_CloseEncoder2)(ASN1encoding_t e){close_encoder(writer(e),1);}
void PUBLIC(ASN1_FreeEncoded)(ASN1encoding_t ctx,void *p){
    Encoder *e=writer(ctx);
    if(!p)return;
    if(e && e->pub.buf==p){
        if(e->owned!=p)return;
        e->pub.buf=e->pub.pos=NULL;e->pub.size=e->pub.len=e->pub.bit=0;e->owned=NULL;e->detached=0;
    }
    release_mem(p);
}
static int input_contains(const Octet *base,U32 capacity,const Octet *input,U32 size){
    uintptr_t begin=(uintptr_t)base,pos=(uintptr_t)input;
    return base && pos>=begin && pos-begin<=capacity && size<=capacity-(pos-begin);
}
static void acquire_decoder_input(Decoder *d,U32 flags){
    Octet *buf=d->pub.buf;
    U32 size=d->pub.size;
    if(!buf || !(flags&ASN1DECODE_AUTOFREEBUFFER) || d->owned)return;
    /* 建構型別的子解碼器借用父解碼器的輸入範圍。 */
    for(Decoder *parent=d->parent;parent;parent=parent->parent){
        if(input_contains(parent->pub.buf,parent->pub.size,buf,size) ||
           input_contains(parent->owned,parent->owned_size,buf,size))return;
    }
    d->owned=buf;d->owned_size=size;
}
static void bind_decoder_input(Decoder *d,Octet *buf,U32 size,U32 flags){
    if(d->owned && d->owned==buf && size>d->owned_size)d->owned_size=size;
    if(d->owned && !input_contains(d->owned,d->owned_size,buf,size)){
        release_mem(d->owned);
        d->owned=NULL;d->owned_size=0;
    }
    d->pub.buf=d->pub.pos=buf;
    d->pub.size=size;d->pub.len=d->pub.bit=0;
    acquire_decoder_input(d,flags);
}
ASN1error_e PUBLIC(ASN1_CreateDecoderEx)(ASN1module_t m,ASN1decoding_t *out,Octet *buf,U32 size,ASN1decoding_t ancestor,U32 flags){
    if(!out)return ASN1_ERR_BADARGS;
    *out=NULL;
    Decoder *parent=reader(ancestor);
    if(!m || (ancestor && !parent))return ASN1_ERR_BADARGS;
    Decoder *d=alloc_zero(sizeof(*d));
    if(!d)return ASN1_ERR_MEMORY;
    d->pub.magic=DEC_MAGIC;d->pub.module=m;d->pub.eRule=parent?parent->pub.eRule:m->eRule;d->pub.dwFlags=m->dwFlags|flags;
    if(parent){d->parent=parent;d->next=parent->children;parent->children=d;}
    if(buf){
        d->pub.dwFlags|=ASN1DECODE_SETBUFFER;
        bind_decoder_input(d,buf,size,d->pub.dwFlags);
    }
    *out=&d->pub;return ASN1_SUCCESS;
}
ASN1error_e PUBLIC(ASN1_CreateDecoder)(ASN1module_t m,ASN1decoding_t *out,Octet *buf,U32 size,ASN1decoding_t parent){
    return aj_ASN1_CreateDecoderEx(m,out,buf,size,parent,0);
}
static void clear_parts(Decoder *d){
    while(d->parts){
        ArenaPart *part=d->parts;d->parts=part->next;
        if(part->outside)release_mem(part->ptr);
        release_mem(part);
    }
}
void PUBLIC(ASN1_CloseDecoder)(ASN1decoding_t context){
    Decoder *d=reader(context);
    if(!d)return;
    if(d->parent){
        Decoder **slot=&d->parent->children;
        while(*slot && *slot!=d)slot=&(*slot)->next;
        if(*slot)*slot=d->next;
    }
    while(d->children)aj_ASN1_CloseDecoder(&d->children->pub);
    clear_parts(d);release_mem(d->owned);d->pub.magic=0;release_mem(d);
}
void PUBLIC(ASN1Free)(void *p){release_mem(p);}
static int inside_arena(const Decoder *root,const void *ptr){
    uintptr_t p=(uintptr_t)ptr,start=(uintptr_t)root->arena;
    return root->arena && p>=start && p-start<root->arena_size;
}
void *PUBLIC(ASN1DecAlloc)(ASN1decoding_t context,U32 bytes){
    Decoder *d=reader(context);
    if(!d)return NULL;
    Decoder *root=root_of(d);
    void *p;
    if(!root->arena)p=alloc_zero(bytes);
    else{
        /* 呼叫端可先以小緩衝區查詢完整尺寸。容量不夠的區塊暫放在客體堆積，
         * 讓 PDU 回呼繼續計數；ASN1_Decode 之後一次回報所需的大小。 */
        const U32 alignment=sizeof(void *);
        U32 padding=(U32)(-((uintptr_t)root->arena+root->required))&(alignment-1);
        U32 begin,end;
        if(__builtin_add_overflow(root->required,padding,&begin) || __builtin_add_overflow(begin,bytes?bytes:1,&end)){
            aj_ASN1DecSetError(context,ASN1_ERR_OVERFLOW);return NULL;
        }
        ArenaPart *node=alloc_zero(sizeof(*node));
        if(!node){aj_ASN1DecSetError(context,ASN1_ERR_MEMORY);return NULL;}
        root->required=end;node->outside=end>root->arena_size;
        if(node->outside)p=alloc_zero(bytes);
        else{p=root->arena+begin;zero_bytes(p,bytes);}
        if(!p)release_mem(node);
        else{node->ptr=p;node->size=bytes;node->next=root->parts;root->parts=node;}
    }
    if(!p)aj_ASN1DecSetError(context,ASN1_ERR_MEMORY);
    return p;
}
void *PUBLIC(ASN1DecRealloc)(ASN1decoding_t context,void *p,U32 size){
    Decoder *d=reader(context);
    if(!d)return NULL;
    if(!p)return aj_ASN1DecAlloc(context,size);
    Decoder *root=root_of(d);
    for(ArenaPart *old=root->parts;old;old=old->next)if(old->ptr==p){
        if(size<=old->size){old->size=size;return p;}
        void *next=aj_ASN1DecAlloc(context,size);
        if(next)bytes_copy(next,p,old->size);
        return next;
    }
    void *next=HeapReAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,p,size?size:1);
    if(!next)aj_ASN1DecSetError(context,ASN1_ERR_MEMORY);
    return next;
}
void PUBLIC(ASN1_FreeDecoded)(ASN1decoding_t ctx,void *object,U32 pdu){
    Decoder *d=reader(ctx);
    if(!d || !object || inside_arena(root_of(d),object))return;
    if(pdu!=ASN1DECFREE_NON_PDU_ID){
        if(pdu>=ctx->module->cPDUs){aj_ASN1DecSetError(ctx,ASN1_ERR_BADPDU);return;}
        ASN1FreeFun_t free_value=ctx->module->apfnFreeMemory[pdu];
        if(free_value)free_value(object);
    }
    release_mem(object);
}
ASN1error_e PUBLIC(ASN1_SetEncoderOption)(ASN1encoding_t e,ASN1optionparam_t *opt){
    if(!writer(e) || !opt)return ASN1_ERR_BADARGS;
    switch(opt->eOption){
    case ASN1OPT_CHANGE_RULE:
        if(!concrete_rule(opt->eRule) || !(e->module->eRule&opt->eRule))return ASN1_ERR_RULE;
        e->eRule=opt->eRule;break;
    case ASN1OPT_NOT_REUSE_BUFFER:
        ((Encoder *)e)->detached=1; e->dwFlags|=ASN1ENCODE_ALLOCATEBUFFER;e->dwFlags&=~ASN1ENCODE_REUSEBUFFER;break;
    case ASN1OPT_REWIND_BUFFER:
        e->pos=e->buf;e->len=e->bit=0;break;
    default:return ASN1_ERR_BADARGS;
    }
    return ASN1_SUCCESS;
}
ASN1error_e PUBLIC(ASN1_GetEncoderOption)(ASN1encoding_t e,ASN1optionparam_t *opt){
    if(!writer(e) || !opt || opt->eOption!=ASN1OPT_GET_RULE)return ASN1_ERR_BADARGS;
    opt->eRule=e->eRule;return ASN1_SUCCESS;
}
ASN1error_e PUBLIC(ASN1_SetDecoderOption)(ASN1decoding_t d,ASN1optionparam_t *opt){
    if(!reader(d) || !opt)return ASN1_ERR_BADARGS;
    Decoder *root=root_of((Decoder *)d);
    switch(opt->eOption){
    case ASN1OPT_CHANGE_RULE:
        if(!concrete_rule(opt->eRule) || !(d->module->eRule&opt->eRule))return ASN1_ERR_RULE;
        d->eRule=opt->eRule;break;
    case ASN1OPT_SET_DECODED_BUFFER:
        if(!opt->Buffer.pbBuf)return ASN1_ERR_BADARGS;
        clear_parts(root);root->arena=opt->Buffer.pbBuf;root->arena_size=opt->Buffer.cbBufSize;root->required=0;break;
    case ASN1OPT_DEL_DECODED_BUFFER:
        clear_parts(root);root->arena=NULL;root->arena_size=root->required=0;break;
    default:return ASN1_ERR_BADARGS;
    }
    return ASN1_SUCCESS;
}
ASN1error_e PUBLIC(ASN1_GetDecoderOption)(ASN1decoding_t d,ASN1optionparam_t *opt){
    if(!reader(d) || !opt)return ASN1_ERR_BADARGS;
    if(opt->eOption==ASN1OPT_GET_RULE)opt->eRule=d->eRule;
    else if(opt->eOption==ASN1OPT_GET_DECODED_BUFFER_SIZE)opt->cbRequiredDecodedBufSize=root_of((Decoder *)d)->required;
    else return ASN1_ERR_BADARGS;
    return ASN1_SUCCESS;
}

static int at_offset(const Octet *base,const Octet *pos,U32 size,U32 *offset){
    uintptr_t start=(uintptr_t)base,end=(uintptr_t)pos;
    if(end<start || end-start>size)return 0;
    *offset=(U32)(end-start);return 1;
}
int PUBLIC(ASN1BEREncCheck)(ASN1encoding_t e,U32 bytes){
    Encoder *state=writer(e);
    if(!state)return 0;
    U32 used,need;
    if(!at_offset(e->buf,e->pos,e->size,&used) || __builtin_add_overflow(used,bytes,&need))
        return enc_fail(e,ASN1_ERR_OVERFLOW);
    if(need<=e->size)return 1;
    if(e->dwFlags&ASN1ENCODE_SETBUFFER)return enc_fail(e,ASN1_ERR_EOD);
    U32 capacity=e->size<128?128:e->size;
    if(capacity<need)capacity=capacity<=UINT32_MAX/2 && 2*capacity>=need?capacity*2:need;
    Octet *p=state->owned?HeapReAlloc(GetProcessHeap(),0,state->owned,capacity):alloc_zero(capacity);
    if(!p)return enc_fail(e,ASN1_ERR_MEMORY);
    state->owned=e->buf=p;e->pos=p+used;e->size=capacity;return 1;
}
int PUBLIC(ASN1BERDecCheck)(ASN1decoding_t d,U32 bytes){
    U32 offset;
    if(!reader(d))return 0;
    return (at_offset(d->buf,d->pos,d->size,&offset) && bytes<=d->size-offset) || dec_fail(d,ASN1_ERR_EOD);
}
int PUBLIC(ASN1BEREncFlush)(ASN1encoding_t e){
    U32 used;
    if(!writer(e) || !at_offset(e->buf,e->pos,e->size,&used))return enc_fail(e,ASN1_ERR_BADARGS);
    if(e->bit){
        if(e->bit>7)return enc_fail(e,ASN1_ERR_BADARGS);
        if(!aj_ASN1BEREncCheck(e,1))return 0;
        *e->pos++ &= (Octet)(0xffu<<(8-e->bit));++used;e->bit=0;
    }
    e->len=used;return 1;
}
int PUBLIC(ASN1BERDecFlush)(ASN1decoding_t d){
    if(!reader(d))return 0;
    if(d->bit>7)return dec_fail(d,ASN1_ERR_BADARGS);
    if(d->bit){if(!aj_ASN1BERDecCheck(d,1))return 0;++d->pos;d->bit=0;}
    return at_offset(d->buf,d->pos,d->size,&d->len) || dec_fail(d,ASN1_ERR_EOD);
}
ASN1error_e PUBLIC(ASN1_Encode)(ASN1encoding_t e,void *object,U32 pdu,U32 flags,Octet *buf,U32 size){
    Encoder *state=writer(e);
    if(!state || !object)return ASN1_ERR_BADARGS;
    ASN1module_t m=e->module;
    if(pdu>=m->cPDUs)return aj_ASN1EncSetError(e,ASN1_ERR_BADPDU);
    if(flags&ASN1ENCODE_SETBUFFER){
        if(!buf || !size)return aj_ASN1EncSetError(e,ASN1_ERR_BADARGS);
        if(state->owned!=buf && !state->detached)release_mem(state->owned);
        if(state->owned!=buf)state->owned=NULL;
        state->detached=0;e->dwFlags|=ASN1ENCODE_SETBUFFER;e->buf=e->pos=buf;e->size=size;e->bit=e->len=0;
    }else if((flags & ASN1ENCODE_ALLOCATEBUFFER) || state->detached){
        if(!state->detached)release_mem(state->owned);
        e->dwFlags&=~ASN1ENCODE_SETBUFFER;state->owned=NULL;e->buf=e->pos=NULL;e->size=0;e->len=e->bit=0;state->detached=0;
    }
    if(!((flags|e->dwFlags)&ASN1ENCODE_APPEND)){e->pos=e->buf;e->len=e->bit=0;}
    e->err=ASN1_SUCCESS;
    int ok;
    if(ber_rule(e->eRule) && m->BER.apfnEncoder && m->BER.apfnEncoder[pdu])ok=m->BER.apfnEncoder[pdu](e,0,object);
    else if(per_rule(e->eRule) && m->PER.apfnEncoder && m->PER.apfnEncoder[pdu])ok=m->PER.apfnEncoder[pdu](e,object);
    else return aj_ASN1EncSetError(e,ber_rule(e->eRule)||per_rule(e->eRule)?ASN1_ERR_BADPDU:ASN1_ERR_RULE);
    if(!ok && e->err==ASN1_SUCCESS)return aj_ASN1EncSetError(e,ASN1_ERR_CORRUPT);
    if(e->err<0 || !aj_ASN1BEREncFlush(e))return e->err;
    if((flags|e->dwFlags)&ASN1ENCODE_ALLOCATEBUFFER)state->detached=state->owned!=NULL;
    return e->err;
}
ASN1error_e PUBLIC(ASN1_Decode)(ASN1decoding_t d,void **out,U32 pdu,U32 flags,Octet *buf,U32 size){
    Decoder *state=reader(d);
    if(!state || !out)return ASN1_ERR_BADARGS;
    *out=NULL;
    ASN1module_t m=d->module;
    if(pdu>=m->cPDUs)return aj_ASN1DecSetError(d,ASN1_ERR_BADPDU);
    if(flags&ASN1DECODE_SETBUFFER){
        if(!buf && size)return aj_ASN1DecSetError(d,ASN1_ERR_BADARGS);
        d->dwFlags|=ASN1DECODE_SETBUFFER;
        bind_decoder_input(state,buf,size,flags|d->dwFlags);
    }else{
        acquire_decoder_input(state,flags|d->dwFlags);
        if(flags&ASN1DECODE_REWINDBUFFER){d->pos=d->buf;d->len=d->bit=0;}
    }
    Decoder *root=root_of(state);
    if(state==root && root->arena){clear_parts(root);root->required=0;}
    d->err=ASN1_SUCCESS;
    void *result=aj_ASN1DecAlloc(d,m->acbStructSize[pdu]);
    if(!result)return d->err;
    int ok;
    if(ber_rule(d->eRule) && m->BER.apfnDecoder && m->BER.apfnDecoder[pdu])ok=m->BER.apfnDecoder[pdu](d,0,result);
    else if(per_rule(d->eRule) && m->PER.apfnDecoder && m->PER.apfnDecoder[pdu])ok=m->PER.apfnDecoder[pdu](d,result);
    else{aj_ASN1DecSetError(d,ber_rule(d->eRule)||per_rule(d->eRule)?ASN1_ERR_BADPDU:ASN1_ERR_RULE);ok=0;}
    if(!ok && d->err==ASN1_SUCCESS)aj_ASN1DecSetError(d,ASN1_ERR_CORRUPT);
    if(d->err>=0 && !aj_ASN1BERDecFlush(d))ok=0;
    if(root->arena && root->required>root->arena_size)aj_ASN1DecSetError(d,ASN1_ERR_MEMORY);
    if(!ok || d->err<0){
        if(root->arena)clear_parts(root);
        else aj_ASN1_FreeDecoded(d,result,pdu);
        return d->err;
    }
    *out=result;
    if(d->len<d->size && !((flags|d->dwFlags)&ASN1DECODE_APPENDED))return aj_ASN1DecSetError(d,ASN1_WRN_NOEOD);
    return d->err;
}
#include "guest_msasn1_ber.inc"
#include "guest_msasn1_strings.inc"
#include "guest_msasn1_oid.inc"
#include "guest_msasn1_time.inc"
#include "guest_msasn1_blocks.inc"
#include "guest_msasn1_numbers.inc"

/* 名稱與大小不足以驗證回呼及整數欄位，另核對 SDK 的完整函式型別。 */
#define ASN1_API(symbol,bytes) _Static_assert(__builtin_types_compatible_p(__typeof__(&aj_##symbol),__typeof__(&symbol)),#symbol " ABI");
#include "msasn1_exports.inc"
#undef ASN1_API
