// 舊 iostream 的 filebuf 以 CRT 描述元共用沙箱檔案、分享模式及文字轉換狀態。
typedef struct FileBuffer {
    Buffer buffer;
    int fd,close_on_destroy;
} FileBuffer;
_Static_assert(sizeof(FileBuffer)==(sizeof(void*)==8?144:84),"filebuf size");
extern void *file_vtable[];
extern int __cdecl _sopen(const char *,int,int,...);
extern int __cdecl _close(int);
extern int __cdecl _read(int,void *,unsigned);
extern long __cdecl _lseek(int,long,int);
extern int __cdecl _setmode(int,int);

const int file_binary=0x8000,file_text=0x4000,file_openprot=0644;
const int file_sh_none=0x800,file_sh_read=0xa00,file_sh_write=0xc00;
enum {FileIn=1,FileOut=2,FileAtEnd=4,FileAppend=8,FileTrunc=16,
      FileNoCreate=32,FileNoReplace=64,FileBinary=128};

FileBuffer *MEMBER file_fd_ctor(FileBuffer *s,int fd){
    buffer_ctor(&s->buffer);
    s->buffer.vtable=file_vtable;
    s->fd=fd;
    s->close_on_destroy=0;
    return s;
}
FileBuffer *MEMBER file_ctor(FileBuffer *s){return file_fd_ctor(s,-1);}
Buffer *MEMBER file_setbuf(FileBuffer *s,unsigned char *storage,int size){
    Buffer *b=&s->buffer;
    buffer_lock(b);
    int allowed=s->fd==-1 || !b->end;
    if(allowed){
        if(storage && size>0)buffer_setb(b,storage,storage+size,0);
        else b->unbuffered=1;
    }
    buffer_unlock(b);
    return allowed?b:NULL;
}
FileBuffer *MEMBER file_storage_ctor(FileBuffer *s,int fd,unsigned char *storage,int size){
    file_ctor(s);
    file_setbuf(s,storage,size);
    s->fd=fd;
    return s;
}
FileBuffer *MEMBER file_assign(FileBuffer *s,const FileBuffer *other){
    buffer_assign(&s->buffer,&other->buffer);
    s->fd=other->fd;
    s->close_on_destroy=other->close_on_destroy;
    return s;
}
FileBuffer *MEMBER file_copy_ctor(FileBuffer *s,const FileBuffer *other){
    s->buffer.vtable=file_vtable;
    return file_assign(s,other);
}
int MEMBER file_fd(const FileBuffer *s){return s->fd;}
int MEMBER file_is_open(const FileBuffer *s){return s->fd!=-1;}

