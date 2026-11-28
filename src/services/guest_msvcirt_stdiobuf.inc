// stdiobuf 借用系統 CRT 的 FILE；解構時同步串流，檔案仍由呼叫端關閉。
typedef struct LegacyFile {
    unsigned char *cursor;
    int count;
    unsigned char *base;
    int flags;
} LegacyFile;
typedef struct LegacyIoInfo {
    HANDLE handle;
    unsigned char flags,lookahead[3];
    unsigned extended;
    CRITICAL_SECTION critical;
} LegacyIoInfo;
typedef struct StdioBuffer {
    Buffer buffer;
    LegacyFile *file;
} StdioBuffer;
_Static_assert(sizeof(StdioBuffer)==(sizeof(void*)==8?144:80),"stdiobuf size");
_Static_assert(sizeof(LegacyIoInfo)==(sizeof(void*)==8?56:36),"ioinfo size");
_Static_assert(offsetof(LegacyFile,flags)==3*sizeof(void*),"FILE flags");
__declspec(dllimport) extern LegacyIoInfo *__pioinfo[];
__declspec(dllimport) extern LegacyIoInfo __badioinfo;
extern size_t __cdecl fread(void *,size_t,size_t,LegacyFile *);
extern size_t __cdecl fwrite(const void *,size_t,size_t,LegacyFile *);
extern int __cdecl fgetc(LegacyFile *);
extern int __cdecl fputc(int,LegacyFile *);
extern int __cdecl fseek(LegacyFile *,long,int);
extern long __cdecl ftell(LegacyFile *);
extern int __cdecl _fileno(LegacyFile *);
extern void *stdio_vtable[];

StdioBuffer *MEMBER stdio_file_ctor(StdioBuffer *s,LegacyFile *file){
    buffer_ctor(&s->buffer);
    s->buffer.vtable=stdio_vtable;
    s->buffer.unbuffered=1;
    s->file=file;
    return s;
}
StdioBuffer *MEMBER stdio_assign(StdioBuffer *s,const StdioBuffer *from){
    buffer_assign(&s->buffer,&from->buffer);
    s->file=from->file;
    return s;
}
StdioBuffer *MEMBER stdio_copy_ctor(StdioBuffer *s,const StdioBuffer *from){
    s->buffer.vtable=stdio_vtable;
    return stdio_assign(s,from);
}
LegacyFile *MEMBER stdio_stdiofile(StdioBuffer *s){return s->file;}

