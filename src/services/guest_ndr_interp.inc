/* Oi／Oif 程序直譯器：用戶端（NdrpClientCall2、stubless 代理、非同步）與伺服器端（NdrServerCall2、
 * NdrStubCall2）共用程序標頭解析、參數描述與同一套型別引擎。另含 RPC 例外攔截與依堆疊配置呼叫管理常式。 */

/* ---- RPC 例外攔截：與 I_RpcExceptionFilter 相同，不攔截程式錯誤類的致命例外 ---- */

static BOOL rpc_catches(DWORD code)
{
    switch (code) {
    case STATUS_ACCESS_VIOLATION:
    case 0xc0000194u: /* STATUS_POSSIBLE_DEADLOCK */
    case 0xc00000aau: /* STATUS_INSTRUCTION_MISALIGNMENT */
    case STATUS_DATATYPE_MISALIGNMENT:
    case STATUS_PRIVILEGED_INSTRUCTION:
    case STATUS_ILLEGAL_INSTRUCTION:
    case STATUS_BREAKPOINT:
    case STATUS_STACK_OVERFLOW:
    case STATUS_IN_PAGE_ERROR:
    case STATUS_GUARD_PAGE_VIOLATION:
    case STATUS_STACK_BUFFER_OVERRUN:
    case 0xc0000235u: /* STATUS_HANDLE_NOT_CLOSABLE */
    case 0xc0000420u: /* STATUS_ASSERTION_FAILURE */
    case 0xc00002c9u: /* STATUS_REG_NAT_CONSUMPTION */
        return FALSE;
    }
    return TRUE;
}

/* 可變參數入口的參數區：x86 的 MIDL 產生碼傳入單一指標（指向第一個參數），
 * x64 則把各參數直接放在可變參數區。 */
#if defined(__i386__)
#define NDR_VARARG_STACK(args) va_arg(args, BYTE *)
#else
#define NDR_VARARG_STACK(args) ((BYTE *)(args))
#endif

typedef void (*GuardedBody)(void *);
typedef BOOL (*GuardFilter)(DWORD code, void *context);

#if defined(__i386__)
typedef struct {
    void *previous;
    void *handler;
    void *resume[5];
    volatile DWORD code;
    GuardFilter filter;
    void *filter_context;
    GuardedBody unwind;              /* 不攔截的例外展開經過時執行一次（相當於 finally） */
    void *unwind_context;
    BOOL plain_only;                 /* 只攔沒有參數的例外（RPC 狀態碼）；帶參數的語言例外照常傳遞 */
    BOOL overflow;                   /* 搜尋階段看過堆疊溢位：展開通知的記錄可能是合成的，不能靠它判斷 */
} NdrGuard;

static BOOL guard_catches(const NdrGuard *guard, const EXCEPTION_RECORD *record)
{
    if (guard->plain_only && record->NumberParameters) return FALSE;
    return guard->filter ? guard->filter(record->ExceptionCode, guard->filter_context)
                         : rpc_catches(record->ExceptionCode);
}

/* 堆疊溢位的展開在已耗盡的堆疊上執行：不收尾（寧可外洩），避免二次溢位直接終止程序。
 * 外層以 NULL 記錄呼叫 RtlUnwind（STATUS_UNWIND）或 C++ catch 的 STATUS_UNWIND_CONSOLIDATE 都拿不到原碼，
 * 所以以搜尋階段記下的旗標為準。旗標不會清除：溢位後外層以 EXCEPTION_CONTINUE_EXECUTION 繼續、
 * 之後另一個例外再展開經過時也不收尾（只會外洩，不會在耗盡的堆疊上執行）。 */
static void guard_unwinding(NdrGuard *guard, DWORD code)
{
    GuardedBody unwind = guard->unwind;
    guard->unwind = NULL;
    if (unwind && !guard->overflow && code != STATUS_STACK_OVERFLOW) unwind(guard->unwind_context);
}

static EXCEPTION_DISPOSITION __cdecl guard_handler(EXCEPTION_RECORD *record, void *frame, CONTEXT *context,
                                                    void *dispatcher)
{
    (void)context;
    (void)dispatcher;
    NdrGuard *guard = frame;
    /* 自己攔截時以 RtlUnwind 展開到本框架為止，本處理常式不會再收到展開通知；
     * 收到展開表示外層攔下了例外，執行收尾後繼續。 */
    if (record->ExceptionFlags & (EXCEPTION_UNWINDING | EXCEPTION_EXIT_UNWIND)) {
        guard_unwinding(guard, record->ExceptionCode);
        return ExceptionContinueSearch;
    }
    if (record->ExceptionCode == STATUS_STACK_OVERFLOW) guard->overflow = TRUE;
    if (!guard_catches(guard, record)) return ExceptionContinueSearch;
    guard->code = record->ExceptionCode;
    RtlUnwind(guard, NULL, record, NULL);
    __asm__ volatile("movl %0, %%fs:0" ::"r"(guard->previous) : "memory");
    __builtin_longjmp(guard->resume, 1);
}

/* 執行 body(context)；正常結束傳回 0，其間發生 filter 接受的例外時展開到此並傳回例外碼
 * （filter 為 NULL 時依 RPC 例外篩選）。 */
static __attribute__((noinline)) DWORD guarded_full(GuardedBody body, void *context, GuardFilter filter,
                                                    void *filter_context, GuardedBody unwind, void *unwind_context,
                                                    BOOL plain_only)
{
    NdrGuard guard = {.handler = (void *)guard_handler, .filter = filter, .filter_context = filter_context,
                      .unwind = unwind, .unwind_context = unwind_context, .plain_only = plain_only};
    if (__builtin_setjmp(guard.resume) == 0) {
        __asm__ volatile("movl %%fs:0, %0" : "=r"(guard.previous));
        __asm__ volatile("movl %0, %%fs:0" ::"r"(&guard) : "memory");
        body(context);
        __asm__ volatile("movl %0, %%fs:0" ::"r"(guard.previous) : "memory");
        return 0;
    }
    return guard.code ? guard.code : RPC_S_INTERNAL_ERROR;
}
#else
typedef struct {
    volatile DWORD code;
    GuardFilter filter;
    void *filter_context;
    GuardedBody unwind;              /* 不攔截的例外展開經過時執行一次（相當於 finally） */
    void *unwind_context;
    BOOL plain_only;                 /* 只攔沒有參數的例外（RPC 狀態碼）；帶參數的語言例外照常傳遞 */
    BOOL overflow;                   /* 搜尋階段看過堆疊溢位：展開通知的記錄可能是合成的，不能靠它判斷 */
} NdrGuard;

static BOOL guard_catches(const NdrGuard *guard, const EXCEPTION_RECORD *record)
{
    if (guard->plain_only && record->NumberParameters) return FALSE;
    return guard->filter ? guard->filter(record->ExceptionCode, guard->filter_context)
                         : rpc_catches(record->ExceptionCode);
}

