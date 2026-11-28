// 舊版 iostream 的 ios 與 streambuf 物件。欄位直接位於客體記憶體中。
#include <windows.h>
#include <stddef.h>
#include <float.h>
#include <stdint.h>

#ifdef _WIN64
#define MEMBER
#else
#define MEMBER __attribute__((thiscall))
#endif

typedef struct Buffer {
    void **vtable;
    int owned,unbuffered,lookahead;
    unsigned char *base,*end;
    unsigned char *pbase,*put,*pend;
    unsigned char *eback,*get,*gend;
    int lock_count;
    CRITICAL_SECTION lock;
} Buffer;

typedef struct Ios {
    void **vtable;
    Buffer *buffer;
    unsigned state;
    int reserved[4];
    int delete_buffer;
    void *tie;
    long flags;
    int precision;
    char fill;
    int width;
    int lock_count;
    CRITICAL_SECTION lock;
} Ios;

_Static_assert(offsetof(Ios,lock)==(sizeof(void*)==8?72:56),"ios lock");
_Static_assert(sizeof(Ios)==(sizeof(void*)==8?112:80),"ios size");
_Static_assert(offsetof(Buffer,lock_count)==(sizeof(void*)==8?88:48),"streambuf lock count");
extern void *ios_vtable[];
extern void __cdecl free(void *);
const long ios_adjustfield=0x0e,ios_basefield=0x70,ios_floatfield=0x1800;
extern LONG ios_lock_refs;
extern CRITICAL_SECTION ios_global_lock;
int ios_index=-1;
unsigned ios_last_bit=0x8000;
extern long ios_words[8];

typedef void *(MEMBER *DeletingDestructor)(void *,unsigned);
#include "guest_msvcirt_streambuf.inc"
#include "guest_msvcirt_strstreambuf.inc"
#include "guest_msvcirt_stdiobuf.inc"

static void drop_buffer(Ios *self){
    if(self->delete_buffer && self->buffer)
        ((DeletingDestructor)self->buffer->vtable[0])(self->buffer,1);
}
static void construct_lock(Ios *self){
    self->lock_count=-1;
    InitializeCriticalSection(&self->lock);
    if(InterlockedIncrement(&ios_lock_refs)==1)InitializeCriticalSection(&ios_global_lock);
}
Ios *MEMBER ios_buffer_ctor(Ios *self,Buffer *buffer){
    self->vtable=ios_vtable;
    self->buffer=buffer;
    self->state=buffer?0:4;
    self->reserved[0]=self->reserved[1]=0;
    self->delete_buffer=0;
    self->tie=NULL;
    self->flags=0;
    self->precision=6;
    self->fill=' ';
    self->width=0;
    construct_lock(self);
    return self;
}
Ios *MEMBER ios_ctor(Ios *self){return ios_buffer_ctor(self,NULL);}
Ios *MEMBER ios_assign(Ios *self,const Ios *other){
    self->tie=other->tie;
    self->flags=other->flags;
    self->precision=(signed char)other->precision;
    self->fill=other->fill;
    self->width=(signed char)other->width;
    self->state=other->state|(self->buffer?0U:4U);
    return self;
}
Ios *MEMBER ios_copy(Ios *self,const Ios *other){
    self->vtable=ios_vtable;
    self->buffer=NULL;
    self->delete_buffer=0;
    ios_assign(self,other);
    construct_lock(self);
    return self;
}
void MEMBER ios_init(Ios *self,Buffer *buffer){
    drop_buffer(self);
    self->buffer=buffer;
    self->state=buffer?(self->state&~4U):(self->state|4U);
}
void MEMBER ios_destroy(Ios *self){
    self->vtable=ios_vtable;
    self->lock_count=-1;
    if(InterlockedDecrement(&ios_lock_refs)==0)DeleteCriticalSection(&ios_global_lock);
    DeleteCriticalSection(&self->lock);
    if(self->delete_buffer){
        drop_buffer(self);
        self->buffer=NULL;
    }
    self->state=4;
}
void *MEMBER ios_dispose(Ios *self,unsigned flags){
    void *allocation=self;
    if(flags&2){
        size_t *header=(size_t*)self-1;
        allocation=header;
        for(size_t n=*header;n;--n)ios_destroy(self+n-1);
    }else ios_destroy(self);
    if(flags&1)free(allocation);
    return allocation;
}

#ifdef __i386__
void *MEMBER ios_scalar_delete(Ios *self,unsigned flags){
    ios_destroy(self);
    if(flags&1)free(self);
    return self;
}
#endif

#define FIELD_ACCESS(name,type,field) \
    type MEMBER ios_##name##_get(const Ios *self){return self->field;} \
    type MEMBER ios_##name##_set(Ios *self,type value){type old=self->field;self->field=value;return old;}
FIELD_ACCESS(tie,void*,tie)
FIELD_ACCESS(flags,long,flags)
FIELD_ACCESS(fill,char,fill)
FIELD_ACCESS(precision,int,precision)
FIELD_ACCESS(width,int,width)

