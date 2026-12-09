#include "mfc140u_exception_abi.h"

typedef struct MfcSimpleException {
    MfcException base;
    BOOL auto_delete, initialized, loaded;
    WCHAR message[128];
    UINT resource;
} MfcSimpleException;
typedef struct MfcOleException { MfcException base; HRESULT result; } MfcOleException;

_Static_assert(sizeof(MfcSimpleException) == 280 && sizeof(MfcOleException) == 12, "x86 MFC 衍生例外");

void WINAPI __attribute__((noreturn)) AfxThrowInvalidArgException(void);

static const MfcRuntimeClass *object_base_class(void) { return &mfc_class_CObject; }
static const MfcRuntimeClass *__attribute__((thiscall)) memory_runtime_class(const MfcException *exception) {
    (void)exception;
    return &mfc_class_CMemoryException;
}
static const MfcRuntimeClass *__attribute__((thiscall)) invalid_arg_runtime_class(const MfcException *exception) {
    (void)exception;
    return &mfc_class_CInvalidArgException;
}
static const MfcRuntimeClass *__attribute__((thiscall)) user_exception_runtime_class(const MfcException *exception) {
    (void)exception;
    return &mfc_class_CUserException;
}
static const MfcRuntimeClass *__attribute__((thiscall)) ole_runtime_class(const MfcException *exception) {
    (void)exception;
    return &mfc_class_COleException;
}

BOOL __attribute__((thiscall)) MfcClassIsDerivedFrom(const MfcRuntimeClass *runtime, const MfcRuntimeClass *base) {
    if (!runtime || !base)
        AfxThrowInvalidArgException();
    for (; runtime; runtime = runtime->get_base ? runtime->get_base() : NULL) {
        if (runtime == base)
            return TRUE;
    }
    return FALSE;
}

BOOL __attribute__((thiscall)) MfcObjectIsKindOf(const void *object, const MfcRuntimeClass *base) {
    if (!object)
        AfxThrowInvalidArgException();
    typedef const MfcRuntimeClass *(__attribute__((thiscall)) *RuntimeClassMethod)(const void *);
    const RuntimeClassMethod get_class = (*(const RuntimeClassMethod *const *)object)[0];
    return MfcClassIsDerivedFrom(get_class(object), base);
}

static MfcException *__attribute__((thiscall)) exception_destroy(MfcException *exception, UINT flags) {
    if ((flags & 1) && exception->auto_delete)
        HeapFree(state_heap, 0, exception);
    return exception;
}

static void __attribute__((thiscall)) exception_serialize(MfcException *exception, void *archive) {
    (void)exception;
    (void)archive;
}
static void __attribute__((thiscall)) exception_assert_valid(const MfcException *exception) { (void)exception; }
static void __attribute__((thiscall)) exception_dump(const MfcException *exception, void *context) {
    (void)exception;
    (void)context;
}

static BOOL exception_message(DWORD code, WCHAR *buffer, UINT size, UINT *help) {
    if (help)
        *help = 0;
    if (!buffer || !size)
        return FALSE;
    *buffer = 0;
    return FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                          NULL, code, 0, buffer, size, NULL) != 0;
}
static BOOL __attribute__((thiscall)) memory_message(const MfcException *instance, WCHAR *buffer, UINT size, UINT *help) {
    (void)instance;
    return exception_message(ERROR_NOT_ENOUGH_MEMORY, buffer, size, help);
}
// COleException::GetErrorMessage：以系統訊息表格式化 SCODE（系統預設語言），截斷複製到呼叫端緩衝區。
// 宿主訊息表若不收 FACILITY_WIN32 的 HRESULT，退回其 Win32 錯誤碼再查一次。
BOOL __attribute__((thiscall)) MfcOleExceptionGetErrorMessage(const MfcException *instance, WCHAR *buffer, UINT size,
                                                             UINT *help) {
    if (help)
        *help = 0;
    const HRESULT error = ((const MfcOleException *)instance)->result;
    const DWORD language = MAKELANGID(LANG_NEUTRAL, SUBLANG_SYS_DEFAULT);
    WCHAR *text = NULL;
    DWORD length = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM, NULL, (DWORD)error,
                                  language, (WCHAR *)&text, 0, NULL);
    if (!length && HRESULT_FACILITY(error) == FACILITY_WIN32)
        length = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM, NULL,
                                (DWORD)HRESULT_CODE(error), language, (WCHAR *)&text, 0, NULL);
    if (!length || !text) {
        if (buffer && size)
            *buffer = 0;
        return FALSE;
    }
    if (buffer && size)
        lstrcpynW(buffer, text, (int)size);
    LocalFree(text);
    return TRUE;
}
#define ole_exception_message MfcOleExceptionGetErrorMessage

