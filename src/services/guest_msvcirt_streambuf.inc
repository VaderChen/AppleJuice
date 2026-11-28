// 舊 iostream 的 streambuf 將保留區、讀取區與寫入區分開維護。
extern void *buffer_vtable[];
extern void * __cdecl malloc(size_t);
extern int __cdecl _write(int,const void *,unsigned);
extern int __cdecl sprintf_s(char *,size_t,const char *,...);
extern int __cdecl _callnewh(size_t);
extern void * __cdecl memmove(void *,const void *,size_t);

typedef int (MEMBER *BufferQuery)(Buffer *);
typedef int (MEMBER *BufferCharacter)(Buffer *,int);
typedef long (MEMBER *BufferSeek)(Buffer *,long,int,int);
typedef int (MEMBER *BufferGet)(Buffer *,char *,int);
typedef int (MEMBER *BufferPut)(Buffer *,const char *,int);
enum { BufSeek=3,BufPut=5,BufGet=6,BufOverflow=7,BufUnderflow=8,BufPutback=9,BufAllocate=10 };

static unsigned char *buffer_offset(unsigned char *p,int n){
    return (unsigned char*)((uintptr_t)p+(uintptr_t)(intptr_t)n);
}
static int buffer_distance(const unsigned char *first,const unsigned char *limit){
    return (uintptr_t)limit>(uintptr_t)first?(int)((uintptr_t)limit-(uintptr_t)first):0;
}
static Buffer *buffer_construct(Buffer *s,unsigned char *base,int count,int unbuffered){
    s->vtable=buffer_vtable;s->owned=0;s->unbuffered=unbuffered;s->lookahead=-1;
    s->base=base;s->end=base?(unsigned char*)((uintptr_t)base+(unsigned)count):NULL;
    s->pbase=s->put=s->pend=NULL;
    s->eback=s->get=s->gend=NULL;
    s->lock_count=-1;InitializeCriticalSection(&s->lock);
    return s;
}
Buffer *MEMBER buffer_ctor(Buffer *s){return buffer_construct(s,NULL,0,0);}
Buffer *MEMBER buffer_reserve_ctor(Buffer *s,unsigned char *base,int count){
    return buffer_construct(s,count?base:NULL,count,!base || !count);
}
Buffer *MEMBER buffer_assign(Buffer *s,const Buffer *from){
    // 此 ABI 的複製是淺複製；指派保留目的物的虛擬表。
    s->owned=from->owned;s->unbuffered=from->unbuffered;s->lookahead=from->lookahead;
    s->base=from->base;s->end=from->end;
    s->pbase=from->pbase;s->put=from->put;s->pend=from->pend;
    s->eback=from->eback;s->get=from->get;s->gend=from->gend;
    s->lock_count=from->lock_count;s->lock=from->lock;
    return s;
}
Buffer *MEMBER buffer_copy_ctor(Buffer *s,const Buffer *from){
    s->vtable=buffer_vtable;return buffer_assign(s,from);
}
void MEMBER buffer_destroy(Buffer *s){
    s->vtable=buffer_vtable;DeleteCriticalSection(&s->lock);
    if(s->owned && s->base)free(s->base);
}
void *MEMBER buffer_dispose(Buffer *s,unsigned flags){
    void *allocation=s;
    if(flags&2){
        size_t *header=(size_t*)s-1;
        allocation=header;
        for(size_t n=*header;n;--n)buffer_destroy(s+n-1);
    }else buffer_destroy(s);
    if(flags&1)free(allocation);
    return allocation;
}
#ifdef __i386__
void *MEMBER buffer_scalar_delete(Buffer *s,unsigned flags){
    buffer_destroy(s);if(flags&1)free(s);
    return s;
}
#endif