/* 堆疊溢位的展開在已耗盡的堆疊上執行：不收尾（寧可外洩），避免二次溢位直接終止程序。
 * 外層以 NULL 記錄呼叫 RtlUnwind（STATUS_UNWIND）或 C++ catch 的 STATUS_UNWIND_CONSOLIDATE 都拿不到原碼，
 * 所以以搜尋階段記下的旗標為準。旗標不會清除：溢位後外層以 EXCEPTION_CONTINUE_EXECUTION 繼續、
 * 之後另一個例外再展開經過時也不收尾（只會外洩，不會在耗盡的堆疊上執行）。 */
static void guard_unwinding(NdrGuard *guard, DWORD code)
{
    GuardedBody unwind = guard->unwind;
    guard->unwind = NULL;
    if (unwind && !guard->overflow && code != STATUS_STACK_OVERFLOW) unwind(guard->unwind_context);
}

ULONG_PTR ndr_guarded_call(NdrGuard *guard, GuardedBody body, void *context) __asm__("ndr_guarded_call");
extern const char ndr_guarded_resume[] __asm__("ndr_guarded_resume");
EXCEPTION_DISPOSITION ndr_guard_handler(EXCEPTION_RECORD *record, void *frame, CONTEXT *context,
                                        DISPATCHER_CONTEXT *dispatcher) __asm__("ndr_guard_handler");

/* 跳板框架 40 位元組，guard 存在 establisher frame+32；展開到 ndr_guarded_resume 並以 1 為傳回值。 */
__attribute__((used)) EXCEPTION_DISPOSITION ndr_guard_handler(EXCEPTION_RECORD *record, void *frame, CONTEXT *context,
                                                              DISPATCHER_CONTEXT *dispatcher)
{
    /* EXCEPTION_UNWINDING｜EXIT_UNWIND｜TARGET_UNWIND｜COLLIDED_UNWIND */
    NdrGuard *guard = *(NdrGuard **)((BYTE *)frame + 32);
    if (record->ExceptionFlags & 0x66u) {
        /* 展開經過（不是展開到本框架的 TARGET_UNWIND）：外層攔下了例外，執行收尾。 */
        if ((record->ExceptionFlags & EXCEPTION_UNWINDING) && !(record->ExceptionFlags & 0x20u))
            guard_unwinding(guard, record->ExceptionCode);
        return ExceptionContinueSearch;
    }
    if (record->ExceptionCode == STATUS_STACK_OVERFLOW) guard->overflow = TRUE;
    if (!guard_catches(guard, record)) return ExceptionContinueSearch;
    guard->code = record->ExceptionCode;
    RtlUnwindEx(frame, (void *)ndr_guarded_resume, record, (void *)1, context, dispatcher->HistoryTable);
    return ExceptionContinueSearch;
}

__asm__(".text\n"
        ".p2align 4\n"
        ".globl ndr_guarded_call\n"
        ".globl ndr_guarded_resume\n"
        ".def ndr_guarded_call; .scl 2; .type 32; .endef\n"
        ".seh_proc ndr_guarded_call\n"
        "ndr_guarded_call:\n"
        "    subq $40, %rsp\n"
        "    .seh_stackalloc 40\n"
        "    .seh_endprologue\n"
        "    movq %rcx, 32(%rsp)\n"
        "    movq %r8, %rcx\n"
        "    callq *%rdx\n"
        "    xorl %eax, %eax\n"
        "ndr_guarded_resume:\n"
        "    addq $40, %rsp\n"
        "    retq\n"
        "    .seh_handler ndr_guard_handler, @except, @unwind\n"
        "    .seh_endproc\n");

static DWORD guarded_full(GuardedBody body, void *context, GuardFilter filter, void *filter_context,
                          GuardedBody unwind, void *unwind_context, BOOL plain_only)
{
    NdrGuard guard = {.filter = filter, .filter_context = filter_context, .unwind = unwind,
                      .unwind_context = unwind_context, .plain_only = plain_only};
    if (!ndr_guarded_call(&guard, body, context)) return 0;
    return guard.code ? guard.code : RPC_S_INTERNAL_ERROR;
}
#endif

/* 執行 body；filter 接受的例外展開到此並傳回例外碼，其餘例外照常往外傳遞，展開經過時先執行 unwind。 */
static DWORD guarded_filter(GuardedBody body, void *context, GuardFilter filter, void *filter_context)
{
    return guarded_full(body, context, filter, filter_context, NULL, NULL, FALSE);
}

static DWORD guarded_finally(GuardedBody body, void *context, GuardedBody unwind, void *unwind_context)
{
    return guarded_full(body, context, NULL, NULL, unwind, unwind_context, FALSE);
}

/* 用戶端：攔下的例外會轉成 RPC 錯誤或只帶例外碼重拋，所以只攔沒有參數的例外；
 * 使用者回呼（user_marshal、generic bind）丟出的 C++／GCC／CLR 例外帶參數，照常傳遞給外層 catch。 */
static DWORD guarded_client(GuardedBody body, void *context, GuardedBody unwind, void *unwind_context)
{
    return guarded_full(body, context, NULL, NULL, unwind, unwind_context, TRUE);
}

static DWORD guarded(GuardedBody body, void *context)
{
    return guarded_filter(body, context, NULL, NULL);
}

/* ---- 依參數堆疊呼叫管理常式 ----
 * x86：複製 bytes 位元組到新堆疊後呼叫，以框架指標復原（cdecl 與 stdcall 皆可）；回傳 edx:eax，
 * floating 非零時把 st(0) 存成 double。x64：前四個欄位同時載入整數與 XMM 暫存器（浮點參數的位元在欄位中），
 * 回傳 rax，xmm0 一律存到 *fp。 */
ULONG64 ndr_invoke(void *routine, const void *args, ULONG bytes, ULONG floating, double *fp) __asm__("ndr_invoke");

#if defined(__i386__)
__asm__(".text\n"
        ".p2align 4\n"
        ".globl ndr_invoke\n"
        "ndr_invoke:\n"
        "    pushl %ebp\n"
        "    movl %esp, %ebp\n"
        "    pushl %esi\n"
        "    pushl %edi\n"
        "    movl 16(%ebp), %ecx\n"
        "    subl %ecx, %esp\n"
        "    andl $-16, %esp\n"
        "    movl 12(%ebp), %esi\n"
        "    movl %esp, %edi\n"
        "    cld\n"
        "    rep movsb\n"
        "    call *8(%ebp)\n"
        "    movl 20(%ebp), %ecx\n"
        "    testl %ecx, %ecx\n"
        "    jz 1f\n"
        "    movl 24(%ebp), %ecx\n"
        "    fstpl (%ecx)\n"
        "1:\n"
        "    leal -8(%ebp), %esp\n"
        "    popl %edi\n"
        "    popl %esi\n"
        "    popl %ebp\n"
        "    ret\n");