static void file_reserve(FileBuffer *s){
    Buffer *b=&s->buffer;
    if(s->fd!=-1 && !b->unbuffered && !b->end && buffer_doallocate(b)==-1)b->unbuffered=1;
}
FileBuffer *MEMBER file_attach(FileBuffer *s,int fd){
    Buffer *b=&s->buffer;
    buffer_lock(b);
    int allowed=s->fd==-1;
    if(allowed){
        s->fd=fd;
        s->close_on_destroy=0;
        file_reserve(s);
    }
    buffer_unlock(b);
    return allowed?s:NULL;
}
int MEMBER file_sync(FileBuffer *s){
    Buffer *b=&s->buffer;
    if(s->fd==-1)return -1;
    if(b->unbuffered)return 0;
    int pending=buffer_out_waiting(b);
    if(pending>0){
        int written=_write(s->fd,b->pbase,(unsigned)pending);
        if(written!=pending){
            if(written>0){
                b->put-=written;
                memmove(b->pbase,b->pbase+written,(size_t)(pending-written));
            }
            return -1;
        }
    }
    buffer_setp(b,NULL,NULL);
    if(buffer_in_avail(b)>0){
        unsigned flags=lowio_flags(s->fd);
        long long bytes=buffer_physical_unread(b,flags,(flags&2)!=0);
        if(bytes>INT32_MAX || _lseek(s->fd,-(long)bytes,1)==-1)return -1;
    }
    buffer_setg(b,NULL,NULL,NULL);
    return 0;
}
int MEMBER file_overflow(FileBuffer *s,int c){
    Buffer *b=&s->buffer;
    if(buffer_allocate(b)==-1 || file_sync(s)==-1)return -1;
    if(!b->unbuffered)buffer_setp(b,b->base,b->end);
    if(c!=-1){
        unsigned char byte=(unsigned char)c;
        if(!b->unbuffered && (uintptr_t)b->put<(uintptr_t)b->pend)*b->put++=byte;
        else if(_write(s->fd,&byte,1)!=1)return -1;
    }
    return 1;
}
int MEMBER file_underflow(FileBuffer *s){
    Buffer *b=&s->buffer;
    if(buffer_in_avail(b)>0)return *b->get;
    if(buffer_allocate(b)==-1 || file_sync(s)==-1)return -1;
    if(b->unbuffered){
        unsigned char byte;
        return _read(s->fd,&byte,1)==1?byte:-1;
    }
    int n=_read(s->fd,b->base,(unsigned)buffer_blen(b));
    if(n<=0)return -1;
    buffer_setg(b,b->base,b->base,b->base+n);
    return *b->get;
}
long MEMBER file_seekoff(FileBuffer *s,long offset,int direction,int which){
    (void)which;
    if(direction<0 || direction>2 || file_sync(s)==-1)return -1;
    return _lseek(s->fd,offset,direction);
}
static int file_virtual_sync(FileBuffer *s){
    return ((BufferQuery)s->buffer.vtable[1])(&s->buffer);
}
FileBuffer *MEMBER file_close(FileBuffer *s){
    Buffer *b=&s->buffer;
    buffer_lock(b);
    FileBuffer *result=NULL;
    if(s->fd!=-1){
        int sync=file_virtual_sync(s);
        if(_close(s->fd)==0){
            // 描述元已釋放，即使先前寫入失敗，也不可在重試時關到別人的檔案。
            s->fd=-1;
            s->close_on_destroy=0;
            buffer_setp(b,NULL,NULL);
            buffer_setg(b,NULL,NULL,NULL);
            if(sync!=-1)result=s;
        }
    }
    buffer_unlock(b);
    return result;
}
int MEMBER file_setmode(FileBuffer *s,int mode){
    if(mode!=file_binary && mode!=file_text)return -1;
    buffer_lock(&s->buffer);
    int result=-1;
    if(s->fd!=-1 && file_virtual_sync(s)!=-1)result=_setmode(s->fd,mode);
    buffer_unlock(&s->buffer);
    return result;
}
FileBuffer *MEMBER file_open(FileBuffer *s,const char *path,int mode,int protection){
    if(mode&(FileAppend|FileTrunc))mode|=FileOut;
    if(!(mode&(FileIn|FileOut)))return NULL;
    int flags=mode&FileBinary?file_binary:file_text;
    if(!(mode&FileNoCreate))flags|=0x100;
    if(mode&FileNoReplace)flags|=0x400;
    if(mode&FileAppend)flags|=8;
    if((mode&FileOut) && !(mode&(FileIn|FileAtEnd|FileAppend|FileNoReplace)))mode|=FileTrunc;
    if(mode&FileTrunc)flags|=0x200;
    if(mode&FileOut)flags|=mode&FileIn?2:1;
    int sharing=0x40;
    switch(protection&0xe00){
    case 0x800:sharing=0x10;break;
    case 0xa00:sharing=0x20;break;
    case 0xc00:sharing=0x30;break;
    }
    Buffer *b=&s->buffer;
    buffer_lock(b);
    FileBuffer *result=NULL;
    if(s->fd==-1){
        s->fd=_sopen(path,flags,sharing,0600);
        if(s->fd!=-1){
            s->close_on_destroy=1;
            file_reserve(s);
            if((mode&FileAtEnd) && ((BufferSeek)b->vtable[BufSeek])(b,0,2,mode)==-1)file_close(s);
            else result=s;
        }
    }
    buffer_unlock(b);
    return result;
}
void MEMBER file_destroy(FileBuffer *s){
    Buffer *b=&s->buffer;
    b->vtable=file_vtable;
    buffer_lock(b);
    if(s->close_on_destroy)(void)file_close(s);
    else (void)file_sync(s);
    buffer_unlock(b);
    buffer_destroy(b);
}
void *MEMBER file_dispose(FileBuffer *s,unsigned flags){
    void *allocation=s;
    if(flags&2){
        size_t *count=(size_t*)s-1;
        allocation=count;
        for(size_t n=*count;n;--n)file_destroy(s+n-1);
    }else file_destroy(s);
    if(flags&1)free(allocation);
    return allocation;
}
#ifdef __i386__
void *MEMBER file_scalar_delete(FileBuffer *s,unsigned flags){
    file_destroy(s);
    if(flags&1)free(s);
    return s;
}
#endif
