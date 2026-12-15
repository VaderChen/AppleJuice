#include <locale.h>
#include <stdlib.h>

typedef union { uint64_t bits; double number; } AsnReal;
#define REAL_SIGN (UINT64_C(1)<<63)
#define REAL_FRACTION ((UINT64_C(1)<<52)-1)
#define REAL_INFINITY (UINT64_C(0x7ff)<<52)

int PUBLIC(ASN1BEREncDouble)(ASN1encoding_t e,U32 tag,double number){
    AsnReal real={.number=number};
    uint64_t fraction=real.bits&REAL_FRACTION;
    int negative=(real.bits&REAL_SIGN)!=0;
    int field=(int)(real.bits>>52)&0x7ff;
    Octet contents[10];
    tag=tag?tag:9;
    if(field==0x7ff || (!field && !fraction)){
        if(!field && !negative)return write_primitive(e,tag,NULL,0);
        contents[0]=!field?0x43:(fraction?0x42:(negative?0x41:0x40));
        return write_primitive(e,tag,contents,1);
    }
    int exponent=field?field-1023-52:-1074;
    uint64_t n=field?fraction|(UINT64_C(1)<<52):fraction;
    int zeros=__builtin_ctzll(n);
    n>>=zeros;exponent+=zeros;
    int extra=exponent< -128 || exponent>127;
    U32 pos=0;
    contents[pos++]=(Octet)(0x80|(negative?0x40:0)|extra);
    if(extra)contents[pos++]=(Octet)((unsigned)exponent>>8);
    contents[pos++]=(Octet)exponent;
    unsigned count=(64-__builtin_clzll(n)+7)/8;
    for(unsigned i=count;i>0;--i)contents[pos++]=(Octet)(n>>(8*(i-1)));
    return write_primitive(e,tag,contents,pos);
}
static unsigned real_bit(const Octet *data,uint64_t pos){
    return (data[(SIZE_T)(pos/8)]>>(7-(unsigned)(pos%8)))&1u;
}
static int real_tail_nonzero(const Octet *data,U32 size,uint64_t pos){
    U32 byte=(U32)(pos/8);
    if(byte==size)return 0;
    if(data[byte]&((unsigned)0xff>>(pos%8)))return 1;
    while(++byte<size)if(data[byte])return 1;
    return 0;
}
static ASN1error_e binary_real(BerCursor c,Octet flags,int canonical,uint64_t *bits){
    unsigned base=(flags>>4)&3,scale=(flags>>2)&3;
    if(base==3 || (canonical && (base || scale)))return ASN1_ERR_BADREAL;
    U32 field=flags&3,count=field+1;
    if(field==3){
        if(!c.left)return ASN1_ERR_BADREAL;
        count=*c.p++;--c.left;
        if(!count || (canonical && count<4))return ASN1_ERR_BADREAL;
    }
    if(count>=c.left)return ASN1_ERR_BADREAL;
    if(count>1 && (canonical || field==3) &&
       ((!c.p[0] && !(c.p[1]&128)) || (c.p[0]==255 && (c.p[1]&128))))return ASN1_ERR_BADREAL;
    const int64_t limit=INT64_C(1)<<45;
    int64_t exponent=(c.p[0]&128)?-1:0;
    for(U32 i=0;i<count;++i){
        if(exponent>=limit/256)exponent=limit;
        else if(exponent< -limit/256)exponent=-limit;
        else exponent=exponent*256+c.p[i];
    }
    c.p+=count;c.left-=count;
    if(canonical && (!c.p[0] || !(c.p[c.left-1]&1)))return ASN1_ERR_BADREAL;
    while(c.left && !c.p[0]){++c.p;--c.left;}
    if(!c.left)return ASN1_ERR_BADREAL;
    unsigned leading=(unsigned)__builtin_clz((unsigned)c.p[0])-24;
    uint64_t length=(uint64_t)c.left*8-leading;
    int64_t top=exponent*(base==2?4:(base==1?3:1))+scale+(int64_t)length-1;
    uint64_t sign=(flags&0x40)?REAL_SIGN:0;
    if(top>1023)return ASN1_ERR_OVERFLOW;
    if(top< -1075){*bits=sign;return ASN1_SUCCESS;}

    /* 只截取 binary64 能表示的前綴，保留下一位與所有後續位元的 sticky bit，
     * 使正常值和次正規值共用最接近、正中取偶數的捨入。 */
    unsigned keep=top>=-1022?53:(unsigned)(top+1075);
    unsigned prefix=length<keep?(unsigned)length:keep;
    uint64_t mantissa=0;
    for(unsigned i=0;i<prefix;++i)mantissa=(mantissa<<1)|real_bit(c.p,leading+i);
    mantissa<<=keep-prefix;
    if(length>keep && real_bit(c.p,leading+keep) &&
       ((mantissa&1) || real_tail_nonzero(c.p,c.left,leading+keep+1)))++mantissa;
    if(top< -1022){*bits=sign|mantissa;return ASN1_SUCCESS;}
    if(mantissa==(UINT64_C(1)<<53)){
        mantissa>>=1;
        if(++top>1023)return ASN1_ERR_OVERFLOW;
    }
    *bits=sign|((uint64_t)(top+1023)<<52)|(mantissa&REAL_FRACTION);
    return ASN1_SUCCESS;
}

