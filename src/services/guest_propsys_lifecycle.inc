HOST void *CALL CoTaskMemRealloc(void *block,Size bytes);
HOST int CALL FreePropVariantArray(unsigned count,Value *values);
HOST int CALL GetStringTypeW(unsigned kind,const WChar *source,int length,unsigned short *classes);

ENTRY void CALL ClearPropVariantArray(Value *values,unsigned count){
    if(count && values)(void)FreePropVariantArray(count,values);
}
ENTRY void CALL ClearVariantArray(Value *values,unsigned count){
    if(values)for(unsigned i=0;i<count;++i)(void)VariantClear(&values[i]);
}

static int value_space(const WChar *character){
    WChar ch=*character;
    if(ch<128)return ch==' ' || (ch>=9 && ch<=13);
    unsigned short classes=0;
    return GetStringTypeW(1,character,1,&classes) && (classes&8);
}

/* 保留欄位內的空白，只修剪兩端。空欄位與最後一個分隔符皆不建立元素。 */
static const WChar *next_string_field(const WChar **cursor,Size *length){
    const WChar *start=*cursor;
    while(*start){
        const WChar *end=start;
        while(*end && *end!=';')++end;
        *cursor=*end?end+1:end;
        while(start<end && value_space(start))++start;
        while(end>start && value_space(end-1))--end;
        if(start<end){
            *length=(Size)(end-start);
            return start;
        }
        start=*cursor;
    }
    return 0;
}

ENTRY int CALL InitPropVariantFromStringAsVector(const WChar *source,Value *out){
    if(!out)return E_INVALIDARG;
    *out=(Value){0};
    if(!source)return 0;
    const WChar *cursor=source;
    Size length;
    WChar **items=0;
    unsigned count=0,capacity=0;
    const WChar *field;
    while((field=next_string_field(&cursor,&length))!=0){
        if(count==capacity){
            Size limit=(~(Size)0)/sizeof(*items);
            if(limit>~0u)limit=~0u;
            if(count>=limit)goto no_memory;
            unsigned next=capacity==0?4:capacity<=limit/2?capacity*2:(unsigned)limit;
            WChar **grown=CoTaskMemRealloc(items,(Size)next*sizeof(*items));
            if(!grown)goto no_memory;
            items=grown;
            capacity=next;
        }
        if(length>=(~(Size)0)/sizeof(WChar))goto no_memory;
        WChar *item=CoTaskMemAlloc((length+1)*sizeof(WChar));
        if(!item)goto no_memory;
        for(Size i=0;i<length;++i)item[i]=field[i];
        item[length]=0;
        items[count++]=item;
    }
    if(!count)return 0;
    out->type=0x101f; /* VT_VECTOR | VT_LPWSTR */
    out->value.bytes.count=count;
    out->value.bytes.data=(const unsigned char*)items;
    return 0;
no_memory:
    while(count)CoTaskMemFree(items[--count]);
    CoTaskMemFree(items);
    return E_OUTOFMEMORY;
}

ENTRY int CALL InitPropVariantVectorFromPropVariant(const Value *source,Value *out){
    if(!out || source==out)return E_INVALIDARG;
    *out=(Value){0};
    if(!source)return E_INVALIDARG;
    switch(source->type){
    case 8: case 31:
        return InitPropVariantFromStringAsVector(source->value.pointer,out);
    case 11:{
        int boolean=source->value.i2!=0;
        return init_sequence(&boolean,1,out,11,2,0);
    }
    case 2: case 3: case 5: case 7: case 18: case 19: case 20: case 21: case 64:
        return init_sequence(&source->value,1,out,source->type,element_width(source->type),0);
    default:
        return E_INVALIDARG;
    }
}