#else
__asm__(".text\n"
        ".p2align 4\n"
        ".globl ndr_invoke\n"
        ".def ndr_invoke; .scl 2; .type 32; .endef\n"
        ".seh_proc ndr_invoke\n"
        "ndr_invoke:\n"
        "    pushq %rbp\n"
        "    .seh_pushreg %rbp\n"
        "    pushq %rsi\n"
        "    .seh_pushreg %rsi\n"
        "    pushq %rdi\n"
        "    .seh_pushreg %rdi\n"
        "    movq %rsp, %rbp\n"
        "    .seh_setframe %rbp, 0\n"
        "    .seh_endprologue\n"
        "    movq %rcx, %r10\n"
        "    movl %r8d, %eax\n"
        "    cmpq $32, %rax\n"
        "    jae 1f\n"
        "    movl $32, %eax\n"
        "1:\n"
        "    addq $15, %rax\n"
        "    andq $-16, %rax\n"
        "    subq %rax, %rsp\n"
        "    movq %rdx, %rsi\n"
        "    movq %rsp, %rdi\n"
        "    movl %r8d, %ecx\n"
        "    cld\n"
        "    rep movsb\n"
        "    movq 0(%rsp), %rcx\n"
        "    movq 8(%rsp), %rdx\n"
        "    movq 16(%rsp), %r8\n"
        "    movq 24(%rsp), %r9\n"
        "    movq 0(%rsp), %xmm0\n"
        "    movq 8(%rsp), %xmm1\n"
        "    movq 16(%rsp), %xmm2\n"
        "    movq 24(%rsp), %xmm3\n"
        "    callq *%r10\n"
        "    movq 64(%rbp), %rcx\n"
        "    testq %rcx, %rcx\n"
        "    jz 2f\n"
        "    movsd %xmm0, (%rcx)\n"
        "2:\n"
        "    leaq 0(%rbp), %rsp\n"
        "    popq %rdi\n"
        "    popq %rsi\n"
        "    popq %rbp\n"
        "    retq\n"
        "    .seh_endproc\n");
#endif

/* ---- 程序標頭 ---- */

enum { oi_full_ptr = 0x01, oi_rpcss = 0x02, oi_object = 0x04, oi_rpc_flags = 0x08, oi_ignore_object_exception = 0x10,
       oi_comm_or_fault = 0x20, oi_object_v2 = 0x20, oi_new_init = 0x40 };
enum { opt_server_must_size = 0x01, opt_client_must_size = 0x02, opt_has_return = 0x04, opt_has_pipes = 0x08,
       opt_has_async_uuid = 0x20, opt_has_extensions = 0x40, opt_has_async_handle = 0x80 };
enum { ext_new_corr = 0x01, ext_range_on_conformance = 0x40 };

typedef struct {
    BYTE handle_type, oi_flags;
    ULONG rpc_flags;
    unsigned proc_num, stack_size;
    PFORMAT_STRING handle_desc;
    BOOL oif;
    BYTE opt_flags, ext_flags2;
    unsigned param_count;
    PFORMAT_STRING param_format;
} ProcHeader;

/* Oif 由呼叫的入口決定（*2 系列）；物件程序的舊入口依 Oi_OBJ_USE_V2_INTERPRETER 判斷。 */
static void parse_proc(PFORMAT_STRING f, BOOL oif, ProcHeader *h)
{
    *h = (ProcHeader){0};
    if (!f) { fault(RPC_X_BAD_STUB_DATA); return; }
    h->handle_type = f[0];
    h->oi_flags = f[1];
    f += 2;
    if (h->oi_flags & oi_rpc_flags) { h->rpc_flags = load_u32(f); f += 4; }
    h->proc_num = fmt_u16(f);
    h->stack_size = fmt_u16(f + 2);
    f += 4;
    if (!h->handle_type) {
        h->handle_desc = f;
        switch (f[0]) {
        case FC_BIND_PRIMITIVE: f += 4; break;
        case FC_BIND_GENERIC: case FC_BIND_CONTEXT: f += 6; break;
        default: fault(RPC_X_BAD_STUB_DATA); return;
        }
    }
    h->oif = oif || ((h->oi_flags & oi_object) && (h->oi_flags & oi_object_v2));
    if (h->oif) {
        h->opt_flags = f[4];
        h->param_count = f[5];
        f += 6;
        if (h->opt_flags & opt_has_extensions) {
            if (f[0] < 2) { fault(RPC_X_BAD_STUB_DATA); return; }
            h->ext_flags2 = f[1];
            f += f[0];
        }
    }
    h->param_format = f;
}

typedef struct {
    PARAM_ATTRIBUTES attr;
    unsigned offset;
    BYTE base;
    PFORMAT_STRING type;
} Param;

typedef struct {
    Param *items;
    unsigned count;
    Param inline_items[16];
} ParamList;

static PFORMAT_STRING type_format(PMIDL_STUB_MESSAGE s, unsigned offset);

static BOOL base_slot_wide(BYTE type)
{
    return type == FC_HYPER || type == FC_DOUBLE;
}

static void param_reserve(ParamList *list, unsigned count)
{
    list->count = 0;
    list->items = list->inline_items;
    if (count <= sizeof(list->inline_items) / sizeof(list->inline_items[0])) return;
    list->items = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, count * sizeof(Param));
    if (!list->items) { list->items = list->inline_items; fault(RPC_S_OUT_OF_MEMORY); }
}

static void param_release(ParamList *list)
{
    if (list->items && list->items != list->inline_items) HeapFree(GetProcessHeap(), 0, list->items);
    list->items = list->inline_items;
    list->count = 0;
}

/* 舊 Oi 參數清單沒有堆疊位移：依序累加（x86 以 4 位元組、x64 以 8 位元組為單位），傳回值放在 stack_size 處。 */
static void load_old_params(PMIDL_STUB_MESSAGE s, const ProcHeader *h, ParamList *list)
{
    unsigned count = 0;
    for (PFORMAT_STRING p = h->param_format;; ++count) {
        BYTE kind = p[0];
        if (kind == FC_END) break;
        if (kind == FC_IN_PARAM_BASETYPE) { p += 2; continue; }
        if (kind == FC_RETURN_PARAM_BASETYPE || kind == FC_RETURN_PARAM) { ++count; break; }
        if (kind < FC_IN_PARAM || kind > FC_RETURN_PARAM) { fault(RPC_X_BAD_STUB_DATA); return; }
        p += 4;
    }
    param_reserve(list, count);
    const unsigned unit = sizeof(void *) == 8 ? 8 : 4;
    unsigned offset = (h->oi_flags & oi_object) ? sizeof(void *) : 0;
    PFORMAT_STRING p = h->param_format;
    for (unsigned i = 0; i < count; ++i) {
        Param *item = &list->items[i];
        *item = (Param){0};
        switch (p[0]) {
        case FC_IN_PARAM_BASETYPE:
        case FC_RETURN_PARAM_BASETYPE:
            item->attr.IsBasetype = 1;
            item->base = p[1];
            if (p[0] == FC_RETURN_PARAM_BASETYPE) {
                item->attr.IsOut = item->attr.IsReturn = 1;
                item->offset = h->stack_size;
            } else {
                item->attr.IsIn = 1;
                item->offset = offset;
                offset += sizeof(void *) == 8 ? 8 : base_slot_wide(p[1]) ? 8 : 4;
            }
            p += 2;
            break;
        default:
            item->attr.MustSize = item->attr.MustFree = 1;
            item->attr.IsIn = p[0] == FC_IN_PARAM || p[0] == FC_IN_PARAM_NO_FREE_INST || p[0] == FC_IN_OUT_PARAM;
            item->attr.IsOut = p[0] == FC_IN_OUT_PARAM || p[0] == FC_OUT_PARAM || p[0] == FC_RETURN_PARAM;
            item->attr.IsReturn = p[0] == FC_RETURN_PARAM;
            item->attr.IsDontCallFreeInst = p[0] == FC_IN_PARAM_NO_FREE_INST;
            item->type = type_format(s, fmt_u16(p + 2));
            if (!pointer_type(item->type[0]) && item->type[0] != FC_BIND_CONTEXT) item->attr.IsByValue = 1;
            if (item->attr.IsReturn) item->offset = h->stack_size;
            else {
                item->offset = offset;
                offset += (p[1] ? p[1] : 1) * unit;
            }
            p += 4;
            break;
        }
        list->count = i + 1;
    }
}

