#include "crt_frame_layout.h"

typedef struct ExceptionFrame {
    void *object;
    struct ExceptionFrame *next;
} ExceptionFrame;

__declspec(dllimport) void **__cdecl __current_exception(void);

static __UINTPTR_TYPE__ frame_teb(void) {
    __UINTPTR_TYPE__ teb;
#ifdef _WIN64
    __asm__("movq %%gs:0x30,%0" : "=r"(teb));
#else
    __asm__("movl %%fs:0x18,%0" : "=r"(teb));
#endif
    return teb;
}
typedef void (__cdecl *SeTranslator)(unsigned,void *);

static SeTranslator exchange_translator(unsigned bank, SeTranslator next) {
    unsigned offset = sizeof(void*) == 8 ? CRT_SE_TRANSLATOR64 : CRT_SE_TRANSLATOR32;
    SeTranslator *slots = (SeTranslator *)(frame_teb() + offset);
    SeTranslator previous = slots[bank];
    slots[bank] = next;
    return previous;
}
ENTRY SeTranslator __cdecl _set_se_translator(SeTranslator next) {
    return exchange_translator(CRT_FRAME_UCRT_BANK,next);
}
#define SE_TRANSLATOR_BANK(n) \
    ENTRY SeTranslator __cdecl frame##n##SetSeTranslator(SeTranslator next) { \
        return exchange_translator(n,next); \
    } \
    ENTRY SeTranslator __cdecl frame##n##SetSeTranslatorInt(int value) { \
        return value ? 0 : exchange_translator(n,0); \
    }
SE_TRANSLATOR_BANK(0)
SE_TRANSLATOR_BANK(1)
SE_TRANSLATOR_BANK(2)
SE_TRANSLATOR_BANK(3)
SE_TRANSLATOR_BANK(4)
#undef SE_TRANSLATOR_BANK

static ExceptionFrame **frame_heads(void) {
    unsigned offset = sizeof(void*) == 8 ? CRT_FRAME_VIEW64 : CRT_FRAME_VIEW32;
    ExceptionFrame **volatile *view = (ExceptionFrame **volatile *)(frame_teb() + offset);
    ExceptionFrame **heads = *view;
    if (!heads) {
        /* 宿主首次配置 fiber 的例外狀態時，一併發布框架表位址。 */
        __current_exception();
        heads = *view;
    }
    return heads;
}

static ExceptionFrame **frame_slot(unsigned bank) {
    return frame_heads() + bank * CRT_FRAME_BANK_SLOTS;
}

#include "guest_crt_termination.inc"

static ExceptionFrame *frame_link(unsigned bank, ExceptionFrame *frame, void *object) {
    frame->object = object;
    ExceptionFrame **slot = frame_slot(bank);
    ExceptionFrame *prior = *slot;
#ifdef _WIN64
    /* Win64 的框架由堆疊高位址向低位址成長。展開後的過期鏈不能接回。 */
    if ((__UINTPTR_TYPE__)frame >= (__UINTPTR_TYPE__)prior) prior = 0;
#endif
    frame->next = prior;
    *slot = frame;
    return frame;
}

static void frame_unlink(unsigned bank, ExceptionFrame *frame) {
    ExceptionFrame **slot = frame_slot(bank);
#ifdef _WIN64
    if (!frame || *slot != frame) terminate_bank(bank);
#else
    /* Win32 支援棧內節點先離開。空鏈的解參考依客體記憶體契約派送。 */
    while (*slot != frame) {
        slot = &(*slot)->next;
        if (!*slot) terminate_bank(bank);
    }
#endif
    *slot = frame->next;
}

static int frame_can_destroy(unsigned bank, const void *object) {
    ExceptionFrame **slot = frame_slot(bank);
    for (unsigned list = CRT_FRAME_HEAD; list <= CRT_FRAME_ACTIVE; ++list)
        for (ExceptionFrame *current = slot[list]; current; current = current->next)
            if (current->object == object) return 0;
    return 1;
}

#define FRAME_BANK(n) \
    ENTRY ExceptionFrame *__cdecl frame##n##_CreateFrameInfo(ExceptionFrame *f,void *o) { return frame_link(n,f,o); } \
    ENTRY void __cdecl frame##n##_FindAndUnlinkFrame(ExceptionFrame *f) { frame_unlink(n,f); } \
    ENTRY int __cdecl frame##n##_IsExceptionObjectToBeDestroyed(const void *o) { return frame_can_destroy(n,o); }
FRAME_BANK(0)
FRAME_BANK(1)
FRAME_BANK(2)
FRAME_BANK(3)
FRAME_BANK(4)
FRAME_BANK(5)
#undef FRAME_BANK

/* 僅宣告 EXCEPTION_RECORD 被這組 CRT 入口讀取的前綴。
   Win64 的參數陣列由編譯器依指標寬度對齊。 */
