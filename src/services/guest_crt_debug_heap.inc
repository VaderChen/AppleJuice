/* Win32 偵錯 CRT。配置資料與保護區都在客體的程序堆積，串列受 CRT heap lock 保護。 */
IMPORT void *__stdcall GetProcessHeap(void);
IMPORT void *__stdcall HeapAlloc(void *, unsigned, Size);
IMPORT void *__stdcall HeapReAlloc(void *, unsigned, void *, Size);
IMPORT int __stdcall HeapFree(void *, unsigned, void *);
IMPORT Size __stdcall HeapSize(void *, unsigned, const void *);
IMPORT int __stdcall HeapValidate(void *, unsigned, const void *);
IMPORT void __stdcall DebugBreak(void);
IMPORT int __cdecl _snprintf(char *,Size,const char *,...);
IMPORT int __stdcall IsBadReadPtr(const void *,Size);
IMPORT int __stdcall IsBadWritePtr(void *,Size);
IMPORT void __cdecl _lock(int);
IMPORT void __cdecl _unlock(int);

typedef struct DebugBlock {
    struct DebugBlock *next, *prev;
    const char *file;
    int line;
    Size size;
    int use;
    long request;
    unsigned char gap[4];
} DebugBlock;
typedef struct {
    DebugBlock *head;
    Size counts[5], sizes[5], peak, total;
} DebugSnapshot;
_Static_assert(sizeof(DebugBlock)==32 && sizeof(DebugSnapshot)==52,"Win32 CRT debug ABI");
enum { dbg_normal=1, dbg_crt=2, dbg_ignore=3, dbg_client=4, heap_lock=4 };
enum { dbg_clean=0xcd, dbg_dead=0xdd, dbg_guard=0xfd };

typedef int (__cdecl *DebugAllocHook)(int,void *,Size,int,long,const unsigned char *,int);
typedef void (__cdecl *DebugDumpClient)(void *,Size);
typedef void (__cdecl *DebugVisit)(void *,void *);
static int __cdecl dbg_default_hook(int operation,void *data,Size size,int use,long request,const unsigned char *file,int line) {
    (void)operation;(void)data;(void)size;(void)use;(void)request;(void)file;(void)line;
    return 1;
}
static struct {
    DebugBlock *head;
    Size blocks, current, peak, total;
    unsigned next_request, operations;
    DebugAllocHook alloc_hook;
    DebugDumpClient dump_client;
} dbg_heap __attribute__((section(".data"))) = {.next_request=1,.alloc_hook=dbg_default_hook};

/* 宿主在映射時寫入內建 DLL 的可寫資料匯出位址，使靜態匯入與存取函式共用同一格。 */
ENTRY long *const volatile debug_break_cell = 0;
ENTRY int *const volatile debug_flag_cell = 0;

