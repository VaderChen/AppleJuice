// ---- Windows Sockets：CAsyncSocket／CSocket／CSocketFile／CSocketWnd ----
//
// 每個「執行緒 × 模組狀態」共用一個隱藏通知視窗（AFX_MODULE_THREAD_STATE::m_hSocketWindow）。
// WSAAsyncSelect 把網路事件以 WM_SOCKET_NOTIFY 送到該視窗，視窗先把訊息排進執行緒狀態的通知佇列，
// 再依 socket 代碼找到物件，呼叫 OnReceive／OnSend／OnAccept 等虛擬函式。
// 關閉的代碼記在 dead 表並補送 WM_SOCKET_DEAD：關閉前已排入佇列的舊通知因此被丟棄，
// 不會送到之後重用同一代碼的新物件。CSocket 以 PumpMessages 等待事件，提供阻塞語義。

enum {
    socket_notify_message = 0x0373,  // WM_SOCKET_NOTIFY
    socket_dead_message = 0x0374,    // WM_SOCKET_DEAD
    socket_timer_id = 1,
    socket_default_timeout = 2000,
};

typedef struct MfcAsyncSocket MfcAsyncSocket;
typedef struct MfcSocket MfcSocket;

typedef void (MFC_THISCALL *MfcSocketEvent)(MfcAsyncSocket *, int);

typedef struct MfcAsyncSocketVtable {
    MfcSlot runtime_class, destroy, serialize, assert_valid, dump;
    BOOL (MFC_THISCALL *accept)(MfcAsyncSocket *, MfcAsyncSocket *, SOCKADDR *, int *);
    void (MFC_THISCALL *close)(MfcAsyncSocket *);
    int (MFC_THISCALL *receive)(MfcAsyncSocket *, void *, int, int);
    int (MFC_THISCALL *send)(MfcAsyncSocket *, const void *, int, int);
    MfcSocketEvent on_receive, on_send, on_out_of_band_data, on_accept, on_connect, on_close;
    BOOL (MFC_THISCALL *connect_helper)(MfcAsyncSocket *, const SOCKADDR *, int);
    int (MFC_THISCALL *receive_from_helper)(MfcAsyncSocket *, void *, int, SOCKADDR *, int *, int);
    int (MFC_THISCALL *send_to_helper)(MfcAsyncSocket *, const void *, int, const SOCKADDR *, int, int);
} MfcAsyncSocketVtable;

typedef struct MfcSocketVtable {
    MfcAsyncSocketVtable base;
    BOOL (MFC_THISCALL *on_message_pending)(MfcSocket *);
    BOOL (MFC_THISCALL *pump_messages)(MfcSocket *, UINT);
} MfcSocketVtable;

struct MfcAsyncSocket {
    const MfcAsyncSocketVtable *vtable;
    SOCKET handle;
};

struct MfcSocket {
    MfcAsyncSocket base;
    int timeout;        // m_nTimeOut：阻塞等待時定期重試的毫秒數
    BOOL *blocking;     // m_pbBlocking：PumpMessages 進行中指向其旗標；CancelBlockingCall 清除
    int connect_error;  // m_nConnectError：FD_CONNECT 回報的錯誤，-1 表示尚未完成
};

typedef struct MfcSocketFile {
    MfcFile file;
    MfcSocket *socket;
    BOOL archive_compatible;
} MfcSocketFile;

_Static_assert(sizeof(MfcAsyncSocketVtable) == 18 * 4 && sizeof(MfcSocketVtable) == 20 * 4,
               "x86 CAsyncSocket／CSocket 虛擬表");
_Static_assert(sizeof(MfcAsyncSocket) == 8 && sizeof(MfcSocket) == 0x14 && sizeof(MfcSocketFile) == 0x1c,
               "x86 CAsyncSocket／CSocket／CSocketFile");

MfcAsyncSocket *WINAPI MfcAsyncSocketLookupHandle(SOCKET handle, BOOL dead);
void WINAPI MfcAsyncSocketAttachHandle(SOCKET handle, MfcAsyncSocket *socket, BOOL dead);
void WINAPI MfcAsyncSocketDetachHandle(SOCKET handle, BOOL dead);
void WINAPI MfcAsyncSocketKillSocket(SOCKET handle, MfcAsyncSocket *socket);
void WINAPI MfcSocketAuxQueueAdd(UINT message, WPARAM wparam, LPARAM lparam);
BOOL WINAPI MfcSocketProcessAuxQueue(void);

// ---- 程序層級的 Winsock 啟動（_AfxSocketInit／AfxSocketTerm） ----

static volatile LONG socket_startup_state;  // 0 未啟動、1 啟動中、2 已啟動

BOOL WINAPI MfcAfxSocketInit(WSADATA *data) {
    for (;;) {
        const LONG state = InterlockedCompareExchange(&socket_startup_state, 1, 0);
        if (state == 2)
            return TRUE;
        if (state == 0)
            break;
        Sleep(0);
    }
    WSADATA local;
    if (!data)
        data = &local;
    if (WSAStartup(MAKEWORD(1, 1), data)) {
        InterlockedExchange(&socket_startup_state, 0);
        return FALSE;
    }
    if (LOBYTE(data->wVersion) != 1 || HIBYTE(data->wVersion) != 1) {
        WSACleanup();
        WSASetLastError(WSAVERNOTSUPPORTED);
        InterlockedExchange(&socket_startup_state, 0);
        return FALSE;
    }
    InterlockedExchange(&socket_startup_state, 2);
    return TRUE;
}

