// CInternetSession、CInternetConnection／CHttpConnection、CInternetFile／CHttpFile、CInternetException 與
// AfxParseURL 系列。版面、vtable 與錯誤語義依 x86 MFC 14；連線、要求、讀寫與 Cookie 一律交給引擎 wininet。
// 會話對照表：MFC 把每個連線／要求控制代碼對應到所屬 CInternetSession，狀態回呼由此找回會話並轉呼叫
// 虛擬 OnStatusCallback。FTP 與 Gopher 專屬類別（CFtpConnection、CGopherFile 等）另批實作。
#include <shlwapi.h>
#include <wininet.h>

#define AFX_INET_SERVICE_FTP INTERNET_SERVICE_FTP
#define AFX_INET_SERVICE_GOPHER INTERNET_SERVICE_GOPHER
#define AFX_INET_SERVICE_HTTP INTERNET_SERVICE_HTTP
#define AFX_INET_SERVICE_UNK 0x1000u
#define AFX_INET_SERVICE_FILE 0x1001u
#define AFX_INET_SERVICE_MAILTO 0x1002u
#define AFX_INET_SERVICE_NNTP 0x1006u
#define AFX_INET_SERVICE_HTTPS 0x100bu
// 解析網址時的元件緩衝長度（字元數，不含結尾）：與 MFC 相同的 INTERNET_MAX_URL_LENGTH。
#define INTERNET_URL_CHARS 0x824

typedef struct MfcInternetSession MfcInternetSession;
typedef struct MfcInternetSessionVtable {
    MfcSlot runtime_class, destroy, serialize, assert_valid, dump;
    void (__attribute__((thiscall)) *close)(MfcInternetSession *);
    void (__attribute__((thiscall)) *on_status_callback)(MfcInternetSession *, DWORD_PTR, DWORD, void *, DWORD);
} MfcInternetSessionVtable;

struct MfcInternetSession {
    const MfcInternetSessionVtable *vtable;
    DWORD_PTR context;
    HINTERNET session;
    INTERNET_STATUS_CALLBACK previous_callback;
    BOOL callback_enabled;
};

typedef struct MfcInternetConnection MfcInternetConnection;
typedef struct MfcInternetConnectionVtable {
    MfcSlot runtime_class, destroy, serialize, assert_valid, dump;
    void (__attribute__((thiscall)) *close)(MfcInternetConnection *);
} MfcInternetConnectionVtable;

struct MfcInternetConnection {
    const MfcInternetConnectionVtable *vtable;
    HINTERNET connection;
    DWORD_PTR context;
    MfcInternetSession *session;
    MfcString server_name;
    INTERNET_PORT port;
};

typedef struct MfcHttpConnection {
    MfcInternetConnection base;
    MfcString server_name;
} MfcHttpConnection;

typedef struct MfcInternetFile {
    MfcStdioFile base;
    HINTERNET file;
    BOOL read_mode;
    DWORD_PTR context;
    HINTERNET connection;
    MfcString server_name;
    UINT write_buffer_size, write_buffer_position;
    BYTE *write_buffer;
    UINT read_buffer_size, read_buffer_position;
    BYTE *read_buffer;
    UINT read_buffer_bytes;
} MfcInternetFile;

typedef struct MfcHttpFile {
    MfcInternetFile base;
    MfcString object, verb;
} MfcHttpFile;

typedef struct MfcHttpFileVtable {
    MfcStdioFileVtable base;
    MfcString *(__attribute__((thiscall)) *get_file_url)(const MfcHttpFile *, MfcString *);
} MfcHttpFileVtable;

typedef struct MfcInternetException {
    MfcException base;
    DWORD error;
    DWORD_PTR context;
} MfcInternetException;

_Static_assert(sizeof(MfcInternetSession) == 20 && sizeof(MfcInternetSessionVtable) == 7 * 4, "x86 CInternetSession");
_Static_assert(sizeof(MfcInternetConnection) == 24 && offsetof(MfcInternetConnection, port) == 20 &&
               sizeof(MfcHttpConnection) == 28, "x86 CInternetConnection／CHttpConnection");
_Static_assert(sizeof(MfcInternetFile) == 0x48 && offsetof(MfcInternetFile, file) == 0x18 &&
               offsetof(MfcInternetFile, server_name) == 0x28 && offsetof(MfcInternetFile, read_buffer) == 0x40 &&
               sizeof(MfcHttpFile) == 0x50 && sizeof(MfcHttpFileVtable) == 28 * 4, "x86 CInternetFile／CHttpFile");
_Static_assert(sizeof(MfcInternetException) == 16, "x86 CInternetException");

// ---- 會話對照表 ----

static CRITICAL_SECTION internet_session_lock;
static MfcMap internet_session_map;

static void internet_attach(void) {
    InitializeCriticalSection(&internet_session_lock);
    MfcMapPtrToPtrConstruct(&internet_session_map, 10);
}

static void internet_detach(void) {
    MfcScalarMapDestruct(&internet_session_map);
    DeleteCriticalSection(&internet_session_lock);
}

static void internet_session_bind(HINTERNET handle, MfcInternetSession *session) {
    EnterCriticalSection(&internet_session_lock);
    *MfcPointerMapAt(&internet_session_map, handle) = session;
    LeaveCriticalSection(&internet_session_lock);
}

static void internet_session_unbind(HINTERNET handle) {
    EnterCriticalSection(&internet_session_lock);
    MfcPointerMapRemoveKey(&internet_session_map, handle);
    LeaveCriticalSection(&internet_session_lock);
}

// ---- CInternetException ----

static const MfcExceptionVtable internet_exception_vtable;

MfcInternetException *__attribute__((thiscall)) MfcInternetExceptionConstruct(MfcInternetException *exception,
                                                                            DWORD error) {
    exception->error = error;
    exception->base.auto_delete = TRUE;
    exception->base.vtable = &internet_exception_vtable;
    return exception;
}

void __attribute__((thiscall)) MfcInternetExceptionDestruct(MfcInternetException *exception) {
    exception->base.vtable = &internet_exception_vtable;
}

static MfcException *__attribute__((thiscall)) internet_exception_destroy(MfcException *exception, UINT flags) {
    return object_delete(exception, flags, (MfcObjectDestructor)MfcInternetExceptionDestruct,
                         sizeof(MfcInternetException));
}

// 先找 wininet 模組的訊息表，再找系統訊息；延伸錯誤（ERROR_INTERNET_EXTENDED_ERROR）改用伺服器最後回應文字。
BOOL __attribute__((thiscall)) MfcInternetExceptionGetErrorMessage(const MfcInternetException *exception,
                                                                  WCHAR *buffer, UINT size, UINT *help) {
    if (help)
        *help = 0;
    WCHAR *message = NULL;
    DWORD length = 0;
    HMODULE module = LoadLibraryExW(L"WININET.DLL", NULL, LOAD_LIBRARY_AS_IMAGE_RESOURCE | LOAD_LIBRARY_AS_DATAFILE_EXCLUSIVE);
    if (!module)
        module = LoadLibraryExW(L"WININET.DLL", NULL, LOAD_LIBRARY_AS_DATAFILE);
    if (module)
        length = FormatMessageW(FORMAT_MESSAGE_FROM_HMODULE | FORMAT_MESSAGE_ALLOCATE_BUFFER, module, exception->error,
                                MAKELANGID(LANG_NEUTRAL, SUBLANG_SYS_DEFAULT), (WCHAR *)&message, 0, NULL);
    if (!length)
        length = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_ALLOCATE_BUFFER, NULL, exception->error,
                                MAKELANGID(LANG_NEUTRAL, SUBLANG_SYS_DEFAULT), (WCHAR *)&message, 0, NULL);
    if (module)
        FreeLibrary(module);
    if (!length) {
        *buffer = 0;
        return FALSE;
    }
    if (exception->error == ERROR_INTERNET_EXTENDED_ERROR) {
        DWORD code = 0, needed = 0;
        if (!InternetGetLastResponseInfoW(&code, NULL, &needed) && GetLastError() == ERROR_INSUFFICIENT_BUFFER) {
            WCHAR *response = LocalAlloc(LPTR, needed * sizeof(WCHAR));
            if (response) {
                InternetGetLastResponseInfoW(&code, response, &needed);
                if (size >= needed)
                    copy_truncated(buffer, size, response);
                else
                    *buffer = 0;
                LocalFree(response);
            } else {
                *buffer = 0;
            }
        }
    } else {
        copy_truncated(buffer, size, message);
    }
    LocalFree(message);
    return TRUE;
}