Buffer *MEMBER ios_buffer(const Ios *self){return self->buffer;}
int MEMBER ios_delbuf_get(const Ios *self){return self->delete_buffer;}
void MEMBER ios_delbuf_set(Ios *self,int value){self->delete_buffer=value;}
unsigned MEMBER ios_state(const Ios *self){return self->state;}
int MEMBER ios_bad(const Ios *self){return self->state&4;}
int MEMBER ios_eof(const Ios *self){return self->state&1;}
int MEMBER ios_fail(const Ios *self){return self->state&6;}
int MEMBER ios_good(const Ios *self){return self->state==0;}
Ios *MEMBER ios_to_pointer(Ios *self){return ios_fail(self)?NULL:self;}

// ios 的六個 lock 方法在 Win32 以 cdecl 顯式傳入 this，streambuf 則使用 ECX。
void __cdecl ios_lock(Ios *self){if(self->lock_count<0)EnterCriticalSection(&self->lock);}
void __cdecl ios_unlock(Ios *self){if(self->lock_count<0)LeaveCriticalSection(&self->lock);}
void MEMBER buffer_lock(Buffer *self){if(self->lock_count<0)EnterCriticalSection(&self->lock);}
void MEMBER buffer_unlock(Buffer *self){if(self->lock_count<0)LeaveCriticalSection(&self->lock);}
void __cdecl ios_lockbuf(Ios *self){buffer_lock(self->buffer);}
void __cdecl ios_unlockbuf(Ios *self){buffer_unlock(self->buffer);}
void MEMBER buffer_setlock(Buffer *self){self->lock_count=(int)((unsigned)self->lock_count-1);}
void MEMBER buffer_clrlock(Buffer *self){if(self->lock_count<=0)++self->lock_count;}
void __cdecl ios_setlock(Ios *self){
    self->lock_count=(int)((unsigned)self->lock_count-1);
    if(self->buffer)buffer_setlock(self->buffer);
}
void __cdecl ios_clrlock(Ios *self){
    if(self->lock_count<=0)++self->lock_count;
    if(self->buffer)buffer_clrlock(self->buffer);
}
CRITICAL_SECTION *MEMBER ios_lockptr(Ios *self){return &self->lock;}
CRITICAL_SECTION *MEMBER buffer_lockptr(Buffer *self){return &self->lock;}
void __cdecl ios_lockc(void){EnterCriticalSection(&ios_global_lock);}
void __cdecl ios_unlockc(void){LeaveCriticalSection(&ios_global_lock);}
void MEMBER ios_clear(Ios *self,unsigned value){
    ios_lock(self);self->state=value;ios_unlock(self);
}
long MEMBER ios_setf_mask(Ios *self,long value,long mask){
    ios_lock(self);
    long previous=self->flags;
    self->flags=(previous&~mask)|(value&mask);
    ios_unlock(self);
    return previous;
}
long MEMBER ios_setf(Ios *self,long value){return ios_setf_mask(self,value,value);}
long MEMBER ios_unsetf(Ios *self,long value){return ios_setf_mask(self,0,value);}

// iword 與 pword 共用八個 32 位元槽，包含 Win64 的四位元組步距。
void *MEMBER ios_word(const Ios *self,int index){
    (void)self;
    return (void*)((uintptr_t)ios_words+(uintptr_t)(intptr_t)index*sizeof(long));
}
int __cdecl ios_xalloc(void){
    ios_lockc();
    int result=ios_index<7?++ios_index:-1;
    ios_unlockc();
    return result;
}
long __cdecl ios_bitalloc(void){
    ios_lockc();
    unsigned result=ios_last_bit*=2;
    ios_unlockc();
    return (long)result;
}
void __cdecl crt_lock(CRITICAL_SECTION *lock){EnterCriticalSection(lock);}
void __cdecl crt_unlock(CRITICAL_SECTION *lock){LeaveCriticalSection(lock);}

static void *stream_allocate(size_t size){
    void *p;
    do{p=malloc(size);}while(!p && _callnewh(size));
    return p;
}
#include "guest_msvcirt_exception.inc"
#include "guest_msvcirt_filebuf.inc"
#include "guest_msvcirt_ostream.inc"
#include "guest_msvcirt_istream.inc"
#include "guest_msvcirt_iostream.inc"
#include "guest_msvcirt_file_streams.inc"
#include "guest_msvcirt_memory_streams.inc"

extern void MEMBER destroy_type(void *);
void *MEMBER ios_type_dispose(void *self,unsigned flags){
    void *allocation=self;
    if(flags&2){
        size_t *header=(size_t*)self-1;
        allocation=header;
        for(size_t n=*header;n;--n)destroy_type((char*)self+(n-1)*3*sizeof(void*));
    }else destroy_type(self);
    if(flags&1)free(allocation);
    return allocation;
}
#include "guest_msvcirt_standard.inc"
BOOL WINAPI DllMain(HINSTANCE module,DWORD reason,LPVOID reserved){
    (void)module;(void)reserved;
    if(reason==DLL_PROCESS_ATTACH)standard_attach();
    if(reason==DLL_PROCESS_DETACH)standard_detach();
    return TRUE;
}
