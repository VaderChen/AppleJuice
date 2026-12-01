/* 依第一次出現的順序解析關鍵字；大括號內的雙右括號代表一個字元。 */
typedef struct ConnectionField {WCHAR *name,*value;struct ConnectionField *next;} ConnectionField;
typedef struct {ConnectionField *first,*last;} ConnectionFields;
static WCHAR *copy_range(const WCHAR *start,SIZE_T n){
    if(n>=SIZE_MAX/sizeof(WCHAR))return NULL;
    WCHAR *s=allocate((n+1)*sizeof(WCHAR));
    if(s)for(SIZE_T i=0;i<n;++i)s[i]=start[i];
    return s;
}
static void release_secret(WCHAR *s){
    if(s){SecureZeroMemory(s,wide_length(s)*sizeof(WCHAR));release(s);}
}
static void clear_fields(ConnectionFields *f){
    while(f->first){ConnectionField *v=f->first;f->first=v->next;release(v->name);release_secret(v->value);release(v);}
    f->last=NULL;
}
static ConnectionField *field(const ConnectionFields *f,const WCHAR *name){
    for(ConnectionField *v=f->first;v;v=v->next)if(equal_name(v->name,name))return v;
    return NULL;
}
static BOOL append_field(ConnectionFields *f,const WCHAR *name,const WCHAR *value){
    if(field(f,name))return TRUE;
    ConnectionField *v=allocate(sizeof(*v));
    if(!v)return FALSE;
    v->name=duplicate(name);v->value=duplicate(value);
    if(!v->name || !v->value){release(v->name);release_secret(v->value);release(v);return FALSE;}
    if(f->last)f->last->next=v;else f->first=v;
    f->last=v;return TRUE;
}
static BOOL space(WCHAR ch){return ch==' ' || ch=='\t' || ch=='\r' || ch=='\n';}
static const DmError bad_driver_keyword={L"IM012",L"IM012",L"[AppleJuice][ODBC Driver Manager] DRIVER keyword syntax error"};
static const DmError bad_keyword={L"01S00",L"01S00",L"[AppleJuice][ODBC Driver Manager] Invalid connection string attribute"};
static const DmError *parse_fields(const WCHAR *in,ConnectionFields *result){
    while(*in){
        while(*in==';' || space(*in))++in;
        if(!*in)break;
        const WCHAR *key=in;
        while(*in && *in!='=' && *in!=';')++in;
        const WCHAR *end=in;while(end>key && space(end[-1]))--end;
        if(*in!='=' || end==key)return &bad_keyword;
        WCHAR *name=copy_range(key,end-key),*value=NULL;if(!name)return &no_memory;
        ++in;const WCHAR *start=in;
        const DmError *error=NULL;
        if(*in=='{'){
            ++in;start=in;
            SIZE_T count=0;
            while(*in){
                if(*in=='}'){if(in[1]!='}')break;++in;}
                ++in;++count;
            }
            if(*in!='}')error=equal_name(name,L"DRIVER")?&bad_driver_keyword:&bad_keyword;
            else{
                value=allocate((count+1)*sizeof(WCHAR));
                if(value)for(SIZE_T i=0;i<count;++i){if(*start=='}')++start;value[i]=*start++;}
                ++in;while(space(*in))++in;
                if(*in && *in!=';')error=equal_name(name,L"DRIVER")?&bad_driver_keyword:&bad_keyword;
            }
        }else{
            while(*in && *in!=';')++in;
            value=copy_range(start,in-start);
        }
        if(!error && (!value || !append_field(result,name,value)))error=&no_memory;
        release(name);release_secret(value);
        if(error)return error;
    }
    return NULL;
}
static BOOL quote_value(const WCHAR *s){
    if(*s=='{' || space(*s))return TRUE;
    while(*s){if(*s==';' || *s=='}' || (space(*s) && !s[1]))return TRUE;++s;}
    return FALSE;
}
static WCHAR *serialize_fields(const ConnectionFields *f,BOOL omit_file){
    SIZE_T size=1;
    for(ConnectionField *p=f->first;p;p=p->next){
        if(omit_file && equal_name(p->name,L"FILEDSN"))continue;
        SIZE_T name=wide_length(p->name),value=wide_length(p->value);
        if(value>INT32_MAX/2 || size+name+2*value+4>INT32_MAX/sizeof(WCHAR))return NULL;
        size+=name+2*value+4;
    }
    WCHAR *out=allocate(size*sizeof(WCHAR));if(!out)return NULL;
    WCHAR *end=out;
    for(ConnectionField *p=f->first;p;p=p->next){
        if(omit_file && equal_name(p->name,L"FILEDSN"))continue;
        for(const WCHAR *s=p->name;*s;++s)*end++=*s;
        *end++='=';
        BOOL quote=quote_value(p->value);
        if(quote)*end++='{';
        for(const WCHAR *s=p->value;*s;++s){if(quote && *s=='}')*end++='}';*end++=*s;}
        if(quote)*end++='}';
        *end++=';';
    }
    *end=0;return out;
}