// 只抵銷 _AfxSocketInit 自己做過的那一次 WSAStartup；之後再呼叫 _AfxSocketInit 會重新啟動。
void WINAPI MfcAfxSocketTerm(void) {
    if (InterlockedCompareExchange(&socket_startup_state, 0, 2) == 2)
        WSACleanup();
}

// ---- 位址轉換 ----

// 位址字串（點分十進位，resolve 時也接受主機名稱）轉成 IPv4 位址；text 為 NULL 時使用 fallback（主機位元組序）。
// 失敗時設定 Winsock 錯誤並回傳 FALSE。
static BOOL socket_make_address(SOCKADDR_IN *address, const WCHAR *text, UINT port, ULONG fallback, BOOL resolve) {
    memset(address, 0, sizeof(*address));
    address->sin_family = AF_INET;
    address->sin_port = htons((u_short)port);
    if (!text) {
        address->sin_addr.s_addr = htonl(fallback);
        return TRUE;
    }
    char local[256];
    char *narrow = local;
    const int needed = WideCharToMultiByte(CP_THREAD_ACP, 0, text, -1, NULL, 0, NULL, NULL);
    if (needed <= 0 || (needed > (int)sizeof(local) && !(narrow = HeapAlloc(GetProcessHeap(), 0, (SIZE_T)needed)))) {
        WSASetLastError(ERROR_NOT_ENOUGH_MEMORY);  // WSA_NOT_ENOUGH_MEMORY
        return FALSE;
    }
    WideCharToMultiByte(CP_THREAD_ACP, 0, text, -1, narrow, needed, NULL, NULL);
    ULONG value = inet_addr(narrow);
    BOOL valid = value != INADDR_NONE;
    if (!valid && resolve) {
        const struct hostent *host = gethostbyname(narrow);
        if (host && host->h_addrtype == AF_INET && host->h_addr_list && host->h_addr_list[0]) {
            memcpy(&value, host->h_addr_list[0], sizeof(value));
            valid = TRUE;
        }
    }
    if (narrow != local)
        HeapFree(GetProcessHeap(), 0, narrow);
    if (!valid) {
        WSASetLastError(WSAEINVAL);
        return FALSE;
    }
    address->sin_addr.s_addr = value;
    return TRUE;
}

static void socket_describe_address(const SOCKADDR_IN *address, MfcString *text, UINT *port) {
    *port = ntohs(address->sin_port);
    assign_ansi_as_wide(text, inet_ntoa(address->sin_addr));
}

// ---- CSocketWnd：通知視窗 ----

static const MfcWindowVtable socket_window_vtable;

MfcWindow *MFC_THISCALL MfcSocketWindowConstruct(MfcWindow *window) {
    MfcWindowInit(window);
    window->vtable = &socket_window_vtable;
    return window;
}

static MfcWindow *MFC_THISCALL socket_window_delete(MfcWindow *window, UINT flags) {
    MfcWindowDestroy(window);
    if (flags & 1)
        MfcOperatorDelete(window);
    return window;
}

LRESULT MFC_THISCALL MfcSocketWindowOnSocketNotify(MfcWindow *window, WPARAM wparam, LPARAM lparam) {
    (void)window;
    MfcSocketAuxQueueAdd(socket_notify_message, wparam, lparam);
    MfcSocketProcessAuxQueue();
    return 0;
}

LRESULT MFC_THISCALL MfcSocketWindowOnSocketDead(MfcWindow *window, WPARAM wparam, LPARAM lparam) {
    (void)window;
    MfcSocketAuxQueueAdd(socket_dead_message, wparam, lparam);
    MfcSocketProcessAuxQueue();
    return 0;
}

const MfcMessageMap *WINAPI MfcSocketWindowThisMessageMap(void) {
    static const MfcMessageMapEntry entries[] = {
        {socket_notify_message, 0, 0, 0, 14, MfcSocketWindowOnSocketNotify},
        {socket_dead_message, 0, 0, 0, 14, MfcSocketWindowOnSocketDead},
        {0},
    };
    static const MfcMessageMap map = {MfcWindowThisMessageMap, entries};
    return &map;
}

static const MfcMessageMap *MFC_THISCALL socket_window_message_map(const void *object) {
    (void)object;
    return MfcSocketWindowThisMessageMap();
}

static HWND socket_create_window(void) {
    MfcWindow *window = MfcSocketWindowConstruct(mfc_allocate(sizeof(MfcWindow)));
    const WCHAR *window_class = AfxRegisterWndClass(0, NULL, NULL, NULL);
    if (!window->vtable->create_ex(window, 0, window_class, L"MFC Socket Events", WS_OVERLAPPED, 0, 0, 0, 0, NULL,
                                   NULL, NULL)) {
        window->vtable->destroy(window, 1);
        AfxThrowResourceException();
    }
    return window->handle;
}

// ---- 代碼對應表 ----

MfcAsyncSocket *WINAPI MfcAsyncSocketLookupHandle(SOCKET handle, BOOL dead) {
    MfcModuleThreadState *state = AfxGetModuleThreadState();
    return MfcPointerMapGetValueAt(dead ? socket_dead_map(state) : socket_handle_map(state), (void *)handle);
}

