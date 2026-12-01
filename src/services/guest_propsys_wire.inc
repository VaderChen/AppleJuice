#include "property_value_width.h"
typedef struct { unsigned type; unsigned char payload[16]; } WireScalar;
HOST WireScalar *CALL StgConvertVariantToProperty(const Value *,unsigned short,WireScalar *,unsigned *,
                                                   unsigned,unsigned char,unsigned *);
HOST unsigned char CALL StgConvertPropertyToVariant(const WireScalar *,unsigned short,Value *,void *);

/* 定寬純量不需配置或回呼，直接在常駐程式內拷貝。DECIMAL 的保留欄與客體 vt 共址。 */
ENTRY WireScalar *CALL ReadStgConvertVariantToProperty(const Value *value,unsigned short page,
        WireScalar *output,unsigned *size,unsigned id,unsigned char reserved,unsigned *indirect)
{
    if(!value || !size || reserved)
        return StgConvertVariantToProperty(value,page,output,size,id,reserved,indirect);
    const unsigned type=value->type;
    const int width=type==14?16:property_value_width(type);
    if(width<0)return StgConvertVariantToProperty(value,page,output,size,id,reserved,indirect);
    const unsigned needed=4+(((unsigned)width+3)&~3u);
    const unsigned capacity=output?*size:0;
    *size=needed;
    if(!output || capacity<needed)return 0;
    WireScalar scalar={type,{0}};
    const unsigned char *src=type==14?(const unsigned char *)value:(const unsigned char *)&value->value;
    for(int i=type==14?2:0;i<width;++i)scalar.payload[i]=src[i];
    output->type=type;
    if(needed==8)__builtin_memcpy(output->payload,scalar.payload,4);
    else if(needed==12)__builtin_memcpy(output->payload,scalar.payload,8);
    else if(needed==20)__builtin_memcpy(output->payload,scalar.payload,16);
    return output;
}
ENTRY unsigned char CALL ReadStgConvertPropertyToVariant(const WireScalar *input,unsigned short page,
                                                         Value *value,void *allocator)
{
    if(!input || !value)return StgConvertPropertyToVariant(input,page,value,allocator);
    const unsigned type=input->type;
    const int width=type==14?16:property_value_width(type);
    if(width<0)return StgConvertPropertyToVariant(input,page,value,allocator);
    Value scalar={0};
    unsigned char *dst=type==14?(unsigned char *)&scalar:(unsigned char *)&scalar.value;
    for(int i=type==14?2:0;i<width;++i)dst[i]=input->payload[i];
    scalar.type=(unsigned short)type;
    *value=scalar;
    return 0;
}