static void load_params(PMIDL_STUB_MESSAGE s, const ProcHeader *h, ParamList *list)
{
    if (!h->oif) { load_old_params(s, h, list); return; }
    param_reserve(list, h->param_count);
    PFORMAT_STRING p = h->param_format;
    for (unsigned i = 0; i < h->param_count; ++i, p += 6) {
        Param *item = &list->items[i];
        uint16_t bits = fmt_u16(p);
        __builtin_memcpy(&item->attr, &bits, sizeof(bits));
        item->offset = fmt_u16(p + 2);
        item->base = 0;
        item->type = NULL;
        if (item->attr.IsBasetype) item->base = p[4];
        else item->type = type_format(s, fmt_u16(p + 4));
        list->count = i + 1;
    }
}

/* 依值傳遞的結構：x86 在參數欄位內；x64 只有 1、2、4、8 位元組放在欄位，其餘傳位址。 */
static BOOL by_value_in_slot(PMIDL_STUB_MESSAGE s, PFORMAT_STRING t)
{
    if (sizeof(void *) == 4) return TRUE;
    ULONG size = fixed_size(s, t);
    return size == 1 || size == 2 || size == 4 || size == 8;
}

/* 直譯器略過的參數：主要繫結控制代碼以 FC_IGNORE 或繫結格式出現在舊 Oi 清單中。 */
static BOOL skipped_param(const Param *p)
{
    if (p->attr.IsBasetype) return p->base == FC_IGNORE;
    return p->type[0] == FC_BIND_PRIMITIVE || p->type[0] == FC_BIND_GENERIC;
}

static void correlation_begin(PMIDL_STUB_MESSAGE s, const ProcHeader *h, void *cache, ULONG bytes)
{
    if (!(h->ext_flags2 & ext_new_corr)) return;
    s->CorrDespIncrement = (h->ext_flags2 & ext_range_on_conformance) ? 12 : 2;
    NdrCorrelationInitialize(s, cache, bytes, 0);
}

/* 依傳送端資料表示就地轉換已收到的緩衝區。 */
static void convert_received(PMIDL_STUB_MESSAGE s, const ProcHeader *h)
{
    if ((s->RpcMsg->DataRepresentation & 0xffff) == NDR_LOCAL_DATA_REPRESENTATION) return;
    if (h->oif) NdrConvert2(s, h->param_format, (LONG)h->param_count);
    else NdrConvert(s, h->param_format);
}

/* ---- 用戶端 ---- */

typedef struct {
    PMIDL_STUB_DESC desc;
    ProcHeader h;
    ParamList params;
    BYTE *stack;
    MIDL_STUB_MESSAGE s;
    RPC_MESSAGE rpc;
    void *object;
    RPC_BINDING_HANDLE handle;
    GENERIC_UNBIND_ROUTINE unbind;
    void *generic_object;
    RPC_ASYNC_STATE *async;
    BOOL keep_reply, replied;
    BOOL zeroed;                     /* 只有 [out] 的參數已清零：失敗清除才可釋放其內容 */
    union {
        LONG_PTR value;
        ULONG64 wide;
        BYTE bytes[16];
    } ret;
    BYTE corr_cache[256];
} ClientCall;

static void *generic_value(const void *where, unsigned size)
{
    ULONG_PTR value = 0;
    if (!where) { fault(RPC_X_NULL_REF_POINTER); return NULL; }
    __builtin_memcpy(&value, where, size && size < sizeof(value) ? size : sizeof(value));
    return (void *)value;
}

static RPC_BINDING_HANDLE callback_binding(void);

static void client_bind(ClientCall *c)
{
    const ProcHeader *h = &c->h;
    if (h->oi_flags & oi_object) return;
    PFORMAT_STRING d = h->handle_desc;
    if (d) {
        BYTE *slot = c->stack + fmt_u16(d + 2);
        BOOL via = (d[1] & HANDLE_PARAM_IS_VIA_PTR) != 0;
        BYTE *where = via ? *(BYTE **)slot : slot;
        if (!where) { fault(RPC_X_NULL_REF_POINTER); return; }
        switch (d[0]) {
        case FC_BIND_PRIMITIVE:
            c->handle = *(RPC_BINDING_HANDLE *)where;
            return;
        case FC_BIND_GENERIC: {
            if (!c->desc->aGenericBindingRoutinePairs) { fault(RPC_X_BAD_STUB_DATA); return; }
            const GENERIC_BINDING_ROUTINE_PAIR *pair = &c->desc->aGenericBindingRoutinePairs[d[4]];
            c->generic_object = generic_value(where, d[1] & 0x0f);
            c->handle = pair->pfnBind(c->generic_object);
            c->unbind = pair->pfnUnbind;
            return;
        }
        case FC_BIND_CONTEXT:
            c->handle = NDRCContextBinding(*(NDR_CCONTEXT *)where);
            return;
        }
        fault(RPC_X_BAD_STUB_DATA);
        return;
    }
    switch (h->handle_type) {
    case FC_AUTO_HANDLE:
        c->handle = c->desc->IMPLICIT_HANDLE_INFO.pAutoHandle ? *c->desc->IMPLICIT_HANDLE_INFO.pAutoHandle : NULL;
        return;
    case FC_BIND_PRIMITIVE:
        if (!c->desc->IMPLICIT_HANDLE_INFO.pPrimitiveHandle) { fault(RPC_S_INVALID_BINDING); return; }
        c->handle = *c->desc->IMPLICIT_HANDLE_INFO.pPrimitiveHandle;
        return;
    case FC_BIND_GENERIC: {
        GENERIC_BINDING_INFO *info = c->desc->IMPLICIT_HANDLE_INFO.pGenericBindingInfo;
        if (!info || !info->pfnBind) { fault(RPC_S_INVALID_BINDING); return; }
        c->generic_object = generic_value(info->pObj, info->Size);
        c->handle = info->pfnBind(c->generic_object);
        c->unbind = info->pfnUnbind;
        return;
    }
    case FC_CALLBACK_HANDLE:
        c->handle = callback_binding();
        return;
    }
    fault(RPC_X_BAD_STUB_DATA);
}