// 一般登錄：第一個 socket 進來時建立通知視窗。dead 登錄：同一代碼每關閉一次，計數加一。
void WINAPI MfcAsyncSocketAttachHandle(SOCKET handle, MfcAsyncSocket *socket, BOOL dead) {
    MfcModuleThreadState *state = AfxGetModuleThreadState();
    if (dead) {
        MfcMap *map = socket_dead_map(state);
        void *count = NULL;
        MfcPointerMapLookup(map, (void *)handle, &count);
        *MfcPointerMapAt(map, (void *)handle) = (void *)((UINT_PTR)count + 1);
        return;
    }
    if (!socket_handle_map(state)->count)
        state->socket_window = socket_create_window();
    *MfcPointerMapAt(socket_handle_map(state), (void *)handle) = socket;
}

void WINAPI MfcAsyncSocketDetachHandle(SOCKET handle, BOOL dead) {
    MfcModuleThreadState *state = AfxGetModuleThreadState();
    if (dead) {
        MfcMap *map = socket_dead_map(state);
        void *count;
        if (MfcPointerMapLookup(map, (void *)handle, &count)) {
            if ((UINT_PTR)count <= 1)
                MfcPointerMapRemoveKey(map, (void *)handle);
            else
                *MfcPointerMapAt(map, (void *)handle) = (void *)((UINT_PTR)count - 1);
        }
        return;
    }
    MfcMap *map = socket_handle_map(state);
    MfcPointerMapRemoveKey(map, (void *)handle);
    if (map->count)
        return;
    // 最後一個 socket 已移除：收掉通知視窗，殘留的 dead 記錄與待處理通知一併作廢。
    MfcWindow *window = MfcWindowFromHandlePermanent(state->socket_window);
    if (window) {
        window->vtable->destroy_window(window);
        window->vtable->destroy(window, 1);
    }
    state->socket_window = NULL;
    MfcScalarMapRemoveAll(socket_dead_map(state));
    MfcList *queue = socket_notification_list(state);
    while (queue->count)
        MfcOperatorDelete(MfcObListRemoveHead(queue));
}

// 關閉或分離代碼：先移出一般表，再登錄 dead 並補送 WM_SOCKET_DEAD，排在所有舊通知之後抵銷 dead 計數。
void WINAPI MfcAsyncSocketKillSocket(SOCKET handle, MfcAsyncSocket *socket) {
    MfcModuleThreadState *state = AfxGetModuleThreadState();
    MfcAsyncSocketDetachHandle(handle, FALSE);
    if (state->socket_window) {
        PostMessageW(state->socket_window, socket_dead_message, (WPARAM)handle, 0);
        MfcAsyncSocketAttachHandle(handle, socket, TRUE);
    }
}

void WINAPI MfcAsyncSocketDoCallBack(WPARAM wparam, LPARAM lparam) {
    if (!wparam && !lparam)
        return;  // PumpMessages 結束時補送的喚醒訊息
    const SOCKET handle = (SOCKET)wparam;
    if (MfcAsyncSocketLookupHandle(handle, TRUE))
        return;  // 已關閉代碼的遲到通知
    MfcAsyncSocket *socket = MfcAsyncSocketLookupHandle(handle, FALSE);
    if (!socket) {
        // Accept 進行中：新連線的代碼尚未登錄，暫掛在 INVALID_SOCKET 下的物件就是接收端。
        socket = MfcAsyncSocketLookupHandle(INVALID_SOCKET, FALSE);
        if (!socket)
            return;
        socket->handle = handle;
        MfcAsyncSocketDetachHandle(INVALID_SOCKET, FALSE);
        MfcAsyncSocketAttachHandle(handle, socket, FALSE);
    }
    int error = WSAGETSELECTERROR(lparam);
    switch (WSAGETSELECTEVENT(lparam)) {
    case FD_READ: {
        // 排隊中的 FD_READ 可能已被先前的 Receive 讀完：只在仍可讀或有錯誤時通知，避免空讀得到 WSAEWOULDBLOCK。
        fd_set readable = {.fd_count = 1, .fd_array = {handle}};
        const struct timeval immediate = {0, 0};
        const int ready = select(0, &readable, NULL, NULL, &immediate);
        if (ready == SOCKET_ERROR)
            error = WSAGetLastError();
        if (ready == 1 || error)
            socket->vtable->on_receive(socket, error);
        break;
    }
    case FD_WRITE: socket->vtable->on_send(socket, error); break;
    case FD_OOB: socket->vtable->on_out_of_band_data(socket, error); break;
    case FD_ACCEPT: socket->vtable->on_accept(socket, error); break;
    case FD_CONNECT: socket->vtable->on_connect(socket, error); break;
    case FD_CLOSE: socket->vtable->on_close(socket, error); break;
    }
}

// ---- CAsyncSocket ----

static const MfcAsyncSocketVtable async_socket_vtable;

MfcAsyncSocket *MFC_THISCALL MfcAsyncSocketConstruct(MfcAsyncSocket *socket) {
    socket->vtable = &async_socket_vtable;
    socket->handle = INVALID_SOCKET;
    return socket;
}

BOOL MFC_THISCALL MfcAsyncSocketAsyncSelect(MfcAsyncSocket *socket, long events) {
    return WSAAsyncSelect(socket->handle, AfxGetModuleThreadState()->socket_window, socket_notify_message, events) !=
           SOCKET_ERROR;
}

