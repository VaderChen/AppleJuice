/* OID 的前兩個弧合併為首個子識別碼，其餘以最短的 base-128 大端表示。 */
static ASN1error_e oid_span(const Octet *p,U32 size,U32 *length){
    if(!size || *p==0x80)return ASN1_ERR_CORRUPT;
    for(U32 i=0;i<size;++i){
        if(!(p[i]&128)){*length=i+1;return ASN1_SUCCESS;}
    }
    return ASN1_ERR_CORRUPT;
}
static ASN1error_e check_encoded_oid(const Octet *p,U32 size){
    if(!p || !size)return ASN1_ERR_CORRUPT;
    while(size){
        U32 span;
        ASN1error_e status=oid_span(p,size,&span);
        if(status<0)return status;
        p+=span;size-=span;
    }
    return ASN1_SUCCESS;
}
int PUBLIC(ASN1BEREncEoid)(ASN1encoding_t e,U32 tag,ASN1encodedOID_t *v){
    if(!v)return enc_fail(e,ASN1_ERR_BADARGS);
    ASN1error_e status=check_encoded_oid(v->value,v->length);
    if(status<0)return enc_fail(e,status);
    return write_primitive(e,tag?tag:6,v->value,v->length);
}
int PUBLIC(ASN1BERDecEoid)(ASN1decoding_t d,U32 tag,ASN1encodedOID_t *v){
    if(!v)return dec_fail(d,ASN1_ERR_BADARGS);
    BerCursor value,after;
    if(!read_primitive(d,tag?tag:6,&value,&after))return 0;
    if(value.left>UINT16_MAX)return dec_fail(d,ASN1_ERR_LARGE);
    ASN1error_e status=check_encoded_oid(value.p,value.left);
    if(status<0)return dec_fail(d,status);
    Octet *copy=aj_ASN1DecAlloc(d,value.left);
    if(!copy)return 0;
    bytes_copy(copy,value.p,value.left);v->value=copy;v->length=(ASN1uint16_t)value.left;
    accept_cursor(d,&after);return 1;
}
void PUBLIC(ASN1BEREoid_free)(ASN1encodedOID_t *v){
    if(v){release_mem(v->value);v->value=NULL;v->length=0;}
}