/* binary64 捨入中點有不超過 768 個有效十進位數字。更長的尾數保留非零標記，
 * 使送入引擎 CRT 的固定 C 語系字串仍位於原中點的同一側。 */
static ASN1error_e decimal_real(BerCursor c,Octet form,int canonical,uint64_t *bits){
    if(form<1 || form>3 || (canonical && form!=3))return ASN1_ERR_BADREAL;
    U32 i=0;
    if(!canonical)while(i<c.left && c.p[i]==' ')++i;
    int negative=i<c.left && c.p[i]=='-';
    if(i<c.left && (negative || c.p[i]=='+')){
        if(canonical && !negative)return ASN1_ERR_BADREAL;
        ++i;
    }
    const U32 start=i;
    enum { decimal_keep=1024 };
    char digits[decimal_keep+1];U32 saved=0,before=0,first=0,total=0,point=UINT32_MAX;
    int nonzero=0,sticky=0;
    while(i<c.left){
        Octet ch=c.p[i];
        if(decimal_digit(ch)){
            if(point==UINT32_MAX)++before;
            if(!nonzero && ch!='0'){nonzero=1;first=total;}
            if(nonzero){
                if(saved<decimal_keep)digits[saved++]=(char)ch;
                else if(ch!='0')sticky=1;
            }
            ++total;++i;
        }else if((ch=='.' || ch==',') && point==UINT32_MAX && form!=1){
            point=i++;
        }else break;
    }
    if(!nonzero || (form==2 && point==UINT32_MAX))return ASN1_ERR_BADREAL;
    if(canonical && (c.p[start]=='0' || point==UINT32_MAX || point<=start || point!=i-1 ||
                     c.p[point]!='.' || c.p[point-1]=='0'))return ASN1_ERR_BADREAL;
    int64_t power=0;
    if(form==3){
        if(i>=c.left || (c.p[i]!='E' && (canonical || c.p[i]!='e')))return ASN1_ERR_BADREAL;
        ++i;
        int minus=i<c.left && c.p[i]=='-',plus=i<c.left && c.p[i]=='+';
        if(minus || plus)++i;
        U32 exp_start=i;
        while(i<c.left && decimal_digit(c.p[i])){
            if(power<(INT64_C(1)<<40))power=power*10+(c.p[i]-'0');
            ++i;
        }
        if(i==exp_start)return ASN1_ERR_BADREAL;
        if(canonical && (power?plus || c.p[exp_start]=='0':!plus || i-exp_start!=1))return ASN1_ERR_BADREAL;
        if(minus)power=-power;
    }
    if(i!=c.left)return ASN1_ERR_BADREAL;
    power+=(int64_t)before-first-1;
    if(power>308)return ASN1_ERR_OVERFLOW;
    if(power< -325){*bits=negative?REAL_SIGN:0;return ASN1_SUCCESS;}
    char normalized[decimal_keep+16],*out=normalized;
    if(negative)*out++='-';
    *out++=digits[0];*out++='.';
    if(saved>1){bytes_copy(out,digits+1,saved-1);out+=saved-1;}
    if(sticky)*out++='1';
    *out++='E';*out++=power<0?'-':'+';
    Octet *exp_out=(Octet *)out;put_decimal(&exp_out,(int)(power<0?-power:power),3);*exp_out=0;
    _locale_t locale=_create_locale(LC_NUMERIC,"C");
    if(!locale)return ASN1_ERR_MEMORY;
    char *end=NULL;AsnReal real={.number=_strtod_l(normalized,&end,locale)};
    _free_locale(locale);
    if(end!=(char *)exp_out)return ASN1_ERR_BADREAL;
    if((real.bits&REAL_INFINITY)==REAL_INFINITY)return ASN1_ERR_OVERFLOW;
    *bits=real.bits;return ASN1_SUCCESS;
}
int PUBLIC(ASN1BERDecDouble)(ASN1decoding_t d,U32 tag,double *out){
    if(!out)return dec_fail(d,ASN1_ERR_BADARGS);
    BerCursor c,after;
    if(!read_primitive(d,tag?tag:9,&c,&after))return 0;
    uint64_t bits=0;ASN1error_e status=ASN1_SUCCESS;
    if(c.left){
        Octet form=*c.p++;--c.left;
        int canonical=d->eRule==ASN1_BER_RULE_CER || d->eRule==ASN1_BER_RULE_DER;
        if(form&128)status=binary_real(c,form,canonical,&bits);
        else if(form&64){
            static const uint64_t special[]={REAL_INFINITY,REAL_SIGN|REAL_INFINITY,REAL_INFINITY|(UINT64_C(1)<<51),REAL_SIGN};
            if(c.left || form>0x43)status=ASN1_ERR_BADREAL;
            else bits=special[form-0x40];
        }else status=decimal_real(c,form,canonical,&bits);
    }
    if(status<0)return dec_fail(d,status);
    bytes_copy(out,&bits,sizeof(bits));accept_cursor(d,&after);return 1;
}