static void client_context_param(ClientCall *c, const Param *p, BYTE *slot, int op)
{
    MIDL_STUB_MESSAGE *s = &c->s;
    BYTE flags = p->type[1];
    NDR_CCONTEXT *where = (flags & HANDLE_PARAM_IS_VIA_PTR) && !p->attr.IsReturn ? *(NDR_CCONTEXT **)slot
                                                                                  : (NDR_CCONTEXT *)slot;
    switch (op) {
    case NDR_SIZE:
        wire_take(s, NDR_SIZE, 4, context_wire_bytes);
        return;
    case NDR_MARSHALL:
        if (!where) { fault(RPC_X_NULL_REF_POINTER); return; }
        NdrClientContextMarshall(s, *where, !(flags & HANDLE_PARAM_IS_OUT) || (flags & NDR_CONTEXT_HANDLE_CANNOT_BE_NULL));
        return;
    case NDR_UNMARSHALL:
        if (!where) { fault(RPC_X_NULL_REF_POINTER); return; }
        NdrClientContextUnmarshall(s, where, c->rpc.Handle ? c->rpc.Handle : c->handle);
        return;
    }
}

static void client_param(ClientCall *c, const Param *p, int op)
{
    MIDL_STUB_MESSAGE *s = &c->s;
    if (skipped_param(p)) return;
    BYTE *slot = p->attr.IsReturn ? c->ret.bytes : c->stack + p->offset;
    s->pPointerQueueState = NULL;
    if (p->attr.IsBasetype) {
        BYTE *memory = slot;
        if (p->attr.IsSimpleRef) {
            memory = *(BYTE **)slot;
            if (!memory) { fault(RPC_X_NULL_REF_POINTER); return; }
        }
        scalar_walk(s, op, memory, p->base, FALSE);
        return;
    }
    PFORMAT_STRING t = p->type;
    if (t[0] == FC_BIND_CONTEXT) { client_context_param(c, p, slot, op); return; }
    if (p->attr.IsSimpleRef) {
        BYTE *memory = *(BYTE **)slot;
        if (!memory) { fault(RPC_X_NULL_REF_POINTER); return; }
        walk(s, op, memory, t, FALSE);
        return;
    }
    if (p->attr.IsByValue && !p->attr.IsReturn) {
        BYTE *memory = by_value_in_slot(s, t) ? slot : *(BYTE **)slot;
        walk(s, op, memory, t, FALSE);
        return;
    }
    walk(s, op, slot, t, FALSE);
}

static RPC_STATUS async_set_handle(RPC_MESSAGE *message, RPC_ASYNC_STATE *async);

/* 還原回覆中的 [out] 參數與傳回值；非同步呼叫在完成時才執行。 */
static void client_receive(ClientCall *c)
{
    MIDL_STUB_MESSAGE *s = &c->s;
    convert_received(s, &c->h);
    for (unsigned i = 0; i < c->params.count; ++i) {
        const Param *p = &c->params.items[i];
        if (p->attr.IsOut || p->attr.IsReturn) client_param(c, p, NDR_UNMARSHALL);
    }
    if (s->fHasNewCorrDesc) NdrCorrelationPass(s);
}

static void client_receive_body(void *context)
{
    client_receive(context);
}

static ULONG out_size(PMIDL_STUB_MESSAGE s, PFORMAT_STRING t);

/* 只有 [out] 的參數在呼叫前清零：呼叫端傳入的內容未定義，還原（介面指標先 Release、
 * 指標沿用既有目的地）與失敗時的釋放都以清零後的內容為準。 */
static void client_zero_out(ClientCall *c)
{
    MIDL_STUB_MESSAGE *s = &c->s;
    for (unsigned i = 0; i < c->params.count; ++i) {
        const Param *p = &c->params.items[i];
        if (!p->attr.IsOut || p->attr.IsIn || p->attr.IsReturn || skipped_param(p)) continue;
        void *target = *(void **)(c->stack + p->offset);
        if (!target) continue;
        if (p->attr.IsBasetype) { __builtin_memset(target, 0, scalar_layout(p->base).memory); continue; }
        PFORMAT_STRING t = p->type;
        if (t[0] == FC_BIND_CONTEXT) continue;
        if (p->attr.IsSimpleRef) __builtin_memset(target, 0, out_size(s, t));
        else if (t[0] == FC_RP) __builtin_memset(target, 0, out_size(s, pointee_format(t)));
    }
    c->zeroed = TRUE;
}

static void client_body(void *context)
{
    ClientCall *c = context;
    MIDL_STUB_MESSAGE *s = &c->s;
    const ProcHeader *h = &c->h;
    BOOL object = (h->oi_flags & oi_object) != 0;
    if (object) {
        c->object = *(void **)c->stack;
        NdrProxyInitialize(c->object, &c->rpc, s, c->desc, h->proc_num);
    } else NdrClientInitializeNew(&c->rpc, s, c->desc, h->proc_num);
    if (h->oi_flags & oi_rpc_flags) c->rpc.RpcFlags = h->rpc_flags;
    s->StackTop = c->stack;
    if (h->oi_flags & oi_full_ptr) s->FullPtrXlatTables = NdrFullPointerXlatInit(0, XLAT_CLIENT);
    correlation_begin(s, h, c->corr_cache, sizeof(c->corr_cache));
    load_params(s, h, &c->params);
    client_bind(c);
    client_zero_out(c);
    s->BufferLength = 0;
    for (unsigned i = 0; i < c->params.count; ++i)
        if (c->params.items[i].attr.IsIn) client_param(c, &c->params.items[i], NDR_SIZE);
    if (object) NdrProxyGetBuffer(c->object, s);
    else if (!h->handle_desc && h->handle_type == FC_AUTO_HANDLE) NdrNsGetBuffer(s, s->BufferLength, c->handle);
    else NdrGetBuffer(s, s->BufferLength, c->handle);
    if (c->async) check_status(async_set_handle(&c->rpc, c->async));
    for (unsigned i = 0; i < c->params.count; ++i)
        if (c->params.items[i].attr.IsIn) client_param(c, &c->params.items[i], NDR_MARSHALL);
    if (object) NdrProxySendReceive(c->object, s);
    else NdrSendReceive(s, s->Buffer);
    if (c->keep_reply) { c->replied = TRUE; return; }
    client_receive(c);
}

/* 失敗時清除 [out] 參數，呼叫端不會拿到部分還原的資料。 */
static void clear_outputs_body(void *context)
{
    ClientCall *c = context;
    /* 清零前（初始化或繫結就失敗）呼叫端的 [out] 內容未定義，不可釋放。 */
    if (!c->zeroed) return;
    for (unsigned i = 0; i < c->params.count; ++i) {
        const Param *p = &c->params.items[i];
        if (!p->attr.IsOut || p->attr.IsIn || p->attr.IsReturn || skipped_param(p)) continue;
        BYTE *slot = c->stack + p->offset;
        void *target = *(void **)slot;
        if (!target) continue;
        if (p->attr.IsBasetype) { __builtin_memset(target, 0, scalar_layout(p->base).memory); continue; }
        if (p->type[0] == FC_BIND_CONTEXT) continue;
        if (p->attr.IsSimpleRef) {
            c->s.pPointerQueueState = NULL;
            walk(&c->s, NDR_FREE, target, p->type, FALSE);
            __builtin_memset(target, 0, out_size(&c->s, p->type));
        } else if (p->type[0] >= FC_RP && p->type[0] <= FC_FP) NdrClearOutParameters(&c->s, p->type, target);
    }
}

