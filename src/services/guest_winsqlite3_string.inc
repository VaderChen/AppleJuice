#include <stdarg.h>
#include "sqlite_format_field.h"

DECLSPEC_IMPORT int WINAPI FormatSqlField(const SqlFormatField *,char *,unsigned,BOOL);
typedef struct SqlConnection SqlConnection;
int SQLCALL sqlite3_limit(SqlConnection *,int,int);

enum { SqlNoMem=7, SqlTooBig=18, SqlMaxLength=1000000000 };
typedef struct {
    char *text;
    unsigned used,capacity,limit;
    int error;
    BOOL fixed;
} SqlString;
static SqlString no_string={.error=SqlNoMem};

void SQLCALL sqlite3_str_reset(SqlString *s) {
    if(!s || s==&no_string)return;
    sqlite3_free(s->text);
    s->text=NULL;
    s->capacity=s->used=0;
}
static void sql_string_error(SqlString *s,int error) {
    if(s==&no_string || s->fixed)return;
    sqlite3_str_reset(s);
    s->error=error;
}
static unsigned sql_string_room(SqlString *s,unsigned count) {
    if(!count || s->error)return 0;
    unsigned room=s->capacity?s->capacity-s->used-1:0;
    if(count<=room)return count;
    if(s->fixed)return room;
    uint64_t need=(uint64_t)s->used+count+1;
    if(need>s->limit){sql_string_error(s,SqlTooBig);return 0;}
    uint64_t capacity=need+s->used;
    if(capacity>s->limit)capacity=s->limit;
    char *p=sqlite3_realloc64(s->text,capacity);
    if(!p){sql_string_error(s,SqlNoMem);return 0;}
    s->text=p;s->capacity=(unsigned)capacity;
    return count;
}
static void sql_string_append(SqlString *s,const char *text,unsigned count) {
    if(!s || !text || !count)return;
    const uintptr_t offset=(uintptr_t)text-(uintptr_t)s->text;
    BOOL alias=s->text && offset<=s->used;
    count=sql_string_room(s,count);
    if(!count)return;
    if(alias)text=s->text+offset;
    for(unsigned i=0;i<count;++i)s->text[s->used+i]=text[i];
    s->used+=count;s->text[s->used]=0;
}
static size_t sql_text_length(const char *p) {
    size_t n=0;
    if(p)while(p[n])++n;
    return n;
}
SqlString *SQLCALL sqlite3_str_new(SqlConnection *db) {
    SqlString *s=sqlite3_malloc(sizeof(*s));
    if(!s)return &no_string;
    *s=(SqlString){.limit=SqlMaxLength};
    if(db)s->limit=(unsigned)sqlite3_limit(db,0,-1);
    return s;
}
int SQLCALL sqlite3_str_length(SqlString *s){return s?(int)s->used:0;}
int SQLCALL sqlite3_str_errcode(SqlString *s){return s?s->error:SqlNoMem;}
char *SQLCALL sqlite3_str_value(SqlString *s){return s && s->used?s->text:NULL;}
char *SQLCALL sqlite3_str_finish(SqlString *s){
    if(!s || s==&no_string)return NULL;
    char *result=s->text;
    sqlite3_free(s);
    return result;
}
void SQLCALL sqlite3_str_append(SqlString *s,const char *p,int n){
    if(n>0)sql_string_append(s,p,(unsigned)n);
}
void SQLCALL sqlite3_str_appendall(SqlString *s,const char *p){
    if(!s || s->error || !p)return;
    size_t length=sql_text_length(p);
    if(length>INT32_MAX)sql_string_error(s,SqlTooBig);
    else sql_string_append(s,p,(unsigned)length);
}
void SQLCALL sqlite3_str_appendchar(SqlString *s,int n,char value){
    if(!s || n<=0)return;
    unsigned count=sql_string_room(s,(unsigned)n);
    if(!count)return;
    for(unsigned i=0;i<count;++i)s->text[s->used+i]=value;
    s->used+=count;s->text[s->used]=0;
}
static int sql_decimal_field(const char **cursor) {
    unsigned value=0;
    while(**cursor>='0' && **cursor<='9'){
        unsigned digit=(unsigned)(*(*cursor)++-'0');
        value=value>((unsigned)INT32_MAX-digit)/10?(unsigned)INT32_MAX:value*10+digit;
    }
    return (int)value;
}
static int sql_magnitude(int value){return value==INT32_MIN?INT32_MAX:value<0?-value:value;}
static unsigned sql_format_text(const unsigned char *text,const SqlFormatField *field) {
    if(!text)return 0;
    const unsigned max=(field->flags&SqlPrecision)?(unsigned)field->precision:(unsigned)INT32_MAX;
    unsigned n=0;
    for(unsigned units=0;units<max && text[n];++units){
        unsigned c=text[n++];
        if((field->flags&SqlUtf8) && c>=0xc0)
            while(n<INT32_MAX && (text[n]&0xc0)==0x80)++n;
        if(n>=INT32_MAX)break;
    }
    return n;
}
static void sql_format_piece(SqlString *s,SqlFormatField *field) {
    if(s->error)return;
    unsigned room=s->capacity?s->capacity-s->used-1:0;
    if(s->fixed){
        if(!room)return;
        int n=FormatSqlField(field,s->text+s->used,room,TRUE);
        if(n<0)return;
        s->used+=(unsigned)n;s->text[s->used]=0;
        return;
    }
    char small[128];
    field->limit=s->limit>s->used?s->limit-s->used-1:0;
    int length=FormatSqlField(field,small,sizeof small,FALSE);
    if(length<0){sql_string_error(s,-length);return;}
    if((unsigned)length<=sizeof small){sql_string_append(s,small,(unsigned)length);return;}
    // 若輸入指向累加器，擴充後以同一偏移重新取得位址。
    const uintptr_t offset=(uintptr_t)field->value-(uintptr_t)s->text;
    BOOL alias=s->text && (field->type=='s' || field->type=='q' || field->type=='Q' || field->type=='w') && offset<=s->used;
    if(!sql_string_room(s,(unsigned)length))return;
    if(alias)field->value=(uintptr_t)(s->text+offset);
    int actual=FormatSqlField(field,s->text+s->used,(unsigned)length,FALSE);
    if(actual!=length){sql_string_error(s,actual<0?-actual:SqlTooBig);return;}
    s->used+=(unsigned)length;s->text[s->used]=0;
}
void SQLCALL sqlite3_str_vappendf(SqlString *s,const char *fmt,va_list args) {
    if(!s || !fmt)return;
    while(*fmt){
        const char *literal=fmt;
        while(*fmt && *fmt!='%')++fmt;
        if(fmt!=literal)sql_string_append(s,literal,(unsigned)(fmt-literal));
        if(!*fmt)return;
        ++fmt;
        if(!*fmt){sqlite3_str_appendchar(s,1,'%');return;}
        SqlFormatField field={0};
        static const char flags[]="-+ 0#!,";
        for(;;){
            unsigned i=0;
            while(flags[i] && flags[i]!=*fmt)++i;
            if(!flags[i])break;
            field.flags|=1U<<i;++fmt;
        }
        if(*fmt=='*'){
            int w=va_arg(args,int);++fmt;
            if(w<0)field.flags|=SqlLeft;
            field.width=sql_magnitude(w);
        }else field.width=sql_decimal_field(&fmt);
        if(*fmt=='.'){
            ++fmt;field.flags|=SqlPrecision;
            if(*fmt=='*'){field.precision=sql_magnitude(va_arg(args,int));++fmt;}
            else field.precision=sql_decimal_field(&fmt);
        }
        unsigned longs=0;
        while(longs<2 && *fmt=='l'){++longs;++fmt;}
        char verb=*fmt;
        if(!verb)return;
        ++fmt;
        field.type=(unsigned char)verb;
        const BOOL string=verb=='s' || verb=='z' || verb=='q' || verb=='Q' || verb=='w';
        if(string){
            char *text=va_arg(args,char *);
            if(verb=='z')field.type='s';
            field.value=(uintptr_t)text;
            if(!s->error)field.text_bytes=sql_format_text((const unsigned char *)text,&field);
            sql_format_piece(s,&field);
            if(verb=='z')sqlite3_free(text);
        }else if(verb=='%'){
            if(!(field.flags&SqlLeft))sqlite3_str_appendchar(s,field.width-1,' ');
            sqlite3_str_appendchar(s,1,'%');
            if(field.flags&SqlLeft)sqlite3_str_appendchar(s,field.width-1,' ');
        }
        else if(verb=='n'){
            int *value=va_arg(args,int *);
            if(value)*value=(int)s->used;
        }else{
            switch(verb){
            case 'd': case 'i': case 'r':
                field.value=(uint64_t)(longs==2?va_arg(args,long long):longs==1?va_arg(args,long):va_arg(args,int));
                break;
            case 'u': case 'o': case 'x': case 'X':
                field.value=longs==2?va_arg(args,unsigned long long):longs==1?va_arg(args,unsigned long):va_arg(args,unsigned);
                break;
            case 'f': case 'e': case 'E': case 'g': case 'G': {
                union {double value;uint64_t bits;} fp={.value=va_arg(args,double)};
                field.value=fp.bits;break;
            }
            case 'p':field.value=(uintptr_t)va_arg(args,void *);break;
            case 'c':field.value=(unsigned)va_arg(args,int);break;
            default:return;
            }
            sql_format_piece(s,&field);
        }
    }
}
void __cdecl sqlite3_str_appendf(SqlString *s,const char *fmt,...) {
    va_list args;va_start(args,fmt);sqlite3_str_vappendf(s,fmt,args);va_end(args);
}
char *SQLCALL sqlite3_vmprintf(const char *fmt,va_list args) {
    if(!fmt)return NULL;
    SqlString s={.limit=SqlMaxLength};
    sqlite3_str_vappendf(&s,fmt,args);
    if(s.error)return NULL;
    if(!s.text){s.text=sqlite3_malloc(1);if(s.text)s.text[0]=0;}
    return s.text;
}
char *__cdecl sqlite3_mprintf(const char *fmt,...) {
    va_list args;va_start(args,fmt);char *out=sqlite3_vmprintf(fmt,args);va_end(args);return out;
}
char *SQLCALL sqlite3_vsnprintf(int n,char *out,const char *fmt,va_list args) {
    if(!out || n<=0)return out;
    SqlString s={.text=out,.capacity=(unsigned)n,.limit=SqlMaxLength,.fixed=TRUE};
    *out=0;
    sqlite3_str_vappendf(&s,fmt,args);
    return out;
}
char *__cdecl sqlite3_snprintf(int n,char *out,const char *fmt,...) {
    va_list args;va_start(args,fmt);char *value=sqlite3_vsnprintf(n,out,fmt,args);va_end(args);return value;
}
