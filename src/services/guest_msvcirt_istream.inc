// istream 的兩個整數分別記錄是否消耗分隔字元，以及上次非格式化讀取的字元數。
typedef struct Input {const int *vbtable;int consume_delimiter,count;} Input;
typedef struct CompleteInput {Input stream;Ios ios;} CompleteInput;
_Static_assert(offsetof(CompleteInput,ios)==(sizeof(void*)==8?16:12),"istream virtual base");
extern void *input_vtable[],*input_assignable_vtable[];
extern const int input_vbtable[],input_assignable_vbtable[];
__declspec(dllimport) extern int __cdecl isspace(int);
extern long __cdecl strtol(const char*,char**,int);
extern unsigned long __cdecl strtoul(const char*,char**,int);
extern double __cdecl strtod(const char*,char**);
__declspec(dllimport) extern int *__cdecl _errno(void);
static Ios *input_ios(const Input *s){return (Ios*)((char*)s+s->vbtable[1]);}
static Input *input_construct(Input *s,int complete,int assignable,const Input *other,Buffer *b,int init){
    if(complete){
        s->vbtable=assignable?input_assignable_vbtable:input_vbtable;
        if(assignable && other)ios_copy(input_ios(s),input_ios(other));
        else ios_ctor(input_ios(s));
    }
    Ios *ios=input_ios(s);
    ios->vtable=assignable?input_assignable_vtable:input_vtable;
    if(init)ios_init(ios,other?input_ios(other)->buffer:b);
    ios->flags|=1;
    s->consume_delimiter=0;
    s->count=0;
    return s;
}
#define INPUT_CONSTRUCTORS(prefix,derived) \
Input *MEMBER prefix##_ctor(Input *s,int complete){return input_construct(s,complete,derived,NULL,NULL,0);} \
Input *MEMBER prefix##_buffer_ctor(Input *s,Buffer *b,int complete){return input_construct(s,complete,derived,NULL,b,1);} \
Input *MEMBER prefix##_copy_ctor(Input *s,const Input *other,int complete){return input_construct(s,complete,derived,other,NULL,1);}
INPUT_CONSTRUCTORS(input,0)
INPUT_CONSTRUCTORS(input_assignable,1)
#undef INPUT_CONSTRUCTORS
Input *MEMBER input_assign_buffer(Input *s,Buffer *b){
    Ios *ios=input_ios(s);
    stream_reset_buffer(ios,b);
    ios->flags|=1;
    s->count=0;
    return s;
}
Input *MEMBER input_assign(Input *s,const Input *other){return input_assign_buffer(s,input_ios(other)->buffer);}
void MEMBER input_destroy(Ios *adjusted){
    Input *s=(Input*)((char*)adjusted-sizeof(Input));
    input_ios(s)->vtable=input_vtable;
}
void MEMBER input_complete_destroy(CompleteInput *s){
    input_destroy(&s->ios);
    ios_destroy(&s->ios);
}
void *MEMBER input_dispose(Ios *adjusted,unsigned flags){
    CompleteInput *s=(CompleteInput*)((char*)adjusted-sizeof(Input));
    void *allocation=s;
    if(flags&2){
        size_t *count=(size_t*)s-1;
        allocation=count;
        for(size_t n=*count;n;--n)input_complete_destroy(s+n-1);
    }else input_complete_destroy(s);
    if(flags&1)free(allocation);
    return allocation;
}
#ifdef __i386__
void *MEMBER input_scalar_delete(Ios *adjusted,unsigned flags){return input_dispose(adjusted,flags&1U);}
#endif