// COleException::Process：把 CATCH_ALL 攔到的例外轉成 SCODE（COleException 取其 m_sc）。
HRESULT WINAPI MfcOleExceptionProcess(const MfcException *exception) {
    if (MfcObjectIsKindOf(exception, &mfc_class_COleException))
        return ((const MfcOleException *)exception)->result;
    if (MfcObjectIsKindOf(exception, &mfc_class_CMemoryException))
        return E_OUTOFMEMORY;
    if (MfcObjectIsKindOf(exception, &mfc_class_CNotSupportedException))
        return E_NOTIMPL;
    return E_UNEXPECTED;
}
static BOOL __attribute__((thiscall)) invalid_arg_message(const MfcException *instance, WCHAR *buffer, UINT size, UINT *help) {
    (void)instance;
    return exception_message(ERROR_INVALID_PARAMETER, buffer, size, help);
}
static BOOL __attribute__((thiscall)) user_exception_message(const MfcException *instance, WCHAR *buffer, UINT size, UINT *help) {
    (void)instance;
    // CUserException 代表使用者已收到通知，例外沒有另外的錯誤字串。
    if (help)
        *help = 0;
    if (size && buffer)
        *buffer = 0;
    return FALSE;
}

// CException::Delete：m_bAutoDelete 大於 0 才經 vtable 刪除。
void __attribute__((thiscall)) MfcExceptionDelete(MfcException *exception) {
    if (exception->auto_delete > 0)
        exception->vtable->destroy(exception, 1);
}

int WINAPI MfcAfxMessageBoxText(LPCWSTR, UINT, UINT);
int WINAPI MfcAfxMessageBoxResource(UINT, UINT, UINT);

int __attribute__((thiscall)) MfcExceptionReportError(MfcException *exception, UINT flags, UINT message_id) {
    WCHAR message[512];
    UINT help = 0;
    if (exception->vtable->get_message(exception, message, ARRAYSIZE(message), &help))
        return MfcAfxMessageBoxText(message, flags, help);
    return MfcAfxMessageBoxResource(message_id ? message_id : 0xf020, flags, help);
}

static const MfcExceptionVtable memory_exception_vtable = {
    memory_runtime_class, exception_destroy, exception_serialize, exception_assert_valid,
    exception_dump, memory_message, memory_message, MfcExceptionReportError
};
static const MfcExceptionVtable ole_exception_vtable = {
    ole_runtime_class, exception_destroy, exception_serialize, exception_assert_valid,
    exception_dump, ole_exception_message, ole_exception_message, MfcExceptionReportError
};
static MfcSimpleException memory_exception = {.base = {&memory_exception_vtable, FALSE}};
static const MfcExceptionVtable invalid_arg_exception_vtable = {
    invalid_arg_runtime_class, exception_destroy, exception_serialize, exception_assert_valid,
    exception_dump, invalid_arg_message, invalid_arg_message, MfcExceptionReportError
};
static MfcSimpleException invalid_arg_exception = {.base = {&invalid_arg_exception_vtable, FALSE}};
static const MfcExceptionVtable user_exception_vtable = {
    user_exception_runtime_class, exception_destroy, exception_serialize, exception_assert_valid,
    exception_dump, user_exception_message, user_exception_message, MfcExceptionReportError
};
static MfcSimpleException user_exception = {.base = {&user_exception_vtable, FALSE}};

typedef struct MfcThrowTypeDescriptor { const void *vtable; void *cached; char name[32]; } MfcThrowTypeDescriptor;
typedef struct MfcCatchableType {
    UINT flags;
    const MfcThrowTypeDescriptor *type;
    int member, vbtable, vbase, size;
    void *copy;
} MfcCatchableType;
typedef struct MfcCatchableTypes { UINT count; const MfcCatchableType *types[5]; } MfcCatchableTypes;
typedef struct MfcThrowInfo { UINT flags; void *destroy, *forward; const MfcCatchableTypes *types; } MfcThrowInfo;
_Static_assert(sizeof(MfcThrowInfo) == 16 && sizeof(MfcCatchableType) == 28, "x86 MSVC ThrowInfo");

// MSVC 的指標例外直接複製位址。這些基底都在物件起點。
#define MFC_POINTER_TYPE(tag, decorated) \
    static const MfcThrowTypeDescriptor tag##_desc = {.name = decorated}; \
    static const MfcCatchableType tag##_type = {1, &tag##_desc, 0, -1, 0, sizeof(void *), NULL}