static void client_cleanup(ClientCall *c)
{
    MIDL_STUB_MESSAGE *s = &c->s;
    if (c->h.oi_flags & oi_object) {
        if (c->object) NdrProxyFreeBuffer(c->object, s);
    } else NdrFreeBuffer(s);
    if (c->unbind) c->unbind(c->generic_object, c->handle);
    if (s->FullPtrXlatTables) {
        NdrFullPointerXlatFree(s->FullPtrXlatTables);
        s->FullPtrXlatTables = NULL;
    }
    if (s->pCorrInfo) NdrCorrelationFree(s);
}

/* x64 可變參數的 float 已提升為 double，換回欄位中的 float 位元。 */
static void demote_float_args(ClientCall *c)
{
    if (sizeof(void *) != 8) return;
    for (unsigned i = 0; i < c->params.count; ++i) {
        const Param *p = &c->params.items[i];
        if (!p->attr.IsBasetype || p->base != FC_FLOAT || p->attr.IsSimpleRef || p->attr.IsReturn) continue;
        double value;
        __builtin_memcpy(&value, c->stack + p->offset, sizeof(value));
        float narrow = (float)value;
        __builtin_memcpy(c->stack + p->offset, &narrow, sizeof(narrow));
    }
}

static void params_unwind(void *context)
{
    param_release(&((ClientCall *)context)->params);
}

static void parse_params_body(void *context)
{
    ClientCall *c = context;
    c->s.StubDesc = c->desc;
    load_params(&c->s, &c->h, &c->params);
}

typedef struct {
    BOOL promoted_floats;            /* x64 可變參數入口 */
    const double *float_registers;   /* x64 stubless 跳板保存的 xmm1～xmm3 */
    RPC_ASYNC_STATE *async;
    BOOL keep_reply;
} ClientOptions;

/* 回報錯誤前先釋放參數表（超過內建容量時是另外配置的）；fault 不會返回。 */
static void client_fault(ClientCall *c, DWORD code)
{
    param_release(&c->params);
    fault(code);
}

static CLIENT_CALL_RETURN client_finish(ClientCall *c, DWORD code)
{
    CLIENT_CALL_RETURN result;
    result.Simple = c->ret.value;
    const ProcHeader *h = &c->h;
    if (!code) return result;
    if (h->oi_flags & oi_object) {
        if (h->oi_flags & oi_ignore_object_exception) { client_fault(c, code); return result; }
        (void)guarded(clear_outputs_body, c);
        result.Simple = NdrProxyErrorHandler(code);
        return result;
    }
    if ((h->oi_flags & oi_comm_or_fault) && c->desc->CommFaultOffsets) {
        const COMM_FAULT_OFFSETS *o = &c->desc->CommFaultOffsets[h->proc_num];
        ULONG *comm = NULL, *failure = NULL;
        if (o->CommOffset == -1) comm = (ULONG *)&c->ret.value;
        else if (o->CommOffset >= 0) comm = *(ULONG **)(c->stack + o->CommOffset);
        if (o->FaultOffset == -1) failure = (ULONG *)&c->ret.value;
        else if (o->FaultOffset >= 0) failure = *(ULONG **)(c->stack + o->FaultOffset);
        RPC_STATUS status = NdrMapCommAndFaultStatus(&c->s, comm, failure, code);
        if (status == RPC_S_OK) {
            result.Simple = c->ret.value;
            return result;
        }
        code = status;
    }
    client_fault(c, code);
    return result;
}

static void client_unwind(void *context)
{
    ClientCall *c = context;
    client_cleanup(c);
    param_release(&c->params);
}

static CLIENT_CALL_RETURN client_call(PMIDL_STUB_DESC desc, PFORMAT_STRING format, BYTE *stack, BOOL oif,
                                      const ClientOptions *options, ClientCall *keep)
{
    ClientCall local;
    ClientCall *c = keep ? keep : &local;
    __builtin_memset(c, 0, sizeof(*c));
    if (!desc || !stack) { fault(RPC_X_BAD_STUB_DATA); CLIENT_CALL_RETURN none = {0}; return none; }
    c->desc = desc;
    c->stack = stack;
    c->params.items = c->params.inline_items;
    parse_proc(format, oif, &c->h);
    if (options) {
        c->async = options->async;
        c->keep_reply = options->keep_reply;
        if (options->promoted_floats || options->float_registers) {
            /* 浮點修正要先知道參數型別；描述解析不涉及傳輸，失敗直接以例外回報。 */
            DWORD code = guarded_finally(parse_params_body, c, params_unwind, c);
            if (code) { param_release(&c->params); fault(code); }
            if (options->promoted_floats) demote_float_args(c);
            if (options->float_registers && sizeof(void *) == 8)
                for (unsigned i = 0; i < c->params.count; ++i) {
                    const Param *p = &c->params.items[i];
                    unsigned index = p->offset / 8;
                    if (!p->attr.IsBasetype || p->attr.IsSimpleRef || p->attr.IsReturn || index < 1 || index > 3 ||
                        (p->base != FC_FLOAT && p->base != FC_DOUBLE)) continue;
                    __builtin_memcpy(stack + p->offset, &options->float_registers[index - 1],
                                     p->base == FC_FLOAT ? 4 : 8);
                }
            param_release(&c->params);
            __builtin_memset(&c->s, 0, sizeof(c->s));
        }
    }
    /* 非 RPC 例外（例如 [in] 參數的存取違規）照常往外傳遞，展開經過時歸還通道、緩衝區與參數表。 */
    DWORD code = guarded_client(client_body, c, client_unwind, c);
    if (!c->keep_reply || code) client_cleanup(c);
    CLIENT_CALL_RETURN result = client_finish(c, code);
    if (!c->keep_reply || code) param_release(&c->params);
    return result;
}

CLIENT_CALL_RETURN RPC_VAR_ENTRY NdrpClientCall2(PMIDL_STUB_DESC desc, PFORMAT_STRING format, unsigned char *stack)
{
    return client_call(desc, format, stack, TRUE, NULL, NULL);
}

/* 程序標頭的堆疊大小（x86 stdcall 由被呼叫端彈出）。 */
static unsigned proc_stack_size(PFORMAT_STRING f)
{
    return fmt_u16(f + ((f[1] & oi_rpc_flags) ? 8 : 4));
}

/* ---- 伺服器端 ---- */

typedef struct {
    PMIDL_STUB_DESC desc;
    PFORMAT_STRING format;
    ProcHeader h;
    BOOL oif;
    ParamList params;
    RPC_MESSAGE *rpc;
    MIDL_STUB_MESSAGE s;
    IRpcStubBuffer *stub;
    IRpcChannelBuffer *channel;
    DWORD *phase;
    void *routine;
    STUB_THUNK thunk;
    void *server_object;
    RPC_BINDING_HANDLE binding;      /* 明確 primitive 繫結控制代碼經指標傳入時的存放處 */
    GuardedBody abandon;             /* 例外穿過 server_call 往外傳遞時，呼叫端的額外收尾 */
    void *abandon_context;
    BYTE *args;
    ULONG args_bytes;
    NDR_SCONTEXT *contexts;
    RPC_ASYNC_STATE *async;          /* 非同步伺服器程序傳給管理常式的狀態 */
    GuardedBody split;               /* 取代單次管理常式呼叫（DCOM 非同步的 Begin_／Finish_） */
    void *split_context;
    BYTE corr_cache[256];
} ServerCall;