void MEMBER input_eatwhite(Input *s){
    Ios *ios=input_ios(s);
    Buffer *b=ios->buffer;
    if(!b){ios_clear(ios,ios->state|1);return;}
    buffer_lock(b);
    int c=buffer_sgetc(b);
    while(c!=-1 && isspace((unsigned char)c))c=buffer_snextc(b);
    if(c==-1)ios_clear(ios,ios->state|1);
    buffer_unlock(b);
}
int MEMBER input_ipfx(Input *s,int needed){
    Ios *ios=input_ios(s);
    ios_lock(ios);
    if(needed)s->count=0;
    if(ios->state || !ios->buffer){
        ios->state|=2;
        ios_unlock(ios);
        return 0;
    }
    if(ios->tie && (!needed || needed>buffer_in_avail(ios->buffer)))output_flush(ios->tie);
    buffer_lock(ios->buffer);
    if(!needed && (ios->flags&1)){
        input_eatwhite(s);
        if(ios->state){
            ios->state|=2;
            buffer_unlock(ios->buffer);
            ios_unlock(ios);
            return 0;
        }
    }
    return 1;
}
void MEMBER input_isfx(Input *s){Ios *ios=input_ios(s);buffer_unlock(ios->buffer);ios_unlock(ios);}
int MEMBER input_gcount(const Input *s){return s->count;}
int MEMBER input_peek(Input *s){
    if(!input_ipfx(s,1))return -1;
    int c=buffer_sgetc(input_ios(s)->buffer);
    input_isfx(s);
    return c;
}
static int input_take(Input *s,char *dst,int formatted){
    if(!input_ipfx(s,!formatted))return -1;
    Ios *ios=input_ios(s);
    int c=buffer_sbumpc(ios->buffer);
    if(c==-1)ios->state|=formatted?5:dst?3:1;
    else if(!formatted)++s->count;
    if(dst && (!formatted || c!=-1))*dst=(char)c;
    input_isfx(s);
    return c;
}
int MEMBER input_get(Input *s){return input_take(s,NULL,0);}
Input *MEMBER input_get_char(Input *s,char *dst){input_take(s,dst,0);return s;}
Input *MEMBER input_extract_char(Input *s,char *dst){input_take(s,dst,1);return s;}
Input *MEMBER input_read(Input *s,char *dst,int n){
    if(input_ipfx(s,1)){
        Ios *ios=input_ios(s);
        s->count=buffer_sgetn(ios->buffer,dst,n);
        if((unsigned)s->count<(unsigned)n)ios->state|=3;
        input_isfx(s);
    }
    return s;
}
Input *MEMBER input_get_delimited(Input *s,char *dst,unsigned capacity,int delimiter){
    unsigned used=0;
    if(input_ipfx(s,1)){
        Ios *ios=input_ios(s);
        while(capacity && used<capacity-1){
            int c=buffer_sgetc(ios->buffer);
            if(c==-1){ios->state|=used?1:3;break;}
            if(c==delimiter){
                if(s->consume_delimiter){buffer_stossc(ios->buffer);++s->count;}
                break;
            }
            if(dst)dst[used]=(char)c;
            buffer_stossc(ios->buffer);
            ++used;
        }
        s->count+=(int)used;
        input_isfx(s);
    }
    if(dst && capacity)dst[used]=0;
    s->consume_delimiter=0;
    return s;
}
Input *MEMBER input_get_chars(Input *s,char *dst,int n,unsigned char delimiter){
    return input_get_delimited(s,dst,n,delimiter);
}
static Input *input_line(Input *s,char *dst,unsigned n,int delimiter){
    Ios *ios=input_ios(s);
    ios_lock(ios);
    s->consume_delimiter=1;
    input_get_delimited(s,dst,n,delimiter);
    ios_unlock(ios);
    return s;
}
Input *MEMBER input_getline(Input *s,char *dst,int n,unsigned char delimiter){return input_line(s,dst,n,delimiter);}
Input *MEMBER input_ignore(Input *s,int n,int delimiter){
    return input_line(s,NULL,(unsigned)n+1U,delimiter);
}
Input *MEMBER input_get_buffer(Input *s,Buffer *dst,signed char delimiter){
    if(input_ipfx(s,1)){
        Ios *ios=input_ios(s);
        int c;
        while((c=buffer_sgetc(ios->buffer))!=delimiter){
            if(c==-1){ios->state|=1;break;}
            buffer_stossc(ios->buffer);
            ++s->count;
            if(buffer_sputc(dst,c)==-1)ios->state|=2;
        }
        input_isfx(s);
    }
    return s;
}
Input *MEMBER input_extract_buffer(Input *s,Buffer *dst){
    if(input_ipfx(s,0)){
        Ios *ios=input_ios(s);
        int c;
        while((c=buffer_sbumpc(ios->buffer))!=-1)
            if(!dst || buffer_sputc(dst,c)==-1)ios->state|=2;
        input_isfx(s);
    }
    return s;
}
Input *MEMBER input_extract_text(Input *s,char *dst){
    if(input_ipfx(s,0)){
        Ios *ios=input_ios(s);
        unsigned limit=(unsigned)ios->width-1,used=0;
        ios->width=0;
        while(dst && used<limit){
            int c=buffer_sgetc(ios->buffer);
            if(c==-1){ios->state|=used?1:7;break;}
            if(isspace((unsigned char)c))break;
            dst[used++]=(char)c;
            buffer_stossc(ios->buffer);
        }
        if(used)dst[used]=0;
        else ios->state|=2;
        input_isfx(s);
    }
    return s;
}
Input *MEMBER input_putback(Input *s,signed char c){
    Ios *ios=input_ios(s);
    if(!ios->state && ios->buffer){
        buffer_lock(ios->buffer);
        if(buffer_sputbackc(ios->buffer,c)==-1)ios_clear(ios,ios->state|2);
        buffer_unlock(ios->buffer);
    }
    return s;
}
enum InputPosition {InputAbsolute,InputRelative,InputSync};
static long input_position(Input *s,long offset,int direction,enum InputPosition op){
    Ios *ios=input_ios(s);Buffer *b=ios->buffer;
    if(!b){ios_clear(ios,ios->state|(op==InputSync?6:2));return -1;}
    buffer_lock(b);
    long result;
    if(op==InputSync)result=output_sync(b);
    else if(op==InputAbsolute)result=((OutputSeekPos)b->vtable[4])(b,offset,1);
    else result=((BufferSeek)b->vtable[BufSeek])(b,offset,direction,1);
    if(result==-1)ios_clear(ios,ios->state|(op==InputSync?6:2));
    buffer_unlock(b);
    return result;
}
long MEMBER input_tellg(Input *s){return input_position(s,0,1,InputRelative);}
Input *MEMBER input_seek_pos(Input *s,long off){input_position(s,off,0,InputAbsolute);return s;}
Input *MEMBER input_seek_off(Input *s,long off,int dir){input_position(s,off,dir,InputRelative);return s;}
int MEMBER input_sync(Input *s){return (int)input_position(s,0,0,InputSync);}

