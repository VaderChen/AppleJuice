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

/* 項目的屬性處理常式：等同以 GPS_HANDLERPROPERTIESONLY（唯讀）或 GPS_READWRITE 呼叫 IShellItem2::GetPropertyStore，
 * 只取屬性處理常式提供的屬性；不支援 IShellItem2 的項目傳回 QueryInterface 的錯誤。 */
typedef struct { unsigned data1; unsigned short data2,data3; unsigned char data4[8]; } ShellIid;
typedef struct ShellItem2 ShellItem2;
typedef struct {
    int (CALL *query)(ShellItem2 *,const ShellIid *,void **);
    unsigned (CALL *add_ref)(ShellItem2 *);
    unsigned (CALL *release)(ShellItem2 *);
    void (CALL *shell_item[5])(void);
    int (CALL *get_property_store)(ShellItem2 *,unsigned,const ShellIid *,void **);
    int (CALL *get_property_store_with_create_object)(ShellItem2 *,unsigned,void *,const ShellIid *,void **);
} ShellItem2Methods;
struct ShellItem2 { const ShellItem2Methods *methods; };
typedef struct Unknown Unknown;
typedef struct { int (CALL *query)(Unknown *,const ShellIid *,void **); } UnknownMethods;
struct Unknown { const UnknownMethods *methods; };
static const ShellIid iid_shell_item2={0x7e9fb0d3,0x919f,0x4307,{0xab,0x2e,0x9b,0x18,0x60,0x31,0x0c,0x93}};

static int item_property_handler(Unknown *item,int read_write,void *create_object,int with_create_object,
                                 const ShellIid *riid,void **out){
    if(!out)return E_POINTER;
    *out=0;
    if(!item || !riid)return E_INVALIDARG;
    ShellItem2 *shell=0;
    int status=item->methods->query(item,&iid_shell_item2,(void **)&shell);
    if(status<0)return status;
    if(!shell)return E_POINTER;
    unsigned flags=read_write?0x2u:0x1u; /* GPS_READWRITE／GPS_HANDLERPROPERTIESONLY */
    status=with_create_object?shell->methods->get_property_store_with_create_object(shell,flags,create_object,riid,out)
                             :shell->methods->get_property_store(shell,flags,riid,out);
    shell->methods->release(shell);
    if(status<0)*out=0;
    return status;
}

ENTRY int CALL PSGetItemPropertyHandler(Unknown *item,int read_write,const ShellIid *riid,void **out){
    return item_property_handler(item,read_write,0,0,riid,out);
}

ENTRY int CALL PSGetItemPropertyHandlerWithCreateObject(Unknown *item,int read_write,void *create_object,
                                                        const ShellIid *riid,void **out){
    return item_property_handler(item,read_write,create_object,1,riid,out);
}