static const MfcExceptionVtable internet_exception_vtable = {
    (void *)MfcClassCInternetException, internet_exception_destroy, exception_serialize, exception_assert_valid,
    exception_dump, (void *)MfcExceptionGetErrorMessage, (void *)MfcInternetExceptionGetErrorMessage,
    MfcExceptionReportError};

#define MFC_POINTER_TYPE(tag, decorated) \
    static const MfcThrowTypeDescriptor tag##_desc = {.name = decorated}; \
    static const MfcCatchableType tag##_type = {1, &tag##_desc, 0, -1, 0, sizeof(void *), NULL}
MFC_POINTER_TYPE(internet_exception, ".PAVCInternetException@@");
#undef MFC_POINTER_TYPE
static const MfcCatchableTypes internet_exception_types = {
    4, {&internet_exception_type, &exception_type, &object_type, &pointer_type}};
static const MfcThrowInfo internet_exception_throw = {.types = &internet_exception_types};

// 錯誤碼照原樣保存（呼叫端已在失敗點取得 GetLastError）。
static void __attribute__((noreturn)) internet_throw(DWORD_PTR context, DWORD error) {
    MfcInternetException *exception = MfcInternetExceptionConstruct(mfc_allocate(sizeof(*exception)), error);
    exception->context = context;
    _CxxThrowException(&exception, &internet_exception_throw);
}

void WINAPI __attribute__((noreturn)) AfxThrowInternetException(DWORD_PTR context, DWORD error) {
    internet_throw(context, error ? error : GetLastError());
}

static void __attribute__((noreturn)) internet_throw_last(DWORD_PTR context) { internet_throw(context, GetLastError()); }

// ---- 網址解析與控制代碼種類 ----

DWORD WINAPI AfxGetInternetHandleType(HINTERNET handle) {
    DWORD type, length = sizeof(type);
    if (!handle || !InternetQueryOptionW(handle, INTERNET_OPTION_HANDLE_TYPE, &type, &length))
        return AFX_INET_SERVICE_UNK;
    return type;
}

// 先正規化再拆解。ICU_ESCAPE／ICU_DECODE 只在要求路徑時生效：瀏覽器模式改為拆解後就地解碼路徑
// （保留查詢字串），否則交給 InternetCrackUrl 的 ICU_ESCAPE。
static BOOL parse_url_worker(const WCHAR *url, URL_COMPONENTSW *parts, DWORD *service, INTERNET_PORT *port,
                             DWORD flags) {
    if (!parts || !url)
        return FALSE;
    const DWORD canonical_flags = flags & (ICU_NO_ENCODE | ICU_NO_META | ICU_ENCODE_SPACES_ONLY | ICU_BROWSER_MODE);
    DWORD crack_flags = 0;
    BOOL unescape_path = FALSE;
    if ((flags & (ICU_ESCAPE | ICU_DECODE)) && parts->dwUrlPathLength) {
        if (flags & ICU_BROWSER_MODE)
            unescape_path = TRUE;
        else
            crack_flags = ICU_ESCAPE;
    }
    WCHAR local[INTERNET_URL_CHARS];
    WCHAR *canonical = local;
    DWORD length = INTERNET_URL_CHARS;
    if (!InternetCanonicalizeUrlW(url, local, &length, canonical_flags)) {
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || length > MAXDWORD / sizeof(WCHAR))
            return FALSE;
        canonical = MfcOperatorNew(length * sizeof(WCHAR));
        if (!canonical)
            return FALSE;
        if (!InternetCanonicalizeUrlW(url, canonical, &length, canonical_flags)) {
            MfcOperatorDelete(canonical);
            return FALSE;
        }
    }
    const BOOL cracked = InternetCrackUrlW(canonical, 0, crack_flags, parts);
    if (unescape_path) {
        if ((parts->lpszUrlPath && wcslen(parts->lpszUrlPath) >= INTERNET_URL_CHARS) ||
            FAILED(UrlUnescapeW(parts->lpszUrlPath, NULL, NULL, URL_UNESCAPE_INPLACE | URL_DONT_UNESCAPE_EXTRA_INFO))) {
            if (canonical != local)
                MfcOperatorDelete(canonical);
            return FALSE;
        }
        parts->dwUrlPathLength = parts->lpszUrlPath ? (DWORD)wcslen(parts->lpszUrlPath) : 0;
    }
    if (canonical != local)
        MfcOperatorDelete(canonical);
    if (!cracked) {
        *service = AFX_INET_SERVICE_UNK;
        return FALSE;
    }
    *port = parts->nPort;
    switch (parts->nScheme) {
    case INTERNET_SCHEME_FTP: *service = AFX_INET_SERVICE_FTP; break;
    case INTERNET_SCHEME_GOPHER: *service = AFX_INET_SERVICE_GOPHER; break;
    case INTERNET_SCHEME_HTTP: *service = AFX_INET_SERVICE_HTTP; break;
    case INTERNET_SCHEME_HTTPS: *service = AFX_INET_SERVICE_HTTPS; break;
    case INTERNET_SCHEME_FILE: *service = AFX_INET_SERVICE_FILE; break;
    case INTERNET_SCHEME_NEWS: *service = AFX_INET_SERVICE_NNTP; break;
    case INTERNET_SCHEME_MAILTO: *service = AFX_INET_SERVICE_MAILTO; break;
    default: *service = AFX_INET_SERVICE_UNK; break;
    }
    return cracked;
}

BOOL WINAPI AfxParseURL(const WCHAR *url, DWORD *service, MfcString *server, MfcString *object, INTERNET_PORT *port) {
    *service = AFX_INET_SERVICE_UNK;
    if (!url)
        return FALSE;
    URL_COMPONENTSW parts = {.dwStructSize = sizeof(parts), .dwHostNameLength = INTERNET_URL_CHARS,
                             .dwUrlPathLength = INTERNET_URL_CHARS};
    parts.lpszHostName = string_prepare(server, INTERNET_URL_CHARS + 1, string_wide);
    parts.lpszUrlPath = string_prepare(object, INTERNET_URL_CHARS + 1, string_wide);
    const BOOL parsed = parse_url_worker(url, &parts, service, port, ICU_BROWSER_MODE);
    string_release_buffer(server, -1, string_wide);
    string_release_buffer(object, -1, string_wide);
    return parsed;
}

