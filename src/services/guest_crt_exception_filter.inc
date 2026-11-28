/* C++ 篩選器以例外記錄的拋出端基底解讀 CatchableTypeArray。 */
typedef struct { unsigned flags; int destructor, forward, types; } FilterThrow;
typedef struct { int count, entries[]; } FilterTypes;
#ifdef _WIN64
__declspec(dllimport) Address __stdcall RtlPcToFileHeader(const void *, Address *);
#endif

static Address filter_reference(Address base, int field) {
    return base + (Address)(__INTPTR_TYPE__)field;
}
static Address filter_throw_base(const ObjectRecord *record) {
#ifdef _WIN64
    return record->info[3];
#else
    (void)record;
    return 0;
#endif
}
static int clr_exception(unsigned bank, unsigned code) {
    return code == 0xe0434f4d || (bank >= 2 && bank <= CRT_FRAME_UCRT_BANK && code == 0xe0434352);
}

static int filter_conversions(unsigned bank, const ObjectRecord *record, const CatchHandler *handler,
                              void *destination) {
    const FilterThrow *info = (const FilterThrow *)record->info[2];
    Address base = filter_throw_base(record);
    const FilterTypes *types = (const FilterTypes *)filter_reference(base,info->types);
    for (int i = 0; i < types->count; ++i) {
        const CatchConversion *item = (const CatchConversion *)filter_reference(base,types->entries[i]);
        if (!catch_type_match(bank,handler,item,(const ThrowHeader *)info)) continue;
        ++exception_state(bank)->processing;
        if (destination)
            GuardCatchConstruction(construct_catch,bank|PerformCopy,record,(Address)destination,handler,item);
        return 1;
    }
    return 0;
}

static int exception_filter(unsigned bank, const ObjectPointers *ep, const CatchType *wanted,
                            unsigned flags, void *destination) {
    if (!ep) return 0;
    const ObjectRecord *record = ep->record;
    if ((!wanted || !wanted->name[0]) && (!(flags & 0x40) || clr_exception(bank,record->code))) {
        if (rethrow_marker(record) && !exception_state(bank)->record) return 0;
        ++exception_state(bank)->processing;
        return 1;
    }
    if (!cpp_record(record)) return 0;
    if (!record->info[2]) {
        record = exception_state(bank)->record;
        if (!record) return 0;
    }
    CatchHandler handler = {flags|DirectStorage,0,0};
#ifdef _WIN64
    ExceptionFrame **slots = frame_slot(bank);
    ExceptionFrame *prior = slots[CRT_FRAME_IMAGE_BASE];
    slots[CRT_FRAME_THROW_IMAGE_BASE] = (ExceptionFrame *)record->info[3];
    int match;
    __try {
        Address base = 0;
        if (wanted) base = RtlPcToFileHeader(wanted,&base);
        slots[CRT_FRAME_IMAGE_BASE] = (ExceptionFrame *)base;
        handler.type = (int)((Address)wanted-base);
        match = filter_conversions(bank,record,&handler,destination);
    } __finally {
        slots[CRT_FRAME_IMAGE_BASE] = prior;
    }
    return match;
#else
    handler.type = (int)(Address)wanted;
    return filter_conversions(bank,record,&handler,destination);
#endif
}

static int frame_unwind_filter(unsigned bank, const ObjectPointers *ep) {
    unsigned code = ep->record->code;
    if (code == 0xe06d7363) {
        ExceptionState *state = exception_state(bank);
        if (bank == CRT_FRAME_UCRT_BANK) {
            state->record = ep->record;
            state->context = ep->context;
        } else state->processing = 0;
        terminate_bank(bank);
    }
    if (clr_exception(bank,code)) {
        ExceptionState *state = exception_state(bank);
        if ((int)state->processing > 0) --state->processing;
    }
    return 0;
}

ENTRY int __cdecl frame5_is_exception_typeof(const CatchType *wanted, const ObjectPointers *ep) {
    if (!ep || !ep->record || !cpp_record(ep->record)) abort();
    const FilterThrow *info = (const FilterThrow *)ep->record->info[2];
    Address base = filter_throw_base(ep->record);
    const FilterTypes *types = (const FilterTypes *)filter_reference(base,info->types);
    for (int i = 0; i < types->count; ++i) {
        const CatchConversion *item = (const CatchConversion *)filter_reference(base,types->entries[i]);
        const CatchType *offered = (const CatchType *)filter_reference(base,item->type);
        if (same_catch_type_name(wanted,offered)) return 1;
    }
    return 0;
}

#define EXCEPTION_FILTER_BANK(n) \
    ENTRY int __cdecl frame##n##__CxxExceptionFilter(const ObjectPointers *ep, const CatchType *t, unsigned f, void *dst) \
        { return exception_filter(n,ep,t,f,dst); }
#define UNWIND_FILTER_BANK(n) \
    EXCEPTION_FILTER_BANK(n) \
    ENTRY int __cdecl frame##n##__FrameUnwindFilter(const ObjectPointers *ep) { return frame_unwind_filter(n,ep); }
UNWIND_FILTER_BANK(0)
UNWIND_FILTER_BANK(1)
UNWIND_FILTER_BANK(2)
UNWIND_FILTER_BANK(3)
UNWIND_FILTER_BANK(4)
UNWIND_FILTER_BANK(5)
EXCEPTION_FILTER_BANK(6)
#ifndef _WIN64
EXCEPTION_FILTER_BANK(7)
EXCEPTION_FILTER_BANK(8)
#endif
#undef UNWIND_FILTER_BANK
#undef EXCEPTION_FILTER_BANK