MFC_POINTER_TYPE(memory, ".PAVCMemoryException@@");
MFC_POINTER_TYPE(invalid_arg, ".PAVCInvalidArgException@@");
MFC_POINTER_TYPE(user, ".PAVCUserException@@");
MFC_POINTER_TYPE(simple, ".PAVCSimpleException@@");
MFC_POINTER_TYPE(ole, ".PAVCOleException@@");
MFC_POINTER_TYPE(dao, ".PAVCDaoException@@");
MFC_POINTER_TYPE(exception, ".PAVCException@@");
MFC_POINTER_TYPE(object, ".PAVCObject@@");
MFC_POINTER_TYPE(pointer, ".PAX");
#undef MFC_POINTER_TYPE

static const MfcCatchableTypes memory_types = {5, {&memory_type, &simple_type, &exception_type, &object_type, &pointer_type}};
static const MfcCatchableTypes invalid_arg_types = {5, {&invalid_arg_type, &simple_type, &exception_type, &object_type, &pointer_type}};
static const MfcCatchableTypes user_types = {5, {&user_type, &simple_type, &exception_type, &object_type, &pointer_type}};
static const MfcCatchableTypes ole_types = {4, {&ole_type, &exception_type, &object_type, &pointer_type}};
static const MfcCatchableTypes dao_types = {4, {&dao_type, &exception_type, &object_type, &pointer_type}};
static const MfcThrowInfo memory_throw = {.types = &memory_types}, ole_throw = {.types = &ole_types};
static const MfcThrowInfo invalid_arg_throw = {.types = &invalid_arg_types};
static const MfcThrowInfo user_throw = {.types = &user_types};
static const MfcThrowInfo dao_throw = {.types = &dao_types};

__declspec(dllimport) __attribute__((noreturn)) void WINAPI _CxxThrowException(void *, const MfcThrowInfo *);

void WINAPI __attribute__((noreturn)) AfxThrowMemoryException(void) {
    MfcException *exception = &memory_exception.base;
    _CxxThrowException(&exception, &memory_throw);
}

void WINAPI __attribute__((noreturn)) AfxThrowInvalidArgException(void) {
    MfcException *exception = &invalid_arg_exception.base;
    _CxxThrowException(&exception, &invalid_arg_throw);
}

void WINAPI __attribute__((noreturn)) AfxThrowUserException(void) {
    MfcException *exception = &user_exception.base;
    _CxxThrowException(&exception, &user_throw);
}

void WINAPI __attribute__((noreturn)) AfxThrowOleException(HRESULT error) {
    MfcOleException *exception = HeapAlloc(state_heap, 0, sizeof(*exception));
    if (!exception)
        AfxThrowMemoryException();
    *exception = (MfcOleException){{&ole_exception_vtable, TRUE}, error};
    _CxxThrowException(&exception, &ole_throw);
}

// CException 建構不寫入 vtable（AFX_NOVTABLE），只設定 m_bAutoDelete。
MfcException *__attribute__((thiscall)) MfcExceptionConstruct(MfcException *exception) {
    exception->auto_delete = TRUE;
    return exception;
}

MfcException *__attribute__((thiscall)) MfcExceptionConstructAuto(MfcException *exception, BOOL auto_delete) {
    exception->auto_delete = auto_delete;
    return exception;
}

BOOL __attribute__((thiscall)) MfcExceptionGetErrorMessageConst(const MfcException *exception, WCHAR *buffer, UINT size,
                                                               UINT *help) {
    (void)exception;
    if (help)
        *help = 0;
    if (size && buffer)
        *buffer = 0;
    return FALSE;
}

// 非 const 版本轉呼叫 vtable 第 6 格（const 版本）。
BOOL __attribute__((thiscall)) MfcExceptionGetErrorMessage(MfcException *exception, WCHAR *buffer, UINT size, UINT *help) {
    return exception->vtable->get_message_const(exception, buffer, size, help);
}

int WINAPI AfxLoadStringW(UINT, WCHAR *, UINT);

void __attribute__((thiscall)) MfcSimpleExceptionInitString(MfcSimpleException *exception) {
    exception->initialized = TRUE;
    exception->loaded = AfxLoadStringW(exception->resource, exception->message, ARRAYSIZE(exception->message)) != 0;
}

BOOL __attribute__((thiscall)) MfcSimpleExceptionGetErrorMessage(const MfcSimpleException *exception, WCHAR *buffer,
                                                                UINT size, UINT *help) {
    if (!buffer || !size)
        return FALSE;
    if (help)
        *help = 0;
    if (!exception->initialized)
        MfcSimpleExceptionInitString((MfcSimpleException *)exception);
    if (exception->loaded) {
        UINT at = 0;
        while (at + 1 < size && exception->message[at]) {
            buffer[at] = exception->message[at];
            ++at;
        }
        buffer[at] = 0;
    } else {
        *buffer = 0;
    }
    return exception->loaded;
}