typedef __UINTPTR_TYPE__ Address;
typedef struct {
    unsigned code, flags;
    void *nested, *address;
    unsigned count;
    Address info[4];
} ObjectRecord;

typedef struct {ObjectRecord *record; void *context;} ObjectPointers;
typedef struct {ExceptionFrame frame; ObjectRecord *prior; void *context;} RegisteredObject;
typedef struct {ObjectRecord *record; void *context; unsigned processing;} ExceptionState;
typedef struct {unsigned flags; int destructor;} ThrowHeader;
__declspec(dllimport) void __cdecl CallExceptionDestructor(Address target, void *object,
                                                           unsigned bank, unsigned com);

static ExceptionState *exception_state(unsigned bank) {
    ExceptionFrame **heads = frame_heads();
    if (bank == CRT_FRAME_UCRT_BANK) return (ExceptionState *)(heads - CRT_FRAME_EXCEPTION_SLOTS);
    return (ExceptionState *)(heads + bank * CRT_FRAME_BANK_SLOTS + CRT_FRAME_RECORD);
}
static int cpp_record(const ObjectRecord *record) {
    return record->code == 0xe06d7363 && record->count == (sizeof(Address)==8 ? 4u : 3u)
        && (unsigned)record->info[0]-0x19930520u <= 2u;
}
static int rethrow_marker(const ObjectRecord *record) {
    return cpp_record(record) && !record->info[2];
}
static int object_detect(unsigned bank, const ObjectPointers *ep) {
    if (!ep || !rethrow_marker(ep->record)) return 0;
    ++exception_state(bank)->processing;
    return 1;
}
static int object_register(unsigned bank, const ObjectPointers *ep, RegisteredObject *saved) {
    ExceptionState *state = exception_state(bank);
    if (ep && ep->record) {
        ObjectRecord *record = rethrow_marker(ep->record) ? state->record : ep->record;
        frame_link(bank, &saved->frame, (void *)record->info[1]);
        saved->prior = state->record;
        saved->context = state->context;
        state->record = record;
    } else {
        saved->prior = (ObjectRecord *)(Address)-1;
        saved->context = (void *)(Address)-1;
    }
    if ((int)--state->processing < 0) state->processing = 0;
    return 1;
}
/* 可拋出的解構直接走客體 ABI；受保護的呼叫讓既有例外派送器在
   回呼邊界執行 terminate，客體函式內自己的 catch 仍可處理例外。 */
static void call_destructor(unsigned bank,Address target,void *self,unsigned forbidden,unsigned com) {
    if ((unsigned char)forbidden) CallExceptionDestructor(target,self,bank,com);
    else if (com) ((unsigned (__stdcall *)(void *))target)(self);
    else ((void (__thiscall *)(void *))target)(self);
}
static void object_destroy(unsigned bank, ObjectRecord *record, unsigned forbidden) {
    if (!record || record->code != 0xe06d7363) return;
    const int winrt = bank >= 3 && bank <= CRT_FRAME_UCRT_BANK;
    if (winrt && !cpp_record(record)) return;
    const ThrowHeader *info = (const ThrowHeader *)record->info[2];
    if (!info) return;
    if (info->destructor) {
        Address target = (Address)(__INTPTR_TYPE__)info->destructor;
#ifdef _WIN64
        target += record->info[3];
#endif
        call_destructor(bank,target,(void *)record->info[1],forbidden,0);
    } else if (winrt && (info->flags & 0x10)) {
        void *object = *(void **)record->info[1];
        if (object) call_destructor(bank,(*(Address **)object)[2],object,forbidden,1);
    }
}
static void object_unregister(unsigned bank, RegisteredObject *saved, int in_use) {
    if (saved->prior == (ObjectRecord *)(Address)-1) return;
    ExceptionState *state = exception_state(bank);
    frame_unlink(bank, &saved->frame);
    if (cpp_record(state->record)) {
        if (in_use) --state->processing;
        else if (frame_can_destroy(bank,(void *)state->record->info[1]))
            object_destroy(bank,state->record,1);
    }
    state->record = saved->prior;
    state->context = saved->context;
}
#define OBJECT_BANK(n) \
    ENTRY unsigned __cdecl frame##n##__CxxQueryExceptionSize(void) { return sizeof(RegisteredObject); } \
    ENTRY int __cdecl frame##n##__CxxDetectRethrow(const ObjectPointers *ep) { return object_detect(n,ep); } \
    ENTRY int __cdecl frame##n##__CxxRegisterExceptionObject(const ObjectPointers *ep,RegisteredObject *s) { return object_register(n,ep,s); } \
    ENTRY void __cdecl frame##n##__CxxUnregisterExceptionObject(RegisteredObject *s,int used) { object_unregister(n,s,used); } \
    ENTRY void __cdecl frame##n##__DestructExceptionObject(ObjectRecord *r,unsigned forbidden) { object_destroy(n,r,forbidden); }
