/* 數值已是目標型別時由客體直接讀取。其他型別交回屬性系統，沿用字串、範圍與捨入規則。 */
#define ENTRY __declspec(dllexport)
#define HOST __declspec(dllimport)
#define CALL __stdcall
typedef unsigned short WChar;
typedef __SIZE_TYPE__ Size;
typedef struct {
    unsigned short type, reserved[3];
    union {
        short i2; unsigned short ui2;
        int i4; unsigned int ui4;
        long long i8; unsigned long long ui8;
        double r8;
        void *pointer;
        struct { unsigned low, high; } file_time;
        struct { unsigned count; const unsigned char *data; } bytes;
        struct { void *object, *record_info; } record;
    } value;
} Value;
_Static_assert(sizeof(Value)==(sizeof(void*)==4?16:24),"VARIANT ABI");
#define E_POINTER ((int)0x80004003u)
#define E_INVALIDARG ((int)0x80070057u)
#define E_OUTOFMEMORY ((int)0x8007000eu)

HOST int CALL VariantCopyInd(Value *output,const Value *source);
HOST int CALL VariantClear(Value *value);
HOST int CALL LoadStringW(void *module,unsigned id,WChar *buffer,int capacity);
HOST WChar *CALL SysAllocStringLen(const WChar *text,unsigned length);
HOST void *CALL CoTaskMemAlloc(Size bytes);

/* WithDefault 原樣回傳呼叫者的預設值，包含 64 位整數、負零與非正規化的 BOOL。
   公開 BOOL 是四位元組，VARIANT_BOOL 則只占兩位元組。 */
#define SCALAR(Name, Type, Tag, Extract) \
    HOST int CALL PropVariantTo##Name(const Value *,Type *); \
    ENTRY int CALL ReadPropVariantTo##Name(const Value *v,Type *out){ \
        if(!out)return E_INVALIDARG; \
        if(!v){*out=0;return E_INVALIDARG;} \
        if(v->type==Tag){*out=(Extract);return 0;} \
        if(!v->type){*out=0;return 0;} \
        return PropVariantTo##Name(v,out); \
    } \
    ENTRY int CALL VariantTo##Name(const Value *v,Type *out){ \
        if(!v || !out || !(v->type&0x4000))return ReadPropVariantTo##Name(v,out); \
        Value copy={0}; \
        int status=VariantCopyInd(&copy,v); \
        if(status>=0)status=ReadPropVariantTo##Name(&copy,out);else *out=0; \
        VariantClear(&copy); \
        return status; \
    } \
    ENTRY Type CALL VariantTo##Name##WithDefault(const Value *v,Type fallback){ \
        Type value;return v && v->type && VariantTo##Name(v,&value)>=0?value:fallback; \
    } \
    ENTRY Type CALL PropVariantTo##Name##WithDefault(const Value *v,Type fallback){ \
        Type value;return v && v->type && ReadPropVariantTo##Name(v,&value)>=0?value:fallback; \
    }
SCALAR(Int16,short,2,v->value.i2)
SCALAR(UInt16,unsigned short,18,v->value.ui2)
SCALAR(Int32,int,3,v->value.i4)
SCALAR(UInt32,unsigned int,19,v->value.ui4)
SCALAR(Int64,long long,20,v->value.i8)
SCALAR(UInt64,unsigned long long,21,v->value.ui8)
SCALAR(Double,double,5,v->value.r8)
SCALAR(Boolean,int,11,v->value.i2!=0)
#undef SCALAR

typedef struct {
    unsigned short dimensions, features;
    unsigned element_size, locks;
    unsigned char *data;
    struct { unsigned count; int lower_bound; } bounds[];
} ArrayDescriptor;
_Static_assert(__builtin_offsetof(ArrayDescriptor,data)==(sizeof(void*)==4?12:16),"SAFEARRAY ABI");

#include "guest_propsys_elements.inc"

static int read_buffer(const Value *value,unsigned char *out,unsigned length,int allow_vector){
    if(!value)return E_INVALIDARG;
    const unsigned char *data;
    unsigned count;
    if(value->type==0x2011){ /* VT_ARRAY | VT_UI1 */
        const ArrayDescriptor *array=value->value.pointer;
        if(!array || array->dimensions!=1 || array->element_size!=1)return E_INVALIDARG;
        data=array->data;
        count=array->bounds[0].count;
    }else if(allow_vector && value->type==0x1011){ /* VT_VECTOR | VT_UI1 */
        data=value->value.bytes.data;
        count=value->value.bytes.count;
    }else return E_INVALIDARG;
    if(length>count)return (int)0x80004005u;
    if(length && (!out || !data))return E_INVALIDARG;
    /* 目的範圍可能位於來源內。長度檢查通過後才寫入。 */
    copy_element_bytes(out,data,length);
    return 0;
}
ENTRY int CALL VariantToBuffer(const Value *value,void *out,unsigned length){
    return read_buffer(value,out,length,0);
}
ENTRY int CALL ReadPropVariantToBuffer(const Value *value,void *out,unsigned length){
    return read_buffer(value,out,length,1);
}

