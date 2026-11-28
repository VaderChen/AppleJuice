// MSVC 透過物件起點的 vbtable 尋找共享的 ios 子物件；衍生類別可使用不同位移。
typedef struct Output {
    const int *vbtable;
    int single_precision;
} Output;
typedef struct CompleteOutput {Output stream;Ios ios;} CompleteOutput;
_Static_assert(offsetof(CompleteOutput,ios)==2*sizeof(void*),"ostream virtual base");
extern const int output_vbtable[],assignable_vbtable[];
extern void *output_vtable[],*assignable_vtable[];
extern void *__cdecl __acrt_iob_func(unsigned);
extern int __cdecl fflush(void *);
static Ios *output_ios(const Output *s){return (Ios*)((char*)s+s->vbtable[1]);}

static Output *output_construct(Output *s,int complete,int assignable,const Output *other,Buffer *b,int init){
    if(complete){
        s->vbtable=assignable?assignable_vbtable:output_vbtable;
        if(assignable && other)ios_copy(output_ios(s),output_ios(other));
        else ios_ctor(output_ios(s));
    }
    Ios *ios=output_ios(s);
    ios->vtable=assignable?assignable_vtable:output_vtable;
    if(init)ios_init(ios,other?output_ios(other)->buffer:b);
    s->single_precision=0;
    return s;
}
#define OUTPUT_CONSTRUCTORS(prefix,derived) \
Output *MEMBER prefix##_ctor(Output *s,int complete){return output_construct(s,complete,derived,NULL,NULL,0);} \
Output *MEMBER prefix##_buffer_ctor(Output *s,Buffer *b,int complete){return output_construct(s,complete,derived,NULL,b,1);} \
Output *MEMBER prefix##_copy_ctor(Output *s,const Output *other,int complete){return output_construct(s,complete,derived,other,NULL,1);}
OUTPUT_CONSTRUCTORS(output,0)
OUTPUT_CONSTRUCTORS(assignable,1)
#undef OUTPUT_CONSTRUCTORS
static void stream_reset_buffer(Ios *ios,Buffer *b){
    int keep_ownership=b && ios->buffer==b && ios->delete_buffer;
    if(!keep_ownership)drop_buffer(ios);
    ios->buffer=NULL;
    Ios defaults;
    ios_ctor(&defaults);
    ios_assign(ios,&defaults);
    ios_destroy(&defaults);
    ios->delete_buffer=0;
    ios_init(ios,b);
    ios->delete_buffer=keep_ownership;
}
Output *MEMBER output_assign_buffer(Output *s,Buffer *b){
    stream_reset_buffer(output_ios(s),b);
    return s;
}
Output *MEMBER output_assign(Output *s,const Output *other){return output_assign_buffer(s,output_ios(other)->buffer);}
// 一般解構入口接收固定調整後的 this；完整物件解構才釋放虛擬基底一次。
void MEMBER output_destroy(Ios *adjusted){
    Output *s=(Output*)((char*)adjusted-sizeof(Output));
    output_ios(s)->vtable=output_vtable;
}
void MEMBER output_complete_destroy(CompleteOutput *s){
    output_destroy(&s->ios);
    ios_destroy(&s->ios);
}
void *MEMBER output_dispose(Ios *adjusted,unsigned flags){
    CompleteOutput *s=(CompleteOutput*)((char*)adjusted-sizeof(Output));
    void *allocation=s;
    if(flags&2){
        size_t *count=(size_t*)s-1;
        allocation=count;
        for(size_t n=*count;n;--n)output_complete_destroy(s+n-1);
    }else output_complete_destroy(s);
    if(flags&1)free(allocation);
    return allocation;
}
#ifdef __i386__
void *MEMBER output_scalar_delete(Ios *adjusted,unsigned flags){return output_dispose(adjusted,flags&1U);}
#endif