BOOL WINAPI AfxParseURLEx(const WCHAR *url, DWORD *service, MfcString *server, MfcString *object, INTERNET_PORT *port,
                          MfcString *user, MfcString *password, DWORD flags) {
    *service = AFX_INET_SERVICE_UNK;
    if (!url)
        return FALSE;
    URL_COMPONENTSW parts = {.dwStructSize = sizeof(parts), .dwHostNameLength = INTERNET_MAX_HOST_NAME_LENGTH,
                             .dwUrlPathLength = INTERNET_MAX_PATH_LENGTH,
                             .dwUserNameLength = INTERNET_MAX_USER_NAME_LENGTH,
                             .dwPasswordLength = INTERNET_MAX_PASSWORD_LENGTH};
    parts.lpszHostName = string_prepare(server, INTERNET_MAX_HOST_NAME_LENGTH + 1, string_wide);
    parts.lpszUrlPath = string_prepare(object, INTERNET_MAX_PATH_LENGTH + 1, string_wide);
    parts.lpszUserName = string_prepare(user, INTERNET_MAX_USER_NAME_LENGTH + 1, string_wide);
    parts.lpszPassword = string_prepare(password, INTERNET_MAX_PASSWORD_LENGTH + 1, string_wide);
    const BOOL parsed = parse_url_worker(url, &parts, service, port, flags);
    string_release_buffer(server, -1, string_wide);
    string_release_buffer(object, -1, string_wide);
    string_release_buffer(user, -1, string_wide);
    string_release_buffer(password, -1, string_wide);
    return parsed;
}

// ---- CInternetSession ----

static const MfcInternetSessionVtable internet_session_vtable;

void CALLBACK AfxInternetStatusCallback(HINTERNET handle, DWORD_PTR context, DWORD status, void *information,
                                        DWORD length) {
    void *found = NULL;
    EnterCriticalSection(&internet_session_lock);
    const BOOL known = MfcPointerMapLookup(&internet_session_map, handle, &found);
    LeaveCriticalSection(&internet_session_lock);
    if (known) {
        MfcInternetSession *session = found;
        session->vtable->on_status_callback(session, context, status, information, length);
    }
}

MfcInternetSession *__attribute__((thiscall)) MfcInternetSessionConstruct(MfcInternetSession *session,
                                                                        const WCHAR *agent, DWORD_PTR context,
                                                                        DWORD access, const WCHAR *proxy,
                                                                        const WCHAR *bypass, DWORD flags) {
    session->callback_enabled = FALSE;
    session->previous_callback = NULL;
    session->context = context;
    session->vtable = &internet_session_vtable;
    MfcString converted = {0};
    if (!agent)
        agent = mfc_app_text_to_wide(&converted, AfxGetModuleState()->application_name);
    session->session = InternetOpenW(agent, access, proxy, bypass, flags);
    mfc_app_text_release(&converted);
    if (!session->session)
        internet_throw_last(session->context);
    internet_session_bind(session->session, session);
    return session;
}

BOOL __attribute__((thiscall)) MfcInternetSessionEnableStatusCallback(MfcInternetSession *session, BOOL enable) {
    if (!session->session)
        return FALSE;
    if (enable) {
        if (!session->callback_enabled) {
            INTERNET_STATUS_CALLBACK previous = InternetSetStatusCallbackW(session->session, AfxInternetStatusCallback);
            if (previous == INTERNET_INVALID_STATUS_CALLBACK)
                internet_throw_last(session->context);
            session->previous_callback = previous;
            session->callback_enabled = TRUE;
        }
    } else if (session->callback_enabled) {
        InternetSetStatusCallbackW(session->session, NULL);
        session->callback_enabled = FALSE;
    }
    return TRUE;
}

void __attribute__((thiscall)) MfcInternetSessionClose(MfcInternetSession *session) {
    if (session->callback_enabled)
        MfcInternetSessionEnableStatusCallback(session, FALSE);
    if (session->session) {
        InternetCloseHandle(session->session);
        internet_session_unbind(session->session);
        session->session = NULL;
    }
}

void __attribute__((thiscall)) MfcInternetSessionDestruct(MfcInternetSession *session) {
    session->vtable = &internet_session_vtable;
    MfcInternetSessionClose(session);
}

static void *__attribute__((thiscall)) internet_session_destroy(MfcInternetSession *session, UINT flags) {
    return object_delete(session, flags, (MfcObjectDestructor)MfcInternetSessionDestruct, sizeof(*session));
}

// 預設行為：轉給啟用回呼前登錄在會話控制代碼上的回呼。
void __attribute__((thiscall)) MfcInternetSessionOnStatusCallback(MfcInternetSession *session, DWORD_PTR context,
                                                                 DWORD status, void *information, DWORD length) {
    if (session->previous_callback)
        session->previous_callback(session->session, context, status, information, length);
}

static const MfcInternetSessionVtable internet_session_vtable = {
    MFC_SLOT(MfcClassCInternetSession), MFC_SLOT(internet_session_destroy), MFC_SLOT(MfcDefault_ret_4),
    MFC_SLOT(MfcDefault_ret_0), MFC_SLOT(MfcDefault_ret_4), MfcInternetSessionClose, MfcInternetSessionOnStatusCallback};

BOOL __attribute__((thiscall)) MfcInternetSessionQueryOptionDword(const MfcInternetSession *session, DWORD option,
                                                                 DWORD *value) {
    DWORD length = sizeof(*value);
    return InternetQueryOptionW(session->session, option, value, &length);
}

BOOL __attribute__((thiscall)) MfcInternetSessionQueryOption(const MfcInternetSession *session, DWORD option,
                                                            void *buffer, DWORD *length) {
    return InternetQueryOptionW(session->session, option, buffer, length);
}

// MFC 的 SetOption 尚未定義任何旗標：旗標非零即為無效參數。
static BOOL internet_set_option(HINTERNET handle, DWORD option, void *buffer, DWORD length, DWORD flags) {
    if (flags) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    return InternetSetOptionW(handle, option, buffer, length);
}

BOOL __attribute__((thiscall)) MfcInternetSessionSetOption(MfcInternetSession *session, DWORD option, void *buffer,
                                                          DWORD length, DWORD flags) {
    return internet_set_option(session->session, option, buffer, length, flags);
}

BOOL __cdecl MfcInternetSessionSetCookie(const WCHAR *url, const WCHAR *name, const WCHAR *data) {
    return InternetSetCookieW(url, name, data);
}

BOOL __cdecl MfcInternetSessionGetCookieBuffer(const WCHAR *url, const WCHAR *name, WCHAR *data, DWORD length) {
    return InternetGetCookieW(url, name, data, &length);
}

DWORD __cdecl MfcInternetSessionGetCookieLength(const WCHAR *url, const WCHAR *name) {
    DWORD length;
    return InternetGetCookieW(url, name, NULL, &length) ? length : 0;
}

BOOL __cdecl MfcInternetSessionGetCookieString(const WCHAR *url, const WCHAR *name, MfcString *data) {
    DWORD length = MfcInternetSessionGetCookieLength(url, name);
    WCHAR *buffer = string_prepare(data, (int)length + 1, string_wide);
    const BOOL found = InternetGetCookieW(url, name, buffer, &length);
    string_release_buffer(data, (int)length, string_wide);
    if (!found)
        string_empty(data, string_wide);
    return found;
}

// ---- CInternetConnection／CHttpConnection ----

static const MfcInternetConnectionVtable internet_connection_vtable;
static const MfcInternetConnectionVtable http_connection_vtable;