BOOL MFC_THISCALL MfcAsyncSocketSocket(MfcAsyncSocket *self, int type, long events, int protocol, int family) {
    self->handle = socket(family, type, protocol);
    if (self->handle == INVALID_SOCKET)
        return FALSE;
    MfcAsyncSocketAttachHandle(self->handle, self, FALSE);
    return MfcAsyncSocketAsyncSelect(self, events);
}

BOOL MFC_THISCALL MfcAsyncSocketBind(MfcAsyncSocket *socket, UINT port, const WCHAR *address_text) {
    SOCKADDR_IN address;
    if (!socket_make_address(&address, address_text, port, INADDR_ANY, FALSE))
        return FALSE;
    return bind(socket->handle, (const SOCKADDR *)&address, sizeof(address)) != SOCKET_ERROR;
}

BOOL MFC_THISCALL MfcAsyncSocketCreate(MfcAsyncSocket *socket, UINT port, int type, long events,
                                       const WCHAR *address) {
    if (!MfcAsyncSocketSocket(socket, type, events, 0, AF_INET))
        return FALSE;
    if (MfcAsyncSocketBind(socket, port, address))
        return TRUE;
    const int error = WSAGetLastError();
    socket->vtable->close(socket);
    WSASetLastError(error);
    return FALSE;
}

BOOL MFC_THISCALL MfcAsyncSocketAttach(MfcAsyncSocket *socket, SOCKET handle, long events) {
    if (handle == INVALID_SOCKET) {
        WSASetLastError(ERROR_INVALID_HANDLE);  // WSA_INVALID_HANDLE
        return FALSE;
    }
    socket->handle = handle;
    MfcAsyncSocketAttachHandle(handle, socket, FALSE);
    return MfcAsyncSocketAsyncSelect(socket, events);
}

SOCKET MFC_THISCALL MfcAsyncSocketDetach(MfcAsyncSocket *socket) {
    const SOCKET handle = socket->handle;
    if (!MfcAsyncSocketAsyncSelect(socket, 0))
        return INVALID_SOCKET;
    MfcAsyncSocketKillSocket(handle, socket);
    socket->handle = INVALID_SOCKET;
    return handle;
}

void MFC_THISCALL MfcAsyncSocketClose(MfcAsyncSocket *socket) {
    if (socket->handle == INVALID_SOCKET)
        return;
    closesocket(socket->handle);
    MfcAsyncSocketKillSocket(socket->handle, socket);
    socket->handle = INVALID_SOCKET;
}

static void async_socket_close_guarded(void *socket) { MfcAsyncSocketClose(socket); }

void MFC_THISCALL MfcAsyncSocketDestruct(MfcAsyncSocket *socket) {
    socket->vtable = &async_socket_vtable;
    if (socket->handle == INVALID_SOCKET)
        return;
    // 解構時吞下 CException 並刪除（與 CFile 解構相同）。
    MfcException *exception = mfc_call_guarded(async_socket_close_guarded, socket, NULL);
    if (exception)
        MfcExceptionDelete(exception);
}

static void *MFC_THISCALL async_socket_destroy(MfcAsyncSocket *socket, UINT flags) {
    return object_delete(socket, flags, (MfcObjectDestructor)MfcAsyncSocketDestruct, sizeof(MfcAsyncSocket));
}

// 新連線在 accept 回傳前就可能有通知排入佇列：先把接收端暫掛在 INVALID_SOCKET 下，DoCallBack 會據此補登錄。
BOOL MFC_THISCALL MfcAsyncSocketAccept(MfcAsyncSocket *socket, MfcAsyncSocket *connected, SOCKADDR *address,
                                       int *length) {
    MfcAsyncSocketAttachHandle(INVALID_SOCKET, connected, FALSE);
    if (!MfcAsyncSocketLookupHandle(INVALID_SOCKET, FALSE))
        return FALSE;
    const SOCKET handle = accept(socket->handle, address, length);
    if (handle == INVALID_SOCKET) {
        const int error = WSAGetLastError();
        MfcAsyncSocketDetachHandle(connected->handle, FALSE);
        connected->handle = INVALID_SOCKET;
        WSASetLastError(error);
        return FALSE;
    }
    if (MfcAsyncSocketLookupHandle(INVALID_SOCKET, FALSE)) {
        connected->handle = handle;
        MfcAsyncSocketDetachHandle(INVALID_SOCKET, FALSE);
        MfcAsyncSocketAttachHandle(handle, connected, FALSE);
    }
    return TRUE;
}

BOOL MFC_THISCALL MfcAsyncSocketConnectHelper(MfcAsyncSocket *socket, const SOCKADDR *address, int length) {
    return connect(socket->handle, address, length) != SOCKET_ERROR;
}

BOOL MFC_THISCALL MfcAsyncSocketConnect(MfcAsyncSocket *socket, const WCHAR *host, UINT port) {
    SOCKADDR_IN address;
    if (!host) {
        WSASetLastError(WSAEINVAL);
        return FALSE;
    }
    if (!socket_make_address(&address, host, port, 0, TRUE))
        return FALSE;
    return socket->vtable->connect_helper(socket, (const SOCKADDR *)&address, sizeof(address));
}

