// 這兩個舊版類別共用三個 ABI 欄位。借用的文字保留原位址，持有的文字則逐份複製。
typedef struct StreamException {
    void **vtable;
    const char *message;
    int owns;
} StreamException;
_Static_assert(sizeof(StreamException)==3*sizeof(void*),"exception size");
_Static_assert(offsetof(StreamException,owns)==2*sizeof(void*),"exception ownership");
extern void *exception_vtable[],*logic_error_vtable[];

static StreamException *exception_init(StreamException *s,void **table,const char *message,int copy){
    s->vtable=table;
    s->owns=0;
    s->message=message;
    if(copy && message){
        size_t bytes=(size_t)lstrlenA(message)+1;
        char *text=stream_allocate(bytes);
        if(text)memmove(text,message,bytes);
        s->message=text;
        s->owns=text!=NULL;
    }
    return s;
}
StreamException *MEMBER exception_default(StreamException *s){return exception_init(s,exception_vtable,NULL,0);}
const char *MEMBER exception_what(const StreamException *s){return s->message?s->message:"Unknown exception";}
void MEMBER exception_destroy(StreamException *s){
    if(s->owns)free((void*)s->message);
    exception_default(s);
}
static StreamException *exception_assign_as(StreamException *s,const StreamException *other,void **table){
    if(s==other)return s;
    // 來源借用目的物件的字串時，保留原配置，兩個物件的指標都繼續有效。
    if(s->owns && !other->owns && other->message==s->message){
        s->vtable=table;
        return s;
    }
    StreamException next;
    exception_init(&next,table,other->message,other->owns);
    if(other->owns && other->message && !next.message)return s;
    exception_destroy(s);
    *s=next;
    return s;
}
#define EXCEPTION_ENTRIES(name) \
StreamException *MEMBER name##_message(StreamException *s,const char *const *message){ \
    return exception_init(s,name##_vtable,message?*message:NULL,1); \
} \
StreamException *MEMBER name##_copy(StreamException *s,const StreamException *other){ \
    return exception_init(s,name##_vtable,other->message,other->owns); \
} \
StreamException *MEMBER name##_assign(StreamException *s,const StreamException *other){ \
    return exception_assign_as(s,other,name##_vtable); \
}
EXCEPTION_ENTRIES(exception)
EXCEPTION_ENTRIES(logic_error)
#undef EXCEPTION_ENTRIES
void *MEMBER exception_dispose(StreamException *s,unsigned flags){
    if(flags&2){
        size_t *count=(size_t*)s-1;
        for(size_t n=*count;n;--n)exception_destroy(s+n-1);
        free(count);
    }else{
        exception_destroy(s);
        if(flags&1)free(s);
    }
    return s;
}
#ifdef __i386__
void *MEMBER exception_scalar_delete(StreamException *s,unsigned flags){return exception_dispose(s,flags&1);}
#endif
