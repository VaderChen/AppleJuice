/* PROPVARIANT 向量以元素數及指標表示。SAFEARRAY 的資料則按實體順序連續排列，
   公開的單一元素索引由零起算，與各維的下界無關。 */
HOST int CALL PropVariantGetStringElem(const Value *value,unsigned index,WChar **text);
HOST int CALL PropVariantCopy(Value *out,const Value *source);
HOST void CALL CoTaskMemFree(void *block);

typedef struct {
    const unsigned char *data;
    unsigned count;
} ElementSpan;

static int array_elements(const ArrayDescriptor *array,unsigned *out){
    if(!array || !array->dimensions)return E_INVALIDARG;
    unsigned total=1;
    for(unsigned i=0;i<array->dimensions;++i){
        unsigned count=array->bounds[i].count;
        if(count && total>(~0u)/count)return E_INVALIDARG;
        total*=count;
    }
    *out=total;
    return 0;
}

static unsigned element_count(const Value *v,int property){
    if(!v)return 0;
    unsigned flags=v->type&0xf000;
    if(flags==0x2000 || flags==0x6000){
        const ArrayDescriptor *array=v->value.pointer;
        if(flags==0x6000 && array)array=*(ArrayDescriptor *const*)v->value.pointer;
        unsigned count=0;
        array_elements(array,&count);
        return count;
    }
    if(property && flags==0x1000)return v->value.bytes.count;
    return !property || v->type!=0;
}
ENTRY unsigned CALL PropVariantGetElementCount(const Value *v){return element_count(v,1);}
ENTRY unsigned CALL VariantGetElementCount(const Value *v){return element_count(v,0);}

static int element_span(const Value *v,unsigned tag,unsigned width,int property,int allow_scalar,ElementSpan *span){
    if(!v || (v->type&0xfffu)!=tag)return E_INVALIDARG;
    switch(v->type&0xf000){
    case 0:
        if(!allow_scalar)return E_INVALIDARG;
        span->data=(const unsigned char*)&v->value;
        span->count=1;
        break;
    case 0x1000:
        if(!property)return E_INVALIDARG;
        span->data=v->value.bytes.data;
        span->count=v->value.bytes.count;
        break;
    case 0x2000:{
        const ArrayDescriptor *array=v->value.pointer;
        if(!array || array->element_size!=width || array_elements(array,&span->count)<0)return E_INVALIDARG;
        span->data=array->data;
        break;
    }
    default:return E_INVALIDARG;
    }
    if(span->count && (!span->data || (~(Size)0)/width<span->count))return E_INVALIDARG;
    return 0;
}

static unsigned element_width(unsigned tag){
    switch(tag){
    case 16: case 17:return 1;
    case 2: case 11: case 18:return 2;
    case 3: case 4: case 10: case 19: case 22: case 23:return 4;
    case 5: case 6: case 7: case 20: case 21: case 64:return 8;
    case 8: case 30: case 31:return sizeof(void*);
    case 12:return sizeof(Value);
    default:return 0;
    }
}

/* 先選出來源型別的資料，再依輸出 ABI 複製。BOOL 的來源只有兩個位元組。 */
static void copy_element_bytes(unsigned char *out,const unsigned char *in,Size length){
    if((Size)out>(Size)in && (Size)out-(Size)in<length){
        while(length){--length;out[length]=in[length];}
    }else{
        for(Size i=0;i<length;++i)out[i]=in[i];
    }
}

static unsigned string_tag(const Value *v,int property){
    if(property && v && (v->type==31 || v->type==0x101f))return 31;
    return 8;
}
static int copy_text_element(unsigned tag,const unsigned char *item,WChar **out){
    Value scalar={0};
    scalar.type=(unsigned short)tag;
    __builtin_memcpy(&scalar.value.pointer,item,sizeof(void*));
    return PropVariantGetStringElem(&scalar,0,out);
}

static int read_element(const Value *v,unsigned index,void *out,unsigned tag,int property){
    if(!out)return E_INVALIDARG;
    ElementSpan span;
    unsigned width=element_width(tag);
    int text=tag==8 || tag==31;
    int status=element_span(v,tag,width,property,1,&span);
    if(status<0 || index>=span.count){
        unsigned output_width=tag==11?sizeof(int):width;
        for(unsigned i=0;i<output_width;++i)((unsigned char*)out)[i]=0;
        return E_INVALIDARG;
    }
    const unsigned char *item=span.data+(Size)index*width;
    if(text)return copy_text_element(tag,item,out);
    if(tag==11){
        short boolean;
        __builtin_memcpy(&boolean,item,sizeof(boolean));
        *(int*)out=boolean!=0;
    }else copy_element_bytes(out,item,width);
    return 0;
}

#define PROP_GET(Name,Tag) \
    ENTRY int CALL PropVariantGet##Name##Elem(const Value *v,unsigned i,void *out){return read_element(v,i,out,Tag,1);}
#define VAR_GET(Name,Tag) \
    ENTRY int CALL VariantGet##Name##Elem(const Value *v,unsigned i,void *out){return read_element(v,i,out,Tag,0);}