OBJECT_BANK(0)
OBJECT_BANK(1)
OBJECT_BANK(2)
OBJECT_BANK(3)
OBJECT_BANK(4)
OBJECT_BANK(5)
OBJECT_BANK(6)
OBJECT_BANK(7)
OBJECT_BANK(8)
#undef OBJECT_BANK

/* 兩個位址均可為零；讀寫不需解參考客體傳入的位址。 */
#define IMAGE_BASE_BANK(n) \
    ENTRY Address __cdecl frame##n##_GetImageBase(void) { return (Address)frame_slot(n)[CRT_FRAME_IMAGE_BASE]; } \
    ENTRY Address __cdecl frame##n##_GetThrowImageBase(void) { return (Address)frame_slot(n)[CRT_FRAME_THROW_IMAGE_BASE]; } \
    ENTRY void __cdecl frame##n##_SetImageBase(Address v) { frame_slot(n)[CRT_FRAME_IMAGE_BASE]=(ExceptionFrame *)v; } \
    ENTRY void __cdecl frame##n##_SetThrowImageBase(Address v) { frame_slot(n)[CRT_FRAME_THROW_IMAGE_BASE]=(ExceptionFrame *)v; }
#ifdef _WIN64
IMAGE_BASE_BANK(0)
IMAGE_BASE_BANK(1)
IMAGE_BASE_BANK(2)
IMAGE_BASE_BANK(3)
IMAGE_BASE_BANK(4)
#endif
IMAGE_BASE_BANK(5)
#undef IMAGE_BASE_BANK

#ifdef _WIN64
typedef struct { unsigned begin, end, handler, target; } CScope;
typedef struct { unsigned count; CScope entries[]; } CScopeTable;
typedef struct {
    Address pc, base, function, establisher, target;
    void *context, *language_handler;
    const CScopeTable *table;
    void *history;
    unsigned index;
} CDispatcher;
typedef int (*CFilter)(const ObjectPointers *, void *);
typedef void (*CFinally)(unsigned char, void *);
__declspec(dllimport) void __stdcall RtlUnwindEx(void *, void *, ObjectRecord *, Address, void *, void *);
void frame5NlgNotify(Address, void *, unsigned);
void frame5NlgReturn2(void);

static int scope_contains(const CScope *scope, Address offset) {
    return scope->begin <= offset && offset < scope->end;
}

/* 最佳化後的同一個 try 可以有多個不相鄰的 PC 區段。目標仍在同一個
   詞法範圍時，以 handler／target 辨識它，避免提早執行 finally。 */
static int target_inside_scope(const CDispatcher *d, const CScope *scope, Address target) {
    if (scope->target && target == scope->target) return 1;
    for (unsigned i = 0; i < d->table->count; ++i) {
        const CScope *other = &d->table->entries[i];
        if (other->handler == scope->handler && other->target == scope->target &&
            scope_contains(other, target)) return 1;
    }
    return 0;
}

ENTRY int frameCSpecific(ObjectRecord *record, void *frame, void *context, CDispatcher *d) {
    Address pc = d->pc - d->base;
    ObjectPointers pointers = {record, context};
    for (unsigned i = d->index; i < d->table->count; ++i) {
        const CScope *scope = &d->table->entries[i];
        if (!scope_contains(scope, pc)) continue;
        if (record->flags & 0x66u) {
            if ((record->flags & 0x20u) && target_inside_scope(d, scope, d->target - d->base)) break;
            if (!scope->target) {
                d->index = i + 1;
                ((CFinally)(d->base + scope->handler))(1, frame);
            }
        } else if (scope->target) {
            int result = scope->handler == 1 ? 1 : ((CFilter)(d->base + scope->handler))(&pointers, frame);
            if (result < 0) return 0;
            if (result > 0) {
                Address target = d->base + scope->target;
                frame5NlgNotify(target, frame, 1);
                RtlUnwindEx(frame, (void *)target, record, record->code, d->context, d->history);
                frame5NlgReturn2();
            }
        }
    }
    return 1;
}

ENTRY int frameCSpecificNoexcept(ObjectRecord *record, void *frame, void *context, CDispatcher *d) {
    int disposition = frameCSpecific(record, frame, context, d);
    if (disposition == 1 && !(record->flags & 0x66u) && record->code == 0xe06d7363u) {
        ExceptionState *state = exception_state(CRT_FRAME_UCRT_BANK);
        state->record = record;
        state->context = context;
        terminate_bank(CRT_FRAME_UCRT_BANK);
    }
    return disposition;
}
#endif