MfcInternetConnection *__attribute__((thiscall)) MfcInternetConnectionConstruct(MfcInternetConnection *connection,
                                                                              MfcInternetSession *session,
                                                                              const WCHAR *server, INTERNET_PORT port,
                                                                              DWORD_PTR context) {
    connection->vtable = &internet_connection_vtable;
    string_init_pointer(&connection->server_name, server, AfxGetStringManager(), string_wide);
    connection->connection = NULL;
    connection->port = port;
    connection->session = session;
    connection->context = context == 1 ? session->context : context;
    return connection;
}

void __attribute__((thiscall)) MfcInternetConnectionClose(MfcInternetConnection *connection) {
    if (connection->connection) {
        InternetCloseHandle(connection->connection);
        internet_session_unbind(connection->connection);
        connection->connection = NULL;
    }
}

void __attribute__((thiscall)) MfcInternetConnectionDestruct(MfcInternetConnection *connection) {
    connection->vtable = &internet_connection_vtable;
    if (connection->connection)
        MfcInternetConnectionClose(connection);
    MfcStringDestroy(&connection->server_name);
}

static void *__attribute__((thiscall)) internet_connection_destroy(MfcInternetConnection *connection, UINT flags) {
    return object_delete(connection, flags, (MfcObjectDestructor)MfcInternetConnectionDestruct, sizeof(*connection));
}

BOOL __attribute__((thiscall)) MfcInternetConnectionQueryOptionDword(const MfcInternetConnection *connection,
                                                                    DWORD option, DWORD *value) {
    DWORD length = sizeof(*value);
    return InternetQueryOptionW(connection->connection, option, value, &length);
}

BOOL __attribute__((thiscall)) MfcInternetConnectionQueryOption(const MfcInternetConnection *connection, DWORD option,
                                                               void *buffer, DWORD *length) {
    return InternetQueryOptionW(connection->connection, option, buffer, length);
}

BOOL __attribute__((thiscall)) MfcInternetConnectionSetOption(MfcInternetConnection *connection, DWORD option,
                                                             void *buffer, DWORD length, DWORD flags) {
    return internet_set_option(connection->connection, option, buffer, length, flags);
}

void __attribute__((thiscall)) MfcHttpConnectionDestruct(MfcHttpConnection *connection) {
    connection->base.vtable = &http_connection_vtable;
    MfcStringDestroy(&connection->server_name);
    MfcInternetConnectionDestruct(&connection->base);
}

static void *__attribute__((thiscall)) http_connection_destroy(MfcHttpConnection *connection, UINT flags) {
    return object_delete(connection, flags, (MfcObjectDestructor)MfcHttpConnectionDestruct, sizeof(*connection));
}

static const MfcInternetConnectionVtable internet_connection_vtable = {
    MFC_SLOT(MfcClassCInternetConnection), MFC_SLOT(internet_connection_destroy), MFC_SLOT(MfcDefault_ret_4),
    MFC_SLOT(MfcDefault_ret_0), MFC_SLOT(MfcDefault_ret_4), MfcInternetConnectionClose};
static const MfcInternetConnectionVtable http_connection_vtable = {
    MFC_SLOT(MfcClassCHttpConnection), MFC_SLOT(http_connection_destroy), MFC_SLOT(MfcDefault_ret_4),
    MFC_SLOT(MfcDefault_ret_0), MFC_SLOT(MfcDefault_ret_4), MfcInternetConnectionClose};

static void http_connection_base(MfcHttpConnection *connection, MfcInternetSession *session, const WCHAR *server,
                                 INTERNET_PORT port, DWORD_PTR context) {
    MfcInternetConnectionConstruct(&connection->base, session, server, port, context);
    connection->base.vtable = &http_connection_vtable;
    string_init_text(&connection->server_name, server);
}

// 建構失敗時與 C++ 例外回溯相同：先解構已完成的成員與基底（基底會關閉已記下的控制代碼），再回報錯誤碼。
static DWORD http_connection_fail(MfcHttpConnection *connection, DWORD error) {
    MfcHttpConnectionDestruct(connection);
    return error;
}

static DWORD http_connection_open(MfcHttpConnection *connection, MfcInternetSession *session, const WCHAR *server,
                                  DWORD flags, INTERNET_PORT port, const WCHAR *user, const WCHAR *password,
                                  DWORD_PTR context) {
    http_connection_base(connection, session, server, port, context);
    connection->base.connection = InternetConnectW(session->session, server, port, user, password,
                                                   INTERNET_SERVICE_HTTP, flags, connection->base.context);
    if (!connection->base.connection)
        return http_connection_fail(connection, GetLastError());
    internet_session_bind(connection->base.connection, connection->base.session);
    return 0;
}

MfcHttpConnection *__attribute__((thiscall)) MfcHttpConnectionConstructHandle(MfcHttpConnection *connection,
                                                                            MfcInternetSession *session,
                                                                            HINTERNET handle, const WCHAR *server,
                                                                            DWORD_PTR context) {
    http_connection_base(connection, session, server, 0, context);
    const BOOL invalid = AfxGetInternetHandleType(handle) != INTERNET_HANDLE_TYPE_CONNECT_HTTP;
    connection->base.connection = handle;
    if (!handle || invalid)
        internet_throw(connection->base.context, http_connection_fail(connection, ERROR_INVALID_HANDLE));
    internet_session_bind(handle, connection->base.session);
    return connection;
}

MfcHttpConnection *__attribute__((thiscall)) MfcHttpConnectionConstruct(MfcHttpConnection *connection,
                                                                      MfcInternetSession *session,
                                                                      const WCHAR *server, INTERNET_PORT port,
                                                                      const WCHAR *user, const WCHAR *password,
                                                                      DWORD_PTR context) {
    const DWORD error = http_connection_open(connection, session, server, 0, port, user, password, context);
    if (error)
        internet_throw(connection->base.context, error);
    return connection;
}

MfcHttpConnection *__attribute__((thiscall)) MfcHttpConnectionConstructFlags(MfcHttpConnection *connection,
                                                                           MfcInternetSession *session,
                                                                           const WCHAR *server, DWORD flags,
                                                                           INTERNET_PORT port, const WCHAR *user,
                                                                           const WCHAR *password, DWORD_PTR context) {
    const DWORD error = http_connection_open(connection, session, server, flags, port, user, password, context);
    if (error)
        internet_throw(connection->base.context, error);
    return connection;
}

// new CHttpConnection：建構失敗時先釋放記憶體再擲出。
static MfcHttpConnection *http_connection_new(MfcInternetSession *session, const WCHAR *server, DWORD flags,
                                              INTERNET_PORT port, const WCHAR *user, const WCHAR *password) {
    MfcHttpConnection *connection = mfc_allocate(sizeof(*connection));
    const DWORD error = http_connection_open(connection, session, server, flags, port, user, password, session->context);
    if (error) {
        const DWORD_PTR context = connection->base.context;
        MfcOperatorDelete(connection);
        internet_throw(context, error);
    }
    return connection;
}

MfcHttpConnection *__attribute__((thiscall)) MfcInternetSessionGetHttpConnection(MfcInternetSession *session,
                                                                               const WCHAR *server, INTERNET_PORT port,
                                                                               const WCHAR *user,
                                                                               const WCHAR *password) {
    return http_connection_new(session, server, 0, port, user, password);
}