static U32 intx_low_word(const ASN1intx_t *v){
    if(!v || !v->value || !v->length)return 0;
    U32 word=(v->value[0]&128)?UINT32_MAX:0;
    U32 start=v->length>4?v->length-4:0;
    for(U32 i=start;i<v->length;++i)word=(word<<8)|v->value[i];
    return word;
}
ASN1int32_t PUBLIC(ASN1intx2int32)(ASN1intx_t *v){return (ASN1int32_t)intx_low_word(v);}
U32 PUBLIC(ASN1intx2uint32)(ASN1intx_t *v){return intx_low_word(v);}
U32 PUBLIC(ASN1uint32_uoctets)(U32 value){
    return value?(32-(unsigned)__builtin_clz(value)+7)/8:1;
}
U32 PUBLIC(ASN1intx_uoctets)(ASN1intx_t *v){
    if(!v || !v->length || !v->value)return 1;
    U32 first=0;
    while(first<v->length-1 && !v->value[first])++first;
    return v->length-first;
}
int PUBLIC(ASN1intxisuint32)(ASN1intx_t *v){
    if(!v || (v->length && !v->value))return 0;
    return !v->length || (!(v->value[0]&128) && aj_ASN1intx_uoctets(v)<=4);
}
void PUBLIC(ASN1intx_setuint32)(ASN1intx_t *out,U32 value){
    if(!out)return;
    U32 bytes=aj_ASN1uint32_uoctets(value);
    U32 sign=(value>>(8*(bytes-1)))>=128;
    Octet *data=alloc_zero(bytes+sign);
    if(data)for(U32 i=bytes;i>0;--i){data[sign+i-1]=(Octet)value;value>>=8;}
    out->value=data;out->length=data?bytes+sign:0;
}
// ASN1intx_add／ASN1intx_sub：大端序二補數任意長度整數。結果另行配置（由 ASN1intx_free 釋放），去掉多餘的符號位元組成為最短表示；
// 配置失敗時結果為空（length 0、value NULL）。輸出可以與輸入是同一個結構（先算完再寫回）。
static Octet intx_byte(const ASN1intx_t *v,U32 index_from_right){
    if(!v || !v->value || !v->length)return 0;
    if(index_from_right<v->length)return v->value[v->length-1-index_from_right];
    return (v->value[0]&128)?0xff:0;
}
static void intx_combine(ASN1intx_t *out,ASN1intx_t *a,ASN1intx_t *b,int subtract){
    if(!out)return;
    U32 la=a && a->value?a->length:0,lb=b && b->value?b->length:0;
    U32 size=(la>lb?la:lb)+1;
    Octet *data=alloc_zero(size);
    if(!data){out->value=NULL;out->length=0;return;}
    unsigned carry=subtract?1u:0u; // a - b = a + ~b + 1
    for(U32 i=0;i<size;++i){
        unsigned x=intx_byte(a,i),y=intx_byte(b,i);if(subtract)y=(~y)&0xffu;
        unsigned sum=x+y+carry;data[size-1-i]=(Octet)sum;carry=sum>>8;
    }
    U32 first=0;
    while(first+1<size && ((data[first]==0 && !(data[first+1]&128)) || (data[first]==0xff && (data[first+1]&128))))++first;
    if(first){for(U32 i=first;i<size;++i)data[i-first]=data[i];}
    out->value=data;out->length=size-first;
}
void PUBLIC(ASN1intx_add)(ASN1intx_t *out,ASN1intx_t *a,ASN1intx_t *b){intx_combine(out,a,b,0);}
void PUBLIC(ASN1intx_sub)(ASN1intx_t *out,ASN1intx_t *a,ASN1intx_t *b){intx_combine(out,a,b,1);}