static int input_digit(int c){
    if(c>='0' && c<='9')return c-'0';
    c|=32;
    return c>='a' && c<='f'?c-'a'+10:16;
}
static void input_restore(Ios *ios,const char *text,int from,int end){
    while(end>from){
        if(buffer_sputbackc(ios->buffer,text[--end])==-1){ios->state|=4;return;}
        ios->state&=~1U;
    }
}
int MEMBER input_getint(Input *s,char *text){
    Ios *ios=input_ios(s);
    int base=ios->flags&0x10?10:ios->flags&0x40?16:ios->flags&0x20?8:0;
    if(!input_ipfx(s,0))return base;
    int c=buffer_sgetc(ios->buffer),len=0,digits=0,first=0;
    while(len<15){
        if(c==-1){ios->state|=1;break;}
        if(!len && (c=='+' || c=='-'))first=1;
        else if(len==first+1 && text[first]=='0' && (c=='x' || c=='X') && (!base || base==16)){
            base=16;digits=0;
        }else{
            if(!base && len==first+1 && text[first]=='0')base=8;
            if(input_digit(c)>=(base?base:10))break;
            ++digits;
        }
        text[len++]=(char)c;
        c=buffer_snextc(ios->buffer);
    }
    if(!digits){ios->state|=2;input_restore(ios,text,0,len);len=0;}
    text[len]=0;
    input_isfx(s);
    return base;
}
int MEMBER input_getdouble(Input *s,char *text,int capacity){
    if(!input_ipfx(s,0))return 0;
    Ios *ios=input_ios(s);
    int c=buffer_sgetc(ios->buffer),len=0,digits=0,point=0,exponent=-1,exp_digits=0;
    while(len<capacity){
        if(c==-1){ios->state|=1;break;}
        if(c>='0' && c<='9'){
            if(exponent<0)++digits;else ++exp_digits;
        }else if(c=='.' && !point && exponent<0)point=1;
        else if((c=='e' || c=='E') && exponent<0)exponent=len;
        else if(!((c=='+' || c=='-') && (!len || (exponent>=0 && len==exponent+1))))break;
        text[len++]=(char)c;
        c=buffer_snextc(ios->buffer);
    }
    if(len==capacity && capacity>0){ios->state|=2;--len;}
    else if(exponent>=0 && !exp_digits){input_restore(ios,text,exponent,len);len=exponent;}
    if(!digits || capacity<=0)ios->state|=2;
    if(capacity>0)text[len]=0;
    input_isfx(s);
    return len;
}
enum InputInteger {InputShort,InputUshort,InputInt,InputUint,InputLong,InputUlong};
static Input *input_integer(Input *s,void *dest,enum InputInteger kind){
    if(!input_ipfx(s,0))return s;
    char text[16]={0};
    int base=input_getint(s,text);
    Ios *ios=input_ios(s);
    if(kind==InputShort || kind==InputInt || kind==InputLong){
        long v=strtol(text,NULL,base);
        if(kind==InputShort){
            if(v>INT16_MAX){v=INT16_MAX;ios->state|=2;}
            if(v<INT16_MIN){v=INT16_MIN;ios->state|=2;}
            *(short*)dest=(short)v;
        }else if(kind==InputInt)*(int*)dest=(int)v;
        else{*(long*)dest=v;if(*_errno()==34)ios->state|=2;}
    }else{
        unsigned long v=strtoul(text,NULL,base);
        int overflow=v==UINT32_MAX && *_errno()==34;
        if(kind==InputUshort){
            if((v>UINT16_MAX && v<(unsigned long)(long)INT16_MIN) || overflow){
                v=UINT16_MAX;ios->state|=2;
            }
            *(unsigned short*)dest=(unsigned short)v;
        }else{
            if(overflow)ios->state|=2;
            if(kind==InputUint)*(unsigned*)dest=(unsigned)v;else *(unsigned long*)dest=v;
        }
    }
    input_isfx(s);
    return s;
}
#define INPUT_NUMBER(name,type,kind) Input *MEMBER input_##name(Input *s,type *dst){return input_integer(s,dst,kind);}
INPUT_NUMBER(short,short,InputShort)
INPUT_NUMBER(ushort,unsigned short,InputUshort)
INPUT_NUMBER(int,int,InputInt)
INPUT_NUMBER(uint,unsigned,InputUint)
INPUT_NUMBER(long,long,InputLong)
INPUT_NUMBER(ulong,unsigned long,InputUlong)
#undef INPUT_NUMBER
static Input *input_real(Input *s,void *dest,int limit){
    if(!input_ipfx(s,0))return s;
    char text[32];
    if(input_getdouble(s,text,limit)>0){
        double value=strtod(text,NULL);
        if(limit==20){
            if(value>FLT_MAX)value=FLT_MAX;
            else if(value < -FLT_MAX)value=-FLT_MAX;
            else if(value>0 && value<FLT_MIN)value=FLT_MIN;
            else if(value<0 && value > -FLT_MIN)value=-FLT_MIN;
            *(float*)dest=(float)value;
        }else *(double*)dest=value;
    }
    input_isfx(s);
    return s;
}
Input *MEMBER input_float(Input *s,float *dst){return input_real(s,dst,20);}
Input *MEMBER input_double(Input *s,double *dst){return input_real(s,dst,28);}
Input *MEMBER input_long_double(Input *s,double *dst){return input_real(s,dst,32);}
Input *MEMBER input_manip(Input *s,Input *(__cdecl *fn)(Input*)){fn(s);return s;}
Input *MEMBER input_ios_manip(Input *s,Ios *(__cdecl *fn)(Ios*)){fn(input_ios(s));return s;}