int MFC_THISCALL MfcAsyncSocketReceive(MfcAsyncSocket *socket, void *buffer, int length, int flags) {
    return recv(socket->handle, buffer, length, flags);
}

int MFC_THISCALL MfcAsyncSocketSend(MfcAsyncSocket *socket, const void *buffer, int length, int flags) {
    return send(socket->handle, buffer, length, flags);
}

int MFC_THISCALL MfcAsyncSocketReceiveFromHelper(MfcAsyncSocket *socket, void *buffer, int length, SOCKADDR *address,
                                                 int *address_length, int flags) {
    return recvfrom(socket->handle, buffer, length, flags, address, address_length);
}

int MFC_THISCALL MfcAsyncSocketSendToHelper(MfcAsyncSocket *socket, const void *buffer, int length,
                                            const SOCKADDR *address, int address_length, int flags) {
    return sendto(socket->handle, buffer, length, flags, address, address_length);
}

int MFC_THISCALL MfcAsyncSocketReceiveFrom(MfcAsyncSocket *socket, void *buffer, int length, MfcString *address_text,
                                           UINT *port, int flags) {
    SOCKADDR_IN address;
    int address_length = sizeof(address);
    memset(&address, 0, sizeof(address));
    const int received =
        socket->vtable->receive_from_helper(socket, buffer, length, (SOCKADDR *)&address, &address_length, flags);
    if (received != SOCKET_ERROR)
        socket_describe_address(&address, address_text, port);
    return received;
}

// 未指定位址時送往 INADDR_BROADCAST。
int MFC_THISCALL MfcAsyncSocketSendTo(MfcAsyncSocket *socket, const void *buffer, int length, UINT port,
                                      const WCHAR *host, int flags) {
    SOCKADDR_IN address;
    if (!socket_make_address(&address, host, port, INADDR_BROADCAST, TRUE))
        return SOCKET_ERROR;
    return socket->vtable->send_to_helper(socket, buffer, length, (const SOCKADDR *)&address, sizeof(address), flags);
}

typedef int (WINAPI *SocketNameQuery)(SOCKET, struct sockaddr *, int *);

static BOOL socket_query_name(const MfcAsyncSocket *socket, SocketNameQuery query, MfcString *address_text,
                              UINT *port) {
    SOCKADDR_IN address;
    int length = sizeof(address);
    memset(&address, 0, sizeof(address));
    if (query(socket->handle, (SOCKADDR *)&address, &length) == SOCKET_ERROR)
        return FALSE;
    socket_describe_address(&address, address_text, port);
    return TRUE;
}

BOOL MFC_THISCALL MfcAsyncSocketGetPeerName(MfcAsyncSocket *socket, MfcString *address, UINT *port) {
    return socket_query_name(socket, getpeername, address, port);
}

BOOL MFC_THISCALL MfcAsyncSocketGetSockName(MfcAsyncSocket *socket, MfcString *address, UINT *port) {
    return socket_query_name(socket, getsockname, address, port);
}

// ---- CSocket：以訊息迴圈提供阻塞語義 ----

static const MfcSocketVtable socket_vtable;

MfcSocket *MFC_THISCALL MfcSocketConstruct(MfcSocket *socket) {
    socket->base.vtable = &socket_vtable.base;
    socket->base.handle = INVALID_SOCKET;
    socket->timeout = socket_default_timeout;
    socket->blocking = NULL;
    socket->connect_error = -1;
    return socket;
}

void MFC_THISCALL MfcSocketCancelBlockingCall(MfcSocket *socket) {
    if (!socket->blocking)
        return;
    *socket->blocking = FALSE;
    socket->blocking = NULL;
}

void MFC_THISCALL MfcSocketClose(MfcSocket *socket) {
    if (socket->base.handle == INVALID_SOCKET)
        return;
    MfcSocketCancelBlockingCall(socket);
    MfcAsyncSocketAsyncSelect(&socket->base, 0);
    MfcAsyncSocketClose(&socket->base);
    socket->base.handle = INVALID_SOCKET;
}

static void socket_close_guarded(void *socket) { MfcSocketClose(socket); }

void MFC_THISCALL MfcSocketDestruct(MfcSocket *socket) {
    socket->base.vtable = &socket_vtable.base;
    if (socket->base.handle != INVALID_SOCKET) {
        MfcException *exception = mfc_call_guarded(socket_close_guarded, socket, NULL);
        if (exception)
            MfcExceptionDelete(exception);
    }
    MfcAsyncSocketDestruct(&socket->base);
}

static void *MFC_THISCALL socket_destroy(MfcSocket *socket, UINT flags) {
    return object_delete(socket, flags, (MfcObjectDestructor)MfcSocketDestruct, sizeof(MfcSocket));
}

BOOL MFC_THISCALL MfcSocketOnMessagePending(MfcSocket *socket) {
    (void)socket;
    MSG message;
    if (PeekMessageW(&message, NULL, WM_PAINT, WM_PAINT, PM_REMOVE))
        DispatchMessageW(&message);
    return FALSE;
}

typedef struct SocketPump {
    MfcSocket *socket;
    HWND window;
    MfcWinThread *thread;
    UINT stop;
    BOOL peek, done;
} SocketPump;