static void set_phase(ServerCall *c, DWORD phase)
{
    if (c->phase) *c->phase = phase;
}

/* [out] 參數的接收區：一致性尾端依頂層相關描述計算。 */
static ULONG out_size(PMIDL_STUB_MESSAGE s, PFORMAT_STRING t)
{
    ULONG size = fixed_size(s, t);
    PFORMAT_STRING tail = NULL;
    switch (t[0]) {
    case FC_CSTRUCT: case FC_CPSTRUCT: case FC_CVSTRUCT: tail = fmt_follow(t + 4); break;
    case FC_BOGUS_STRUCT: if (fmt_u16(t + 4)) tail = fmt_follow(t + 4); break;
    case FC_CARRAY: case FC_CVARRAY: case FC_C_CSTRING: case FC_C_WSTRING: case FC_C_SSTRING: tail = t; break;
    case FC_BOGUS_ARRAY: if (corr_present(t + 4)) tail = t; break;
    }
    if (!tail) return size;
    ArrayInfo a = array_info(s, tail);
    PFORMAT_STRING corr = a.kind == 2 ? a.string.correlation : a.conformance;
    if (!corr) { fault(RPC_X_BAD_STUB_DATA); return 0; }
    return checked_sum(size, checked_product(corr_count(s, corr, NULL), a.element));
}

static void server_in(ServerCall *c, unsigned index)
{
    MIDL_STUB_MESSAGE *s = &c->s;
    const Param *p = &c->params.items[index];
    if (skipped_param(p)) return;
    BYTE *slot = c->args + p->offset;
    s->pPointerQueueState = NULL;
    if (p->attr.IsBasetype) {
        if (p->attr.IsReturn) return;
        BYTE *memory = slot;
        if (p->attr.IsSimpleRef) {
            memory = allocate_zeroed(s, 8);
            *(BYTE **)slot = memory;
        }
        if (p->attr.IsIn) scalar_walk(s, NDR_UNMARSHALL, memory, p->base, FALSE);
        return;
    }
    PFORMAT_STRING t = p->type;
    if (t[0] == FC_BIND_CONTEXT) {
        NDR_SCONTEXT context = p->attr.IsIn ? NdrServerContextNewUnmarshall(s, t) : NdrContextHandleInitialize(s, t);
        c->contexts[index] = context;
        if (p->attr.IsReturn) return;
        void *value = (t[1] & HANDLE_PARAM_IS_VIA_PTR) || p->attr.IsOut ? (void *)&context->userContext
                                                                        : context->userContext;
        __builtin_memcpy(slot, &value, sizeof(value));
        return;
    }
    if (p->attr.IsReturn) return;
    if (p->attr.IsSimpleRef) {
        BYTE *memory = allocate_zeroed(s, p->attr.IsIn ? peek_flat_size(s, t) : out_size(s, t));
        *(BYTE **)slot = memory;
        if (p->attr.IsIn) walk(s, NDR_UNMARSHALL, memory, t, FALSE);
        return;
    }
    if (p->attr.IsByValue) {
        BYTE *memory = slot;
        if (!by_value_in_slot(s, t)) {
            memory = allocate_zeroed(s, fixed_size(s, t));
            *(BYTE **)slot = memory;
        }
        if (p->attr.IsIn) walk(s, NDR_UNMARSHALL, memory, t, FALSE);
        return;
    }
    if (p->attr.IsIn) { walk(s, NDR_UNMARSHALL, slot, t, FALSE); return; }
    /* 只有 [out] 的參照指標：伺服器配置 referent 供管理常式填入。 */
    if (!pointer_type(t[0]) || t[0] == FC_IP) { fault(RPC_X_BAD_STUB_DATA); return; }
    *(BYTE **)slot = allocate_zeroed(s, out_size(s, pointee_format(t)));
}

static void server_out(ServerCall *c, unsigned index, int op)
{
    MIDL_STUB_MESSAGE *s = &c->s;
    const Param *p = &c->params.items[index];
    if (skipped_param(p)) return;
    BYTE *slot = c->args + p->offset;
    s->pPointerQueueState = NULL;
    if (p->attr.IsBasetype) {
        scalar_walk(s, op, p->attr.IsSimpleRef ? *(BYTE **)slot : slot, p->base, FALSE);
        return;
    }
    PFORMAT_STRING t = p->type;
    if (t[0] == FC_BIND_CONTEXT) {
        if (op == NDR_SIZE) { wire_take(s, NDR_SIZE, 4, context_wire_bytes); return; }
        NDR_RUNDOWN rundown = c->desc->apfnNdrRundownRoutines ? c->desc->apfnNdrRundownRoutines[t[2]] : NULL;
        NdrServerContextNewMarshall(s, c->contexts[index], rundown, t);
        return;
    }
    if (p->attr.IsSimpleRef) { walk(s, op, *(BYTE **)slot, t, FALSE); return; }
    walk(s, op, slot, t, FALSE);
}

static int server_return_kind(const ServerCall *c, const Param **out)
{
    *out = NULL;
    for (unsigned i = 0; i < c->params.count; ++i)
        if (c->params.items[i].attr.IsReturn) {
            *out = &c->params.items[i];
            if ((*out)->attr.IsBasetype && ((*out)->base == FC_FLOAT || (*out)->base == FC_DOUBLE)) return 1;
            return 0;
        }
    return 0;
}

static void server_dispatch(ServerCall *c)
{
    MIDL_STUB_MESSAGE *s = &c->s;
    set_phase(c, STUB_CALL_SERVER);
    if (c->split) {
        c->split(c->split_context);
        return;
    }
    if (c->thunk) {
        s->StackTop = c->args;
        c->thunk(s);
        return;
    }
    if (!c->routine) { fault(RPC_S_PROCNUM_OUT_OF_RANGE); return; }
    const Param *ret = NULL;
    int floating = server_return_kind(c, &ret);
    double fp = 0;
    ULONG64 value = ndr_invoke(c->routine, c->args, c->h.stack_size, (ULONG)floating, &fp);
    /* 非同步管理常式沒有傳回值，回覆可能已由 RpcAsyncCompleteCall（本執行緒或其他執行緒）封送。 */
    if (!ret || c->async) return;
    BYTE *slot = c->args + ret->offset;
    if (ret->attr.IsBasetype) {
        if (ret->base == FC_FLOAT) {
            /* x86 經 fstpl 已是 double；x64 的 xmm0 低 32 位元就是 float。 */
            float narrow;
            if (sizeof(void *) == 8) __builtin_memcpy(&narrow, &fp, sizeof(narrow));
            else narrow = (float)fp;
            __builtin_memcpy(slot, &narrow, sizeof(narrow));
        } else if (ret->base == FC_DOUBLE) __builtin_memcpy(slot, &fp, sizeof(fp));
        else __builtin_memcpy(slot, &value, scalar_layout(ret->base).memory);
        return;
    }
    if (ret->type[0] == FC_BIND_CONTEXT) {
        unsigned index = (unsigned)(ret - c->params.items);
        c->contexts[index]->userContext = (void *)(ULONG_PTR)value;
        return;
    }
    __builtin_memcpy(slot, &value, sizeof(void *));
}

static void server_reply(ServerCall *c);