#define BUFFER_POINTER(name,field) unsigned char *MEMBER buffer_##name(const Buffer *s){return s->field;}
BUFFER_POINTER(base,base)
BUFFER_POINTER(ebuf,end)
BUFFER_POINTER(pbase,pbase)
BUFFER_POINTER(pptr,put)
BUFFER_POINTER(epptr,pend)
BUFFER_POINTER(eback,eback)
BUFFER_POINTER(gptr,get)
BUFFER_POINTER(egptr,gend)
#undef BUFFER_POINTER
int MEMBER buffer_blen(const Buffer *s){return buffer_distance(s->base,s->end);}
int MEMBER buffer_in_avail(const Buffer *s){return buffer_distance(s->get,s->gend);}
int MEMBER buffer_out_waiting(const Buffer *s){return buffer_distance(s->pbase,s->put);}
void MEMBER buffer_pbump(Buffer *s,int n){if(s->pend)s->put=buffer_offset(s->put,n);}
void MEMBER buffer_gbump(Buffer *s,int n){if(s->gend)s->get=buffer_offset(s->get,n);}
void MEMBER buffer_setp(Buffer *s,unsigned char *first,unsigned char *end){
    s->pbase=s->put=first;s->pend=end;
}
void MEMBER buffer_setg(Buffer *s,unsigned char *base,unsigned char *current,unsigned char *end){
    s->eback=base;s->get=current;s->gend=end;s->lookahead=-1;
}
void MEMBER buffer_setb(Buffer *s,unsigned char *first,unsigned char *end,int owned){
    if(s->owned && s->base)free(s->base);
    s->base=first;s->end=end;s->owned=owned;
}
Buffer *MEMBER buffer_setbuf(Buffer *s,unsigned char *base,int count){
    if(s->base)return NULL;
    s->unbuffered=!base || !count;
    if(!s->unbuffered){s->base=base;s->end=(unsigned char*)((uintptr_t)base+(unsigned)count);}
    return s;
}
int MEMBER buffer_unbuffered_get(const Buffer *s){return s->unbuffered;}
void MEMBER buffer_unbuffered_set(Buffer *s,int value){s->unbuffered=value;}
int MEMBER buffer_doallocate(Buffer *s){
    unsigned char *p;
    do{p=malloc(512);}while(!p && _callnewh(512));
    if(!p)return -1;
    buffer_setb(s,p,p+512,1);return 1;
}
int MEMBER buffer_allocate(Buffer *s){
    if(s->unbuffered || s->base)return 0;
    return ((BufferQuery)s->vtable[BufAllocate])(s)==-1?-1:1;
}
int MEMBER buffer_sync(Buffer *s){
    return (uintptr_t)s->get<(uintptr_t)s->gend || (uintptr_t)s->put>(uintptr_t)s->pbase?-1:0;
}
// 基底的 seekoff 無定位裝置；seekpos 交給衍生類別的 seekoff 處理。
long MEMBER buffer_seekoff(Buffer *s,long offset,int direction,int which){
    (void)s;(void)offset;(void)direction;(void)which;return -1;
}
long MEMBER buffer_seekpos(Buffer *s,long pos,int which){
    return ((BufferSeek)s->vtable[BufSeek])(s,pos,0,which);
}
static int buffer_underflow(Buffer *s){return ((BufferQuery)s->vtable[BufUnderflow])(s);}
int MEMBER buffer_sgetc(Buffer *s){
    if(!s->unbuffered)return buffer_underflow(s);
    if(s->lookahead==-1)s->lookahead=buffer_underflow(s);
    return s->lookahead;
}
int MEMBER buffer_sbumpc(Buffer *s){
    if(s->unbuffered){
        int c=s->lookahead;
        if(c==-1)return buffer_underflow(s);
        s->lookahead=-1;return c;
    }
    int c=(uintptr_t)s->get<(uintptr_t)s->gend?*s->get:buffer_underflow(s);
    s->get=buffer_offset(s->get,1);
    return c;
}
int MEMBER buffer_snextc(Buffer *s){
    if(s->unbuffered){
        if(s->lookahead==-1)(void)buffer_underflow(s);
        return s->lookahead=buffer_underflow(s);
    }
    if(!s->gend || (uintptr_t)s->get>=(uintptr_t)s->gend)(void)buffer_underflow(s);
    s->get=buffer_offset(s->get,1);
    return (uintptr_t)s->get<(uintptr_t)s->gend?*s->get:buffer_underflow(s);
}
void MEMBER buffer_stossc(Buffer *s){
    if(s->unbuffered){(void)buffer_sbumpc(s);return;}
    if((uintptr_t)s->get>=(uintptr_t)s->gend)(void)buffer_underflow(s);
    if((uintptr_t)s->get<(uintptr_t)s->gend)++s->get;
}
int MEMBER buffer_pbackfail(Buffer *s,int c){
    if((uintptr_t)s->get>(uintptr_t)s->eback){
        *--s->get=(unsigned char)c;return (signed char)c;
    }
    if(((BufferSeek)s->vtable[BufSeek])(s,-1,1,1)==-1)return -1;
    int room=buffer_in_avail(s);
    if(!s->unbuffered && room>0){
        memmove(s->get+1,s->get,(size_t)(room-1));*s->get=(unsigned char)c;
    }
    return c;
}
int MEMBER buffer_sputbackc(Buffer *s,signed char c){
    if((uintptr_t)s->get<=(uintptr_t)s->eback)return ((BufferCharacter)s->vtable[BufPutback])(s,c);
    *--s->get=(unsigned char)c;return c;
}
int MEMBER buffer_sputc(Buffer *s,int c){
    if((uintptr_t)s->put>=(uintptr_t)s->pend)return ((BufferCharacter)s->vtable[BufOverflow])(s,c);
    *s->put++=(unsigned char)c;return (unsigned char)c;
}
int MEMBER buffer_xsputn(Buffer *s,const char *text,int count){
    int n=0;
    while(n<count){
        unsigned char c=(unsigned char)text[n];
        if(!s->unbuffered && (uintptr_t)s->put<(uintptr_t)s->pend)*s->put++=c;
        else if(((BufferCharacter)s->vtable[BufOverflow])(s,c)==-1)break;
        ++n;
    }
    return n;
}
int MEMBER buffer_xsgetn(Buffer *s,char *text,int count){
    int n=0;
    if(s->unbuffered){
        if(s->lookahead==-1)s->lookahead=buffer_underflow(s);
        while(n<count && s->lookahead!=-1){
            text[n++]=(char)s->lookahead;s->lookahead=buffer_underflow(s);
        }
    }else{
        while(n<count && buffer_underflow(s)!=-1){
            int take=buffer_in_avail(s);
            if(take>count-n)take=count-n;
            if(take>0){(void)memcpy_s(text+n,(size_t)(count-n),s->get,(size_t)take);s->get+=take;n+=take;}
        }
    }
    return n;
}
int MEMBER buffer_sgetn(Buffer *s,char *text,int count){return ((BufferGet)s->vtable[BufGet])(s,text,count);}
int MEMBER buffer_sputn(Buffer *s,const char *text,int count){return ((BufferPut)s->vtable[BufPut])(s,text,count);}
void MEMBER buffer_dbp(Buffer *s){
    char text[256];
    int n=s->unbuffered?sprintf_s(text,sizeof(text),"\nSTREAMBUF DEBUG INFO: this=%p, unbuffered\n",(void*)s):
        sprintf_s(text,sizeof(text),"\nSTREAMBUF DEBUG INFO: this=%p, _fAlloc=%d\n  base()=%p, ebuf()=%p,  blen()=%d\n pbase()=%p, pptr()=%p, epptr()=%p\n eback()=%p, gptr()=%p, egptr()=%p\n",
                  (void*)s,s->owned,s->base,s->end,buffer_blen(s),s->pbase,s->put,s->pend,s->eback,s->get,s->gend);
    if(n>0)_write(1,text,(unsigned)n);
}