// PumpMessages 的一輪：本 socket 的停止事件或 FD_CLOSE、逾時計時器都結束等待；
// 其他 socket 的通知排進輔助佇列，等待結束後由補送的喚醒訊息處理。
static void socket_pump_step(void *context) {
    SocketPump *pump = context;
    MSG message;
    if (PeekMessageW(&message, pump->window, socket_notify_message, socket_dead_message, PM_REMOVE)) {
        if (message.message == socket_notify_message && (SOCKET)message.wParam == pump->socket->base.handle) {
            const UINT event = WSAGETSELECTEVENT(message.lParam);
            if (event == FD_CLOSE) {
                pump->done = TRUE;
                return;
            }
            if (event == pump->stop) {
                if (event == FD_CONNECT)
                    pump->socket->connect_error = WSAGETSELECTERROR(message.lParam);
                pump->done = TRUE;
                return;
            }
        }
        if (message.wParam || message.lParam)
            MfcSocketAuxQueueAdd(message.message, message.wParam, message.lParam);
        pump->peek = TRUE;
    } else if (PeekMessageW(&message, pump->window, WM_TIMER, WM_TIMER, PM_REMOVE)) {
        pump->done = TRUE;
        return;
    } else if (!pump->peek) {
        WaitMessage();
        pump->peek = TRUE;
        return;
    }
    if (PeekMessageW(&message, NULL, 0, 0, PM_NOREMOVE)) {
        const MfcSocketVtable *vtable = (const MfcSocketVtable *)pump->socket->base.vtable;
        if (vtable->on_message_pending(pump->socket)) {
            // 讓介面更新照常進行。
            if (pump->thread)
                pump->thread->vtable->on_idle(pump->thread, -1);
        } else {
            pump->peek = FALSE;
        }
    } else {
        WaitMessage();
        pump->peek = TRUE;
    }
}

BOOL MFC_THISCALL MfcSocketPumpMessages(MfcSocket *socket, UINT stop) {
    MfcModuleThreadState *state = AfxGetModuleThreadState();
    BOOL blocking = TRUE;
    SocketPump pump = {
        .socket = socket, .window = state->socket_window, .thread = state->current_thread, .stop = stop, .peek = TRUE,
    };
    socket->blocking = &blocking;
    const UINT_PTR timer = SetTimer(pump.window, socket_timer_id, (UINT)socket->timeout, NULL);
    if (!timer)
        AfxThrowResourceException();
    while (blocking && !pump.done) {
        MfcException *exception = mfc_call_guarded(socket_pump_step, &pump, NULL);
        if (exception) {
            MfcExceptionDelete(exception);
            pump.peek = TRUE;
        }
    }
    KillTimer(pump.window, timer);
    if (!blocking) {
        WSASetLastError(WSAEINTR);
        return FALSE;
    }
    socket->blocking = NULL;
    // 喚醒通知視窗，處理等待期間排進輔助佇列的其他 socket 事件。
    PostMessageW(pump.window, socket_notify_message, 0, 0);
    return TRUE;
}

static BOOL socket_wait(MfcSocket *socket, UINT event) {
    const MfcSocketVtable *vtable = (const MfcSocketVtable *)socket->base.vtable;
    return WSAGetLastError() == WSAEWOULDBLOCK && vtable->pump_messages(socket, event);
}

static BOOL socket_busy(const MfcSocket *socket) {
    if (!socket->blocking)
        return FALSE;
    WSASetLastError(WSAEINPROGRESS);
    return TRUE;
}

BOOL MFC_THISCALL MfcSocketAccept(MfcSocket *socket, MfcAsyncSocket *connected, SOCKADDR *address, int *length) {
    if (socket_busy(socket))
        return FALSE;
    while (!MfcAsyncSocketAccept(&socket->base, connected, address, length))
        if (!socket_wait(socket, FD_ACCEPT))
            return FALSE;
    return TRUE;
}

BOOL MFC_THISCALL MfcSocketConnectHelper(MfcSocket *socket, const SOCKADDR *address, int length) {
    if (socket_busy(socket))
        return FALSE;
    socket->connect_error = -1;
    if (MfcAsyncSocketConnectHelper(&socket->base, address, length))
        return TRUE;
    if (WSAGetLastError() != WSAEWOULDBLOCK)
        return FALSE;
    const MfcSocketVtable *vtable = (const MfcSocketVtable *)socket->base.vtable;
    while (vtable->pump_messages(socket, FD_CONNECT)) {
        if (socket->connect_error != -1) {
            WSASetLastError(socket->connect_error);
            return socket->connect_error == 0;
        }
    }
    return FALSE;
}

int MFC_THISCALL MfcSocketReceive(MfcSocket *socket, void *buffer, int length, int flags) {
    if (socket_busy(socket))
        return FALSE;
    int received;
    while ((received = MfcAsyncSocketReceive(&socket->base, buffer, length, flags)) == SOCKET_ERROR)
        if (!socket_wait(socket, FD_READ))
            return SOCKET_ERROR;
    return received;
}

int MFC_THISCALL MfcSocketSendChunk(MfcSocket *socket, const void *buffer, int length, int flags) {
    int sent;
    while ((sent = MfcAsyncSocketSend(&socket->base, buffer, length, flags)) == SOCKET_ERROR)
        if (!socket_wait(socket, FD_WRITE))
            return SOCKET_ERROR;
    return sent;
}