MfcHttpConnection *__attribute__((thiscall)) MfcInternetSessionGetHttpConnectionFlags(MfcInternetSession *session,
                                                                                    const WCHAR *server, DWORD flags,
                                                                                    INTERNET_PORT port,
                                                                                    const WCHAR *user,
                                                                                    const WCHAR *password) {
    return http_connection_new(session, server, flags, port, user, password);
}

// ---- CInternetFile ----

static const MfcStdioFileVtable internet_file_vtable;
static const MfcHttpFileVtable http_file_vtable;

static void internet_file_clear_buffers(MfcInternetFile *file) {
    file->read_buffer_bytes = 0;
    file->read_buffer = NULL;
    file->write_buffer = NULL;
    file->read_buffer_size = file->read_buffer_position = 0;
    file->write_buffer_size = file->write_buffer_position = 0;
}

MfcInternetFile *__attribute__((thiscall)) MfcInternetFileConstruct(MfcInternetFile *file, HINTERNET handle,
                                                                  HINTERNET session, const WCHAR *name,
                                                                  const WCHAR *server, DWORD_PTR context,
                                                                  BOOL read_mode) {
    (void)session;
    MfcStdioFileConstruct(&file->base);
    file->base.base.vtable = &internet_file_vtable.base;
    file->context = context;
    MfcStringInit(&file->server_name);
    string_set(&file->base.base.name, name, name ? (int)wcslen(name) : 0, string_wide);
    string_set(&file->server_name, server, server ? (int)wcslen(server) : 0, string_wide);
    file->file = handle;
    file->read_mode = read_mode;
    file->connection = NULL;
    internet_file_clear_buffers(file);
    return file;
}

MfcInternetFile *__attribute__((thiscall)) MfcInternetFileConstructConnection(MfcInternetFile *file, HINTERNET handle,
                                                                            const WCHAR *name,
                                                                            MfcInternetConnection *connection,
                                                                            BOOL read_mode) {
    MfcStdioFileConstruct(&file->base);
    file->base.base.vtable = &internet_file_vtable.base;
    MfcStringInit(&file->server_name);
    internet_session_bind(handle, connection->session);
    string_set(&file->base.base.name, name, name ? (int)wcslen(name) : 0, string_wide);
    file->context = connection->context;
    string_assign(&file->server_name, &connection->server_name, string_wide);
    file->file = handle;
    file->read_mode = read_mode;
    file->connection = NULL;
    internet_file_clear_buffers(file);
    return file;
}

// 寫入緩衝有資料時送出；送出失敗或短寫都視為錯誤。
void __attribute__((thiscall)) MfcInternetFileFlush(MfcInternetFile *file) {
    if (!file->write_buffer || !file->write_buffer_position)
        return;
    DWORD written;
    if (!InternetWriteFile(file->file, file->write_buffer, file->write_buffer_position, &written) ||
        written != file->write_buffer_position)
        internet_throw_last(file->context);
    file->write_buffer_position = 0;
}

void __attribute__((thiscall)) MfcInternetFileClose(MfcInternetFile *file) {
    if (!file->file)
        return;
    file->base.base.vtable->flush(&file->base.base);
    InternetCloseHandle(file->file);
    internet_session_unbind(file->file);
    file->file = NULL;
    if (file->write_buffer) {
        MfcOperatorDelete(file->write_buffer);
        file->write_buffer = NULL;
    }
    if (file->read_buffer) {
        MfcOperatorDelete(file->read_buffer);
        file->read_buffer = NULL;
    }
}

void __attribute__((thiscall)) MfcInternetFileAbort(MfcInternetFile *file) {
    if (file->file)
        file->base.base.vtable->close(&file->base.base);
    string_empty(&file->base.base.name, string_wide);
}

void __attribute__((thiscall)) MfcInternetFileDestruct(MfcInternetFile *file) {
    file->base.base.vtable = &internet_file_vtable.base;
    if (file->file)
        MfcInternetFileClose(file);
    if (file->read_buffer)
        MfcOperatorDelete(file->read_buffer);
    if (file->write_buffer)
        MfcOperatorDelete(file->write_buffer);
    MfcStringDestroy(&file->server_name);
    MfcStdioFileDestruct(&file->base);
}

static void *__attribute__((thiscall)) internet_file_destroy(MfcInternetFile *file, UINT flags) {
    return object_delete(file, flags, (MfcObjectDestructor)MfcInternetFileDestruct, sizeof(*file));
}

// 讀取緩衝的大小在讀取中途改變時，尚未取用的資料（以舊大小計）搬到新緩衝開頭。
BOOL __attribute__((thiscall)) MfcInternetFileSetReadBufferSize(MfcInternetFile *file, UINT size) {
    if (size == (UINT)-1 || size == file->read_buffer_size)
        return TRUE;
    if (file->read_buffer_position > size)
        return FALSE;
    if (!size) {
        MfcOperatorDelete(file->read_buffer);
        file->read_buffer = NULL;
    } else if (!file->read_buffer) {
        file->read_buffer = MfcOperatorNew(size);
        file->read_buffer_position = size;
    } else {
        BYTE *old = file->read_buffer;
        UINT pending = file->read_buffer_size - file->read_buffer_position;
        file->read_buffer = MfcOperatorNew(size);
        UINT position = size;
        if (pending && pending <= size) {
            memcpy(file->read_buffer, old + file->read_buffer_position, pending);
            position = 0;
        } else {
            pending = 0;
        }
        file->read_buffer_position = position;
        file->read_buffer_bytes = pending;
        MfcOperatorDelete(old);
    }
    file->read_buffer_size = size;
    return TRUE;
}

BOOL __attribute__((thiscall)) MfcInternetFileSetWriteBufferSize(MfcInternetFile *file, UINT size) {
    if (size == file->write_buffer_size)
        return TRUE;
    if (file->write_buffer_position > size)
        file->base.base.vtable->flush(&file->base.base);
    if (!size) {
        MfcOperatorDelete(file->write_buffer);
        file->write_buffer = NULL;
    } else {
        BYTE *old = file->write_buffer;
        file->write_buffer = MfcOperatorNew(size);
        if (!old) {
            file->write_buffer_position = 0;
        } else {
            if (file->write_buffer_position <= size && file->write_buffer_position) {
                if (!file->write_buffer)
                    AfxThrowInvalidArgException();
                memcpy(file->write_buffer, old, file->write_buffer_position);
            }
            MfcOperatorDelete(old);
        }
    }
    file->write_buffer_size = size;
    return TRUE;
}

UINT __attribute__((thiscall)) MfcInternetFileRead(MfcInternetFile *file, void *buffer, UINT count) {
    if (!file->read_mode || !file->file)
        internet_throw(file->context, ERROR_INVALID_HANDLE);
    DWORD read;
    BYTE *target = buffer;
    if (!file->read_buffer) {
        if (!InternetReadFile(file->file, buffer, count, &read))
            internet_throw_last(file->context);
        return read;
    }
    const UINT position = file->read_buffer_position;
    if (count < file->read_buffer_size && count + position < file->read_buffer_bytes) {
        memcpy(target, file->read_buffer + position, count);
        file->read_buffer_position += count;
        return count;
    }
    int available = (int)(file->read_buffer_bytes - position);
    if (available < 0)
        available = 0;
    else if ((UINT)available > count)
        return 0;
    memcpy(target, file->read_buffer + position, (size_t)available);
    if (count >= file->read_buffer_size) {
        // 要求量不小於緩衝：剩餘部分直接讀進呼叫端緩衝，內部緩衝視為已耗盡。
        file->read_buffer_position = file->read_buffer_size;
        if (!InternetReadFile(file->file, target + available, count - (UINT)available, &read))
            internet_throw_last(file->context);
        return (UINT)available + read;
    }
    if (!InternetReadFile(file->file, file->read_buffer, file->read_buffer_size, &read))
        internet_throw_last(file->context);
    file->read_buffer_bytes = read;
    const UINT rest = count - (UINT)available;
    const UINT copied = rest < read ? rest : read;
    memcpy(target + available, file->read_buffer, copied);
    file->read_buffer_position = copied;
    return copied + (UINT)available;
}