static int output_sync(Buffer *b){return ((BufferQuery)b->vtable[1])(b);}
Output *MEMBER output_flush(Output *s){
    Ios *ios=output_ios(s);
    ios_lock(ios);
    Buffer *b=ios->buffer;
    if(b){
        buffer_lock(b);
        if(output_sync(b)==-1)ios->state|=2;
        buffer_unlock(b);
    }else ios->state|=2;
    ios_unlock(ios);
    return s;
}
int MEMBER output_opfx(Output *s){
    Ios *ios=output_ios(s);
    ios_lock(ios);
    if(ios->state || !ios->buffer){
        ios->state|=2;
        ios_unlock(ios);
        return 0;
    }
    if(ios->tie)output_flush(ios->tie);
    buffer_lock(ios->buffer);
    return 1;
}
void MEMBER output_osfx(Output *s){
    Ios *ios=output_ios(s);
    ios->width=0;
    if((ios->flags&0x2000) && output_sync(ios->buffer)==-1)ios->state=6;
    if(ios->flags&0x4000){
        for(unsigned i=1;i<=2;++i)if(fflush(__acrt_iob_func(i))==-1)ios->state|=2;
    }
    buffer_unlock(ios->buffer);
    ios_unlock(ios);
}
Output *MEMBER output_put(Output *s,unsigned char c){
    if(output_opfx(s)){
        Ios *ios=output_ios(s);
        if(buffer_sputc(ios->buffer,c)==-1)ios->state|=6;
        output_osfx(s);
    }
    return s;
}
Output *MEMBER output_write(Output *s,const char *text,int n){
    if(output_opfx(s)){
        Ios *ios=output_ios(s);
        if(buffer_sputn(ios->buffer,text,n)!=n)ios->state|=6;
        output_osfx(s);
    }
    return s;
}
typedef long (MEMBER *OutputSeekPos)(Buffer*,long,int);
static long output_position(Output *s,long off,int direction,int absolute){
    Ios *ios=output_ios(s);
    Buffer *b=ios->buffer;
    if(!b){ios_clear(ios,ios->state|2);return -1;}
    buffer_lock(b);
    long pos=absolute?((OutputSeekPos)b->vtable[4])(b,off,2):((BufferSeek)b->vtable[BufSeek])(b,off,direction,2);
    if(pos==-1)ios_clear(ios,ios->state|2);
    buffer_unlock(b);
    return pos;
}
long MEMBER output_tellp(Output *s){return output_position(s,0,1,0);}
Output *MEMBER output_seek_pos(Output *s,long pos){output_position(s,pos,0,1);return s;}
Output *MEMBER output_seek_off(Output *s,long off,int dir){output_position(s,off,dir,0);return s;}
static void output_fill(Ios *ios,int n){
    for(int i=0;i<n;++i)if(buffer_sputc(ios->buffer,(unsigned char)ios->fill)==-1)ios->state|=6;
}
Output *MEMBER output_writepad(Output *s,const char *prefix,const char *text){
    Ios *ios=output_ios(s);
    int p=lstrlenA(prefix),n=lstrlenA(text);
    long long remaining=(long long)ios->width-p-n;
    int pad=remaining>0?(int)remaining:0;
    if(!(ios->flags&0xa))output_fill(ios,pad);
    if(p && buffer_sputn(ios->buffer,prefix,p)!=p)ios->state|=6;
    if(ios->flags&8)output_fill(ios,pad);
    if(buffer_sputn(ios->buffer,text,n)!=n)ios->state|=6;
    if((ios->flags&0xa)==2)output_fill(ios,pad);
    return s;
}
Output *MEMBER output_char(Output *s,unsigned char c){
    if(output_opfx(s)){
        Ios *ios=output_ios(s);
        if(ios->width){
            char text[2]={(char)c,0};
            output_writepad(s,"",text);
        }else if(buffer_sputc(ios->buffer,c)==-1 &&
                 ((BufferCharacter)ios->buffer->vtable[BufOverflow])(ios->buffer,c)==-1)ios->state|=6;
        output_osfx(s);
    }
    return s;
}
Output *MEMBER output_string(Output *s,const char *text){
    if(output_opfx(s)){
        if(text)output_writepad(s,"",text);
        else output_ios(s)->state|=6;
        output_osfx(s);
    }
    return s;
}
static Output *output_integer(Output *s,unsigned value,int negative,unsigned mask){
    if(output_opfx(s)){
        long flags=output_ios(s)->flags;
        char text[16];
        const char *prefix="";
        unsigned base=flags&0x40?16:flags&0x20?8:10;
        if(base!=10){
            value&=mask;
            if(value && (flags&0x80))prefix=base==8?"0":flags&0x200?"0X":"0x";
        }else if(negative)value=0U-value;
        else if(value && (flags&0x400))prefix="+";
        char *digits=text+sizeof(text)-1;
        *digits=0;
        const char *alphabet=flags&0x200?"0123456789ABCDEF":"0123456789abcdef";
        do{*--digits=alphabet[value%base];value/=base;}while(value);
        if(negative && base==10)*--digits='-';
        output_writepad(s,prefix,digits);
        output_osfx(s);
    }
    return s;
}
Output *MEMBER output_short(Output *s,short n){return output_integer(s,(unsigned)(int)n,n<0,UINT16_MAX);}
Output *MEMBER output_ushort(Output *s,unsigned short n){return output_integer(s,n,0,UINT16_MAX);}
Output *MEMBER output_int(Output *s,int n){return output_integer(s,(unsigned)n,n<0,UINT32_MAX);}
Output *MEMBER output_uint(Output *s,unsigned n){return output_integer(s,n,0,UINT32_MAX);}
Output *MEMBER output_pointer(Output *s,const void *p){
    if(output_opfx(s)){
        char text[2*sizeof(void*)+1];
        int n=sprintf_s(text,sizeof(text),"%p",p);
        if(n>=0)output_writepad(s,p && (output_ios(s)->flags&0x200)?"0X":"0x",text);
        else output_ios(s)->state|=6;
        output_osfx(s);
    }
    return s;
}
static Output *output_real(Output *s,double value,unsigned cap,size_t buffer_size){
    Ios *ios=output_ios(s);
    unsigned precision=(unsigned)ios->precision;
    if(precision>cap)precision=cap;
    if(output_opfx(s)){
        char fmt[10],*p=fmt;
        *p++='%';
        if(ios->flags&0x400)*p++='+';
        if(ios->flags&0x100)*p++='#';
        *p++='.';if(precision>=10)*p++='1';*p++=(char)('0'+precision%10);
        long field=ios->flags&ios_floatfield;
        char conversion=field==0x1000?'f':field==0x800?'e':'g';
        if(conversion!='f' && (ios->flags&0x200))conversion=(char)(conversion-'a'+'A');
        *p++=conversion;*p=0;
        // 保留原 CRT 各多載的容量契約，溢位時由 sprintf_s 呼叫客體的無效參數處理器。
        char text[28]={0};
        (void)sprintf_s(text,buffer_size,fmt,value);
        int sign=text[0]=='-' || text[0]=='+';
        char prefix[2]={sign?text[0]:0,0};
        output_writepad(s,prefix,text+sign);
        output_osfx(s);
    }
    return s;
}
Output *MEMBER output_double(Output *s,double value){
    unsigned cap=s->single_precision?6:15;
    s->single_precision=0;
    return output_real(s,value,cap,24);
}
Output *MEMBER output_float(Output *s,float value){s->single_precision=1;return output_double(s,value);}
Output *MEMBER output_long_double(Output *s,double value){return output_real(s,value,15,28);}
Output *MEMBER output_buffer(Output *s,Buffer *source){
    if(output_opfx(s)){
        Ios *ios=output_ios(s);
        int c;
        if(!source)ios->state|=2;
        else while((c=buffer_sbumpc(source))!=-1){
            if(buffer_sputc(ios->buffer,c)==-1){ios->state|=2;break;}
        }
        output_osfx(s);
    }
    return s;
}
Output *MEMBER output_manip(Output *s,Output *(__cdecl *fn)(Output*)){fn(s);return s;}
Output *MEMBER output_ios_manip(Output *s,Ios *(__cdecl *fn)(Ios*)){fn(output_ios(s));return s;}