HOST ArrayDescriptor *CALL SafeArrayCreateVector(unsigned short type,int lower_bound,unsigned count);
HOST int CALL PropVariantToVariant(const Value *source,Value *out);

/* 向量持有 CoTaskMem 配置。SAFEARRAY 持有自己的儲存區，可直接交給 VariantClear。 */
static int init_sequence(const void *source,unsigned count,Value *out,
                         unsigned short type,unsigned width,int array){
    if(!out)return E_INVALIDARG;
    *out=(Value){0};
    if(array && count && !source)return E_INVALIDARG;
    unsigned input_width=type==11?sizeof(int):width;
    if((Size)count>(~(Size)0)/input_width)return E_OUTOFMEMORY;
    unsigned char *data;
    ArrayDescriptor *descriptor=0;
    Size bytes=(Size)count*width;
    if(array){
        descriptor=SafeArrayCreateVector(type,0,count);
        if(!descriptor)return E_OUTOFMEMORY;
        data=descriptor->data;
    }else{
        data=bytes?CoTaskMemAlloc(bytes):0;
        if(bytes && !data)return E_OUTOFMEMORY;
    }
    if(type==11 && source){
        const int *input=source;
        short *boolean=(short*)data;
        for(unsigned i=0;i<count;++i)boolean[i]=input[i]?-1:0;
    }else{
        const unsigned char *input=source;
        if(input)for(Size i=0;i<bytes;++i)data[i]=input[i];
        else for(Size i=0;i<bytes;++i)data[i]=0;
    }
    if(array)out->value.pointer=descriptor;
    else{
        out->value.bytes.count=count;
        out->value.bytes.data=data;
    }
    out->type=(unsigned short)((array?0x2000:0x1000)|type);
    return 0;
}

#define SEQUENCE(Name,Tag,Width) \
    ENTRY int CALL InitPropVariantFrom##Name##Vector(const void *src,unsigned count,Value *out){ \
        return init_sequence(src,count,out,Tag,Width,0); \
    } \
    ENTRY int CALL InitVariantFrom##Name##Array(const void *src,unsigned count,Value *out){ \
        return init_sequence(src,count,out,Tag,Width,1); \
    }
SEQUENCE(Int16,2,2)
SEQUENCE(UInt16,18,2)
SEQUENCE(Int32,3,4)
SEQUENCE(UInt32,19,4)
SEQUENCE(Int64,20,8)
SEQUENCE(UInt64,21,8)
SEQUENCE(Double,5,8)
SEQUENCE(Boolean,11,2)
#undef SEQUENCE

/* DATE 與 BSTR 的規則由共用的屬性系統處理。來源向量只在這次轉換內借用。 */
static int converted_array(const void *source,unsigned count,Value *out,unsigned short element_type){
    if(!out)return E_INVALIDARG;
    *out=(Value){0};
    if(count && !source)return E_INVALIDARG;
    Value input={0};
    input.type=(unsigned short)(0x1000|element_type);
    input.value.bytes.count=count;
    input.value.bytes.data=source;
    return PropVariantToVariant(&input,out);
}
ENTRY int CALL InitVariantFromStringArray(const WChar *const *input,unsigned count,Value *out){
    return converted_array(input,count,out,31);
}
ENTRY int CALL InitVariantFromFileTimeArray(const void *input,unsigned count,Value *out){
    return converted_array(input,count,out,64);
}
ENTRY int CALL InitPropVariantFromFileTimeVector(const void *input,unsigned count,Value *out){
    return init_sequence(input,count,out,64,8,0);
}
ENTRY int CALL InitPropVariantFromFileTime(const unsigned *input,Value *out){
    if(!out)return E_INVALIDARG;
    if(!input){*out=(Value){0};return E_INVALIDARG;}
    unsigned low=input[0],high=input[1];
    *out=(Value){0};
    out->value.file_time.low=low;
    out->value.file_time.high=high;
    out->type=64;
    return 0;
}

#include "guest_propsys_lifecycle.inc"
#include "guest_propsys_wire.inc"
#include "guest_propsys_shell.inc"
#include "guest_propsys_described.inc"

static int resource_string(void *module,unsigned id,Value *out,int automation){
    if(!out)return E_INVALIDARG;
    *out=(Value){0};
    /* LoadStringW 的零容量形式取得資源範圍，無須將完整資源複製到堆疊。 */
    WChar *resource=0;
    int count=LoadStringW(module,id,(WChar *)&resource,0);
    unsigned length=0;
    while(length<(unsigned)count && length<1024 && resource[length])++length;
    WChar *text;
    if(automation)text=SysAllocStringLen(resource,length);
    else{
        text=CoTaskMemAlloc((length+1)*sizeof(WChar));
        if(text){
            for(unsigned i=0;i<length;++i)text[i]=resource[i];
            text[length]=0;
        }
    }
    if(!text)return E_OUTOFMEMORY;
    out->value.pointer=text;
    out->type=automation?8:31;
    return 0;
}
ENTRY int CALL InitVariantFromResource(void *module,unsigned id,Value *out){
    return resource_string(module,id,out,1);
}
ENTRY int CALL InitPropVariantFromResource(void *module,unsigned id,Value *out){
    return resource_string(module,id,out,0);
}
