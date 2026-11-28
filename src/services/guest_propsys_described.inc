/* 屬性鍵由呼叫者提供的 IPropertyDescription 決定，包含未登錄到系統的自訂鍵。 */
typedef struct { unsigned format[4], id; } PropertyKey;
typedef struct PropertyStore PropertyStore;
typedef struct PropertyDescription PropertyDescription;
typedef struct {
    void (CALL *before_get_value[5])(void);
    int (CALL *get_value)(PropertyStore *,const PropertyKey *,Value *);
    int (CALL *set_value)(PropertyStore *,const PropertyKey *,const Value *);
} PropertyStoreMethods;
typedef struct {
    void (CALL *unknown[3])(void);
    int (CALL *get_key)(PropertyDescription *,PropertyKey *);
    void (CALL *before_format[18])(void);
    int (CALL *format)(PropertyDescription *,const Value *,unsigned,WChar **);
} PropertyDescriptionMethods;
struct PropertyStore { const PropertyStoreMethods *methods; };
struct PropertyDescription { const PropertyDescriptionMethods *methods; };
_Static_assert(sizeof(PropertyKey)==20,"PROPERTYKEY ABI");
HOST int CALL PropVariantClear(Value *value);

ENTRY int CALL PSGetPropertyValue(PropertyStore *store,PropertyDescription *description,Value *out){
    if(!out)return E_POINTER;
    *out=(Value){0};
    if(!store || !description)return E_POINTER;
    PropertyKey key;
    int status=description->methods->get_key(description,&key);
    if(status<0)return status;
    status=store->methods->get_value(store,&key,out);
    if(status<0 && out->type)PropVariantClear(out);
    return status;
}

ENTRY int CALL PSSetPropertyValue(PropertyStore *store,PropertyDescription *description,const Value *value){
    if(!store || !description || !value)return E_POINTER;
    PropertyKey key;
    int status=description->methods->get_key(description,&key);
    if(status<0)return status;
    return store->methods->set_value(store,&key,value);
}

ENTRY int CALL PSFormatPropertyValue(PropertyStore *store,PropertyDescription *description,
                                     unsigned flags,WChar **out){
    if(!out)return E_POINTER;
    *out=0;
    Value value;
    int status=PSGetPropertyValue(store,description,&value);
    if(status<0)return status;
    status=description->methods->format(description,&value,flags,out);
    PropVariantClear(&value);
    return status;
}
