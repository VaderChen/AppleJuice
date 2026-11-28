/* i386 SEH2 使用獨立儲存的父 EBP，SEH4 的 scope table 以呼叫端 cookie 編碼。
   scope／registration 與碰撞展開保護都在客體堆疊，RtlUnwind 沿用引擎的 SEH walker。 */
#ifdef __i386__
typedef int (__cdecl *SehFunclet)(void);
typedef void (__cdecl *SehNotify)(SehFunclet,unsigned);
typedef struct {int parent; SehFunclet filter,body;} SehScope;
typedef struct {
    void *previous,*handler;
    Address scope;
    volatile int level;
    void *parent;
    ObjectPointers *pointers;
} SehRegistration;
typedef struct SehWalk {
    void *previous;
    int (__cdecl *handler)(ObjectRecord *,struct SehWalk *,void *,void **);
    SehRegistration *registration;
    const SehScope *scopes;
    void *parent;
    SehNotify notify;
    int target,root;
    volatile int published;
} SehWalk;

__declspec(dllimport) void __stdcall RtlUnwind(void *,void *,void *,void *);

/* funclet 可使用父框架及非易失暫存器。清理 funclet 的 ECX 在 SEH4 為 1。 */
__attribute__((naked,noinline)) static int call_seh_funclet(SehFunclet fn,void *parent,SehNotify notify,unsigned eh4){
    __asm__("pushl %ebp\n\tpushl %edi\n\tpushl %esi\n\tpushl %ebx\n\t"
            "movl 20(%esp),%eax\n\tmovl 24(%esp),%ebp\n\t"
            "movl 28(%esp),%edx\n\tmovl 32(%esp),%ecx\n\t"
            "testl %edx,%edx\n\tjz 1f\n\t"
            "pushl %ecx\n\tpushl %eax\n\tcall *%edx\n\taddl $8,%esp\n\tjmp 2f\n"
            "1: call *%eax\n"
            "2: cld\n\tpopl %ebx\n\tpopl %esi\n\tpopl %edi\n\tpopl %ebp\n\tret");
}
ENTRY void __cdecl frameGlobalUnwind2(void *target){RtlUnwind(target,0,0,0);}

static void walk_seh_scopes(SehWalk *walk){
    SehRegistration *reg=walk->registration;
    int level;
    while((level=reg->level)!=walk->root && (walk->target==walk->root || (unsigned)level>(unsigned)walk->target)){
        const SehScope *item=walk->scopes+level;
        reg->level=walk->published=item->parent;
        if(!item->filter)call_seh_funclet(item->body,walk->parent,walk->notify,walk->root==-2);
    }
}
ENTRY int __cdecl frameSehCollision(ObjectRecord *record,SehWalk *walk,void *context,void **dispatcher){
    (void)context;
    if(!(record->flags&6))return 1;
    walk_seh_scopes(walk);
    *dispatcher=walk;
    return 3;
}
static void local_seh_unwind(SehRegistration *reg,const SehScope *scopes,int target,int root,void *parent,SehNotify notify){
    SehWalk walk;
    __asm__ volatile("movl %%fs:0,%0":"=r"(walk.previous));
    walk.handler=frameSehCollision;
    walk.registration=reg;walk.scopes=scopes;walk.parent=parent;walk.notify=notify;
    walk.target=target;walk.root=root;walk.published=reg->level;
    __asm__ volatile("movl %0,%%fs:0"::"r"(&walk):"memory");
    walk_seh_scopes(&walk);
    __asm__ volatile("movl %0,%%fs:0"::"r"(walk.previous):"memory");
}
static int handle_seh2(ObjectRecord *record,SehRegistration *reg,void *context,SehNotify notify){
    __asm__ volatile("cld" ::: "cc");
    const SehScope *scopes=(const SehScope *)reg->scope;
    if(record->flags&6){
        local_seh_unwind(reg,scopes,-1,-1,reg->parent,notify);
        return 1;
    }
    ObjectPointers pointers={record,context};
    reg->pointers=&pointers;
    for(int level=reg->level;level!=-1;level=scopes[level].parent){
        if(!scopes[level].filter)continue;
        const int result=call_seh_funclet(scopes[level].filter,reg->parent,0,0);
        if(result<0)return 0;
        if(result>0){
            frameGlobalUnwind2(reg);
            local_seh_unwind(reg,scopes,level,-1,reg->parent,notify);
            reg->level=scopes[level].parent;
            call_seh_funclet(scopes[level].body,reg->parent,0,0);
        }
    }
    return 1;
}
static void unwind_seh4(const unsigned *cookie,SehRegistration *reg,int target,void *parent,SehNotify notify){
    const SehScope *scopes=(const SehScope *)((reg->scope^*cookie)+16);
    local_seh_unwind(reg,scopes,target,-2,parent,notify);
}
#define SEH_DECLARE(n) extern void __cdecl frame##n##NlgUnwind(SehFunclet,unsigned)
SEH_DECLARE(0); SEH_DECLARE(1); SEH_DECLARE(2); SEH_DECLARE(3); SEH_DECLARE(4); SEH_DECLARE(5);
#define SEH_BANK(n,notify) \
    ENTRY int __cdecl frame##n##Handler2(ObjectRecord *r,SehRegistration *f,void *c,void **d){ \
        (void)d;return handle_seh2(r,f,c,notify); \
    } \
    ENTRY __attribute__((naked)) void frame##n##Local4(void){ \
        __asm__("pushl %ebp\n\tpushl 16(%esp)\n\tpushl 16(%esp)\n\tpushl 16(%esp)\n\t" \
                "call _seh_local_" #n "\n\taddl $16,%esp\n\tret"); \
    } \
    static __attribute__((used,noinline)) void seh_local_##n(const unsigned *k,SehRegistration *f,int t,void *p){ \
        unwind_seh4(k,f,t,p,notify); \
    } \
    ENTRY __attribute__((naked)) void frame##n##Jump4(void){ \
        __asm__("movl 4(%esp),%eax\n\tpushl (%eax)\n\tpushl 28(%eax)\n\tpushl 24(%eax)\n\tpushl 40(%eax)\n\t" \
                "call _seh_local_" #n "\n\taddl $16,%esp\n\tret $4"); \
    }
SEH_BANK(0,frame0NlgUnwind)
SEH_BANK(1,frame1NlgUnwind)
SEH_BANK(2,frame2NlgUnwind)
SEH_BANK(3,frame3NlgUnwind)
SEH_BANK(4,frame4NlgUnwind)
SEH_BANK(5,frame5NlgUnwind)
SEH_BANK(6,0)
#undef SEH_BANK
#undef SEH_DECLARE
#endif