void __attribute__((thiscall)) MfcInternetFileWrite(MfcInternetFile *file, const void *buffer, UINT count) {
    if (file->read_mode == TRUE || !file->file)
        internet_throw(file->context, ERROR_INVALID_HANDLE);
    DWORD written;
    if (!file->write_buffer) {
        if (!InternetWriteFile(file->file, buffer, count, &written) || written != count)
            internet_throw_last(file->context);
        return;
    }
    if (count + file->write_buffer_position >= file->write_buffer_size) {
        if (!InternetWriteFile(file->file, file->write_buffer, file->write_buffer_position, &written))
            internet_throw_last(file->context);
        file->write_buffer_position = 0;
    }
    if (count >= file->write_buffer_size) {
        if (!InternetWriteFile(file->file, buffer, count, &written))
            internet_throw_last(file->context);
        return;
    }
    if (count + file->write_buffer_position > file->write_buffer_size)
        return;
    memcpy(file->write_buffer + file->write_buffer_position, buffer, count);
    file->write_buffer_position += count;
}

void __attribute__((thiscall)) MfcInternetFileWriteString(MfcInternetFile *file, const WCHAR *text) {
    if (file->read_mode == TRUE)
        internet_throw(file->context, ERROR_INVALID_HANDLE);
    file->base.base.vtable->write(&file->base.base, text, text ? (UINT)wcslen(text) * sizeof(WCHAR) : 0);
}

// 只能在未啟用讀取緩衝的讀取模式下移動；位移限制在 LONG 範圍。
ULONGLONG __attribute__((thiscall)) MfcInternetFileSeek(MfcInternetFile *file, LONGLONG offset, UINT from) {
    if (!file->read_mode || file->read_buffer)
        internet_throw(file->context, ERROR_INVALID_HANDLE);
    DWORD method;
    switch (from) {
    case 0: method = FILE_BEGIN; break;
    case 1: method = FILE_CURRENT; break;
    case 2: method = FILE_END; break;
    default: internet_throw(file->context, ERROR_INVALID_PARAMETER);
    }
    if (offset < LONG_MIN || offset > LONG_MAX)
        internet_throw(file->context, ERROR_INVALID_PARAMETER);
    const DWORD position = InternetSetFilePointer(file->file, (LONG)offset, NULL, method, file->context);
    if (position == (DWORD)-1)
        internet_throw_last(file->context);
    return (ULONGLONG)(LONGLONG)(LONG)position;
}

ULONGLONG __attribute__((thiscall)) MfcInternetFileGetLength(const MfcInternetFile *file) {
    DWORD available = 0;
    if (file->file && !InternetQueryDataAvailable(file->file, &available, 0, 0))
        available = 0;
    return available;
}

// 與 MFC 相同以位元組處理資料流：略過 CR 位元組、讀到 LF 位元組為止，原樣存入 TCHAR 緩衝。
// 結尾補零時若已寫入奇數個位元組，多清一個位元組讓結尾落在完整的 WCHAR 上。
WCHAR *__attribute__((thiscall)) MfcInternetFileReadBuffer(MfcInternetFile *file, WCHAR *buffer, UINT count) {
    DWORD read;
    if (!file->read_buffer) {
        if (!MfcInternetFileSetReadBufferSize(file, 4096))
            return NULL;
        if (!InternetReadFile(file->file, file->read_buffer, file->read_buffer_size, &read))
            internet_throw_last(file->context);
        file->read_buffer_position = 0;
        file->read_buffer_bytes = read;
    }
    BYTE *target = (BYTE *)buffer;
    UINT remaining = count * sizeof(WCHAR) - sizeof(WCHAR);
    UINT position = file->read_buffer_position;
    const BYTE *source = file->read_buffer + position;
    while (remaining) {
        if (position >= file->read_buffer_bytes) {
            if (!InternetReadFile(file->file, file->read_buffer, file->read_buffer_size, &read))
                internet_throw_last(file->context);
            file->read_buffer_bytes = read;
            if (!read) {
                memset(target, 0, (remaining & 1) + sizeof(WCHAR));
                return target == (BYTE *)buffer ? NULL : buffer;
            }
            file->read_buffer_position = position = 0;
            source = file->read_buffer;
        }
        const BYTE unit = *source++;
        if (unit != '\r') {
            *target++ = unit;
            --remaining;
        }
        file->read_buffer_position = ++position;
        if (unit == '\n')
            break;
    }
    memset(target, 0, (remaining & 1) + sizeof(WCHAR));
    return buffer;
}

// 每次以 128 字元為單位續讀，直到一段不滿 127 字元或以換行結尾；結果去掉最後的 '\n'。
BOOL __attribute__((thiscall)) MfcInternetFileReadString(MfcInternetFile *file, MfcString *text) {
    const MfcStdioFileVtable *vtable = (const MfcStdioFileVtable *)file->base.base.vtable;
    string_set(text, L"", 0, string_wide);
    WCHAR *chunk = string_prepare(text, 128, string_wide);
    WCHAR *result;
    for (;;) {
        result = vtable->read_buffer(&file->base, chunk, 128);
        string_release_buffer(text, -1, string_wide);
        if (!result || !chunk)
            break;
        const size_t length = wcslen(chunk);
        if (length < 127 || chunk[length - 1] == L'\n')
            break;
        const int used = string_data(text)->length;
        chunk = (WCHAR *)string_prepare(text, used + 128, string_wide) + used;
    }
    WCHAR *characters = string_prepare(text, 0, string_wide);
    const int length = string_data(text)->length;
    if (length && characters[length - 1] == L'\n')
        characters[length - 1] = 0;
    string_release_buffer(text, -1, string_wide);
    return result || length;
}

BOOL __attribute__((thiscall)) MfcInternetFileQueryOptionDword(const MfcInternetFile *file, DWORD option,
                                                              DWORD *value) {
    DWORD length = sizeof(*value);
    return InternetQueryOptionW(file->file, option, value, &length);
}

BOOL __attribute__((thiscall)) MfcInternetFileQueryOption(const MfcInternetFile *file, DWORD option, void *buffer,
                                                         DWORD *length) {
    return InternetQueryOptionW(file->file, option, buffer, length);
}

BOOL __attribute__((thiscall)) MfcInternetFileSetOption(MfcInternetFile *file, DWORD option, void *buffer,
                                                       DWORD length, DWORD flags) {
    return internet_set_option(file->file, option, buffer, length, flags);
}

