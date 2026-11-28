typedef void (__cdecl *TerminationHandler)(void);
__declspec(dllimport) __attribute__((noreturn)) void __cdecl abort(void);
__declspec(dllimport) void __cdecl GuardTerminationHandler(TerminationHandler);

static TerminationHandler current_handler(unsigned bank, unsigned slot) {
    return (TerminationHandler)frame_slot(bank)[slot];
}

static TerminationHandler exchange_handler(unsigned bank, unsigned slot, TerminationHandler next,
                                          TerminationHandler fallback) {
    ExceptionFrame **cell = frame_slot(bank) + slot;
    TerminationHandler previous = (TerminationHandler)*cell;
    *cell = (ExceptionFrame *)next;
    return previous ? previous : fallback;
}

static __attribute__((noreturn)) void terminate_bank(unsigned bank) {
    TerminationHandler handler = current_handler(bank, CRT_FRAME_TERMINATE);
    if (handler) GuardTerminationHandler(handler);
    abort();
}

/* unexpected 的處理常式可更換 terminate，也可拋出例外。只有正常返回
   才重新讀取 terminate。整數多載的非零值不代表函式指標。 */
#define TERMINATION_BANK(n) \
    ENTRY void __cdecl frame##n##Terminate(void) { terminate_bank(n); } \
    ENTRY void __cdecl frame##n##Unexpected(void) { \
        TerminationHandler h = current_handler(n, CRT_FRAME_UNEXPECTED); \
        if (h) h(); \
        terminate_bank(n); \
    } \
    ENTRY TerminationHandler __cdecl frame##n##GetTerminate(void) { \
        TerminationHandler h = current_handler(n, CRT_FRAME_TERMINATE); \
        return !h && n == CRT_FRAME_UCRT_BANK ? abort : h; \
    } \
    ENTRY TerminationHandler __cdecl frame##n##GetUnexpected(void) { \
        TerminationHandler h = current_handler(n, CRT_FRAME_UNEXPECTED); \
        return !h && n == CRT_FRAME_UCRT_BANK ? frame##n##Terminate : h; \
    } \
    ENTRY TerminationHandler __cdecl frame##n##SetTerminate(TerminationHandler h) { \
        return exchange_handler(n, CRT_FRAME_TERMINATE, h, n >= 3 && n <= CRT_FRAME_UCRT_BANK ? abort : 0); \
    } \
    ENTRY TerminationHandler __cdecl frame##n##SetUnexpected(TerminationHandler h) { \
        return exchange_handler(n, CRT_FRAME_UNEXPECTED, h, n >= 3 && n <= CRT_FRAME_UCRT_BANK ? frame##n##Terminate : 0); \
    }
#define INTEGER_OVERLOADS(n) \
    ENTRY TerminationHandler __cdecl frame##n##SetTerminateInt(int value) { \
        return value ? 0 : frame##n##SetTerminate(0); \
    } \
    ENTRY TerminationHandler __cdecl frame##n##SetUnexpectedInt(int value) { \
        return value ? 0 : frame##n##SetUnexpected(0); \
    }
TERMINATION_BANK(0) INTEGER_OVERLOADS(0)
TERMINATION_BANK(1) INTEGER_OVERLOADS(1)
TERMINATION_BANK(2) INTEGER_OVERLOADS(2)
TERMINATION_BANK(3) INTEGER_OVERLOADS(3)
TERMINATION_BANK(4) INTEGER_OVERLOADS(4)
TERMINATION_BANK(5)
TERMINATION_BANK(6)
#ifndef _WIN64
TERMINATION_BANK(7)
TERMINATION_BANK(8)
TERMINATION_BANK(9)
#endif
#undef INTEGER_OVERLOADS
#undef TERMINATION_BANK
