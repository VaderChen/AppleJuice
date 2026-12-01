/* 識別碼的高位存類別與建構位元，低 29 位存標籤號。線上格式依 X.690。 */
#define BER_CLASS 0xc0000000u
#define BER_CONSTRUCTED 0x20000000u
#define BER_NUMBER 0x1fffffffu
typedef struct { const Octet *p; U32 left; } BerCursor;
typedef struct { U32 tag,size; int infinite; } BerHeader;

static int read_cursor(ASN1decoding_t d,BerCursor *c){
    U32 offset;
    if(!reader(d) || !at_offset(d->buf,d->pos,d->size,&offset))return dec_fail(d,ASN1_ERR_BADARGS);
    c->p=d->pos;c->left=d->size-offset;return 1;
}
static void accept_cursor(ASN1decoding_t d,const BerCursor *c){
    d->pos=(Octet *)c->p;d->len=d->size-c->left;
}
static ASN1error_e take_tag(BerCursor *c,U32 *tag){
    if(!c->left)return ASN1_ERR_EOD;
    U32 first=*c->p++;--c->left;
    U32 number=first&31;
    if(number==31){
        number=0;int more=1;
        while(more){
            if(!c->left)return ASN1_ERR_EOD;
            Octet b=*c->p++;--c->left;
            if(!number && b==0x80)return ASN1_ERR_CORRUPT;
            if(number>(BER_NUMBER>>7))return ASN1_ERR_LARGE;
            number=number*128+(b&127);more=(b&128)!=0;
        }
        if(number<31)return ASN1_ERR_CORRUPT;
    }
    *tag=(first&0xe0u)<<24 | number;return ASN1_SUCCESS;
}
static ASN1error_e take_length(BerCursor *c,ASN1encodingrule_e rule,U32 *size,int *infinite){
    if(!c->left)return ASN1_ERR_EOD;
    int canonical=rule==ASN1_BER_RULE_CER || rule==ASN1_BER_RULE_DER;
    U32 b=*c->p++;--c->left;*infinite=0;
    if(b<128){*size=b;return ASN1_SUCCESS;}
    if(b==128){if(rule==ASN1_BER_RULE_DER)return ASN1_ERR_CORRUPT;*infinite=1;*size=0;return ASN1_SUCCESS;}
    U32 n=b-128;
    if(n==127)return ASN1_ERR_CORRUPT;
    if(n>c->left)return ASN1_ERR_EOD;
    if(canonical && !c->p[0])return ASN1_ERR_CORRUPT;
    U32 len=0;
    for(U32 i=0;i<n;++i){if(len>(UINT32_MAX>>8))return ASN1_ERR_LARGE;len=(len<<8)|*c->p++;}
    c->left-=n;
    if(canonical && len<128)return ASN1_ERR_CORRUPT;
    *size=len;return ASN1_SUCCESS;
}
static ASN1error_e take_header(BerCursor *c,ASN1encodingrule_e rule,BerHeader *h){
    ASN1error_e status=take_tag(c,&h->tag);
    if(status<0)return status;
    status=take_length(c,rule,&h->size,&h->infinite);
    if(status<0)return status;
    if(h->infinite && !(h->tag&BER_CONSTRUCTED))return ASN1_ERR_CORRUPT;
    if(rule==ASN1_BER_RULE_CER && !h->infinite && (h->tag&BER_CONSTRUCTED))return ASN1_ERR_CORRUPT;
    if(!h->infinite && h->size>c->left)return ASN1_ERR_EOD;
    return ASN1_SUCCESS;
}
static U32 put_tag(Octet *out,U32 tag){
    U32 cls=(tag>>24)&0xe0,num=tag&BER_NUMBER;
    if(num<31){out[0]=(Octet)(cls|num);return 1;}
    U32 count=1,part=num;
    while((part>>=7)!=0)++count;
    out[0]=(Octet)(cls|31);
    for(U32 i=count;i>0;--i){out[i]=(Octet)((num&127)|(i<count?128:0));num>>=7;}
    return count+1;
}
static U32 put_length(Octet *out,U32 length){
    if(length<128){out[0]=(Octet)length;return 1;}
    U32 n=1,part=length;while((part>>=8)!=0)++n;
    out[0]=(Octet)(0x80|n);
    for(U32 i=n;i>0;--i){out[i]=(Octet)length;length>>=8;}
    return n+1;
}
static int write_record(ASN1encoding_t e,const Octet *header,U32 n,const Octet *bytes,U32 count){
    U32 need,source=0;
    if(!writer(e) || (count && !bytes))return enc_fail(e,ASN1_ERR_BADARGS);
    if(__builtin_add_overflow(n,count,&need))return enc_fail(e,ASN1_ERR_OVERFLOW);
    int internal=count && e->buf && at_offset(e->buf,bytes,e->size,&source);
    if(internal && count>e->size-source)return enc_fail(e,ASN1_ERR_EOD);
    if(!aj_ASN1BEREncCheck(e,need))return 0;
    if(internal)bytes=e->buf+source;
    if(count){
        Octet *out=e->pos+n;
        if((uintptr_t)out>(uintptr_t)bytes && (uintptr_t)out-(uintptr_t)bytes<count)
            for(U32 i=count;i>0;--i)out[i-1]=bytes[i-1];
        else bytes_copy(out,bytes,count);
    }
    if(n)bytes_copy(e->pos,header,n);
    if(need)e->pos+=need;
    e->len=(U32)((uintptr_t)e->pos-(uintptr_t)e->buf);return 1;
}
static int write_encoded(ASN1encoding_t e,const Octet *bytes,U32 count){
    return write_record(e,NULL,0,bytes,count);
}
static int write_primitive(ASN1encoding_t e,U32 tag,const Octet *bytes,U32 count){
    Octet header[11];
    U32 n=put_tag(header,tag);n+=put_length(header+n,count);
    return write_record(e,header,n,bytes,count);
}
int PUBLIC(ASN1BEREncTag)(ASN1encoding_t e,U32 tag){
    Octet out[6];U32 n=put_tag(out,tag);return write_encoded(e,out,n);
}
int PUBLIC(ASN1BEREncLength)(ASN1encoding_t e,U32 length){
    Octet out[5];U32 n=put_length(out,length);return write_encoded(e,out,n);
}
int PUBLIC(ASN1BERDecPeekTag)(ASN1decoding_t d,U32 *tag){
    if(!tag)return dec_fail(d,ASN1_ERR_BADARGS);
    BerCursor c;U32 found;
    if(!read_cursor(d,&c))return 0;
    ASN1error_e status=take_tag(&c,&found);
    if(status<0)return dec_fail(d,status);
    *tag=found&~BER_CONSTRUCTED;return 1;
}
int PUBLIC(ASN1BERDecTag)(ASN1decoding_t d,U32 tag,U32 *constructed){
    BerCursor c;U32 found;
    if(!read_cursor(d,&c))return 0;
    ASN1error_e status=take_tag(&c,&found);
    if(status<0)return dec_fail(d,status);
    if((found&~BER_CONSTRUCTED)!=(tag&~BER_CONSTRUCTED))return dec_fail(d,ASN1_ERR_BADTAG);
    if(constructed)*constructed=(found&BER_CONSTRUCTED)!=0;
    accept_cursor(d,&c);return 1;
}
int PUBLIC(ASN1BERDecLength)(ASN1decoding_t d,U32 *length,U32 *infinite){
    if(!length)return dec_fail(d,ASN1_ERR_BADARGS);
    BerCursor c;int indefinite;U32 size;
    if(!read_cursor(d,&c))return 0;
    ASN1error_e status=take_length(&c,d->eRule,&size,&indefinite);
    if(status<0)return dec_fail(d,status);
    if(indefinite && !infinite)return dec_fail(d,ASN1_ERR_CORRUPT);
    if(!indefinite && size>c.left)return dec_fail(d,ASN1_ERR_EOD);
    *length=size;if(infinite)*infinite=(U32)indefinite;accept_cursor(d,&c);return 1;
}
static int read_primitive(ASN1decoding_t d,U32 tag,BerCursor *value,BerCursor *after){
    if(!read_cursor(d,after))return 0;
    BerHeader h;ASN1error_e status=take_header(after,d->eRule,&h);
    if(status<0)return dec_fail(d,status);
    if(h.tag!=tag)return dec_fail(d,ASN1_ERR_BADTAG);
    if(h.infinite)return dec_fail(d,ASN1_ERR_CORRUPT);
    value->p=after->p;value->left=h.size;
    after->p+=h.size;after->left-=h.size;return 1;
}
int PUBLIC(ASN1BEREncExplicitTag)(ASN1encoding_t e,U32 tag,U32 *offset){
    if(!offset)return enc_fail(e,ASN1_ERR_BADARGS);
    Octet header[7];U32 n=put_tag(header,tag|BER_CONSTRUCTED);
    header[n]=e && e->eRule==ASN1_BER_RULE_CER?0x80:0;
    if(!write_encoded(e,header,n+1))return 0;
    *offset=e->len-1;return 1;
}
int PUBLIC(ASN1BEREncEndOfContents)(ASN1encoding_t e,U32 offset){
    U32 end;
    if(!writer(e) || !at_offset(e->buf,e->pos,e->size,&end) || offset>=end)return enc_fail(e,ASN1_ERR_BADARGS);
    if(e->buf[offset]==0x80){static const Octet eoc[2]={0,0};return write_encoded(e,eoc,2);}
    U32 length=end-offset-1;Octet encoded[5];U32 n=put_length(encoded,length);
    if(!aj_ASN1BEREncCheck(e,n-1))return 0;
    if(n>1)for(U32 i=end;i>offset+1;--i)e->buf[(i-1)+(n-1)]=e->buf[i-1];
    bytes_copy(e->buf+offset,encoded,n);e->pos+=n-1;e->len=end+n-1;return 1;
}
int PUBLIC(ASN1BERDecExplicitTag)(ASN1decoding_t d,U32 tag,ASN1decoding_t *child,Octet **end){
    if(!child || !end)return dec_fail(d,ASN1_ERR_BADARGS);
    BerCursor c;BerHeader h;
    if(!read_cursor(d,&c))return 0;
    ASN1error_e status=take_header(&c,d->eRule,&h);
    if(status<0)return dec_fail(d,status);
    if(h.tag!=(tag|BER_CONSTRUCTED))return dec_fail(d,ASN1_ERR_BADTAG);
    status=aj_ASN1_CreateDecoder(d->module,child,(Octet *)c.p,h.infinite?c.left:h.size,d);
    if(status<0)return dec_fail(d,status);
    *end=h.infinite?NULL:(Octet *)c.p+h.size;
    accept_cursor(d,&c);return 1;
}
int PUBLIC(ASN1BERDecNotEndOfContents)(ASN1decoding_t d,Octet *end){
    BerCursor c;
    if(!read_cursor(d,&c))return 0;
    if(end)return (uintptr_t)c.p<(uintptr_t)end;
    if(c.left<2)return dec_fail(d,ASN1_ERR_EOD);
    return c.p[0] || c.p[1];
}
int PUBLIC(ASN1BERDecEndOfContents)(ASN1decoding_t d,ASN1decoding_t child,Octet *end){
    if(!reader(d) || !reader(child) || ((Decoder *)child)->parent!=(Decoder *)d)return dec_fail(d,ASN1_ERR_BADARGS);
    BerCursor c;
    if(!read_cursor(child,&c))return 0;
    ASN1error_e status=child->err;
    if(status>=0){
        if(end){if(c.p!=end)status=ASN1_ERR_CORRUPT;}
        else if(c.left<2)status=ASN1_ERR_EOD;
        else if(c.p[0] || c.p[1])status=ASN1_ERR_CORRUPT;
        else c.p+=2;
    }
    U32 offset;
    if(status>=0 && !at_offset(d->buf,c.p,d->size,&offset))status=ASN1_ERR_EOD;
    if(status>=0){d->pos=(Octet *)c.p;d->len=offset;}
    aj_ASN1_CloseDecoder(child);return status>=0 || dec_fail(d,status);
}
static int encoded_value(ASN1decoding_t d,BerCursor *value,BerCursor *after){
    if(!read_cursor(d,after))return 0;
    value->p=after->p;U32 left=after->left,depth=0;
    do{
        BerHeader h;ASN1error_e status=take_header(after,d->eRule,&h);
        if(status<0)return dec_fail(d,status);
        if(!h.tag){
            if(!depth || h.size || h.infinite)return dec_fail(d,ASN1_ERR_CORRUPT);
            --depth;
        }else if(h.infinite)++depth;
        else{after->p+=h.size;after->left-=h.size;}
    }while(depth);
    value->left=left-after->left;return 1;
}
int PUBLIC(ASN1BERDecSkip)(ASN1decoding_t d){
    BerCursor value,after;if(!encoded_value(d,&value,&after))return 0;
    accept_cursor(d,&after);return 1;
}
static int read_open(ASN1decoding_t d,ASN1open_t *out,int borrow){
    if(!out)return dec_fail(d,ASN1_ERR_BADARGS);
    BerCursor value,after;if(!encoded_value(d,&value,&after))return 0;
    void *data=(void *)value.p;
    if(!borrow){data=aj_ASN1DecAlloc(d,value.left);if(!data)return 0;bytes_copy(data,value.p,value.left);}
    out->length=value.left;out->encoded=data;accept_cursor(d,&after);return 1;
}
int PUBLIC(ASN1BERDecOpenType)(ASN1decoding_t d,ASN1open_t *v){return read_open(d,v,0);}
int PUBLIC(ASN1BERDecOpenType2)(ASN1decoding_t d,ASN1open_t *v){return read_open(d,v,1);}
int PUBLIC(ASN1BEREncOpenType)(ASN1encoding_t e,ASN1open_t *v){
    if(!v || (!v->encoded && v->length))return enc_fail(e,ASN1_ERR_BADARGS);
    return write_encoded(e,v->encoded,v->length);
}
void PUBLIC(ASN1open_free)(ASN1open_t *v){
    if(v){release_mem(v->encoded);v->encoded=NULL;v->length=0;}
}
int PUBLIC(ASN1BEREncBool)(ASN1encoding_t e,U32 tag,ASN1bool_t value){
    Octet byte=value?0xff:0;return write_primitive(e,tag?tag:1,&byte,1);
}
int PUBLIC(ASN1BERDecBool)(ASN1decoding_t d,U32 tag,ASN1bool_t *out){
    if(!out)return dec_fail(d,ASN1_ERR_BADARGS);
    BerCursor part,after;if(!read_primitive(d,tag?tag:1,&part,&after))return 0;
    if(part.left!=1 || ((d->eRule==ASN1_BER_RULE_DER || d->eRule==ASN1_BER_RULE_CER) && *part.p!=0 && *part.p!=255))return dec_fail(d,ASN1_ERR_CORRUPT);
    *out=*part.p!=0;accept_cursor(d,&after);return 1;
}
int PUBLIC(ASN1BEREncNull)(ASN1encoding_t e,U32 tag){return write_primitive(e,tag?tag:5,NULL,0);}
int PUBLIC(ASN1BERDecNull)(ASN1decoding_t d,U32 tag){
    BerCursor part,after;if(!read_primitive(d,tag?tag:5,&part,&after))return 0;
    if(part.left)return dec_fail(d,ASN1_ERR_CORRUPT);
    accept_cursor(d,&after);return 1;
}
static void canonical_integer(const Octet **data,U32 *size){
    while(*size>1){
        Octet prefix=(*data)[0],next=(*data)[1];
        if(!((prefix==0 && !(next&128)) || (prefix==255 && (next&128))))break;
        ++*data;--*size;
    }
}
int PUBLIC(ASN1BEREncSX)(ASN1encoding_t e,U32 tag,ASN1intx_t *v){
    if(!v || (v->length && !v->value))return enc_fail(e,ASN1_ERR_BADARGS);
    const Octet zero=0;
    const Octet *data=v->length?v->value:&zero;U32 count=v->length?v->length:1;
    canonical_integer(&data,&count);return write_primitive(e,tag?tag:2,data,count);
}
static int write_integer(ASN1encoding_t e,U32 tag,U32 value,int is_signed){
    Octet raw[5];raw[0]=0;
    for(unsigned i=0;i<4;++i)raw[4-i]=(Octet)(value>>(8*i));
    ASN1intx_t v={is_signed?4u:5u,raw+(is_signed?1:0)};
    return aj_ASN1BEREncSX(e,tag,&v);
}
int PUBLIC(ASN1BEREncS32)(ASN1encoding_t e,U32 tag,ASN1int32_t v){return write_integer(e,tag,(U32)v,1);}
int PUBLIC(ASN1BEREncU32)(ASN1encoding_t e,U32 tag,U32 v){return write_integer(e,tag,v,0);}
static int get_integer(ASN1decoding_t d,U32 tag,BerCursor *part,BerCursor *after){
    if(!read_primitive(d,tag?tag:2,part,after))return 0;
    if(!part->left)return dec_fail(d,ASN1_ERR_CORRUPT);
    U32 before=part->left;canonical_integer(&part->p,&part->left);
    return before==part->left || dec_fail(d,ASN1_ERR_CORRUPT);
}
int PUBLIC(ASN1BERDecSXVal)(ASN1decoding_t d,U32 tag,ASN1intx_t *out){
    if(!out)return dec_fail(d,ASN1_ERR_BADARGS);
    BerCursor part,after;if(!get_integer(d,tag,&part,&after))return 0;
    Octet *b=aj_ASN1DecAlloc(d,part.left);if(!b)return 0;
    bytes_copy(b,part.p,part.left);out->value=b;out->length=part.left;accept_cursor(d,&after);return 1;
}
void PUBLIC(ASN1intx_free)(ASN1intx_t *v){if(v){release_mem(v->value);v->value=NULL;v->length=0;}}
static int read_integer(ASN1decoding_t d,U32 tag,U32 bits,int is_signed,void *out){
    if(!out)return dec_fail(d,ASN1_ERR_BADARGS);
    BerCursor part,after;if(!get_integer(d,tag,&part,&after))return 0;
    int negative=(part.p[0]&128)!=0;
    if(!is_signed && !negative && part.left>1 && !part.p[0]){++part.p;--part.left;}
    if((!is_signed && negative) || part.left>bits/8)return dec_fail(d,ASN1_ERR_OVERFLOW);
    U32 value=negative?UINT32_MAX:0;
    for(U32 i=0;i<part.left;++i)value=(value<<8)|part.p[i];
    /* Win32 與 Win64 客體都是小端，亦容許呼叫端提供未對齊欄位。 */
    bytes_copy(out,&value,bits/8);accept_cursor(d,&after);return 1;
}
#define INTEGER_READER(name,type,bits,sign) int PUBLIC(name)(ASN1decoding_t d,U32 tag,type *out){return read_integer(d,tag,bits,sign,out);}
INTEGER_READER(ASN1BERDecU8Val,ASN1uint8_t,8,0)
INTEGER_READER(ASN1BERDecU16Val,ASN1uint16_t,16,0)
INTEGER_READER(ASN1BERDecU32Val,ASN1uint32_t,32,0)
INTEGER_READER(ASN1BERDecS8Val,ASN1int8_t,8,1)
INTEGER_READER(ASN1BERDecS16Val,ASN1int16_t,16,1)
INTEGER_READER(ASN1BERDecS32Val,ASN1int32_t,32,1)
#undef INTEGER_READER