typedef struct {
    ASN1objectidentifier_t node;
    const ASN1objectidentifier2_t *fixed;
    U32 index;
} OidSource;
static int next_oid_arc(OidSource *source,U32 *arc){
    if(source->fixed){
        if(source->index>=source->fixed->count || source->index>=16)return 0;
        *arc=source->fixed->value[source->index++];
    }else{
        if(!source->node)return 0;
        *arc=source->node->value;source->node=source->node->next;
    }
    return 1;
}
static ASN1error_e encode_oid_arcs(OidSource source,Octet *out,U32 capacity,U32 *size){
    U32 first,second;
    if(!next_oid_arc(&source,&first) || !next_oid_arc(&source,&second) ||
       first>2 || (first<2 && second>=40))return ASN1_ERR_CONSTRAINT;
    uint64_t value=(uint64_t)first*40+second;
    U32 used=0;
    for(;;){
        Octet reverse[5];
        U32 count=0,arc;
        do{reverse[count++]=(Octet)(value&127);value>>=7;}while(value);
        if(count>capacity-used)return ASN1_ERR_LARGE;
        if(out)for(U32 i=count;i>0;--i)out[used++]=reverse[i-1]|(i>1?128:0);
        else used+=count;
        if(!next_oid_arc(&source,&arc))break;
        value=arc;
    }
    *size=used;return ASN1_SUCCESS;
}
static int write_oid_arcs(ASN1encoding_t e,U32 tag,OidSource source){
    U32 required;
    ASN1error_e status=encode_oid_arcs(source,NULL,UINT32_MAX,&required);
    if(status<0)return enc_fail(e,status);
    Octet local[80],*out=required<=sizeof(local)?local:alloc_zero(required);
    if(!out)return enc_fail(e,ASN1_ERR_MEMORY);
    U32 used;
    status=encode_oid_arcs(source,out,required,&used);
    int ok=status<0?enc_fail(e,status):write_primitive(e,tag?tag:6,out,used);
    if(out!=local)release_mem(out);
    return ok;
}
int PUBLIC(ASN1BEREncObjectIdentifier)(ASN1encoding_t e,U32 tag,ASN1objectidentifier_t *v){
    if(!v)return enc_fail(e,ASN1_ERR_BADARGS);
    ASN1objectidentifier_t slow=*v,fast=*v;
    while(fast && fast->next){
        slow=slow->next;fast=fast->next->next;
        if(slow==fast)return enc_fail(e,ASN1_ERR_CORRUPT);
    }
    return write_oid_arcs(e,tag,(OidSource){.node=*v});
}
int PUBLIC(ASN1BEREncObjectIdentifier2)(ASN1encoding_t e,U32 tag,ASN1objectidentifier2_t *v){
    if(!v)return enc_fail(e,ASN1_ERR_BADARGS);
    if(v->count>16)return enc_fail(e,ASN1_ERR_CONSTRAINT);
    return write_oid_arcs(e,tag,(OidSource){.fixed=v});
}
static ASN1error_e read_oid_number(BerCursor *c,uint64_t limit,uint64_t *result){
    U32 span;
    ASN1error_e status=oid_span(c->p,c->left,&span);
    if(status<0)return status;
    uint64_t number=0;
    for(U32 i=0;i<span;++i){
        U32 digit=c->p[i]&127;
        if(number>(limit-digit)/128)return ASN1_ERR_OVERFLOW;
        number=128*number+digit;
    }
    c->p+=span;c->left-=span;*result=number;return ASN1_SUCCESS;
}
void PUBLIC(ASN1objectidentifier_free)(ASN1objectidentifier_t *v){
    if(!v)return;
    while(*v){
        ASN1objectidentifier_t node=*v;
        *v=node->next;release_mem(node);
    }
}
static int decode_oid_arcs(ASN1decoding_t d,U32 tag,ASN1objectidentifier_t *list,ASN1objectidentifier2_t *array){
    BerCursor c,after;
    if(!read_primitive(d,tag?tag:6,&c,&after))return 0;
    uint64_t value;
    ASN1error_e status=read_oid_number(&c,(uint64_t)UINT32_MAX+80,&value);
    if(status<0)return dec_fail(d,status);
    U32 first=value<40?0:(value<80?1:2),second=(U32)(value-first*40);
    ASN1objectidentifier2_t fixed={0};
    ASN1objectidentifier_t head=NULL,*tail=&head;
    U32 arc=first;
    int second_pending=1;
    for(;;){
        if(array){
            if(fixed.count==16){status=ASN1_ERR_LARGE;break;}
            fixed.value[fixed.count++]=arc;
        }else{
            ASN1objectidentifier_t node=aj_ASN1DecAlloc(d,sizeof(*node));
            if(!node){status=d->err;break;}
            node->value=arc;*tail=node;tail=&node->next;
        }
        if(second_pending){second_pending=0;arc=second;continue;}
        if(!c.left)break;
        status=read_oid_number(&c,UINT32_MAX,&value);
        if(status<0)break;
        arc=(U32)value;
    }
    if(status<0){
        if(!root_of(reader(d))->arena)aj_ASN1objectidentifier_free(&head);
        return dec_fail(d,status);
    }
    if(array)*array=fixed;
    else *list=head;
    accept_cursor(d,&after);return 1;
}
int PUBLIC(ASN1BERDecObjectIdentifier)(ASN1decoding_t d,U32 tag,ASN1objectidentifier_t *v){
    if(!v)return dec_fail(d,ASN1_ERR_BADARGS);
    return decode_oid_arcs(d,tag,v,NULL);
}
int PUBLIC(ASN1BERDecObjectIdentifier2)(ASN1decoding_t d,U32 tag,ASN1objectidentifier2_t *v){
    if(!v)return dec_fail(d,ASN1_ERR_BADARGS);
    return decode_oid_arcs(d,tag,NULL,v);
}
int PUBLIC(ASN1objectidentifier_cmp)(ASN1objectidentifier_t *left,ASN1objectidentifier_t *right){
    ASN1objectidentifier_t a=left?*left:NULL,b=right?*right:NULL;
    while(a && b){
        if(a->value!=b->value)return a->value<b->value?-1:1;
        a=a->next;b=b->next;
    }
    return (a!=NULL)-(b!=NULL);
}
int PUBLIC(ASN1objectidentifier2_cmp)(ASN1objectidentifier2_t *a,ASN1objectidentifier2_t *b){
    if(!a || !b)return (a!=NULL)-(b!=NULL);
    U32 count=a->count<b->count?a->count:b->count;
    for(U32 i=0;i<count && i<16;++i){
        if(a->value[i]!=b->value[i])return a->value[i]<b->value[i]?-1:1;
    }
    return (a->count>b->count)-(a->count<b->count);
}