// 阻塞送出全部資料；回傳已送出的位元組數。
int MFC_THISCALL MfcSocketSend(MfcSocket *socket, const void *buffer, int length, int flags) {
    if (socket_busy(socket))
        return FALSE;
    const char *cursor = buffer;
    int left = length;
    while (left > 0) {
        const int sent = MfcSocketSendChunk(socket, cursor, left, flags);
        if (sent == SOCKET_ERROR)
            return SOCKET_ERROR;
        cursor += sent;
        left -= sent;
    }
    return length - left;
}

int MFC_THISCALL MfcSocketReceiveFromHelper(MfcSocket *socket, void *buffer, int length, SOCKADDR *address,
                                            int *address_length, int flags) {
    if (socket_busy(socket))
        return FALSE;
    int received;
    while ((received = MfcAsyncSocketReceiveFromHelper(&socket->base, buffer, length, address, address_length,
                                                       flags)) == SOCKET_ERROR)
        if (!socket_wait(socket, FD_READ))
            return SOCKET_ERROR;
    return received;
}

int MFC_THISCALL MfcSocketSendToHelper(MfcSocket *socket, const void *buffer, int length, const SOCKADDR *address,
                                       int address_length, int flags) {
    if (socket_busy(socket))
        return SOCKET_ERROR;
    int sent;
    while ((sent = MfcAsyncSocketSendToHelper(&socket->base, buffer, length, address, address_length, flags)) ==
           SOCKET_ERROR)
        if (!socket_wait(socket, FD_WRITE))
            return SOCKET_ERROR;
    return sent;
}

// ---- 通知佇列（m_plistSocketNotifications） ----

void WINAPI MfcSocketAuxQueueAdd(UINT message, WPARAM wparam, LPARAM lparam) {
    MfcModuleThreadState *state = AfxGetModuleThreadState();
    MSG *entry = mfc_allocate(sizeof(MSG));
    memset(entry, 0, sizeof(*entry));
    entry->message = message;
    entry->wParam = wparam;
    entry->lParam = lparam;
    MfcObListAddTail(socket_notification_list(state), entry);
}

// 依序處理佇列；回呼期間新排入的通知也在同一輪處理。有處理任何項目時回傳 TRUE。
BOOL WINAPI MfcSocketProcessAuxQueue(void) {
    MfcList *queue = socket_notification_list(AfxGetModuleThreadState());
    if (!queue->count)
        return FALSE;
    while (queue->count) {
        MSG *entry = MfcObListRemoveHead(queue);
        if (entry->message == socket_notify_message)
            MfcAsyncSocketDoCallBack(entry->wParam, entry->lParam);
        else
            MfcAsyncSocketDetachHandle((SOCKET)entry->wParam, TRUE);
        MfcOperatorDelete(entry);
        // 回呼可能關閉最後一個 socket 而清空並重設佇列，重新取得狀態。
        queue = socket_notification_list(AfxGetModuleThreadState());
    }
    return TRUE;
}

// ---- CSocketFile：以 CSocket 作為 CArchive 的串流 ----

static const MfcFileVtable socket_file_vtable;

MfcSocketFile *MFC_THISCALL MfcSocketFileConstruct(MfcSocketFile *file, MfcSocket *socket, BOOL archive_compatible) {
    if (!socket)
        AfxThrowInvalidArgException();
    MfcFileConstruct(&file->file);
    file->file.vtable = &socket_file_vtable;
    file->socket = socket;
    file->archive_compatible = archive_compatible;
    return file;
}

void MFC_THISCALL MfcSocketFileDestruct(MfcSocketFile *file) {
    file->file.vtable = &socket_file_vtable;
    MfcFileDestruct(&file->file);
}

static void *MFC_THISCALL socket_file_destroy(MfcSocketFile *file, UINT flags) {
    return object_delete(file, flags, (MfcObjectDestructor)MfcSocketFileDestruct, sizeof(MfcSocketFile));
}

static void __attribute__((noreturn)) socket_file_throw(void) {
    AfxThrowFileException(file_generic, WSAGetLastError(), NULL);
}

// 一般模式讀滿 count 位元組或讀到對方關閉為止；相容模式（CArchive 舊格式）只讀一次。
UINT MFC_THISCALL MfcSocketFileRead(MfcSocketFile *file, void *buffer, UINT count) {
    if (!file->socket || !buffer)
        AfxThrowInvalidArgException();
    MfcAsyncSocket *socket = &file->socket->base;
    if (file->archive_compatible) {
        const int received = socket->vtable->receive(socket, buffer, (int)count, 0);
        if (received == SOCKET_ERROR)
            socket_file_throw();
        return (UINT)received;
    }
    char *cursor = buffer;
    int left = (int)count;
    while (left > 0) {
        const int received = socket->vtable->receive(socket, cursor, left, 0);
        if (received == SOCKET_ERROR)
            socket_file_throw();
        if (!received)
            break;
        cursor += received;
        left -= received;
    }
    return count - (UINT)(left > 0 ? left : 0);
}

void MFC_THISCALL MfcSocketFileWrite(MfcSocketFile *file, const void *buffer, UINT count) {
    if (!file->socket || !buffer)
        AfxThrowInvalidArgException();
    MfcAsyncSocket *socket = &file->socket->base;
    if (socket->vtable->send(socket, buffer, (int)count, 0) == SOCKET_ERROR)
        socket_file_throw();
}

ULONGLONG MFC_THISCALL MfcSocketFileSeek(MfcSocketFile *file, LONGLONG offset, UINT origin) {
    (void)file;
    (void)offset;
    (void)origin;
    return 0;
}

