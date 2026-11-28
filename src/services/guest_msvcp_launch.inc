// 兩版 _Pad 都保存條件變數、互斥鎖的不透明 handle，最後一個位元組記錄交接狀態。
namespace stl_launch {
using Address=__UINTPTR_TYPE__;
struct Pad;
using Go=unsigned (MEMBER *)(Pad*);
struct Pad {
    Go const* vptr;
    void* condition;
    void* mutex;
    bool started;
};
struct Services {
    Go const* table;
    int (__cdecl *create_condition)(void**);
    int (__cdecl *create_mutex)(void**,int);
    int (__cdecl *lock)(void*);
    int (__cdecl *unlock)(void*);
    void (__cdecl *destroy_mutex)(void*);
    void (__cdecl *destroy_condition)(void*);
    int (__cdecl *start)(void*,unsigned (__stdcall *)(void*),void*);
    int (__cdecl *wait)(void*,void*);
    int (__cdecl *signal)(void*);
    void (__cdecl *throw_error)(int);
};
EXPORT __attribute__((section(".rdata"))) const volatile Services pad_services[2]{};
// 每個 locator 在宿主建立 MSVC RTTI 時填入，隨後複製到 DLL 唯讀匯出頁。
EXPORT __attribute__((section(".rdata"))) const volatile Address pad_locators[2]{};
using Invoke=void (MEMBER *)(void*);
EXPORT void __cdecl stl_invoke(void* object){
    auto table=*static_cast<Invoke**>(object);
    table[0](object);
}
static unsigned __stdcall run(void* object){
    auto* p=static_cast<Pad*>(object);
    return p->vptr[0](p);
}
static void check(const volatile Services& s,int status){if(status)s.throw_error(status);}
static Pad* assign(Pad* p,const Pad* source){
    p->condition=source->condition;p->mutex=source->mutex;p->started=source->started;
    return p;
}
static Pad* construct(Pad* p,const volatile Services& s){
    p->vptr=s.table;
    check(s,s.create_condition(&p->condition));
    int result=s.create_mutex(&p->mutex,0);
    if(!result){
        p->started=false;
        result=s.lock(p->mutex);
        if(!result)return p;
        s.destroy_mutex(p->mutex);
    }
    s.destroy_condition(p->condition);
    s.throw_error(result);return p;
}
static void destroy(Pad* p,const volatile Services& s){
    p->vptr=s.table;
    check(s,s.unlock(p->mutex));s.destroy_mutex(p->mutex);s.destroy_condition(p->condition);
}
static void launch(Pad* p,void* thread,const volatile Services& s){
    check(s,s.start(thread,run,p));
    while(!p->started)check(s,s.wait(p->condition,p->mutex));
}
static void release(Pad* p,const volatile Services& s){
    check(s,s.lock(p->mutex));p->started=true;
    const int signaled=s.signal(p->condition);
    const int unlocked=s.unlock(p->mutex);
    check(s,signaled);check(s,unlocked);
}
#define PAD(version,index) \
EXPORT Pad* MEMBER pad_construct##version(Pad* p){return construct(p,pad_services[index]);} \
EXPORT Pad* MEMBER pad_copy##version(Pad* p,const Pad* src){p->vptr=pad_services[index].table;return assign(p,src);} \
EXPORT Pad* MEMBER pad_assign##version(Pad* p,const Pad* src){return assign(p,src);} \
EXPORT void MEMBER pad_destroy##version(Pad* p){destroy(p,pad_services[index]);} \
EXPORT void MEMBER pad_launch##version(Pad* p,void* thread){launch(p,thread,pad_services[index]);} \
EXPORT void MEMBER pad_release##version(Pad* p){release(p,pad_services[index]);}
PAD(110,0)
PAD(120,1)
#undef PAD
}