static int dbg_walk(DebugSnapshot *snap);
static void dbg_check_interval(void) {
    unsigned flags=(unsigned)*debug_flag_cell;
    if(!(flags&1)) return;
    unsigned interval=(flags&4)?1:flags>>16;
    if(interval && ++dbg_heap.operations>=interval) {
        dbg_heap.operations=0;
        if(!HeapValidate(GetProcessHeap(),0,0) || !dbg_walk(0)) debug_report(report_warning,0,0,0,"CRT debug heap: integrity check failed\n");
    }
}
static void dbg_fill(void *data,Size size,unsigned char byte) {
    unsigned char *p=data;
    while(size--) *p++=byte;
}
static int dbg_valid_use(int use) {
    return use==dbg_normal || use==dbg_ignore || (unsigned short)use==dbg_crt || (unsigned short)use==dbg_client;
}
static int dbg_has_header(void *heap,DebugBlock *b) {
    if(!HeapValidate(heap,0,b)) return 0;
    Size physical=HeapSize(heap,0,b);
    return physical!=(Size)-1 && physical>=sizeof(*b)+4 && b->size<=physical-sizeof(*b)-4;
}
static int dbg_guards(DebugBlock *b) {
    const unsigned char *end=(const unsigned char *)(b+1)+b->size;
    for(unsigned i=0;i<4;++i) if(b->gap[i]!=dbg_guard || end[i]!=dbg_guard) return 0;
    return 1;
}
/* 檢查整條鏈時先驗證 base 與長度，再碰使用者可能改壞的欄位。 */
static DebugBlock *dbg_find(void *heap,const void *p) {
    DebugBlock *b=dbg_heap.head;
    for(Size left=dbg_heap.blocks;b && left;--left,b=b->next) {
        if(!dbg_has_header(heap,b)) break;
        if(b+1==p) return b;
    }
    return 0;
}
static void dbg_mark_size(DebugBlock *b,Size size,Size old) {
    unsigned char *data=(unsigned char *)(b+1);
    if(size>old) dbg_fill(data+old,size-old,dbg_clean);
    dbg_fill(data+size,4,dbg_guard);
    dbg_fill(b->gap,4,dbg_guard);
    b->size=size;
}
static void dbg_account(Size old,Size size) {
    dbg_heap.current=dbg_heap.current-old+size;
    if(dbg_heap.current>dbg_heap.peak) dbg_heap.peak=dbg_heap.current;
    Size previous=dbg_heap.total-old;
    dbg_heap.total=size>(Size)-1-previous?(Size)-1:previous+size;
}
static void dbg_link(DebugBlock *b) {
    b->prev=0;
    b->next=dbg_heap.head;
    if(b->next) b->next->prev=b;
    dbg_heap.head=b;
    ++dbg_heap.blocks;
}
static void dbg_unlink(DebugBlock *b) {
    if(b->prev) b->prev->next=b->next; else dbg_heap.head=b->next;
    if(b->next) b->next->prev=b->prev;
    --dbg_heap.blocks;
}
static int dbg_request(void) {
    unsigned request=dbg_heap.next_request++;
    if((long)request==*debug_break_cell) DebugBreak();
    return (int)request;
}
ENTRY DebugAllocHook debug_set_alloc_hook(DebugAllocHook hook) {
    _lock(heap_lock);
    DebugAllocHook old=dbg_heap.alloc_hook;dbg_heap.alloc_hook=hook;
    _unlock(heap_lock);return old;
}
ENTRY DebugDumpClient debug_set_dump_client(DebugDumpClient client) {
    _lock(heap_lock);
    DebugDumpClient old=dbg_heap.dump_client;dbg_heap.dump_client=client;
    _unlock(heap_lock);return old;
}
/* 在客體配置器外先保留序號，回呼重新配置時仍有唯一的 request。 */
static int dbg_begin(int operation,Size size,int use,const char *file,int line,long *request) {
    _lock(heap_lock);
    *request=dbg_request();
    DebugAllocHook hook=dbg_heap.alloc_hook;
    _unlock(heap_lock);
    if(hook && !hook(operation,0,size,use,*request,(const unsigned char *)file,line)) {
        _set_errno(12);return 0;
    }
    return 1;
}
static void *dbg_allocate(Size n,int use,const char *file,int line,int force_handler) {
    if(!dbg_valid_use(use)) {_set_errno(22);return 0;}
    if(n>(Size)0xffffffe0-sizeof(DebugBlock)-4) {_set_errno(12);return 0;}
    void *heap=GetProcessHeap();
    long request;
    if(!dbg_begin(1,n,use,file,line,&request)) return 0;
    DebugBlock *b;
    do {
        b=HeapAlloc(heap,0,sizeof(*b)+n+4);
    } while(!b && (force_handler || debug__query_new_mode()) && debug__callnewh(n));
    if(!b) {_set_errno(12);return 0;}
    _lock(heap_lock);
    dbg_check_interval();
    b->request=request;b->use=(*debug_flag_cell&1) || (unsigned short)use==dbg_crt?use:dbg_ignore;
    b->file=file;b->line=line;
    dbg_mark_size(b,n,0);
    if(b->use!=dbg_ignore) dbg_account(0,n);
    dbg_link(b);
    _unlock(heap_lock);
    return b+1;
}
ENTRY void *debug_malloc_dbg(Size n,int use,const char *file,int line) {return dbg_allocate(n,use,file,line,0);}
ENTRY void *debug_operator_new(Size n) {return dbg_allocate(n,dbg_normal,0,0,1);}
ENTRY void *debug_operator_new_dbg(Size n,int use,const char *file,int line) {return dbg_allocate(n,use,file,line,1);}
ENTRY void *debug_calloc_dbg(Size count,Size unit,int use,const char *file,int line) {
    if(unit && count>(Size)-1/unit) {_set_errno(12);return 0;}
    Size size=count*unit;
    void *p=debug_malloc_dbg(size,use,file,line);
    if(p) dbg_fill(p,size,0);
    return p;
}
ENTRY void debug_free_dbg(void *p,int use) {
    if(!p) return;
    void *heap=GetProcessHeap();
    _lock(heap_lock);
    dbg_check_interval();
    DebugAllocHook hook=dbg_heap.alloc_hook;
    if(hook && !hook(3,p,0,use,0,0,0)) {_unlock(heap_lock);return;}
    DebugBlock *b=dbg_find(heap,p);
    if(!b) {
        /* 其他內建 CRT 服務（例如 _strdup）可能回傳共用配置器的原始區塊。 */
        if(HeapValidate(heap,0,p)) HeapFree(heap,0,p); else _set_errno(22);
    } else {
        if(!dbg_guards(b) || ((unsigned short)b->use!=(unsigned short)use && use!=dbg_normal))
            debug_report(report_warning,0,0,0,"CRT debug heap: invalid block type or damaged guard\n");
        if(!b->use) {debug_report(report_warning,0,0,0,"CRT debug heap: block already freed\n");_unlock(heap_lock);return;}
        if(b->use!=dbg_ignore) dbg_heap.current-=b->size;
        if((*debug_flag_cell&2) && b->use!=dbg_ignore) {
            b->use=0;dbg_fill(b+1,b->size,dbg_dead);
        } else {
            dbg_unlink(b);
            dbg_fill(b,sizeof(*b)+b->size+4,dbg_dead);
            HeapFree(heap,0,b);
        }
    }
    _unlock(heap_lock);
}
static void *dbg_resize(void *p,Size n,int use,const char *file,int line,int in_place) {
    if(!p) {
        if(!in_place) return debug_malloc_dbg(n,use,file,line);
        _set_errno(22);return 0;
    }
    if(!in_place && !n) {debug_free_dbg(p,use);return 0;}
    if(!dbg_valid_use(use)) {_set_errno(22);return 0;}
    if(n>(Size)0xffffffe0-sizeof(DebugBlock)-4) {_set_errno(12);return 0;}
    void *heap=GetProcessHeap();
    long request;
    if(!dbg_begin(2,n,use,file,line,&request)) return 0;
    for(;;) {
        _lock(heap_lock);
        dbg_check_interval();
        DebugBlock *b=dbg_find(heap,p);
        if(!b) {
            int valid=HeapValidate(heap,0,p);
            void *raw=valid?HeapReAlloc(heap,in_place?16:0,p,n):0;
            _unlock(heap_lock);
            if(!raw) _set_errno(valid?12:22);
            return raw;
        }
        if(!b->use) {_unlock(heap_lock);_set_errno(22);return 0;}
        if(!dbg_guards(b)) debug_report(report_warning,0,0,0,"CRT debug heap: damaged guard on resize\n");
        const Size old=b->size;
        DebugBlock *prev=b->prev,*next=b->next;
        DebugBlock *resized=HeapReAlloc(heap,in_place?16:0,b,sizeof(*b)+n+4);
        if(resized) {
            if(resized!=b){
                if(prev) prev->next=next; else dbg_heap.head=next;
                if(next) next->prev=prev;
                --dbg_heap.blocks;dbg_link(resized);
            }
            resized->request=request;resized->file=file;resized->line=line;
            dbg_mark_size(resized,n,old);if(resized->use!=dbg_ignore) dbg_account(old,n);
            _unlock(heap_lock);return resized+1;
        }
        _unlock(heap_lock);
        if(in_place || !debug__query_new_mode() || !debug__callnewh(n)) {_set_errno(12);return 0;}
    }
}
ENTRY void *debug_realloc_dbg(void *p,Size n,int use,const char *file,int line) {
    return dbg_resize(p,n,use,file,line,0);
}
ENTRY void *debug_expand_dbg(void *p,Size n,int use,const char *file,int line) {
    return dbg_resize(p,n,use,file,line,1);
}
ENTRY Size debug_msize_dbg(void *p,int use) {
    (void)use;
    _lock(heap_lock);
    void *heap=GetProcessHeap();
    DebugBlock *b=dbg_find(heap,p);
    Size size=b?b->size:p && HeapValidate(heap,0,p)?HeapSize(heap,0,p):(Size)-1;
    _unlock(heap_lock);
    if(size==(Size)-1) _set_errno(22);
    return size;
}
ENTRY void *debug_heap_malloc(Size n) {return debug_malloc_dbg(n,dbg_normal,0,0);}
ENTRY void *debug_heap_calloc(Size n,Size unit) {return debug_calloc_dbg(n,unit,dbg_normal,0,0);}
ENTRY void *debug_heap_realloc(void *p,Size n) {return debug_realloc_dbg(p,n,dbg_normal,0,0);}
ENTRY void *debug_heap_expand(void *p,Size n) {return debug_expand_dbg(p,n,dbg_normal,0,0);}
ENTRY Size debug_heap_msize(void *p) {return debug_msize_dbg(p,dbg_normal);}
ENTRY void debug_heap_free(void *p) {debug_free_dbg(p,dbg_normal);}
ENTRY long *debug_break_ptr(void) {return debug_break_cell;}
ENTRY long debug_set_break(long n) {return __atomic_exchange_n(debug_break_cell,n,__ATOMIC_SEQ_CST);}
ENTRY void debug_break(void) {DebugBreak();}
ENTRY int debug_is_heap_pointer(const void *p) {
    _lock(heap_lock);int ok=p && dbg_find(GetProcessHeap(),p);_unlock(heap_lock);return ok;
}
ENTRY int debug_is_memory_block(const void *p,Size n,long *request,const char **file,int *line) {
    _lock(heap_lock);
    DebugBlock *b=p?dbg_find(GetProcessHeap(),p):0;
    int ok=b && dbg_valid_use(b->use) && b->size==n;
    if(request) *request=ok?b->request:0;
    if(file) *file=ok?b->file:0;
    if(line) *line=ok?b->line:0;
    _unlock(heap_lock);return ok;
}
ENTRY void debug_set_block_type(void *p,int use) {
    _lock(heap_lock);
    DebugBlock *b=p?dbg_find(GetProcessHeap(),p):0;
    if(b && b->use && dbg_valid_use(use)) {
        if(b->use==dbg_ignore && use!=dbg_ignore) dbg_account(0,b->size);
        else if(b->use!=dbg_ignore && use==dbg_ignore) dbg_heap.current-=b->size;
        b->use=use;
    }
    _unlock(heap_lock);
}
static int dbg_walk(DebugSnapshot *snap) {
    void *heap=GetProcessHeap();
    Size seen=0;
    DebugBlock *prev=0,*b=dbg_heap.head;
    while(b && seen<dbg_heap.blocks) {
        if(!dbg_has_header(heap,b) || b->prev!=prev || (b->use && !dbg_valid_use(b->use)) || (!snap && !dbg_guards(b))) return 0;
        if(!snap && !b->use){
            const unsigned char *data=(const unsigned char *)(b+1);
            for(Size i=0;i<b->size;++i) if(data[i]!=dbg_dead) return 0;
        }
        if(snap && b->use!=dbg_ignore) {if(!snap->head) snap->head=b;unsigned kind=(unsigned short)b->use;++snap->counts[kind];snap->sizes[kind]+=b->size;}
        ++seen;prev=b;b=b->next;
    }
    return !b && seen==dbg_heap.blocks;
}
ENTRY int debug_check_memory(void) {
    if(!(*debug_flag_cell&1)) return 1;
    _lock(heap_lock);int ok=HeapValidate(GetProcessHeap(),0,0) && dbg_walk(0);_unlock(heap_lock);
    if(!ok) debug_report(report_warning,0,0,0,"CRT debug heap: block or guard damaged\n");
    return ok;
}
ENTRY void debug_checkpoint(DebugSnapshot *snap) {
    if(!snap) {_set_errno(22);return;}
    _lock(heap_lock);
    dbg_fill(snap,sizeof(*snap),0);
    snap->peak=dbg_heap.peak;snap->total=dbg_heap.total;
    if(!dbg_walk(snap)) debug_report(report_warning,0,0,0,"CRT debug heap: checkpoint encountered a damaged block\n");
    _unlock(heap_lock);
}
ENTRY int debug_difference(DebugSnapshot *out,const DebugSnapshot *older,const DebugSnapshot *newer) {
    if(!out || !older || !newer) {_set_errno(22);return 0;}
    int significant=0;
    for(unsigned i=0;i<5;++i) {
        Size count=newer->counts[i]-older->counts[i],bytes=newer->sizes[i]-older->sizes[i];
        out->counts[i]=count;out->sizes[i]=bytes;
        if(i && (i!=dbg_crt || (*debug_flag_cell&16)) && (count || bytes)) significant=1;
    }
    out->peak=newer->peak-older->peak;out->total=newer->total-older->total;out->head=0;
    return significant;
}
ENTRY int *debug_flag_ptr(void) {return debug_flag_cell;}
ENTRY int debug_set_flags(int flags) {
    if(flags==-1) return *debug_flag_cell;
    if(((unsigned)flags&0xffffU&~0x37U)!=0) {
        _set_errno(22);_invalid_parameter_noinfo();return *debug_flag_cell;
    }
    _lock(heap_lock);
    int old=*debug_flag_cell;
    *debug_flag_cell=flags;dbg_heap.operations=0;
    _unlock(heap_lock);return old;
}
ENTRY int debug_is_valid_pointer(const void *p,Size n,int write_access) {
    return p && !IsBadReadPtr(p,n) && (!write_access || !IsBadWritePtr((void *)p,n));
}
static const char *dbg_type_name(unsigned use) {
    static const char *const names[]={"Free","Normal","CRT","Ignore","Client"};
    return names[use];
}
ENTRY void debug_dump_statistics(const DebugSnapshot *s) {
    if(!s) {_set_errno(22);return;}
    char text[128];
    for(unsigned i=0;i<5;++i) {
        _snprintf(text,sizeof(text),"%ld bytes in %ld %s Blocks.\n",(long)s->sizes[i],(long)s->counts[i],dbg_type_name(i));
        debug_report(report_warning,0,0,0,"%s",text);
    }
    _snprintf(text,sizeof(text),"Largest number used: %lu bytes.\nTotal allocations: %lu bytes.\n",
              (unsigned long)s->peak,(unsigned long)s->total);
    debug_report(report_warning,0,0,0,"%s",text);
}
/* 回呼可能配置或釋放物件。先記下呼叫開始時的集合，以序號辨別位址重用。 */
typedef struct {DebugBlock *block;long request;} DebugRef;
static DebugRef *dbg_collect(DebugBlock *end,int clients,Size *count) {
    *count=0;
    if(!dbg_heap.blocks || dbg_heap.blocks>(Size)-1/sizeof(DebugRef)) return 0;
    void *heap=GetProcessHeap();
    DebugRef *refs=HeapAlloc(heap,0,dbg_heap.blocks*sizeof(*refs));
    if(!refs) return 0;
    DebugBlock *b=dbg_heap.head;
    for(Size left=dbg_heap.blocks;b && b!=end && left;--left,b=b->next) {
        if(!dbg_has_header(heap,b)) break;
        unsigned kind=(unsigned short)b->use;
        if(clients && kind!=dbg_client) continue;
        if(!kind || kind==dbg_ignore || (kind==dbg_crt && !(*debug_flag_cell&16)) || !dbg_valid_use(b->use)) continue;
        refs[(*count)++]=(DebugRef){b,b->request};
    }
    return refs;
}
static DebugBlock *dbg_live_ref(DebugRef ref,int after_callback) {
    DebugBlock *b=ref.block;
    if(after_callback && (!dbg_find(GetProcessHeap(),b+1) || b->request!=ref.request || !b->use)) return 0;
    return b;
}
ENTRY void debug_for_clients(DebugVisit visit,void *context) {
    if(!visit) {_set_errno(22);_invalid_parameter_noinfo();return;}
    if(!(*debug_flag_cell&1)) return;
    _lock(heap_lock);
    Size count;
    DebugRef *refs=dbg_collect(0,1,&count);
    for(Size i=0;i<count;++i) {
        DebugBlock *b=dbg_live_ref(refs[i],i!=0);
        if(b && (unsigned short)b->use==dbg_client) visit(b+1,context);
    }
    if(refs) HeapFree(GetProcessHeap(),0,refs);
    _unlock(heap_lock);
}
ENTRY void debug_dump_since(const DebugSnapshot *s) {
    _lock(heap_lock);
    Size count;
    DebugRef *refs=dbg_collect(s?s->head:0,0,&count);
    int called=0;
    for(Size index=0;index<count;++index) {
        DebugBlock *b=dbg_live_ref(refs[index],called);
        if(!b) continue;
        unsigned kind=(unsigned short)b->use;
        if(kind==dbg_ignore || (kind==dbg_crt && !(*debug_flag_cell&16))) continue;
        char text[400];
        _snprintf(text,sizeof(text),"%.240s(%d): {%ld} %s block at %p, %lu bytes long.\n",
                  b->file?b->file:"",b->line,b->request,dbg_type_name(kind),(void *)(b+1),(unsigned long)b->size);
        debug_report(report_warning,0,0,0,"%s",text);
        if(kind==dbg_client && dbg_heap.dump_client) {
            called=1;dbg_heap.dump_client(b+1,b->size);continue;
        }
        const unsigned char *data=(const unsigned char *)(b+1);
        static const char hex[]="0123456789ABCDEF";
        unsigned pos=0;
        for(Size i=0;i<b->size && i<16;++i) {text[pos++]=hex[data[i]>>4];text[pos++]=hex[data[i]&15];text[pos++]=' ';}
        text[pos++]='\n';text[pos]=0;debug_report(report_warning,0,0,0,"%s",text);
    }
    if(refs) HeapFree(GetProcessHeap(),0,refs);
    _unlock(heap_lock);
}
ENTRY int debug_dump_leaks(void) {
    DebugSnapshot state;
    debug_checkpoint(&state);
    if(!state.counts[dbg_normal] && !state.counts[dbg_client] && (!(*debug_flag_cell&16) || !state.counts[dbg_crt])) return 0;
    debug_report(report_warning,0,0,0,"Detected memory leaks!\n");debug_dump_since(0);return 1;
}