int MEMBER stdio_setrwbuf(StdioBuffer *s,int read_size,int write_size){
    Buffer *b=&s->buffer;
    if(read_size<0 || write_size<0)return 0;
    size_t total=(size_t)read_size+(size_t)write_size;
    b->unbuffered=total==0;
    if(!total)return 0;
    unsigned char *storage;
    do{storage=malloc(total);}while(!storage && _callnewh(total));
    if(!storage)return -1;
    unsigned char *middle=storage+read_size;
    buffer_setb(b,storage,storage+total,1);
    buffer_setg(b,read_size?storage:NULL,read_size?middle:NULL,read_size?middle:NULL);
    buffer_setp(b,write_size?middle:NULL,write_size?storage+total:NULL);
    return 1;
}
int MEMBER stdio_overflow(StdioBuffer *s,int c){
    Buffer *b=&s->buffer;
    if(buffer_allocate(b)==-1)return -1;
    if(!b->unbuffered){
        int pending=b->pend?buffer_out_waiting(b):0;
        if(pending>0){
            size_t written=fwrite(b->pbase,1,(size_t)pending,s->file);
            b->put-=written;
            if(written<(size_t)pending){
                memmove(b->pbase,b->pbase+written,(size_t)pending-written);
                return -1;
            }
        }
        if(!b->pend)buffer_setp(b,buffer_offset(b->base,buffer_blen(b)/2),b->end);
    }
    if(c==-1)return 1;
    if(!b->unbuffered && (uintptr_t)b->put<(uintptr_t)b->pend){
        *b->put++=(unsigned char)c;
        return 1;
    }
    return fputc(c,s->file);
}
int MEMBER stdio_underflow(StdioBuffer *s){
    Buffer *b=&s->buffer;
    if(buffer_allocate(b)==-1)return -1;
    if(b->unbuffered)return fgetc(s->file);
    if(!b->gend){
        unsigned char *middle=buffer_offset(b->base,buffer_blen(b)/2);
        buffer_setg(b,b->base,middle,middle);
        if(!middle)return fgetc(s->file);
    }
    if((uintptr_t)b->get>=(uintptr_t)b->gend){
        size_t capacity=(uintptr_t)b->gend-(uintptr_t)b->eback;
        size_t n=fread(b->eback,1,capacity,s->file);
        if(!n)return -1;
        b->get=b->gend-n;
        b->lookahead=-1;
        // 尾段短讀靠右排列，保留前端可回退的空間。
        if(b->get!=b->eback)memmove(b->get,b->eback,n);
    }
    return *b->get++;
}
long MEMBER stdio_seekoff(StdioBuffer *s,long offset,int direction,int which){
    (void)which;
    if(direction<0 || direction>2)return -1;
    (void)stdio_overflow(s,-1);
    if(fseek(s->file,offset,direction))return -1;
    return ftell(s->file);
}
int MEMBER stdio_pbackfail(StdioBuffer *s,int c){
    Buffer *b=&s->buffer;
    if((uintptr_t)b->get>(uintptr_t)b->eback){
        *--b->get=(unsigned char)c;
        return (signed char)c;
    }
    if(stdio_seekoff(s,-1,1,1)==-1)return -1;
    int available=buffer_in_avail(b);
    if(!b->unbuffered && available>0){
        memmove(b->get+1,b->get,(size_t)(available-1));
        *b->get=(unsigned char)c;
    }
    return c;
}
static unsigned lowio_flags(int fd){
    if((unsigned)fd>=8192 || !__pioinfo[(unsigned)fd/32])return __badioinfo.flags;
    return __pioinfo[(unsigned)fd/32][fd%32].flags;
}
static long long buffer_physical_unread(const Buffer *b,unsigned flags,int text_eof){
    long long count=buffer_in_avail(b);
    if(flags&0x80){
        for(const unsigned char *p=b->get;p<b->gend;++p)if(*p=='\n')++count;
        if(text_eof)++count;
    }
    return count;
}
int MEMBER stdio_sync(StdioBuffer *s){
    Buffer *b=&s->buffer;
    if(b->unbuffered)return 0;
    if(stdio_overflow(s,-1)==-1)return -1;
    int unread=buffer_in_avail(b);
    if(unread<=0)return 0;
    int fd=_fileno(s->file);
    long long rewind_bytes=buffer_physical_unread(b,lowio_flags(fd),(s->file->flags&0x2000)!=0);
    if(rewind_bytes>INT32_MAX || stdio_seekoff(s,-(long)rewind_bytes,1,1)==-1)return -1;
    b->get=b->gend;
    b->lookahead=-1;
    return 0;
}
void MEMBER stdio_destroy(StdioBuffer *s){
    s->buffer.vtable=stdio_vtable;
    (void)stdio_sync(s);
    buffer_destroy(&s->buffer);
}
void *MEMBER stdio_dispose(StdioBuffer *s,unsigned flags){
    void *allocation=s;
    if(flags&2){
        size_t *count=(size_t*)s-1;
        allocation=count;
        for(size_t n=*count;n;--n)stdio_destroy(s+n-1);
    }else stdio_destroy(s);
    if(flags&1)free(allocation);
    return allocation;
}
#ifdef __i386__
void *MEMBER stdio_scalar_delete(StdioBuffer *s,unsigned flags){
    stdio_destroy(s);
    if(flags&1)free(s);
    return s;
}
#endif
