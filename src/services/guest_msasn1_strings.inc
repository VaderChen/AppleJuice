/* X.690 的字串以 octet string 分段，bit string 的每一段另有未用位元數。 */
enum { string_octets = 4, string_bits = 3, cer_limit = 1000 };

static void copy_string_units(Octet *dst,const Octet *src,U32 size,U32 width){
    if(width==1){bytes_copy(dst,src,size);return;}
    for(U32 pos=0;pos<size;pos+=width)
        for(U32 i=0;i<width;++i)dst[pos+i]=src[pos+width-1-i];
}
static int encode_string(ASN1encoding_t e,U32 tag,const void *input,U32 units,U32 width,int bits,int cer){
    if(!writer(e) || (units && !input))return enc_fail(e,ASN1_ERR_BADARGS);
    U32 size,unused=0;
    if(bits){
        size=units/8+(units%8!=0);
        unused=(0u-units)&7;
    }else if(__builtin_mul_overflow(units,width,&size))return enc_fail(e,ASN1_ERR_OVERFLOW);

    Octet prefix[11],length_buf[5];
    U32 capacity=cer_limit-(U32)bits;
    int constructed=cer && size>capacity;
    U32 tag_size=put_tag(prefix,tag|(constructed?BER_CONSTRUCTED:0));
    uint64_t total;
    if(constructed){
        U32 full=(size-1)/capacity,last=size-full*capacity+(U32)bits;
        prefix[tag_size]=0x80;
        total=tag_size+1+(uint64_t)full*(1+3+cer_limit)+1+put_length(length_buf,last)+last+2;
    }else{
        U32 contents=size+(U32)bits;
        total=(uint64_t)tag_size+put_length(prefix+tag_size,contents)+contents;
    }
    if(total>UINT32_MAX)return enc_fail(e,ASN1_ERR_OVERFLOW);
    const Octet *src=input;
    Octet *snapshot=NULL;
    U32 offset;
    if(size && e->buf && at_offset(e->buf,src,e->size,&offset)){
        if(size>e->size-offset)return enc_fail(e,ASN1_ERR_EOD);
        snapshot=alloc_zero(size);
        if(!snapshot)return enc_fail(e,ASN1_ERR_MEMORY);
        bytes_copy(snapshot,src,size);src=snapshot;
    }
    if(!aj_ASN1BEREncCheck(e,(U32)total)){release_mem(snapshot);return 0;}
    Octet *out=e->pos;
    U32 header_size=constructed?tag_size+1:(U32)total-size-(U32)bits;
    bytes_copy(out,prefix,header_size);out+=header_size;
    U32 remaining=size;
    do{
        U32 count=constructed && remaining>capacity?capacity:remaining;
        U32 padding=count==remaining?unused:0;
        if(constructed){
            *out++=(Octet)(bits?string_bits:string_octets);
            out+=put_length(out,count+(U32)bits);
        }
        if(bits)*out++=(Octet)padding;
        if(count){copy_string_units(out,src,count,width);out+=count;src+=count;}
        if(padding)out[-1]&=(Octet)(0xffu<<padding);
        remaining-=count;
    }while(remaining);
    if(constructed){*out++=0;*out++=0;}
    e->pos=out;e->len=(U32)(out-e->buf);
    release_mem(snapshot);return 1;
}

/* 每一層保存父層尚可用的輸入。長度未確定的子層也受最近的確定長度限制。 */
typedef struct { U32 parent_end; int indefinite; } StringFrame;
typedef struct {
    const Octet *first;
    Octet *copy;
    U32 size,unused,previous_contents,capacity;
    int fragmented;
} StringData;

