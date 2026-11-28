// 舊版 strstreambuf 共用基底的讀寫區，配置與釋放回呼依客體 CRT ABI 呼叫。
typedef void *(__cdecl *StringAllocate)(long);
typedef void (__cdecl *StringRelease)(void *);
typedef struct StringBuffer {
    Buffer buffer;
    int dynamic,increment,reserved,fixed;
    StringAllocate allocate;
    StringRelease release;
} StringBuffer;
_Static_assert(sizeof(StringBuffer)==(sizeof(void*)==8?168:100),"strstreambuf size");
extern void *string_vtable[];

StringBuffer *MEMBER string_callbacks_ctor(StringBuffer *s,StringAllocate allocate,StringRelease release){
    buffer_ctor(&s->buffer);
    s->buffer.vtable=string_vtable;
    s->dynamic=1;
    s->increment=1;
    s->fixed=0;
    s->allocate=allocate;
    s->release=release;
    return s;
}
StringBuffer *MEMBER string_ctor(StringBuffer *s){
    return string_callbacks_ctor(s,NULL,NULL);
}
StringBuffer *MEMBER string_size_ctor(StringBuffer *s,int size){
    string_ctor(s);
    if(size)s->increment=size;
    return s;
}
void MEMBER string_init(StringBuffer *s,unsigned char *text,int size,unsigned char *put){
    Buffer *b=&s->buffer;
    if(!size)size=lstrlenA((const char*)text);
    if(size<0)size=INT32_MAX;
    unsigned char *end=buffer_offset(text,size);
    s->fixed=1;
    s->dynamic=0;
    buffer_setb(b,text,end,0);
    buffer_setg(b,text,text,put?put:end);
    buffer_setp(b,put,put?end:NULL);
}
StringBuffer *MEMBER string_fixed_ctor(StringBuffer *s,unsigned char *text,int size,unsigned char *put){
    string_ctor(s);
    string_init(s,text,size,put);
    return s;
}
StringBuffer *MEMBER string_assign(StringBuffer *s,const StringBuffer *from){
    buffer_assign(&s->buffer,&from->buffer);
    s->dynamic=from->dynamic;
    s->increment=from->increment;
    s->reserved=from->reserved;
    s->fixed=from->fixed;
    s->allocate=from->allocate;
    s->release=from->release;
    return s;
}
StringBuffer *MEMBER string_copy_ctor(StringBuffer *s,const StringBuffer *from){
    s->buffer.vtable=string_vtable;
    return string_assign(s,from);
}
static void string_release(StringBuffer *s,void *memory){
    if(s->release)s->release(memory);
    else free(memory);
}
void MEMBER string_destroy(StringBuffer *s){
    s->buffer.vtable=string_vtable;
    if(s->dynamic && s->buffer.base)string_release(s,s->buffer.base);
    buffer_destroy(&s->buffer);
}
void *MEMBER string_dispose(StringBuffer *s,unsigned flags){
    void *allocation=s;
    if(flags&2){
        size_t *count=(size_t*)s-1;
        allocation=count;
        for(size_t n=*count;n;--n)string_destroy(s+n-1);
    }else string_destroy(s);
    if(flags&1)free(allocation);
    return allocation;
}
#ifdef __i386__
void *MEMBER string_scalar_delete(StringBuffer *s,unsigned flags){
    string_destroy(s);
    if(flags&1)free(s);
    return s;
}
#endif
void MEMBER string_freeze(StringBuffer *s,int freeze){
    if(!s->fixed)s->dynamic=!freeze;
}
unsigned char *MEMBER string_str(StringBuffer *s){
    s->dynamic=0;
    return s->buffer.base;
}
Buffer *MEMBER string_setbuf(StringBuffer *s,unsigned char *unused,int increment){
    (void)unused;
    if(increment)s->increment=increment;
    return &s->buffer;
}
int MEMBER string_doallocate(StringBuffer *s){
    Buffer *b=&s->buffer;
    unsigned char *old=b->base;
    int used=buffer_blen(b);
    int step=s->increment>0?s->increment:1;
    if(s->fixed || used<0 || used>INT32_MAX-step)return -1;
    int size=used+step;
    unsigned char *next;
    if(s->allocate)next=s->allocate(size);
    else do{next=malloc((size_t)size);}while(!next && _callnewh((size_t)size));
    if(!next)return -1;
    if(used)memmove(next,old,(size_t)used);
    // 以保留區起點計算位移，即使配置器在 Win64 回傳相隔 4 GiB 的位址也能搬移。
    uintptr_t delta=(uintptr_t)next-(uintptr_t)old;
    if(used && delta){
        if(b->gend)buffer_setg(b,(unsigned char*)((uintptr_t)b->eback+delta),
            (unsigned char*)((uintptr_t)b->get+delta),(unsigned char*)((uintptr_t)b->gend+delta));
        if(b->pend){
            b->pbase=(unsigned char*)((uintptr_t)b->pbase+delta);
            b->put=(unsigned char*)((uintptr_t)b->put+delta);
            b->pend=(unsigned char*)((uintptr_t)b->pend+delta);
        }
    }
    string_release(s,old);
    buffer_setb(b,next,next+size,0);
    return 1;
}
int MEMBER string_overflow(StringBuffer *s,int c){
    Buffer *b=&s->buffer;
    if((uintptr_t)b->put>=(uintptr_t)b->pend){
        if(!s->dynamic || string_doallocate(s)==-1)return -1;
        if(!b->pend){
            unsigned char *start=buffer_offset(b->base,buffer_distance(b->eback,b->gend));
            buffer_setp(b,start,b->end);
        }else b->pend=b->end;
    }
    if(c!=-1)*b->put++=(unsigned char)c;
    return 1;
}
int MEMBER string_underflow(StringBuffer *s){
    Buffer *b=&s->buffer;
    if((uintptr_t)b->get>=(uintptr_t)b->gend && (uintptr_t)b->gend<(uintptr_t)b->put){
        uintptr_t pos=(uintptr_t)b->get-(uintptr_t)b->eback;
        buffer_setg(b,b->base,(unsigned char*)((uintptr_t)b->base+pos),b->put);
    }
    return (uintptr_t)b->get<(uintptr_t)b->gend?*b->get:-1;
}
static int64_t string_position(unsigned char *first,unsigned char *current,unsigned char *end,long off,int dir){
    if(dir<0 || dir>2)return -1;
    uintptr_t origin=(uintptr_t)(dir==0?first:dir==1?current:end);
    return (int64_t)(intptr_t)(origin-(uintptr_t)first)+off;
}
long MEMBER string_seekoff(StringBuffer *s,long off,int dir,int mode){
    Buffer *b=&s->buffer;
    int64_t pos=-1;
    if(mode&1){
        (void)string_underflow(s);
        pos=string_position(b->eback,b->get,b->gend,off,dir);
        if(pos<0 || pos>buffer_distance(b->eback,b->gend))return -1;
        if(b->gend)b->get=buffer_offset(b->eback,(int)pos);
    }
    if(mode&2){
        if(!b->pend && string_overflow(s,-1)==-1)return -1;
        pos=string_position(b->pbase,b->put,b->pend,off,dir);
        if(pos<0 || pos>INT32_MAX)return -1;
        if(pos>buffer_distance(b->pbase,b->pend)){
            if(!s->dynamic)return -1;
            if(pos>s->increment)s->increment=(int)pos;
            if(string_doallocate(s)==-1)return -1;
            b->pend=b->end;
        }
        b->put=buffer_offset(b->pbase,(int)pos);
    }
    return (long)pos;
}
// 字串串流沒有外部裝置，所有寫入都直接反映在保留區。
int MEMBER string_sync(StringBuffer *s){(void)s;return 0;}