typedef struct { Octet *data; U32 size,capacity; } EncodedOid;
static ASN1error_e append_oid_digit(EncodedOid *out,Octet digit){
    if(out->size==out->capacity){
        if(out->capacity==UINT16_MAX)return ASN1_ERR_LARGE;
        U32 capacity=out->capacity?2*out->capacity:32;
        if(capacity>UINT16_MAX)capacity=UINT16_MAX;
        Octet *data=out->data?HeapReAlloc(GetProcessHeap(),0,out->data,capacity):alloc_zero(capacity);
        if(!data)return ASN1_ERR_MEMORY;
        out->data=data;out->capacity=capacity;
    }
    out->data[out->size++]=digit;
    return ASN1_SUCCESS;
}
/* 在目前的子識別碼中用低位在前的 base-128 數字累加，完成後才轉成線上順序。 */
static ASN1error_e multiply_oid_tail(EncodedOid *out,U32 start,U32 multiplier,U32 carry){
    for(U32 i=start;i<out->size;++i){
        carry+=out->data[i]*multiplier;
        out->data[i]=(Octet)(carry&127);carry>>=7;
    }
    while(carry){
        ASN1error_e status=append_oid_digit(out,(Octet)(carry&127));
        if(status<0)return status;
        carry>>=7;
    }
    return ASN1_SUCCESS;
}
static void finish_oid_arc(EncodedOid *out,U32 start){
    U32 last=out->size-1;
    for(U32 left=start,right=last;left<right;++left,--right){
        Octet temp=out->data[left];out->data[left]=out->data[right];out->data[right]=temp;
    }
    for(U32 i=start;i<last;++i)out->data[i]|=128;
}
int PUBLIC(ASN1BERDotVal2Eoid)(ASN1encoding_t e,char *text,ASN1encodedOID_t *v){
    if(!writer(e) || !text || !v)return enc_fail(e,ASN1_ERR_BADARGS);
    const char *p=text;
    U32 first=0;
    if(*p<'0' || *p>'9')return enc_fail(e,ASN1_ERR_CONSTRAINT);
    do{
        first=first*10+(U32)(*p++-'0');
        if(first>2)return enc_fail(e,ASN1_ERR_CONSTRAINT);
    }while(*p>='0' && *p<='9');
    if(*p!='.')return enc_fail(e,ASN1_ERR_CONSTRAINT);
    EncodedOid out={0};
    ASN1error_e status=ASN1_SUCCESS;
    int second=1;
    do{
        ++p;
        if(*p<'0' || *p>'9'){status=ASN1_ERR_CONSTRAINT;break;}
        U32 start=out.size;
        status=append_oid_digit(&out,0);
        while(status>=0 && *p>='0' && *p<='9')
            status=multiply_oid_tail(&out,start,10,(U32)(*p++-'0'));
        if(status<0)break;
        if(second){
            if(first<2 && (out.size-start!=1 || out.data[start]>=40)){status=ASN1_ERR_CONSTRAINT;break;}
            status=multiply_oid_tail(&out,start,1,first*40);
            if(status<0)break;
            second=0;
        }
        finish_oid_arc(&out,start);
    }while(*p=='.');
    if(status>=0 && *p)status=ASN1_ERR_CONSTRAINT;
    if(status<0){release_mem(out.data);return enc_fail(e,status);}
    v->value=out.data;v->length=(ASN1uint16_t)out.size;
    return 1;
}

/* 一個 base-128 數字最多增加三個十進位數字。首次轉換扣除首弧偏移。 */
static U32 oid_decimal(const Octet *data,U32 size,U32 subtract,char *out){
    U32 len=1;out[0]=0;
    for(U32 i=0;i<size;++i){
        U32 carry=data[i]&127;
        for(U32 j=0;j<len;++j){
            carry+=128*(U32)out[j];out[j]=(char)(carry%10);carry/=10;
        }
        while(carry){out[len++]=(char)(carry%10);carry/=10;}
    }
    for(U32 i=0;subtract;++i){
        int value=(int)out[i]-(int)(subtract%10);subtract/=10;
        if(value<0){value+=10;++subtract;}
        out[i]=(char)value;
    }
    while(len>1 && !out[len-1])--len;
    for(U32 i=0;i<len/2;++i){char temp=out[i];out[i]=out[len-i-1];out[len-i-1]=temp;}
    for(U32 i=0;i<len;++i)out[i]+='0';
    return len;
}
int PUBLIC(ASN1BEREoid2DotVal)(ASN1decoding_t d,ASN1encodedOID_t *v,char **out){
    if(!reader(d) || !v || !out)return dec_fail(d,ASN1_ERR_BADARGS);
    ASN1error_e status=check_encoded_oid(v->value,v->length);
    if(status<0)return dec_fail(d,status);
    /* 一個位元組可各自代表三位數及分隔符號，首弧另需兩個字元。 */
    U32 capacity=(U32)v->length*4+3;
    char local[128],*text=capacity<=sizeof(local)?local:alloc_zero(capacity);
    if(!text)return dec_fail(d,ASN1_ERR_MEMORY);
    U32 used=0,pos=0;
    while(pos<v->length){
        U32 span;
        status=oid_span(v->value+pos,v->length-pos,&span);
        if(status<0)break;
        U32 subtract=0;
        if(!pos){
            U32 first=span>1 || v->value[0]>=80?2:(v->value[0]>=40?1:0);
            text[used++]=(char)('0'+first);subtract=first*40;
        }
        text[used++]='.';
        used+=oid_decimal(v->value+pos,span,subtract,text+used);
        pos+=span;
    }
    char *result=NULL;
    if(status>=0){
        result=aj_ASN1DecAlloc(d,used+1);
        if(!result)status=d->err;
        else{bytes_copy(result,text,used);result[used]=0;}
    }
    if(text!=local)release_mem(text);
    if(status<0)return dec_fail(d,status);
    *out=result;return 1;
}
