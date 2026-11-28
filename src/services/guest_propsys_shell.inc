/* STRRET 的聯集依指標對齊。LPWSTR 與 BSTR 交給各自的配置服務。 */
typedef struct {
    unsigned kind;
    union { WChar *wide; unsigned offset; char ansi[260]; } value;
} ShellString;
_Static_assert(__builtin_offsetof(ShellString,value)==sizeof(void*),"STRRET ABI");

HOST int CALL StrRetToStrW(ShellString *source,const void *item,WChar **out);
HOST int CALL StrRetToBSTR(ShellString *source,const void *item,WChar **out);
HOST int CALL PropVariantToStringAlloc(const Value *value,WChar **out);
HOST int CALL PropVariantToFileTime(const Value *value,unsigned flags,void *out);
HOST int CALL PropVariantChangeType(Value *out,const Value *source,unsigned flags,unsigned short tag);
HOST int CALL VariantTimeToDosDateTime(double date,unsigned short *day,unsigned short *time);

static int from_shell_string(ShellString *source,const void *item,Value *out,int automation){
    if(!out)return E_INVALIDARG;
    *out=(Value){0};
    WChar *text=0;
    int status=automation?StrRetToBSTR(source,item,&text):StrRetToStrW(source,item,&text);
    if(status>=0){
        out->type=automation?8:31;
        out->value.pointer=text;
    }
    return status;
}
ENTRY int CALL InitPropVariantFromStrRet(ShellString *source,const void *item,Value *out){
    return from_shell_string(source,item,out,0);
}
ENTRY int CALL InitVariantFromStrRet(ShellString *source,const void *item,Value *out){
    return from_shell_string(source,item,out,1);
}
ENTRY int CALL VariantToStringAlloc(const Value *v,WChar **out){
    if(!v || !out || !(v->type&0x4000))return PropVariantToStringAlloc(v,out);
    *out=0;
    Value copy={0};
    int status=VariantCopyInd(&copy,v);
    if(status>=0)status=PropVariantToStringAlloc(&copy,out);
    VariantClear(&copy);
    return status;
}
static int to_shell_string(const Value *source,ShellString *out,int automation){
    if(!out)return E_INVALIDARG;
    out->kind=0;
    out->value.wide=0;
    return automation?VariantToStringAlloc(source,&out->value.wide):PropVariantToStringAlloc(source,&out->value.wide);
}
ENTRY int CALL VariantToStrRet(const Value *source,ShellString *out){
    return to_shell_string(source,out,1);
}
ENTRY int CALL PropVariantToStrRet(const Value *source,ShellString *out){
    return to_shell_string(source,out,0);
}

static int automation_date(const Value *input,Value *out){
    if(!input)return E_INVALIDARG;
    if(input->type==7){
        out->type=7;
        out->value.r8=input->value.r8;
        return 0;
    }
    if(!(input->type&0x4000))return PropVariantChangeType(out,input,0,7);
    Value copy={0};
    int status=VariantCopyInd(&copy,input);
    if(status>=0)status=PropVariantChangeType(out,&copy,0,7);
    VariantClear(&copy);
    return status;
}
ENTRY int CALL VariantToDosDateTime(const Value *source,unsigned short *day,unsigned short *time){
    if(!day || !time)return E_INVALIDARG;
    *day=0;
    *time=0;
    Value date={0};
    int status=automation_date(source,&date);
    if(status<0)return status;
    return VariantTimeToDosDateTime(date.value.r8,day,time)?0:E_INVALIDARG;
}
ENTRY int CALL VariantToFileTime(const Value *source,unsigned flags,unsigned *out){
    if(!out)return E_INVALIDARG;
    out[0]=out[1]=0;
    if(flags>1)return E_INVALIDARG;
    Value date={0};
    int status=automation_date(source,&date);
    return status<0?status:PropVariantToFileTime(&date,flags,out);
}