// 槽位 5／10／11 沿用 CStdioFile／CFile 的實作；Duplicate、SetLength 與鎖定區段不支援。
#define INTERNET_FILE_SLOTS(runtime, destroy)                                                                        \
    {MFC_SLOT(runtime), MFC_SLOT(destroy), MFC_SLOT(MfcDefault_ret_4), MFC_SLOT(MfcDefault_ret_0),                 \
     MFC_SLOT(MfcDefault_ret_4), (void *)MfcStdioFileGetPosition, MfcFileGetFileName, MfcFileGetFileTitle,         \
     MfcFileGetFilePath, MfcFileSetFilePath, MfcFileOpenTransacted, (void *)MfcStdioFileOpen,                     \
     (void *)MfcMemFileDuplicate, (void *)MfcInternetFileSeek, (void *)MfcMemFileLockRange,                       \
     (void *)MfcInternetFileGetLength, (void *)MfcInternetFileRead, (void *)MfcInternetFileWrite,                 \
     (void *)MfcMemFileLockRange, (void *)MfcMemFileLockRange, (void *)MfcInternetFileAbort,                      \
     (void *)MfcInternetFileFlush, (void *)MfcInternetFileClose, MfcFileGetBufferPtr},                            \
        (void *)MfcInternetFileWriteString, (void *)MfcInternetFileReadString, (void *)MfcInternetFileReadBuffer

static const MfcStdioFileVtable internet_file_vtable = {INTERNET_FILE_SLOTS(MfcClassCInternetFile, internet_file_destroy)};

// ---- CHttpFile ----

MfcHttpFile *__attribute__((thiscall)) MfcHttpFileConstruct(MfcHttpFile *file, HINTERNET handle, HINTERNET session,
                                                          const WCHAR *object, const WCHAR *server, const WCHAR *verb,
                                                          DWORD_PTR context) {
    MfcInternetFileConstruct(&file->base, handle, session, object, server, context, TRUE);
    file->base.base.base.vtable = &http_file_vtable.base.base;
    string_init_pointer(&file->object, object, AfxGetStringManager(), string_wide);
    string_init_pointer(&file->verb, verb, AfxGetStringManager(), string_wide);
    file->base.connection = handle;
    return file;
}

MfcHttpFile *__attribute__((thiscall)) MfcHttpFileConstructConnection(MfcHttpFile *file, HINTERNET handle,
                                                                    const WCHAR *verb, const WCHAR *object,
                                                                    MfcHttpConnection *connection) {
    MfcInternetFileConstructConnection(&file->base, handle, object, &connection->base, TRUE);
    file->base.base.base.vtable = &http_file_vtable.base.base;
    string_init_pointer(&file->object, object, AfxGetStringManager(), string_wide);
    string_init_pointer(&file->verb, verb, AfxGetStringManager(), string_wide);
    file->base.connection = handle;
    return file;
}

void __attribute__((thiscall)) MfcHttpFileDestruct(MfcHttpFile *file) {
    file->base.base.base.vtable = &http_file_vtable.base.base;
    MfcStringDestroy(&file->verb);
    MfcStringDestroy(&file->object);
    MfcInternetFileDestruct(&file->base);
}

static void *__attribute__((thiscall)) http_file_destroy(MfcHttpFile *file, UINT flags) {
    return object_delete(file, flags, (MfcObjectDestructor)MfcHttpFileDestruct, sizeof(*file));
}

// http:// 加上伺服器名稱與物件路徑；路徑不以 '/' 或 '\' 開頭時補上 '/'。
MfcString *__attribute__((thiscall)) MfcHttpFileGetFileURL(const MfcHttpFile *file, MfcString *url) {
    string_init_text(url, L"http://");
    if (file->base.connection) {
        string_append_text(url, file->base.server_name.characters, string_data(&file->base.server_name)->length,
                           string_wide);
        const int length = string_data(&file->object)->length;
        if (length > 0) {
            const WCHAR first = ((const WCHAR *)file->object.characters)[0];
            if (first != L'/' && first != L'\\')
                string_append_char(url, L'/', string_wide);
            string_append_text(url, file->object.characters, length, string_wide);
        }
    }
    return url;
}

static const MfcHttpFileVtable http_file_vtable = {{INTERNET_FILE_SLOTS(MfcClassCHttpFile, http_file_destroy)},
                                                   MfcHttpFileGetFileURL};
#undef INTERNET_FILE_SLOTS

MfcString *__attribute__((thiscall)) MfcHttpFileGetObject(const MfcHttpFile *file, MfcString *object) {
    string_attach(object, string_clone_data(string_data(&file->object), string_wide));
    return object;
}

MfcString *__attribute__((thiscall)) MfcHttpFileGetVerb(const MfcHttpFile *file, MfcString *verb) {
    string_attach(verb, string_clone_data(string_data(&file->verb), string_wide));
    return verb;
}

BOOL __attribute__((thiscall)) MfcHttpFileAddRequestHeaders(MfcHttpFile *file, const WCHAR *headers, DWORD flags,
                                                           int length) {
    if (length == -1)
        length = headers ? (int)wcslen(headers) : 0;
    return HttpAddRequestHeadersW(file->base.file, headers, (DWORD)length, flags);
}

BOOL __attribute__((thiscall)) MfcHttpFileAddRequestHeadersString(MfcHttpFile *file, MfcString *headers,
                                                                 DWORD flags) {
    return MfcHttpFileAddRequestHeaders(file, headers->characters, flags, string_data(headers)->length);
}

BOOL __attribute__((thiscall)) MfcHttpFileSendRequest(MfcHttpFile *file, const WCHAR *headers, DWORD length,
                                                     void *optional, DWORD optional_length) {
    if (!HttpSendRequestW(file->base.file, headers, length, optional, optional_length))
        internet_throw_last(file->base.context);
    return TRUE;
}

BOOL __attribute__((thiscall)) MfcHttpFileSendRequestString(MfcHttpFile *file, MfcString *headers, void *optional,
                                                           DWORD optional_length) {
    return MfcHttpFileSendRequest(file, headers->characters, (DWORD)string_data(headers)->length, optional,
                                  optional_length);
}

// 分段送出開始後檔案可讀可寫（讀取模式改為 -1：不等於 FALSE 也不等於 TRUE）。
BOOL __attribute__((thiscall)) MfcHttpFileSendRequestExBuffers(MfcHttpFile *file, INTERNET_BUFFERSW *input,
                                                              INTERNET_BUFFERSW *output, DWORD flags,
                                                              DWORD_PTR context) {
    if (context == 1)
        context = file->base.context;
    if (!HttpSendRequestExW(file->base.file, input, output, flags, context))
        internet_throw_last(file->base.context);
    file->base.read_mode = -1;
    return TRUE;
}

BOOL __attribute__((thiscall)) MfcHttpFileSendRequestEx(MfcHttpFile *file, DWORD total_length, DWORD flags,
                                                       DWORD_PTR context) {
    INTERNET_BUFFERSW buffers = {.dwStructSize = sizeof(buffers), .dwBufferTotal = total_length};
    if (context == 1)
        context = file->base.context;
    return MfcHttpFileSendRequestExBuffers(file, &buffers, NULL, flags, context);
}

BOOL __attribute__((thiscall)) MfcHttpFileEndRequest(MfcHttpFile *file, DWORD flags, INTERNET_BUFFERSW *output,
                                                    DWORD_PTR context) {
    if (context == 1)
        context = file->base.context;
    if (!HttpEndRequestW(file->base.file, output, flags, context))
        internet_throw_last(file->base.context);
    return TRUE;
}

BOOL __attribute__((thiscall)) MfcHttpFileQueryInfo(const MfcHttpFile *file, DWORD level, void *buffer,
                                                   DWORD *length, DWORD *index) {
    return HttpQueryInfoW(file->base.file, level, buffer, length, index);
}

BOOL __attribute__((thiscall)) MfcHttpFileQueryInfoDword(const MfcHttpFile *file, DWORD level, DWORD *value,
                                                        DWORD *index) {
    DWORD length = sizeof(*value);
    return HttpQueryInfoW(file->base.file, level | HTTP_QUERY_FLAG_NUMBER, value, &length, index);
}