static ASN1error_e append_string_part(StringData *data,const Octet *src,U32 contents,int bits,int canonical){
    U32 count=contents,padding=0;
    if(data->unused)return ASN1_ERR_CORRUPT;
    if(bits){
        if(!count)return ASN1_ERR_CORRUPT;
        padding=*src++;--count;
        if(padding>7 || (padding && !count))return ASN1_ERR_CORRUPT;
        if(canonical && padding && (src[count-1]&((1u<<padding)-1)))return ASN1_ERR_CORRUPT;
    }
    U32 next;
    if(__builtin_add_overflow(data->size,count,&next) ||
       (bits && (uint64_t)next*8-padding>UINT32_MAX))return ASN1_ERR_OVERFLOW;
    if(data->copy && next>data->capacity)return ASN1_ERR_CORRUPT;
    if(count){
        if(!data->first)data->first=src;
        else if(data->first+data->size!=src)data->fragmented=1;
        if(data->copy)bytes_copy(data->copy+data->size,src,count);
    }
    data->size=next;data->unused=padding;data->previous_contents=contents;
    return ASN1_SUCCESS;
}
static ASN1error_e scan_string(ASN1decoding_t d,U32 tag,int bits,StringData *data,BerCursor *after){
    BerCursor c;
    if(!read_cursor(d,&c))return ASN1_ERR_BADARGS;
    const Octet *base=c.p;
    U32 input_size=c.left,limit=input_size,depth=0,capacity=8;
    StringFrame local[8],*frames=local;
    int cer=d->eRule==ASN1_BER_RULE_CER,der=d->eRule==ASN1_BER_RULE_DER;
    ASN1error_e status=ASN1_SUCCESS;
    int outer_constructed=0;
    do{
        if(depth){
            const StringFrame *frame=frames+depth-1;
            if(frame->indefinite && c.left<2){status=ASN1_ERR_EOD;break;}
            int end=frame->indefinite?!c.p[0] && !c.p[1]:!c.left;
            if(end){
                if(frame->indefinite)c.p+=2;
                limit=frame->parent_end;
                c.left=limit-(U32)(c.p-base);
                --depth;continue;
            }
            if(cer && data->previous_contents && data->previous_contents!=cer_limit){status=ASN1_ERR_CORRUPT;break;}
        }
        BerHeader h;
        status=take_header(&c,d->eRule,&h);
        if(status<0)break;
        if((h.tag&~BER_CONSTRUCTED)!=(depth?(U32)(bits?string_bits:string_octets):tag)){status=ASN1_ERR_BADTAG;break;}
        if(h.tag&BER_CONSTRUCTED){
            if(der || (cer && (depth || !h.infinite))){status=ASN1_ERR_CORRUPT;break;}
            if(!depth)outer_constructed=1;
            if(depth==capacity){
                if(capacity>UINT32_MAX/2/sizeof(*frames)){status=ASN1_ERR_LARGE;break;}
                capacity*=2;
                StringFrame *more=alloc_zero((SIZE_T)capacity*sizeof(*frames));
                if(!more){status=ASN1_ERR_MEMORY;break;}
                bytes_copy(more,frames,depth*sizeof(*more));
                if(frames!=local)release_mem(frames);
                frames=more;
            }
            frames[depth++]=(StringFrame){limit,h.infinite};
            if(!h.infinite){limit=(U32)(c.p-base)+h.size;c.left=h.size;}
        }else{
            if(cer && (h.size>cer_limit || (depth && h.size<=(U32)bits))){status=ASN1_ERR_CORRUPT;break;}
            status=append_string_part(data,c.p,h.size,bits,cer||der);
            if(status<0)break;
            c.p+=h.size;c.left-=h.size;
        }
    }while(depth);
    if(frames!=local)release_mem(frames);
    if(status<0)return status;
    if(cer && outer_constructed && data->size<=cer_limit-(U32)bits)return ASN1_ERR_CORRUPT;
    after->p=c.p;after->left=input_size-(U32)(c.p-base);return ASN1_SUCCESS;
}

static int decode_string(ASN1decoding_t d,U32 tag,U32 width,int bits,int borrow,int terminate,
                         void **result,U32 *units){
    StringData data={0};
    BerCursor after;
    ASN1error_e status=scan_string(d,tag,bits,&data,&after);
    if(status<0)return dec_fail(d,status);
    if(data.size%width)return dec_fail(d,ASN1_ERR_CORRUPT);
    Octet *out=(Octet *)data.first;
    if(borrow){
        if(data.fragmented)return dec_fail(d,ASN1_ERR_CORRUPT);
    }else{
        U32 need;
        if(__builtin_add_overflow(data.size,terminate?width:0,&need))return dec_fail(d,ASN1_ERR_OVERFLOW);
        out=need?aj_ASN1DecAlloc(d,need):NULL;
        if(need && !out)return 0;
        if(data.fragmented){
            StringData copy={.copy=out,.capacity=data.size};
            status=scan_string(d,tag,bits,&copy,&after);
            if(status>=0 && (copy.size!=data.size || copy.unused!=data.unused))status=ASN1_ERR_CORRUPT;
            if(status<0){
                if(!root_of(reader(d))->arena)release_mem(out);
                return dec_fail(d,status);
            }
            /* 原地還原多位元組字元序。分段可在單一字元中間結束。 */
            for(U32 pos=0;width>1 && pos<data.size;pos+=width)
                for(U32 j=0;j<width/2;++j){
                    Octet tmp=out[pos+j];out[pos+j]=out[pos+width-1-j];out[pos+width-1-j]=tmp;
                }
        }else if(data.size)copy_string_units(out,data.first,data.size,width);
        if(data.unused)out[data.size-1]&=(Octet)(0xffu<<data.unused);
        if(terminate)zero_bytes(out+data.size,width);
    }
    *result=out;*units=bits?(U32)((uint64_t)data.size*8-data.unused):data.size/width;
    accept_cursor(d,&after);return 1;
}

