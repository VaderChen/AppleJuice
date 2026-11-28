#include "crt_catch_flags.h"

/* EH 的型別、複製建構子欄位在 Win32 是絕對位址，在 Win64 是有號 RVA。
   HandlerType 使用處理端基底，CatchableType 使用拋出端基底。 */
typedef struct { unsigned flags; int type, displacement; } CatchHandler;
typedef struct { int member, vbptr, vbase; } CatchDisplacement;
typedef struct {
    unsigned flags;
    int type;
    CatchDisplacement adjustment;
    int size, constructor;
} CatchConversion;
typedef struct { void *vtable, *spare; char name[1]; } CatchType;

static Address catch_address(unsigned bank, unsigned cell, int field) {
#ifdef _WIN64
    return (Address)frame_slot(bank)[cell] + (Address)(__INTPTR_TYPE__)field;
#else
    (void)bank;
    (void)cell;
    return (Address)(unsigned)field;
#endif
}

static const CatchType *handler_type(unsigned bank, const CatchHandler *handler) {
    return handler->type ? (const CatchType *)catch_address(bank, CRT_FRAME_IMAGE_BASE, handler->type) : 0;
}

static int same_catch_type_name(const CatchType *a, const CatchType *b) {
    const char *left = a->name, *right = b->name;
    while (*left == *right && *left) { ++left; ++right; }
    return *left == *right;
}

static int catch_type_match(unsigned bank, const CatchHandler *handler,
                            const CatchConversion *conversion, const ThrowHeader *info) {
    const CatchType *wanted = handler_type(bank, handler);
    if (!wanted || !wanted->name[0]) return 1;
    /* VC12 起，Platform::Exception 的匹配可由 bad_alloc 轉換提供。 */
    if (crt_catch_oom(bank,handler->flags,conversion->flags)) return 1;
    const CatchType *offered = (const CatchType *)catch_address(bank, CRT_FRAME_THROW_IMAGE_BASE, conversion->type);
    if (wanted != offered && !same_catch_type_name(wanted,offered)) return 0;
    if ((conversion->flags & 2) && !(handler->flags & 8)) return 0;
    return crt_catch_qualifiers(handler->flags,conversion->flags,info->flags,sizeof(Address)==8);
}

static Address catch_adjust(Address object, CatchDisplacement pmd) {
    if (pmd.vbptr >= 0) {
        object += (Address)pmd.vbptr;
        Address table = *(const Address *)object;
        object += (Address)(__INTPTR_TYPE__)*(const int *)(table + (Address)(__INTPTR_TYPE__)pmd.vbase);
    }
    return object + (Address)(__INTPTR_TYPE__)pmd.member;
}

typedef Address (__cdecl *OomFactory)(void);
typedef int (__cdecl *BuildBody)(unsigned, const ObjectRecord *, Address,
                                 const CatchHandler *, const CatchConversion *, OomFactory);
__declspec(dllimport) int __cdecl GuardCatchConstruction(BuildBody, unsigned, const ObjectRecord *,
                                                          Address, const CatchHandler *, const CatchConversion *);
enum { PerformCopy = 0x100, DirectStorage = 0x80000000u };

/* 派送器已解碼 FH3 或 FH4 的目的位址，直接進入相同的轉換與複製流程。 */
ENTRY int __cdecl frameConstructCatch(unsigned mode, const ObjectRecord *record, Address target,
                                      unsigned flags, const CatchConversion *conversion, OomFactory make_oom) {
    const unsigned bank = mode & 0xff;
    if (!target) terminate_bank(bank);
    Address object = record->info[1];
    if (crt_catch_oom(bank,flags,conversion->flags) && make_oom) {
        object = make_oom();
        if (!object) terminate_bank(bank);
        *(Address *)target = catch_adjust(object, conversion->adjustment);
        return 0;
    }
    if (!object) terminate_bank(bank);
    if (flags & 8) {
        *(Address *)target = catch_adjust(object, conversion->adjustment);
        return 0;
    }
    if (conversion->flags & 1) {
        __builtin_memmove((void *)target, (void *)object, (Size)conversion->size);
        if (conversion->size == (int)sizeof(Address) && *(Address *)target)
            *(Address *)target = catch_adjust(*(Address *)target, conversion->adjustment);
        return 0;
    }
    Address ctor = conversion->constructor ? catch_address(bank, CRT_FRAME_THROW_IMAGE_BASE, conversion->constructor) : 0;
    if (!ctor) {
        __builtin_memmove((void *)target, (void *)catch_adjust(object, conversion->adjustment), (Size)conversion->size);
        return 0;
    }
    int virtual_bases = (conversion->flags & 4) != 0;
    if (!(mode & PerformCopy)) return 1 + virtual_bases;
    void *source = (void *)catch_adjust(object, conversion->adjustment);
    if (virtual_bases) ((void (__thiscall *)(void *, void *, int))ctor)((void *)target, source, 1);
    else ((void (__thiscall *)(void *, void *))ctor)((void *)target, source);
    return 0;
}

static int __cdecl construct_catch(unsigned mode, const ObjectRecord *record, Address frame,
                                   const CatchHandler *handler, const CatchConversion *conversion,
                                   OomFactory make_oom) {
    unsigned bank = mode & 0xff;
    const CatchType *type = handler_type(bank, handler);
    if (!type || !type->name[0] || (!handler->displacement && !(handler->flags & DirectStorage))) return 0;
    Address target = frame;
    if (!(handler->flags & DirectStorage)) {
#ifdef _WIN64
        target = *(const Address *)frame;
#else
        target += 3 * sizeof(Address);
#endif
        target += (Address)(__INTPTR_TYPE__)handler->displacement;
    }
    return frameConstructCatch(mode,record,target,handler->flags,conversion,make_oom);
}

#define CATCH_BANK(n) \
    ENTRY int __cdecl frame##n##__TypeMatch(const CatchHandler *h, const CatchConversion *c, const ThrowHeader *t) \
        { return catch_type_match(n,h,c,t); } \
    ENTRY int __cdecl frame##n##__BuildCatchObjectHelper(const ObjectRecord *r, Address f, const CatchHandler *h, const CatchConversion *c) \
        { return GuardCatchConstruction(construct_catch,n,r,f,h,c); } \
    ENTRY void __cdecl frame##n##__BuildCatchObject(const ObjectRecord *r, Address f, const CatchHandler *h, const CatchConversion *c) \
        { GuardCatchConstruction(construct_catch,n|PerformCopy,r,f,h,c); }
CATCH_BANK(0)
CATCH_BANK(1)
CATCH_BANK(2)
CATCH_BANK(3)
CATCH_BANK(4)
CATCH_BANK(5)
#undef CATCH_BANK