/* 路徑與名稱碰撞交給共用 CRT；動態結果移入偵錯堆積。
   tmpnam(NULL) 則使用此 CRT 自己的窄／寬靜態緩衝區。 */
IMPORT char *__cdecl _tempnam(const char *,const char *);
IMPORT unsigned short *__cdecl _wtempnam(const unsigned short *,const unsigned short *);
IMPORT char *__cdecl tmpnam(char *);
IMPORT unsigned short *__cdecl _wtmpnam(unsigned short *);
IMPORT void __cdecl free(void *);
static char debug_tmp_buffer[260] __attribute__((section(".data")));
static unsigned short debug_wtmp_buffer[260] __attribute__((section(".data")));
ENTRY char *debug_tmpnam(char *buffer) {
    return tmpnam(buffer?buffer:debug_tmp_buffer);
}
ENTRY unsigned short *debug_wtmpnam(unsigned short *buffer) {
    return _wtmpnam(buffer?buffer:debug_wtmp_buffer);
}
static void *dbg_take_tempname(void *raw,Size width) {
    if(!raw) return 0;
    Size units=0;
    if(width==1) while(((const char *)raw)[units]) ++units;
    else while(((const unsigned short *)raw)[units]) ++units;
    Size bytes=(units+1)*width;
    unsigned char *result=debug_heap_malloc(bytes);
    if(result) for(Size i=0;i<bytes;++i) result[i]=((const unsigned char *)raw)[i];
    free(raw);
    return result;
}
ENTRY char *debug_tempnam(const char *directory,const char *prefix) {
    return dbg_take_tempname(_tempnam(directory,prefix),1);
}
ENTRY unsigned short *debug_wtempnam(const unsigned short *directory,const unsigned short *prefix) {
    return dbg_take_tempname(_wtempnam(directory,prefix),2);
}