static void server_parse_body(void *context)
{
    ServerCall *c = context;
    parse_proc(c->format, c->oif, &c->h);
}

static void server_body(void *context)
{
    ServerCall *c = context;
    MIDL_STUB_MESSAGE *s = &c->s;
    const ProcHeader *h = &c->h;
    set_phase(c, STUB_UNMARSHAL);
    if (c->channel) NdrStubInitialize(c->rpc, s, c->desc, c->channel);
    else NdrServerInitializeNew(c->rpc, s, c->desc);
    if (h->oi_flags & oi_full_ptr) s->FullPtrXlatTables = NdrFullPointerXlatInit(0, XLAT_SERVER);
    /* 非同步呼叫的回覆可能由其他執行緒在分派返回前封送：相關資訊在分派前就釋放。 */
    correlation_begin(s, h, c->corr_cache, sizeof(c->corr_cache));
    load_params(s, h, &c->params);
    ULONG bytes = h->stack_size;
    for (unsigned i = 0; i < c->params.count; ++i)
        if (c->params.items[i].offset + 16u > bytes) bytes = c->params.items[i].offset + 16u;
    c->args_bytes = bytes + 16u;
    c->args = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, c->args_bytes);
    c->contexts = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (c->params.count + 1) * sizeof(NDR_SCONTEXT));
    if (!c->args || !c->contexts) { fault(RPC_S_OUT_OF_MEMORY); return; }
    s->StackTop = c->args;
    if (h->oi_flags & oi_object) __builtin_memcpy(c->args, &c->server_object, sizeof(void *));
    if (c->async) __builtin_memcpy(c->args, &c->async, sizeof(void *));
    /* 明確 primitive 繫結控制代碼：管理常式拿到這次呼叫的繫結。 */
    if (!(h->oi_flags & oi_object) && h->handle_desc && h->handle_desc[0] == FC_BIND_PRIMITIVE) {
        ULONG offset = fmt_u16(h->handle_desc + 2);
        if (offset + sizeof(void *) > c->args_bytes) { fault(RPC_X_BAD_STUB_DATA); return; }
        c->binding = c->rpc->Handle;
        void *value = (h->handle_desc[1] & HANDLE_PARAM_IS_VIA_PTR) ? (void *)&c->binding : (void *)c->binding;
        __builtin_memcpy(c->args + offset, &value, sizeof(value));
    }
    convert_received(s, h);
    /* 先還原全部 [in]，只有 [out] 的參數依還原後的大小再配置（size_is 可參照後面的 [in]）。 */
    for (unsigned i = 0; i < c->params.count; ++i)
        if (c->params.items[i].attr.IsIn) server_in(c, i);
    if (s->fHasNewCorrDesc) NdrCorrelationPass(s);
    for (unsigned i = 0; i < c->params.count; ++i)
        if (!c->params.items[i].attr.IsIn) server_in(c, i);
    if (c->async && s->pCorrInfo) NdrCorrelationFree(s);
    server_dispatch(c);
    if (c->async) return;            /* [out] 在 RpcAsyncCompleteCall 時封送 */
    server_reply(c);
}

/* 計算並封送 [out] 參數與傳回值到回覆緩衝區。 */
static void server_reply(ServerCall *c)
{
    MIDL_STUB_MESSAGE *s = &c->s;
    set_phase(c, STUB_MARSHAL);
    s->BufferLength = 0;
    for (unsigned i = 0; i < c->params.count; ++i) {
        const Param *p = &c->params.items[i];
        if (p->attr.IsOut || p->attr.IsReturn) server_out(c, i, NDR_SIZE);
    }
    if (c->channel) NdrStubGetBuffer(c->stub, c->channel, s);
    else NdrServerInitializeMarshall(c->rpc, s);
    for (unsigned i = 0; i < c->params.count; ++i) {
        const Param *p = &c->params.items[i];
        if (p->attr.IsOut || p->attr.IsReturn) server_out(c, i, NDR_MARSHALL);
    }
    c->rpc->BufferLength = (ULONG)(s->Buffer - (BYTE *)c->rpc->Buffer);
}

/* 釋放本次呼叫配置的參數記憶體；[out] 由管理常式配置的資料一併釋放。 */
static void server_free_body(void *context)
{
    ServerCall *c = context;
    MIDL_STUB_MESSAGE *s = &c->s;
    if (!c->args) return;
    for (unsigned i = 0; i < c->params.count; ++i) {
        const Param *p = &c->params.items[i];
        if (skipped_param(p)) continue;
        BYTE *slot = c->args + p->offset;
        s->pPointerQueueState = NULL;
        if (p->attr.IsBasetype) {
            BYTE *memory = *(BYTE **)slot;
            if (p->attr.IsSimpleRef && memory && s->pfnFree) {
                *(BYTE **)slot = NULL;
                s->pfnFree(memory);
            }
            continue;
        }
        PFORMAT_STRING t = p->type;
        if (t[0] == FC_BIND_CONTEXT) continue;
        if (p->attr.IsDontCallFreeInst && (t[0] == FC_TRANSMIT_AS || t[0] == FC_REPRESENT_AS)) continue;
        if (p->attr.IsSimpleRef || (p->attr.IsByValue && !by_value_in_slot(s, t))) {
            BYTE *memory = *(BYTE **)slot;
            if (!memory) continue;
            *(BYTE **)slot = NULL;
            walk(s, NDR_FREE, memory, t, FALSE);
            if (s->pfnFree) s->pfnFree(memory);
            continue;
        }
        walk(s, NDR_FREE, slot, t, FALSE);
        if (pointer_type(t[0])) *(BYTE **)slot = NULL;
    }
}

/* 釋放參數與本次呼叫的配置；非同步呼叫在完成或中止時才執行。 */
static void server_release(ServerCall *c)
{
    (void)guarded(server_free_body, c);
    if (c->s.FullPtrXlatTables) {
        NdrFullPointerXlatFree(c->s.FullPtrXlatTables);
        c->s.FullPtrXlatTables = NULL;
    }
    if (c->args) HeapFree(GetProcessHeap(), 0, c->args);
    if (c->contexts) HeapFree(GetProcessHeap(), 0, c->contexts);
    c->args = NULL;
    c->contexts = NULL;
    param_release(&c->params);
}

/* 不攔截的例外（存取違規等）穿過管理常式往外傳遞時，展開經過這裡先釋放本次呼叫的配置，
 * 再執行呼叫端登記的收尾（非同步呼叫的參照、DCOM 拆分呼叫的參數區）。 */
static void server_unwind(void *context)
{
    ServerCall *c = context;
    if (!c->async) {
        if (c->s.pCorrInfo) NdrCorrelationFree(&c->s);
        server_release(c);
    }
    if (c->abandon) c->abandon(c->abandon_context);
}

static DWORD server_call(ServerCall *c)
{
    c->params.items = c->params.inline_items;
    DWORD code = guarded_finally(server_parse_body, c, server_unwind, c);
    if (!code) code = guarded_finally(server_body, c, server_unwind, c);
    if (c->async) return code;       /* 參數與相關資訊由 rpc_server_call 依參照計數釋放 */
    if (c->s.pCorrInfo) NdrCorrelationFree(&c->s);
    server_release(c);
    return code;
}