#define GET_PAIR(Name,Tag) PROP_GET(Name,Tag) VAR_GET(Name,Tag)
GET_PAIR(Int16,2)
GET_PAIR(UInt16,18)
GET_PAIR(Int32,3)
GET_PAIR(UInt32,19)
GET_PAIR(Int64,20)
GET_PAIR(UInt64,21)
GET_PAIR(Double,5)
GET_PAIR(Boolean,11)
PROP_GET(FileTime,64)
VAR_GET(String,8)
#undef GET_PAIR
#undef VAR_GET
#undef PROP_GET

ENTRY int CALL ReadPropVariantGetStringElem(const Value *v,unsigned i,WChar **out){
    return read_element(v,i,out,string_tag(v,1),1);
}

static int init_element(const Value *v,unsigned index,Value *out,int property){
    if(!out || out==v)return E_INVALIDARG;
    *out=(Value){0};
    if(!v)return E_INVALIDARG;
    unsigned tag=v->type&0xfff;
    unsigned width=element_width(tag);
    if(!width || (!property && (tag==30 || tag==31 || tag==64)))return E_INVALIDARG;
    ElementSpan span;
    if(element_span(v,tag,width,property,1,&span)<0 || index>=span.count)return E_INVALIDARG;
    const unsigned char *item=span.data+(Size)index*width;
    if(tag==12){
        if(v->type==12)return E_INVALIDARG;
        return property?PropVariantCopy(out,(const Value*)item):VariantCopyInd(out,(const Value*)item);
    }
    if(tag==8 || tag==30 || tag==31){
        Value scalar={0};
        scalar.type=(unsigned short)tag;
        __builtin_memcpy(&scalar.value.pointer,item,sizeof(void*));
        return property?PropVariantCopy(out,&scalar):VariantCopyInd(out,&scalar);
    }
    copy_element_bytes((unsigned char*)&out->value,item,width);
    out->type=(unsigned short)tag;
    return 0;
}
ENTRY int CALL InitPropVariantFromPropVariantVectorElem(const Value *v,unsigned i,Value *out){
    return init_element(v,i,out,1);
}
ENTRY int CALL InitVariantFromVariantArrayElem(const Value *v,unsigned i,Value *out){
    return init_element(v,i,out,0);
}

static int extract_sequence(const Value *v,void *out,unsigned capacity,void **allocated,unsigned *written,
                            unsigned tag,int property){
    if(allocated)*allocated=0;
    if(!written)return E_INVALIDARG;
    *written=0;
    unsigned width=element_width(tag);
    unsigned out_width=tag==11?sizeof(int):width;
    ElementSpan span;
    if(element_span(v,tag,width,property,0,&span)<0)return E_INVALIDARG;
    if(!allocated && span.count>capacity)return (int)0x80028016u;
    if(!span.count)return 0;
    if(span.count>(~(Size)0)/out_width)return E_OUTOFMEMORY;
    Size bytes=(Size)span.count*out_width;
    if(allocated){
        out=CoTaskMemAlloc(bytes);
        if(!out)return E_OUTOFMEMORY;
    }else if(!out)return E_INVALIDARG;
    if(tag==11){
        int *booleans=out;
        for(unsigned i=0;i<span.count;++i){
            short item;
            __builtin_memcpy(&item,span.data+(Size)i*width,sizeof(item));
            booleans[i]=item!=0;
        }
    }else if(tag==8 || tag==31){
        WChar **strings=out;
        for(unsigned i=0;i<span.count;++i){
            int status=copy_text_element(tag,span.data+(Size)i*width,&strings[i]);
            if(status<0){
                while(i){--i;CoTaskMemFree(strings[i]);strings[i]=0;}
                if(allocated)CoTaskMemFree(out);
                return status;
            }
        }
    }else copy_element_bytes(out,span.data,bytes);
    if(allocated)*allocated=out;
    *written=span.count;
    return 0;
}

#define EXTRACT(Prefix,Name,Tag,Property) \
    ENTRY int CALL Prefix##To##Name(const Value *v,void *out,unsigned capacity,unsigned *written){ \
        return extract_sequence(v,out,capacity,0,written,Tag,Property); \
    } \
    ENTRY int CALL Prefix##To##Name##Alloc(const Value *v,void **out,unsigned *written){ \
        if(!out){if(written)*written=0;return E_INVALIDARG;} \
        return extract_sequence(v,0,0,out,written,Tag,Property); \
    }
#define EXTRACT_PAIR(Name,Tag) EXTRACT(PropVariant,Name##Vector,Tag,1) EXTRACT(Variant,Name##Array,Tag,0)
EXTRACT_PAIR(Int16,2)
EXTRACT_PAIR(UInt16,18)
EXTRACT_PAIR(Int32,3)
EXTRACT_PAIR(UInt32,19)
EXTRACT_PAIR(Int64,20)
EXTRACT_PAIR(UInt64,21)
EXTRACT_PAIR(Double,5)
EXTRACT_PAIR(Boolean,11)
EXTRACT(PropVariant,FileTimeVector,64,1)
EXTRACT(PropVariant,StringVector,string_tag(v,1),1)
EXTRACT(Variant,StringArray,8,0)
#undef EXTRACT_PAIR
#undef EXTRACT