static U32 string_unit(const Octet *p,U32 width){
    U32 value=p[0];
    for(U32 i=1;i<width;++i)value|=(U32)p[i]<<(8*i);
    return value;
}
static int compare_strings(const void *left,U32 left_size,const void *right,U32 right_size,U32 width,int terminated){
    const Octet *a=left,*b=right;
    U32 count=left_size<right_size?left_size:right_size;
    if(!a || !b){
        if(terminated || count)return (a!=NULL)-(b!=NULL);
    }
    for(U32 i=0;terminated || i<count;++i,a+=width,b+=width){
        U32 x=string_unit(a,width),y=string_unit(b,width);
        if(x!=y)return x<y?-1:1;
        if(terminated && !x)return 0;
    }
    return (left_size>right_size)-(left_size<right_size);
}
#define COMPARE_COUNTED(name,type,member,width) \
int PUBLIC(name)(type *a,type *b){ \
    if(!a || !b)return (a!=NULL)-(b!=NULL); \
    return compare_strings(a->member,a->length,b->member,b->length,width,0); \
}
COMPARE_COUNTED(ASN1octetstring_cmp,ASN1octetstring_t,value,1)
COMPARE_COUNTED(ASN1charstring_cmp,ASN1charstring_t,value,1)
COMPARE_COUNTED(ASN1char16string_cmp,ASN1char16string_t,value,2)
COMPARE_COUNTED(ASN1char32string_cmp,ASN1char32string_t,value,4)
COMPARE_COUNTED(ASN1open_cmp,ASN1open_t,encoded,1)
#undef COMPARE_COUNTED
int PUBLIC(ASN1ztcharstring_cmp)(ASN1ztcharstring_t a,ASN1ztcharstring_t b){return compare_strings(a,0,b,0,1,1);}
// ASN1bitstring_cmp：length 以位元計、位元 0 為第一個位元組的最高位。trailing_zero 非 0 時結尾的 0 位元不影響比較（具名位元清單的語義）。
static U32 bitstring_length(const ASN1bitstring_t *v,int trailing_zero){
    U32 length=v && v->value?v->length:0;
    if(trailing_zero)while(length && !((v->value[(length-1)/8]>>(7-(length-1)%8))&1))--length;
    return length;
}
int PUBLIC(ASN1bitstring_cmp)(ASN1bitstring_t *a,ASN1bitstring_t *b,int trailing_zero){
    if(!a || !b)return (a!=NULL)-(b!=NULL);
    U32 la=bitstring_length(a,trailing_zero),lb=bitstring_length(b,trailing_zero),count=la<lb?la:lb;
    for(U32 i=0;i<count;++i){
        unsigned x=(a->value[i/8]>>(7-i%8))&1,y=(b->value[i/8]>>(7-i%8))&1;
        if(x!=y)return x<y?-1:1;
    }
    return (la>lb)-(la<lb);
}
int PUBLIC(ASN1ztchar16string_cmp)(ASN1ztchar16string_t a,ASN1ztchar16string_t b){return compare_strings(a,0,b,0,2,1);}