BOOL __attribute__((thiscall)) MfcHttpFileQueryInfoTime(const MfcHttpFile *file, DWORD level, SYSTEMTIME *time,
                                                       DWORD *index) {
    DWORD length = sizeof(*time);
    return HttpQueryInfoW(file->base.file, level | HTTP_QUERY_FLAG_SYSTEMTIME, time, &length, index);
}

// 先以空緩衝取得所需位元組數，再以該長度取值；第一次查詢若意外成功即直接回報成功。
BOOL __attribute__((thiscall)) MfcHttpFileQueryInfoString(const MfcHttpFile *file, DWORD level, MfcString *text,
                                                         DWORD *index) {
    DWORD length = 0;
    string_empty(text, string_wide);
    if (HttpQueryInfoW(file->base.file, level, NULL, &length, NULL))
        return TRUE;
    WCHAR *buffer = string_prepare(text, (int)(length / sizeof(WCHAR)), string_wide);
    string_set_length(text, (int)(length / sizeof(WCHAR)), string_wide);
    const BOOL found = HttpQueryInfoW(file->base.file, level, buffer, &length, index);
    string_set_length(text, found ? (int)(length / sizeof(WCHAR)) : 0, string_wide);
    return found;
}

BOOL __attribute__((thiscall)) MfcHttpFileQueryInfoStatusCode(const MfcHttpFile *file, DWORD *status) {
    WCHAR text[40];
    DWORD length = sizeof(text);
    const BOOL found = HttpQueryInfoW(file->base.file, HTTP_QUERY_STATUS_CODE, text, &length, NULL);
    if (found)
        *status = (DWORD)wcstol(text, NULL, 10);
    return found;
}

// ---- CHttpConnection::OpenRequest ----

static const WCHAR *const http_verbs[] = {L"POST", L"GET", L"HEAD", L"PUT", L"LINK", L"DELETE", L"UNLINK"};

MfcHttpFile *__attribute__((thiscall)) MfcHttpConnectionOpenRequest(MfcHttpConnection *connection, const WCHAR *verb,
                                                                  const WCHAR *object, const WCHAR *referer,
                                                                  DWORD_PTR context, const WCHAR **accept_types,
                                                                  const WCHAR *version, DWORD flags) {
    if (context == 1)
        context = connection->base.context;
    HINTERNET request = HttpOpenRequestW(connection->base.connection, verb, object, version ? version : L"HTTP/1.0",
                                         referer, accept_types, flags, context);
    MfcHttpFile *file = MfcHttpFileConstructConnection(mfc_allocate(sizeof(*file)), request, verb, object, connection);
    file->base.context = context;
    return file;
}

MfcHttpFile *__attribute__((thiscall)) MfcHttpConnectionOpenRequestVerb(MfcHttpConnection *connection, int verb,
                                                                      const WCHAR *object, const WCHAR *referer,
                                                                      DWORD_PTR context, const WCHAR **accept_types,
                                                                      const WCHAR *version, DWORD flags) {
    const WCHAR *name = (unsigned)verb < ARRAYSIZE(http_verbs) ? http_verbs[verb] : L"";
    return MfcHttpConnectionOpenRequest(connection, name, object, referer, context, accept_types, version, flags);
}

// ---- CInternetSession::OpenURL ----

// file:// 網址：路徑解碼後以 CStdioFile 唯讀開啟（INTERNET_FLAG_TRANSFER_BINARY 決定二進位或文字模式）。
// 失敗時與 C++ 例外回溯相同，先釋放呼叫端的伺服器與物件字串及配置中的檔案物件。
static MfcStdioFile *internet_open_local(MfcInternetSession *session, MfcString *server, MfcString *object,
                                         DWORD flags) {
    if (string_data(object)->length > INTERNET_URL_CHARS) {
        MfcStringDestroy(object);
        MfcStringDestroy(server);
        AfxThrowInvalidArgException();
    }
    MfcString path;
    MfcStringInit(&path);
    DWORD length = INTERNET_URL_CHARS + 1;
    WCHAR *buffer = string_prepare(&path, INTERNET_URL_CHARS + 1, string_wide);
    const HRESULT result = UrlUnescapeW(object->characters, buffer, &length, URL_DONT_UNESCAPE_EXTRA_INFO);
    string_release_buffer(&path, -1, string_wide);
    MfcStringDestroy(object);
    MfcStringDestroy(server);
    if (FAILED(result)) {
        MfcStringDestroy(&path);
        internet_throw(session->context, (DWORD)result);
    }
    const UINT mode = (flags & INTERNET_FLAG_TRANSFER_BINARY) ? file_type_binary : file_type_text;
    MfcStdioFile *file = MfcStdioFileConstruct(mfc_allocate(sizeof(*file)));
    MfcFileException error = {.base = {NULL, FALSE}, .cause = file_none, .os_error = -1};
    MfcStringInit(&error.file_name);
    const BOOL opened = file->base.vtable->open(&file->base, path.characters, mode, &error.base);
    MfcStringDestroy(&path);
    if (!opened) {
        MfcStdioFileDestruct(file);
        MfcOperatorDelete(file);
        file_open_failed(&error);
    }
    MfcStringDestroy(&error.file_name);
    return file;
}

MfcStdioFile *__attribute__((thiscall)) MfcInternetSessionOpenURL(MfcInternetSession *session, const WCHAR *url,
                                                                DWORD_PTR context, DWORD flags, const WCHAR *headers,
                                                                DWORD headers_length) {
    if (context == 1)
        context = session->context;
    MfcString server, object;
    MfcStringInit(&server);
    MfcStringInit(&object);
    DWORD service;
    INTERNET_PORT port;
    const BOOL parsed = AfxParseURL(url, &service, &server, &object, &port);
    MfcStdioFile *result = NULL;
    if (parsed && service == AFX_INET_SERVICE_FILE)
        return internet_open_local(session, &server, &object, flags);
    {
        HINTERNET handle = InternetOpenUrlW(session->session, url, headers, headers_length, flags, context);
        if (!handle) {
            const DWORD error = GetLastError();
            MfcStringDestroy(&object);
            MfcStringDestroy(&server);
            internet_throw(session->context, error);
        }
        if (!parsed)
            service = AfxGetInternetHandleType(handle);
        switch (service) {
        case AFX_INET_SERVICE_FTP:
        case INTERNET_HANDLE_TYPE_FTP_FILE:
            result = &MfcInternetFileConstruct(mfc_allocate(sizeof(MfcInternetFile)), handle, session->session,
                                               object.characters, server.characters, context, TRUE)->base;
            break;
        case AFX_INET_SERVICE_HTTP:
        case INTERNET_HANDLE_TYPE_HTTP_REQUEST:
        case AFX_INET_SERVICE_HTTPS:
            result = &MfcHttpFileConstruct(mfc_allocate(sizeof(MfcHttpFile)), handle, session->session,
                                           object.characters, server.characters, L"GET", context)->base.base;
            break;
        default:
            // Gopher 檔案物件屬於 Gopher 家族（尚未實作）；其餘服務沒有對應的檔案類別，MFC 一律回傳 NULL。
            InternetCloseHandle(handle);
            break;
        }
        if (result)
            internet_session_bind(handle, session);
    }
    MfcStringDestroy(&object);
    MfcStringDestroy(&server);
    return result;
}