#define ENCODE_STRINGS(name,element,default_tag,width,is_bits) \
int PUBLIC(ASN1BEREnc##name)(ASN1encoding_t e,U32 tag,U32 count,element *value){ \
    return encode_string(e,tag?tag:default_tag,value,count,width,is_bits,0); \
} \
int PUBLIC(ASN1CEREnc##name)(ASN1encoding_t e,U32 tag,U32 count,element *value){ \
    return encode_string(e,tag?tag:default_tag,value,count,width,is_bits,1); \
}
ENCODE_STRINGS(OctetString,Octet,4,1,0)
ENCODE_STRINGS(BitString,Octet,3,1,1)
ENCODE_STRINGS(CharString,ASN1char_t,22,1,0)
ENCODE_STRINGS(Char16String,ASN1char16_t,30,2,0)
ENCODE_STRINGS(Char32String,ASN1char32_t,28,4,0)
#undef ENCODE_STRINGS

#define DECODE_STRING(name,type,default_tag,width,is_bits,borrow) \
int PUBLIC(ASN1BERDec##name)(ASN1decoding_t d,U32 tag,type *value){ \
    if(!value)return dec_fail(d,ASN1_ERR_BADARGS); \
    void *ptr;U32 count; \
    if(!decode_string(d,tag?tag:default_tag,width,is_bits,borrow,0,&ptr,&count))return 0; \
    value->value=ptr;value->length=count;return 1; \
}
DECODE_STRING(OctetString,ASN1octetstring_t,4,1,0,0)
DECODE_STRING(OctetString2,ASN1octetstring_t,4,1,0,1)
DECODE_STRING(BitString,ASN1bitstring_t,3,1,1,0)
DECODE_STRING(BitString2,ASN1bitstring_t,3,1,1,1)
DECODE_STRING(CharString,ASN1charstring_t,22,1,0,0)
DECODE_STRING(Char16String,ASN1char16string_t,30,2,0,0)
DECODE_STRING(Char32String,ASN1char32string_t,28,4,0,0)
DECODE_STRING(MultibyteString,ASN1charstring_t,20,1,0,0)
#undef DECODE_STRING

#define DECODE_ZSTRING(name,type,default_tag,width) \
int PUBLIC(ASN1BERDecZero##name)(ASN1decoding_t d,U32 tag,type *value){ \
    if(!value)return dec_fail(d,ASN1_ERR_BADARGS); \
    void *ptr;U32 count; \
    if(!decode_string(d,tag?tag:default_tag,width,0,0,1,&ptr,&count))return 0; \
    *value=ptr;return 1; \
}
DECODE_ZSTRING(CharString,ASN1ztcharstring_t,22,1)
DECODE_ZSTRING(Char16String,ASN1ztchar16string_t,30,2)
DECODE_ZSTRING(Char32String,ASN1ztchar32string_t,28,4)
DECODE_ZSTRING(MultibyteString,ASN1ztcharstring_t,20,1)
#undef DECODE_ZSTRING

static int encode_multibyte(ASN1encoding_t e,U32 tag,ASN1charstring_t *v,int cer){
    if(!v)return enc_fail(e,ASN1_ERR_BADARGS);
    return encode_string(e,tag?tag:20,v->value,v->length,1,0,cer);
}
static int encode_zmultibyte(ASN1encoding_t e,U32 tag,ASN1ztcharstring_t v,int cer){
    if(!v)return enc_fail(e,ASN1_ERR_BADARGS);
    U32 len=0;
    while(v[len]){if(len==UINT32_MAX)return enc_fail(e,ASN1_ERR_LARGE);++len;}
    return encode_string(e,tag?tag:20,v,len,1,0,cer);
}
int PUBLIC(ASN1BEREncMultibyteString)(ASN1encoding_t e,U32 tag,ASN1charstring_t *v){return encode_multibyte(e,tag,v,0);}
int PUBLIC(ASN1CEREncMultibyteString)(ASN1encoding_t e,U32 tag,ASN1charstring_t *v){return encode_multibyte(e,tag,v,1);}
int PUBLIC(ASN1BEREncZeroMultibyteString)(ASN1encoding_t e,U32 tag,ASN1ztcharstring_t v){return encode_zmultibyte(e,tag,v,0);}
int PUBLIC(ASN1CEREncZeroMultibyteString)(ASN1encoding_t e,U32 tag,ASN1ztcharstring_t v){return encode_zmultibyte(e,tag,v,1);}