void MFC_THISCALL MfcSocketFileClose(MfcSocketFile *file) { file->socket = NULL; }

// 串流沒有可直接存取的緩衝區；回報 bufferBlocking，讓 CArchive 只讀取實際需要的長度。
UINT MFC_THISCALL MfcSocketFileGetBufferPtr(MfcSocketFile *file, UINT command, UINT count, void **start, void **max) {
    (void)file;
    (void)command;
    (void)count;
    (void)start;
    (void)max;
    return buffer_blocking;
}

static void MFC_THISCALL socket_file_flush(MfcFile *file) { (void)file; }

// ---- 虛擬表 ----

#define SOCKET_EVENT_DEFAULT ((MfcSocketEvent)MfcDefault_ret_4)

static const MfcAsyncSocketVtable async_socket_vtable = {
    MFC_SLOT(MfcClassCAsyncSocket), MFC_SLOT(async_socket_destroy), MFC_SLOT(MfcDefault_ret_4),
    MFC_SLOT(MfcDefault_ret_0), MFC_SLOT(MfcDefault_ret_4),
    MfcAsyncSocketAccept, MfcAsyncSocketClose, MfcAsyncSocketReceive, MfcAsyncSocketSend,
    SOCKET_EVENT_DEFAULT, SOCKET_EVENT_DEFAULT, SOCKET_EVENT_DEFAULT, SOCKET_EVENT_DEFAULT, SOCKET_EVENT_DEFAULT,
    SOCKET_EVENT_DEFAULT,
    MfcAsyncSocketConnectHelper, MfcAsyncSocketReceiveFromHelper, MfcAsyncSocketSendToHelper,
};

static const MfcSocketVtable socket_vtable = {
    {
        MFC_SLOT(MfcClassCSocket), MFC_SLOT(socket_destroy), MFC_SLOT(MfcDefault_ret_4), MFC_SLOT(MfcDefault_ret_0),
        MFC_SLOT(MfcDefault_ret_4),
        (BOOL (MFC_THISCALL *)(MfcAsyncSocket *, MfcAsyncSocket *, SOCKADDR *, int *))MfcSocketAccept,
        (void (MFC_THISCALL *)(MfcAsyncSocket *))MfcSocketClose,
        (int (MFC_THISCALL *)(MfcAsyncSocket *, void *, int, int))MfcSocketReceive,
        (int (MFC_THISCALL *)(MfcAsyncSocket *, const void *, int, int))MfcSocketSend,
        SOCKET_EVENT_DEFAULT, SOCKET_EVENT_DEFAULT, SOCKET_EVENT_DEFAULT, SOCKET_EVENT_DEFAULT, SOCKET_EVENT_DEFAULT,
        SOCKET_EVENT_DEFAULT,
        (BOOL (MFC_THISCALL *)(MfcAsyncSocket *, const SOCKADDR *, int))MfcSocketConnectHelper,
        (int (MFC_THISCALL *)(MfcAsyncSocket *, void *, int, SOCKADDR *, int *, int))MfcSocketReceiveFromHelper,
        (int (MFC_THISCALL *)(MfcAsyncSocket *, const void *, int, const SOCKADDR *, int, int))MfcSocketSendToHelper,
    },
    MfcSocketOnMessagePending, MfcSocketPumpMessages,
};

// GetPosition／GetLength／Duplicate／Abort 與 Open／SetLength／LockRange／UnlockRange 對串流不成立，
// 與 CMemFile 的不支援處理共用（擲出 CNotSupportedException）。
static const MfcFileVtable socket_file_vtable = {
    MFC_SLOT(MfcClassCSocketFile), MFC_SLOT(socket_file_destroy), MFC_SLOT(MfcDefault_ret_4),
    MFC_SLOT(MfcDefault_ret_0), MFC_SLOT(MfcDefault_ret_4),
    (void *)MfcMemFileDuplicate, MfcFileGetFileName, MfcFileGetFileTitle, MfcFileGetFilePath, MfcFileSetFilePath,
    MfcFileOpenTransacted, (void *)MfcMemFileLockRange, (void *)MfcMemFileDuplicate, (void *)MfcSocketFileSeek,
    (void *)MfcMemFileLockRange, (void *)MfcMemFileDuplicate, (void *)MfcSocketFileRead, (void *)MfcSocketFileWrite,
    (void *)MfcMemFileLockRange, (void *)MfcMemFileLockRange, (void *)MfcMemFileDuplicate, socket_file_flush,
    (void *)MfcSocketFileClose, (void *)MfcSocketFileGetBufferPtr,
};

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Woverride-init"

static const MfcWindowVtable socket_window_vtable = {
    .runtime_class = MfcWindowGetRuntimeClass, .destroy = socket_window_delete,
    .on_command_message = MfcCommandTargetOnCmdMsg, .message_map = socket_window_message_map,
    .pre_translate = MfcWindowPreTranslateMessage,
    .check_auto_center = (BOOL (__attribute__((thiscall)) *)(MfcWindow *))MfcDefault_one_0,
    .set_occ_dialog_info = MfcWindowSetOccDialogInfo, .get_occ_dialog_info = MfcWindowGetOccDialogInfo,
    MFC_WINDOW_COMMON_METHODS,
};

#pragma GCC diagnostic pop