int PUBLIC(ASN1BEREncRemoveZeroBits)(U32 *bits,Octet *value){
    if(!bits || (*bits && !value))return 0;
    U32 n=*bits;
    while(n && !(value[(n-1)/8]&(0x80u>>((n-1)&7))))--n;
    *bits=n;return 1;
}
#define FREE_STRING(name,type) \
void PUBLIC(name)(type *v){if(v){release_mem(v->value);v->value=NULL;v->length=0;}}
FREE_STRING(ASN1bitstring_free,ASN1bitstring_t)
FREE_STRING(ASN1octetstring_free,ASN1octetstring_t)
FREE_STRING(ASN1charstring_free,ASN1charstring_t)
FREE_STRING(ASN1char16string_free,ASN1char16string_t)
FREE_STRING(ASN1char32string_free,ASN1char32string_t)
FREE_STRING(ASN1utf8string_free,ASN1wstring_t)
#undef FREE_STRING
void PUBLIC(ASN1ztcharstring_free)(ASN1ztcharstring_t v){release_mem(v);}
void PUBLIC(ASN1ztchar16string_free)(ASN1ztchar16string_t v){release_mem(v);}
void PUBLIC(ASN1ztchar32string_free)(ASN1ztchar32string_t v){release_mem(v);}

int PUBLIC(ASN1BEREncUTF8String)(ASN1encoding_t e,U32 tag,U32 count,WCHAR *value){
    if(!writer(e) || (count && !value))return enc_fail(e,ASN1_ERR_BADARGS);
    if(count>INT_MAX)return enc_fail(e,ASN1_ERR_LARGE);
    int cer=e->eRule==ASN1_BER_RULE_CER;
    tag=tag?tag:12;
    if(!count)return encode_string(e,tag,NULL,0,1,0,cer);
    int needed=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,value,(int)count,NULL,0,NULL,NULL);
    if(needed<=0)return enc_fail(e,ASN1_ERR_UTF8);
    char *bytes=alloc_zero((U32)needed);
    if(!bytes)return enc_fail(e,ASN1_ERR_MEMORY);
    int written=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,value,(int)count,bytes,needed,NULL,NULL);
    int ok=written==needed?encode_string(e,tag,bytes,(U32)needed,1,0,cer):enc_fail(e,ASN1_ERR_UTF8);
    release_mem(bytes);return ok;
}
static ASN1error_e contiguous_string(ASN1decoding_t d,U32 tag,U32 limit,BerCursor *value,
                                     BerCursor *after,Octet **scratch){
    StringData data={0};
    ASN1error_e status=scan_string(d,tag,0,&data,after);
    if(status<0)return status;
    if(data.size>limit)return ASN1_ERR_LARGE;
    *scratch=NULL;
    if(data.fragmented){
        Octet *buffer=alloc_zero(data.size);
        if(!buffer)return ASN1_ERR_MEMORY;
        StringData copy={.copy=buffer,.capacity=data.size};
        status=scan_string(d,tag,0,&copy,after);
        if(status>=0 && copy.size!=data.size)status=ASN1_ERR_CORRUPT;
        if(status<0){release_mem(buffer);return status;}
        *scratch=buffer;data.first=buffer;
    }
    *value=(BerCursor){data.first,data.size};
    return ASN1_SUCCESS;
}
int PUBLIC(ASN1BERDecUTF8String)(ASN1decoding_t d,U32 tag,ASN1wstring_t *value){
    if(!value)return dec_fail(d,ASN1_ERR_BADARGS);
    BerCursor bytes,after;Octet *scratch;
    ASN1error_e status=contiguous_string(d,tag?tag:12,INT_MAX,&bytes,&after,&scratch);
    if(status<0)return dec_fail(d,status);
    const char *src=(const char *)bytes.p;
    int units=0;WCHAR *out=NULL;
    if(bytes.left){
        units=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,src,(int)bytes.left,NULL,0);
        if(units<=0)status=ASN1_ERR_UTF8;
        else{
            out=aj_ASN1DecAlloc(d,(U32)units*sizeof(WCHAR));
            if(!out)status=d->err;
            else if(MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,src,(int)bytes.left,out,units)!=units){
                if(!root_of(reader(d))->arena)release_mem(out);
                status=ASN1_ERR_UTF8;
            }
        }
    }
    release_mem(scratch);
    if(status<0)return dec_fail(d,status);
    value->length=(U32)units;value->value=out;accept_cursor(d,&after);return 1;
}
