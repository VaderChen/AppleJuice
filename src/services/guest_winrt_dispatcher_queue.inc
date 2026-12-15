/* ---- Windows.System.DispatcherQueue／DispatcherQueueController／DispatcherQueueTimer，與 coremessaging.dll 的 CreateDispatcherQueueController ----
   每個佇列有一條所屬執行緒，以及該執行緒上的訊息專用視窗（HWND_MESSAGE）：
   - TryEnqueue／TryEnqueueWithPriority 依優先權（High、Normal、Low）把處理常式排入佇列並以 PostMessage 喚醒；視窗程序在所屬執行緒的
     訊息迴圈中每則喚醒訊息執行一個工作（還有工作就再喚醒），所以其他視窗訊息可以穿插，新排入的高優先權工作會先執行。
     建立後第一個排入的工作不論優先權最先執行。只剩 Low 工作而執行緒還有輸入、重繪或其他訊息時，改以 WM_TIMER（取訊息順序在輸入與
     WM_PAINT 之後）延後，Low 工作只在沒有其他工作時執行。喚醒訊息送不出去（程序的 posted 訊息配額已滿）時不接受工作（傳回 FALSE）；
     所屬執行緒補送失敗時改設重試計時器（不受配額限制）。
   - DQTYPE_THREAD_CURRENT 由呼叫端執行緒自己的訊息迴圈派送；DQTYPE_THREAD_DEDICATED 建立專用執行緒（apartmentType：ASTA 以
     RoInitialize(RO_INIT_SINGLETHREADED)、STA 以 CoInitializeEx(COINIT_APARTMENTTHREADED)、NONE 不初始化 COM）執行 GetMessage 迴圈，
     建立完成後才傳回。同一執行緒只能有一個佇列，重複建立回 HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS)（官方文件只說會失敗，未列錯誤碼）。
   - DispatcherQueueTimer 以佇列視窗的 SetTimer 實作（Interval 以 100 ns 為單位，向上取整到毫秒）；其他執行緒呼叫 Start／Stop／put_Interval／
     put_IsRepeating 時轉送到所屬執行緒套用（訊息送不出去時，由執行中的 Win32 計時器在所屬執行緒觸發時補套用；沒有可依附的計時器時
     Start 傳回錯誤）。執行中變更 Interval 或 IsRepeating 都以新值重新計時；不重複的計時器觸發一次後停止。執行中的計時器由佇列持有引用。
   - ShutdownQueueAsync：在所屬執行緒觸發 ShutdownStarting（事件引數可取得延遲；觸發期間與所有延遲 Complete 之前仍可排入工作），
     最後一份延遲完成時起不再接受工作（TryEnqueue 傳回 FALSE），接著執行已排入的工作、觸發 ShutdownCompleted（之後清除兩份事件的處理常式）、
     停止計時器並銷毀視窗，傳回的 IAsyncAction 隨即完成（觸發後不再保留 Completed 處理常式）；專用執行緒結束訊息迴圈。其他執行緒完成延遲而
     最後階段的訊息送不出去時，由所屬執行緒的看門狗計時器接手。延遲物件在 Close 或最後一份引用釋放時視為 Complete，避免關閉流程永遠停住。
     重複呼叫傳回同一個非同步作業。
   - 佇列視窗類別的視窗程序在本 DLL 內，第一次登錄類別時把模組釘住（不再卸載）；專用執行緒另持有一份模組引用，以 FreeLibraryAndExitThread 結束。
   - DispatcherQueue.GetForCurrentThread 依執行緒找佇列；關閉完成後解除關聯。佇列在關閉完成前由執行緒關聯持有引用。 */
static const GUID iid_dq_queue = {0x603e88e4, 0xa338, 0x4ffe, {0xa4, 0x57, 0xa5, 0xcf, 0xb9, 0xce, 0xb8, 0x99}};
static const GUID iid_dq_queue2 = {0xc822c647, 0x30ef, 0x506e, {0xbd, 0x1e, 0xa6, 0x47, 0xae, 0x66, 0x75, 0xff}};
static const GUID iid_dq_controller = {0x22f34e66, 0x50db, 0x4e36, {0xa9, 0x8d, 0x61, 0xc0, 0x1b, 0x38, 0x4d, 0x20}};
static const GUID iid_dq_controller_statics = {0x0a6c98e0, 0x5198, 0x49a2, {0xa3, 0x13, 0x3f, 0x70, 0xd1, 0xf1, 0x3c, 0x27}};
static const GUID iid_dq_starting_args = {0xc4724c4c, 0xff97, 0x40c0, {0xa2, 0x26, 0xcc, 0x0a, 0xaa, 0x54, 0x5e, 0x89}};
static const GUID iid_dq_statics = {0xa96d83d7, 0x9371, 0x4517, {0x92, 0x45, 0xd0, 0x82, 0x4a, 0xc1, 0x2c, 0x74}};
static const GUID iid_dq_timer = {0x5feabb1d, 0xa31c, 0x4727, {0xb1, 0xac, 0x37, 0x45, 0x46, 0x49, 0xd5, 0x6a}};
static const GUID iid_dq_deferral = {0xd6269732, 0x3b7f, 0x46a7, {0xb4, 0x0b, 0x4f, 0xdc, 0xa2, 0xa2, 0xc6, 0x93}};
static const GUID iid_dq_closable = {0x30d5a829, 0x7fa4, 0x4026, {0x83, 0xbb, 0xd7, 0x5b, 0xae, 0x4e, 0xa9, 0x9e}};

typedef __x_ABI_CWindows_CSystem_CIDispatcherQueue DqQueue;
typedef __x_ABI_CWindows_CSystem_CIDispatcherQueue2 DqQueue2;
typedef __x_ABI_CWindows_CSystem_CIDispatcherQueueController DqController;
typedef __x_ABI_CWindows_CSystem_CIDispatcherQueueControllerStatics DqControllerStatics;
typedef __x_ABI_CWindows_CSystem_CIDispatcherQueueStatics DqStatics;
typedef __x_ABI_CWindows_CSystem_CIDispatcherQueueTimer DqTimer;
typedef __x_ABI_CWindows_CSystem_CIDispatcherQueueShutdownStartingEventArgs DqStartingArgs;
typedef __x_ABI_CWindows_CSystem_CIDispatcherQueueHandler DqHandler;
typedef __FITypedEventHandler_2_Windows__CSystem__CDispatcherQueue_Windows__CSystem__CDispatcherQueueShutdownStartingEventArgs DqStartingHandler;
typedef __FITypedEventHandler_2_Windows__CSystem__CDispatcherQueue_IInspectable DqCompletedHandler;
typedef __FITypedEventHandler_2_Windows__CSystem__CDispatcherQueueTimer_IInspectable DqTickHandler;
typedef __x_ABI_CWindows_CFoundation_CIDeferral DqDeferral;
typedef __x_ABI_CWindows_CFoundation_CIClosable DqClosable;

/* 事件訂閱清單（依登錄順序觸發；觸發時先在鎖內取得快照與引用，鎖外呼叫） */
typedef struct {
    INT64 token;
    IUnknown *handler;
} DqSubscription;
typedef struct {
    DqSubscription *items;
    UINT32 count, capacity;
} DqSubscriptions;
static volatile LONG dq_tokens;
static HRESULT dq_subscribe(SRWLOCK *lock, DqSubscriptions *list, IUnknown *handler, EventRegistrationToken *token) {
    CHECK_OUT(token);
    token->value = 0;
    if (!handler)
        return E_INVALIDARG;
    HRESULT hr = S_OK;
    AcquireSRWLockExclusive(lock);
    if (list->count == list->capacity) {
        UINT32 capacity = list->capacity ? list->capacity * 2 : 4;
        DqSubscription *next = capacity <= 0x100000 ? alloc_zero((SIZE_T)capacity * sizeof(DqSubscription)) : NULL;
        if (!next)
            hr = E_OUTOFMEMORY;
        else {
            copy_bytes(next, list->items, (SIZE_T)list->count * sizeof(DqSubscription));
            dispose_memory(list->items);
            list->items = next;
            list->capacity = capacity;
        }
    }
    if (SUCCEEDED(hr)) {
        IUnknown_AddRef(handler);
        token->value = InterlockedIncrement(&dq_tokens);
        list->items[list->count++] = (DqSubscription){token->value, handler};
    }
    ReleaseSRWLockExclusive(lock);
    return hr;
}
static HRESULT dq_unsubscribe(SRWLOCK *lock, DqSubscriptions *list, EventRegistrationToken token) {
    IUnknown *removed = NULL;
    AcquireSRWLockExclusive(lock);
    for (UINT32 i = 0; i < list->count; ++i)
        if (list->items[i].token == token.value) {
            removed = list->items[i].handler;
            for (UINT32 j = i + 1; j < list->count; ++j)
                list->items[j - 1] = list->items[j];
            --list->count;
            break;
        }
    ReleaseSRWLockExclusive(lock);
    if (removed)
        IUnknown_Release(removed);
    return S_OK; /* 未知的權杖不是錯誤 */
}
static IUnknown **dq_snapshot(SRWLOCK *lock, DqSubscriptions *list, UINT32 *count) {
    IUnknown **out = NULL;
    *count = 0;
    AcquireSRWLockShared(lock);
    if (list->count && (out = alloc_zero((SIZE_T)list->count * sizeof(IUnknown *)))) {
        for (UINT32 i = 0; i < list->count; ++i) {
            out[i] = list->items[i].handler;
            IUnknown_AddRef(out[i]);
        }
        *count = list->count;
    }
    ReleaseSRWLockShared(lock);
    return out;
}
static void dq_clear(DqSubscriptions *list) {
    for (UINT32 i = 0; i < list->count; ++i)
        IUnknown_Release(list->items[i].handler);
    dispose_memory(list->items);
    list->items = NULL;
    list->count = list->capacity = 0;
}

/* ---- 佇列、計時器、控制器、關閉事件引數與延遲的物件版面 ---- */
/* RUNNING → STARTING（ShutdownStarting 與延遲期間仍接受工作）→ DRAINING（不再接受工作，排空中）→ STOPPED */
enum { DQ_RUNNING, DQ_STARTING, DQ_DRAINING, DQ_STOPPED };
enum { DQ_WAKE = WM_USER + 0x100, DQ_SHUTDOWN, DQ_FINISH, DQ_TIMER };
/* 佇列視窗的保留計時器 ID（DispatcherQueueTimer 以物件位址為 ID，不會是這些小整數） */
enum { DQ_IDLE_TIMER = 1, DQ_RETRY_TIMER = 2, DQ_FINISH_TIMER = 3 };
#define DQ_CLASS L"AppleJuiceDispatcherQueue"
typedef struct DqWork {
    struct DqWork *next;
    DqHandler *handler;
} DqWork;
typedef struct DqQueueObject DqQueueObject;
typedef struct DqTimerObject DqTimerObject;
struct DqQueueObject {
    Object base; /* view 0 IDispatcherQueue、1 IDispatcherQueue2 */
    SRWLOCK lock;
    DqWork *first;             /* 建立後第一個排入的工作 */
    DqWork *head[3], *tail[3]; /* 0 High、1 Normal、2 Low */
    HWND window;
    DWORD thread;
    BOOL dedicated, woken, idle, first_used, finished; /* woken：DQ_WAKE 或重試計時器在途；idle：Low 工作的延後計時器已設定 */
    LONG state, deferrals;
    DqSubscriptions starting, completed;
    Action *shutdown;
    DqTimerObject *running;
    DqQueueObject *next_thread;
};
struct DqTimerObject {
    Object base;
    SRWLOCK lock;
    DqQueueObject *queue;
    INT64 interval;
    BOOL repeating, running;
    UINT32 version, applied;        /* version：每次變更遞增；applied：所屬執行緒最後套用的版本，不同表示尚有變更待套用 */
    volatile LONG requests;         /* 在途的 DQ_TIMER 訊息數 */
    DqSubscriptions tick;
    DqTimerObject *next_running;
};
typedef struct {
    Object base;
    DqQueueObject *queue;
} DqControllerObject;
typedef struct {
    Object base;
    DqQueueObject *queue;
} DqArgsObject;
typedef struct {
    Object base; /* view 0 IDeferral、1 IClosable */
    DqQueueObject *queue;
    volatile LONG done;
} DqDeferralObject;

static HRESULT dq_last_error(void) {
    DWORD error = GetLastError();
    return error ? HRESULT_FROM_WIN32(error) : E_FAIL;
}
static BOOL dq_pending_locked(const DqQueueObject *q) { return q->first || q->head[0] || q->head[1] || q->head[2]; }
/* 佇列鎖內：沒有喚醒在途時送出一則喚醒訊息；PostMessage 失敗（程序的 posted 訊息配額已滿）時，所屬執行緒改設重試計時器。
   傳回是否有喚醒在途。 */
static BOOL dq_post_wake_locked(DqQueueObject *q) {
    if (q->woken)
        return TRUE;
    if (!q->window)
        return FALSE;
    if (PostMessageW(q->window, DQ_WAKE, 0, 0) || (GetCurrentThreadId() == q->thread && SetTimer(q->window, DQ_RETRY_TIMER, USER_TIMER_MINIMUM, NULL)))
        q->woken = TRUE;
    return q->woken;
}
static DqHandler *dq_pop_locked(DqQueueObject *q) {
    DqWork *w = q->first;
    if (w)
        q->first = NULL;
    else
        for (unsigned lane = 0; lane < 3 && !w; ++lane) {
            w = q->head[lane];
            if (!w)
                continue;
            q->head[lane] = w->next;
            if (!q->head[lane])
                q->tail[lane] = NULL;
        }
    if (!w)
        return NULL;
    DqHandler *handler = w->handler;
    dispose_memory(w);
    return handler;
}
static void dq_run(DqHandler *handler) {
    handler->lpVtbl->Invoke(handler); /* 處理常式的失敗不影響佇列 */
    handler->lpVtbl->Release(handler);
}

/* 執行緒關聯（GetForCurrentThread）：清單持有佇列的一份引用，關閉完成時解除 */
static SRWLOCK dq_threads_lock = SRWLOCK_INIT;
static DqQueueObject *dq_threads;
static BOOL dq_register(DqQueueObject *q) {
    BOOL added = TRUE;
    AcquireSRWLockExclusive(&dq_threads_lock);
    for (DqQueueObject *p = dq_threads; p; p = p->next_thread)
        if (p->thread == q->thread)
            added = FALSE;
    if (added) {
        retain(&q->base);
        q->next_thread = dq_threads;
        dq_threads = q;
    }
    ReleaseSRWLockExclusive(&dq_threads_lock);
    return added;
}
static BOOL dq_unregister(DqQueueObject *q) {
    BOOL removed = FALSE;
    AcquireSRWLockExclusive(&dq_threads_lock);
    for (DqQueueObject **link = &dq_threads; *link; link = &(*link)->next_thread)
        if (*link == q) {
            *link = q->next_thread;
            q->next_thread = NULL;
            removed = TRUE;
            break;
        }
    ReleaseSRWLockExclusive(&dq_threads_lock);
    return removed;
}
static DqQueueObject *dq_current(void) {
    DqQueueObject *found = NULL;
    DWORD thread = GetCurrentThreadId();
    AcquireSRWLockShared(&dq_threads_lock);
    for (DqQueueObject *p = dq_threads; p; p = p->next_thread)
        if (p->thread == thread) {
            found = p;
            retain(&p->base);
            break;
        }
    ReleaseSRWLockShared(&dq_threads_lock);
    return found;
}

/* ---- 計時器：在所屬執行緒依旗標設定或取消 SetTimer，並維護佇列的執行中清單（清單持有計時器的一份引用） ---- */
/* 鎖序固定為佇列鎖 → 計時器鎖：讀取旗標與更新執行中清單在同一個佇列鎖區段內，dq_timer_request 依清單判斷是否有可依附的套用時不會看到過期的狀態。
   from_message：由 DQ_TIMER 呼叫，在同一個佇列鎖區段內遞減在途數，requests>0 因此精確表示「還有尚未讀取旗標的套用」。 */
static void dq_timer_apply(DqTimerObject *t, BOOL from_message) {
    DqQueueObject *q = t->queue;
    AcquireSRWLockExclusive(&q->lock);
    if (from_message)
        InterlockedDecrement(&t->requests);
    AcquireSRWLockExclusive(&t->lock);
    BOOL want = t->running;
    INT64 interval = t->interval;
    t->applied = t->version;
    ReleaseSRWLockExclusive(&t->lock);
    HWND window = q->window;
    BOOL alive = window && q->state != DQ_STOPPED;
    DqTimerObject **link = &q->running;
    while (*link && *link != t)
        link = &(*link)->next_running;
    BOOL listed = *link != NULL;
    BOOL arm = want && alive;
    if (arm && !listed) {
        retain(&t->base);
        t->next_running = q->running;
        q->running = t;
    } else if (!arm && listed) {
        *link = t->next_running;
        t->next_running = NULL;
    }
    ReleaseSRWLockExclusive(&q->lock);
    if (arm) {
        UINT64 ms = interval > 0 ? ((UINT64)interval + 9999) / 10000 : 0;
        if (ms > USER_TIMER_MAXIMUM)
            ms = USER_TIMER_MAXIMUM;
        if (!SetTimer(window, (UINT_PTR)t, (UINT)ms, NULL)) {
            AcquireSRWLockExclusive(&t->lock);
            t->running = FALSE;
            ++t->version;
            ReleaseSRWLockExclusive(&t->lock);
            dq_timer_apply(t, FALSE);
        }
        return;
    }
    if (want) { /* 佇列已關閉：計時器不再執行 */
        AcquireSRWLockExclusive(&t->lock);
        t->running = FALSE;
        ReleaseSRWLockExclusive(&t->lock);
    }
    if (window && listed)
        KillTimer(window, (UINT_PTR)t);
    if (listed)
        drop(&t->base);
}
/* 任何執行緒（呼叫前已在計時器鎖內遞增 version）：在所屬執行緒直接套用，否則送到佇列視窗（訊息持有計時器的一份引用；佇列鎖內送出，
   關閉時可完整回收）。SetTimer／KillTimer 只能由視窗所屬執行緒呼叫：訊息送不出去時，若計時器在執行中清單或有在途的 DQ_TIMER，
   所屬執行緒會在下一次 WM_TIMER（version 與 applied 不同）或 DQ_TIMER 補套用；否則依這次呼叫的意圖處理：Start（start_call）確實沒有生效，
   撤回 running 並傳回錯誤；Stop 與屬性變更的值已存下，下次 Start 會使用，傳回 S_OK（此時 running 為 TRUE 只可能來自另一個即將撤回的失敗 Start）。
   判斷與撤回都在佇列鎖內，不會與 dq_timer_apply 交錯。佇列已關閉時只清除旗標。 */
static HRESULT dq_timer_request(DqTimerObject *t, BOOL start_call) {
    DqQueueObject *q = t->queue;
    if (GetCurrentThreadId() == q->thread) {
        dq_timer_apply(t, FALSE);
        return S_OK;
    }
    retain(&t->base);
    AcquireSRWLockExclusive(&q->lock);
    HWND window = q->window;
    InterlockedIncrement(&t->requests);
    BOOL posted = window && PostMessageW(window, DQ_TIMER, 0, (LPARAM)t);
    DWORD error = posted ? 0 : GetLastError();
    HRESULT hr = S_OK;
    if (!posted) {
        InterlockedDecrement(&t->requests);
        BOOL pending = t->requests > 0;
        for (DqTimerObject *p = q->running; p && !pending; p = p->next_running)
            pending = p == t;
        if (window && !pending && start_call) {
            AcquireSRWLockExclusive(&t->lock);
            if (t->running) {
                t->running = FALSE;
                ++t->version;
            }
            ReleaseSRWLockExclusive(&t->lock);
            hr = HRESULT_FROM_WIN32(error ? error : ERROR_NOT_ENOUGH_QUOTA);
        }
    }
    ReleaseSRWLockExclusive(&q->lock);
    if (posted)
        return S_OK;
    drop(&t->base);
    if (!window)
        dq_timer_apply(t, FALSE);
    return hr;
}
static void dq_timer_fire(DqQueueObject *q, UINT_PTR id) {
    DqTimerObject *t = NULL;
    AcquireSRWLockShared(&q->lock);
    for (DqTimerObject *p = q->running; p; p = p->next_running)
        if ((UINT_PTR)p == id) {
            t = p;
            retain(&t->base);
            break;
        }
    HWND window = q->window;
    ReleaseSRWLockShared(&q->lock);
    if (!t) {
        if (window)
            KillTimer(window, id);
        return;
    }
    AcquireSRWLockExclusive(&t->lock);
    BOOL dirty = t->version != t->applied;
    BOOL fire = t->running && !dirty; /* 待套用的變更以新值重新計時，這次不觸發 */
    if (fire && !t->repeating)
        t->running = FALSE;
    BOOL stopped = !t->running;
    ReleaseSRWLockExclusive(&t->lock);
    if (stopped || dirty)
        dq_timer_apply(t, FALSE);
    if (fire) {
        UINT32 count;
        IUnknown **list = dq_snapshot(&t->lock, &t->tick, &count);
        for (UINT32 i = 0; i < count; ++i) {
            DqTickHandler *h = (DqTickHandler *)list[i];
            h->lpVtbl->Invoke(h, (DqTimer *)&t->base.view[0], NULL);
            IUnknown_Release(list[i]);
        }
        dispose_memory(list);
    }
    drop(&t->base);
}
#define DQ_TIMER_OF(s) ((DqTimerObject *)owner(s))
INSPECT_METHODS(DqTimer, dqt)
static HRESULT STDMETHODCALLTYPE dqt_get_interval(DqTimer *s, TimeSpan *out) {
    CHECK_OUT(out);
    DqTimerObject *t = DQ_TIMER_OF(s);
    AcquireSRWLockShared(&t->lock);
    out->Duration = t->interval;
    ReleaseSRWLockShared(&t->lock);
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE dqt_put_interval(DqTimer *s, TimeSpan value) {
    if (value.Duration < 0)
        return E_INVALIDARG;
    DqTimerObject *t = DQ_TIMER_OF(s);
    AcquireSRWLockExclusive(&t->lock);
    t->interval = value.Duration;
    ++t->version;
    BOOL running = t->running;
    ReleaseSRWLockExclusive(&t->lock);
    return running ? dq_timer_request(t, FALSE) : S_OK; /* 執行中變更間隔：以新間隔重新計時 */
}
static HRESULT STDMETHODCALLTYPE dqt_get_running(DqTimer *s, boolean *out) {
    CHECK_OUT(out);
    DqTimerObject *t = DQ_TIMER_OF(s);
    AcquireSRWLockShared(&t->lock);
    *out = (boolean)(t->running != FALSE);
    ReleaseSRWLockShared(&t->lock);
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE dqt_get_repeating(DqTimer *s, boolean *out) {
    CHECK_OUT(out);
    DqTimerObject *t = DQ_TIMER_OF(s);
    AcquireSRWLockShared(&t->lock);
    *out = (boolean)(t->repeating != FALSE);
    ReleaseSRWLockShared(&t->lock);
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE dqt_put_repeating(DqTimer *s, boolean value) {
    DqTimerObject *t = DQ_TIMER_OF(s);
    AcquireSRWLockExclusive(&t->lock);
    BOOL changed = t->repeating != (value != 0);
    t->repeating = value != 0;
    if (changed)
        ++t->version;
    BOOL running = t->running;
    ReleaseSRWLockExclusive(&t->lock);
    return changed && running ? dq_timer_request(t, FALSE) : S_OK; /* 執行中變更：以新值重新計時 */
}
static HRESULT dq_timer_set(DqTimerObject *t, BOOL running) {
    AcquireSRWLockExclusive(&t->lock);
    t->running = running;
    ++t->version;
    ReleaseSRWLockExclusive(&t->lock);
    return dq_timer_request(t, running);
}
static HRESULT STDMETHODCALLTYPE dqt_start(DqTimer *s) { return dq_timer_set(DQ_TIMER_OF(s), TRUE); }
static HRESULT STDMETHODCALLTYPE dqt_stop(DqTimer *s) { return dq_timer_set(DQ_TIMER_OF(s), FALSE); }
static HRESULT STDMETHODCALLTYPE dqt_add_tick(DqTimer *s, DqTickHandler *handler, EventRegistrationToken *token) {
    DqTimerObject *t = DQ_TIMER_OF(s);
    return dq_subscribe(&t->lock, &t->tick, (IUnknown *)handler, token);
}
static HRESULT STDMETHODCALLTYPE dqt_remove_tick(DqTimer *s, EventRegistrationToken token) {
    DqTimerObject *t = DQ_TIMER_OF(s);
    return dq_unsubscribe(&t->lock, &t->tick, token);
}
static const __x_ABI_CWindows_CSystem_CIDispatcherQueueTimerVtbl dqt_vt = {
    INSPECT_SLOTS(dqt), dqt_get_interval, dqt_put_interval, dqt_get_running, dqt_get_repeating, dqt_put_repeating,
    dqt_start, dqt_stop, dqt_add_tick, dqt_remove_tick};
static const Binding dq_timer_bindings[] = {{&iid_dq_timer, &dqt_vt}};
static void dq_destroy_timer(Object *o) {
    DqTimerObject *t = (DqTimerObject *)o;
    dq_clear(&t->tick);
    if (t->queue)
        drop(&t->queue->base);
}

/* ---- 關閉流程（所屬執行緒） ---- */
static Action *dq_pending_action(void) {
    Action *a = make_object(sizeof(Action), NULL, 0, L"Windows.Foundation.IAsyncAction", destroy_action);
    if (!a)
        return NULL;
    a->binding[0] = (Binding){&iid_async_action, &action_vt};
    a->binding[1] = (Binding){&iid_async_info, &ainfo_vt};
    rebind(&a->base, a->binding, 2);
    InitializeSRWLock(&a->lock);
    a->status = Started;
    a->id = (UINT32)InterlockedIncrement(&async_ids);
    return a;
}
static void dq_complete_action(Action *a, HRESULT hr) {
    AcquireSRWLockExclusive(&a->lock);
    if (a->status == Started) {
        a->status = FAILED(hr) ? Error : Completed;
        a->error = hr;
    }
    ReleaseSRWLockExclusive(&a->lock);
    action_fire(a);
}
/* 關閉的最後階段：不再接受工作，執行已排入的工作，觸發 ShutdownCompleted，停止計時器、銷毀視窗並完成非同步作業。
   最後釋放執行緒關聯持有的引用，之後不可再使用 q。 */
static void dq_finish(DqQueueObject *q) {
    AcquireSRWLockExclusive(&q->lock);
    BOOL first = !q->finished;
    q->finished = TRUE;
    q->state = DQ_STOPPED;
    ReleaseSRWLockExclusive(&q->lock);
    if (!first)
        return;
    for (;;) {
        AcquireSRWLockExclusive(&q->lock);
        DqHandler *handler = dq_pop_locked(q);
        ReleaseSRWLockExclusive(&q->lock);
        if (!handler)
            break;
        dq_run(handler);
    }
    UINT32 count;
    IUnknown **list = dq_snapshot(&q->lock, &q->completed, &count);
    for (UINT32 i = 0; i < count; ++i) {
        DqCompletedHandler *h = (DqCompletedHandler *)list[i];
        h->lpVtbl->Invoke(h, (DqQueue *)&q->base.view[0], NULL);
        IUnknown_Release(list[i]);
    }
    dispose_memory(list);
    /* 兩份事件都不會再觸發：取走處理常式，切斷處理常式捕捉佇列造成的循環引用 */
    AcquireSRWLockExclusive(&q->lock);
    DqSubscriptions starting = q->starting, completed = q->completed;
    q->starting = (DqSubscriptions){0};
    q->completed = (DqSubscriptions){0};
    ReleaseSRWLockExclusive(&q->lock);
    dq_clear(&starting);
    dq_clear(&completed);
    AcquireSRWLockExclusive(&q->lock);
    DqTimerObject *timers = q->running;
    q->running = NULL;
    HWND window = q->window;
    q->window = NULL;
    Action *action = q->shutdown;
    if (action)
        retain(&action->base);
    ReleaseSRWLockExclusive(&q->lock);
    while (timers) {
        DqTimerObject *next = timers->next_running;
        timers->next_running = NULL;
        if (window)
            KillTimer(window, (UINT_PTR)timers);
        AcquireSRWLockExclusive(&timers->lock);
        timers->running = FALSE;
        ReleaseSRWLockExclusive(&timers->lock);
        drop(&timers->base);
        timers = next;
    }
    if (window) {
        MSG message;
        while (PeekMessageW(&message, window, DQ_TIMER, DQ_TIMER, PM_REMOVE)) {
            DqTimerObject *t = (DqTimerObject *)message.lParam;
            InterlockedDecrement(&t->requests);
            AcquireSRWLockExclusive(&t->lock);
            t->running = FALSE;
            ReleaseSRWLockExclusive(&t->lock);
            drop(&t->base);
        }
        SetWindowLongPtrW(window, GWLP_USERDATA, 0);
        DestroyWindow(window);
    }
    BOOL registered = dq_unregister(q);
    if (action) {
        dq_complete_action(action, S_OK);
        drop(&action->base);
    }
    if (q->dedicated)
        PostQuitMessage(0);
    if (registered)
        drop(&q->base);
}
/* 釋放一份延遲（觸發 ShutdownStarting 本身也算一份）；全部釋放時起不再接受工作，並進入最後階段。
   其他執行緒送不出 DQ_FINISH 時，由所屬執行緒的看門狗計時器（DQ_FINISH_TIMER）接手。 */
static void dq_release_deferral(DqQueueObject *q) {
    AcquireSRWLockExclusive(&q->lock);
    BOOL last = q->deferrals > 0 && --q->deferrals == 0;
    if (last)
        q->state = DQ_DRAINING;
    BOOL posted = last && q->window && PostMessageW(q->window, DQ_FINISH, 0, 0);
    ReleaseSRWLockExclusive(&q->lock);
    if (last && !posted && GetCurrentThreadId() == q->thread)
        dq_finish(q);
}
#define DQ_DEFERRAL_OF(s) ((DqDeferralObject *)owner(s))
static void dq_deferral_complete(DqDeferralObject *d) {
    if (d->queue && !InterlockedExchange(&d->done, 1))
        dq_release_deferral(d->queue);
}
INSPECT_METHODS(DqDeferral, dqd)
static HRESULT STDMETHODCALLTYPE dqd_complete(DqDeferral *s) {
    dq_deferral_complete(DQ_DEFERRAL_OF(s));
    return S_OK;
}
INSPECT_METHODS(DqClosable, dqx)
static HRESULT STDMETHODCALLTYPE dqx_close(DqClosable *s) {
    dq_deferral_complete(DQ_DEFERRAL_OF(s));
    return S_OK;
}
static const __x_ABI_CWindows_CFoundation_CIDeferralVtbl dqd_vt = {INSPECT_SLOTS(dqd), dqd_complete};
static const __x_ABI_CWindows_CFoundation_CIClosableVtbl dqx_vt = {INSPECT_SLOTS(dqx), dqx_close};
static const Binding dq_deferral_bindings[] = {{&iid_dq_deferral, &dqd_vt}, {&iid_dq_closable, &dqx_vt}};
static void dq_destroy_deferral(Object *o) {
    DqDeferralObject *d = (DqDeferralObject *)o;
    dq_deferral_complete(d);
    if (d->queue)
        drop(&d->queue->base);
}
#define DQ_ARGS_OF(s) ((DqArgsObject *)owner(s))
INSPECT_METHODS(DqStartingArgs, dqa)
static HRESULT STDMETHODCALLTYPE dqa_deferral(DqStartingArgs *s, DqDeferral **out) {
    CHECK_OUT(out);
    *out = NULL;
    DqQueueObject *q = DQ_ARGS_OF(s)->queue;
    DqDeferralObject *d = make_object(sizeof(DqDeferralObject), dq_deferral_bindings, 2, L"Windows.Foundation.Deferral", dq_destroy_deferral);
    if (!d)
        return E_OUTOFMEMORY;
    /* 觸發期間或仍有其他延遲時才計數；關閉已進入最後階段時傳回已完成的延遲。 */
    AcquireSRWLockExclusive(&q->lock);
    BOOL counted = q->deferrals > 0;
    if (counted)
        ++q->deferrals;
    ReleaseSRWLockExclusive(&q->lock);
    retain(&q->base);
    d->queue = q;
    d->done = counted ? 0 : 1;
    return publish(&d->base, &iid_dq_deferral, (void **)out);
}
static const __x_ABI_CWindows_CSystem_CIDispatcherQueueShutdownStartingEventArgsVtbl dqa_vt = {INSPECT_SLOTS(dqa), dqa_deferral};
static const Binding dq_args_bindings[] = {{&iid_dq_starting_args, &dqa_vt}};
static void dq_destroy_args(Object *o) {
    DqArgsObject *a = (DqArgsObject *)o;
    if (a->queue)
        drop(&a->queue->base);
}
static void dq_begin_shutdown(DqQueueObject *q) {
    AcquireSRWLockExclusive(&q->lock);
    BOOL first = q->state == DQ_RUNNING;
    if (first) {
        q->state = DQ_STARTING;
        q->deferrals = 1;
        if (q->window)
            SetTimer(q->window, DQ_FINISH_TIMER, 50, NULL); /* 看門狗：延遲全部完成而 DQ_FINISH 送不出去時接手 */
    }
    ReleaseSRWLockExclusive(&q->lock);
    if (!first)
        return;
    DqArgsObject *args = make_object(sizeof(DqArgsObject), dq_args_bindings, 1, L"Windows.System.DispatcherQueueShutdownStartingEventArgs", dq_destroy_args);
    if (args) {
        retain(&q->base);
        args->queue = q;
        UINT32 count;
        IUnknown **list = dq_snapshot(&q->lock, &q->starting, &count);
        for (UINT32 i = 0; i < count; ++i) {
            DqStartingHandler *h = (DqStartingHandler *)list[i];
            h->lpVtbl->Invoke(h, (DqQueue *)&q->base.view[0], (DqStartingArgs *)&args->base.view[0]);
            IUnknown_Release(list[i]);
        }
        dispose_memory(list);
        drop(&args->base);
    }
    dq_release_deferral(q); /* 之後不可再使用 q（可能已在最後階段釋放） */
}

/* ---- 訊息專用視窗 ---- */
/* 所屬執行緒：取出並執行一個工作（idle 為 Low 工作的延後計時器觸發）。只剩 Low 工作而執行緒還有輸入、重繪、posted 或 sent 訊息時，
   改設延後計時器（WM_TIMER 在這些訊息之後才取出）並且不再補送喚醒；高優先權工作排入時仍會送出喚醒，不受延後影響。
   共享鎖的預查只決定要不要在鎖外查詢訊息狀態；是否只剩 Low 在取出工作的同一個獨占區段內重新判斷，預查之後排入的 High／Normal 工作
   （woken 仍為 TRUE 而沒有補送喚醒）在這裡照常取出。 */
static void dq_dispatch(DqQueueObject *q, BOOL idle) {
    AcquireSRWLockShared(&q->lock);
    BOOL hint = q->state != DQ_STOPPED && !q->first && !q->head[0] && !q->head[1] && q->head[2];
    ReleaseSRWLockShared(&q->lock);
    BOOL busy = hint && !idle && HIWORD(GetQueueStatus(QS_INPUT | QS_PAINT | QS_POSTMESSAGE | QS_SENDMESSAGE)) != 0;
    DqHandler *handler = NULL;
    AcquireSRWLockExclusive(&q->lock);
    if (idle)
        q->idle = FALSE;
    else
        q->woken = FALSE;
    if (q->state != DQ_STOPPED && q->window) {
        BOOL low_only = !q->first && !q->head[0] && !q->head[1] && q->head[2];
        if (busy && low_only && (q->idle || SetTimer(q->window, DQ_IDLE_TIMER, USER_TIMER_MINIMUM, NULL)))
            q->idle = TRUE;
        else {
            handler = dq_pop_locked(q);
            if (dq_pending_locked(q))
                dq_post_wake_locked(q);
        }
    }
    ReleaseSRWLockExclusive(&q->lock);
    if (handler)
        dq_run(handler);
}
static LRESULT CALLBACK dq_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    DqQueueObject *q = (DqQueueObject *)GetWindowLongPtrW(window, GWLP_USERDATA);
    if (q)
        switch (message) {
        case DQ_WAKE:
            dq_dispatch(q, FALSE);
            return 0;
        case WM_TIMER:
            if (wparam == DQ_IDLE_TIMER || wparam == DQ_RETRY_TIMER) {
                KillTimer(window, wparam);
                dq_dispatch(q, wparam == DQ_IDLE_TIMER);
            } else if (wparam == DQ_FINISH_TIMER) {
                AcquireSRWLockShared(&q->lock);
                LONG state = q->state;
                ReleaseSRWLockShared(&q->lock);
                if (state == DQ_DRAINING)
                    dq_finish(q);
                else if (state == DQ_STOPPED)
                    KillTimer(window, wparam);
            } else
                dq_timer_fire(q, (UINT_PTR)wparam);
            return 0;
        case DQ_TIMER: {
            DqTimerObject *t = (DqTimerObject *)lparam;
            dq_timer_apply(t, TRUE);
            drop(&t->base);
            return 0;
        }
        case DQ_SHUTDOWN:
            dq_begin_shutdown(q);
            return 0;
        case DQ_FINISH:
            dq_finish(q);
            return 0;
        default:
            break;
        }
    return DefWindowProcW(window, message, wparam, lparam);
}
static HMODULE dq_module(void) {
    HMODULE module = NULL;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)(void *)dq_proc, &module);
    return module;
}
static INIT_ONCE dq_class_once = INIT_ONCE_STATIC_INIT;
static BOOL CALLBACK dq_register_class(PINIT_ONCE once, PVOID parameter, PVOID *context) {
    (void)once;
    (void)parameter;
    (void)context;
    WNDCLASSEXW wc = {0};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = dq_proc;
    wc.hInstance = dq_module();
    wc.lpszClassName = DQ_CLASS;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        return FALSE;
    /* 類別的視窗程序在本 DLL 內，而類別從不登出：釘住模組，避免 CoFreeUnusedLibraries 卸載後留下懸空的視窗程序。 */
    HMODULE pinned = NULL;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, (LPCWSTR)(void *)dq_proc, &pinned);
    return TRUE;
}
/* 在目前執行緒建立佇列視窗並登錄執行緒關聯 */
static HRESULT dq_attach(DqQueueObject *q) {
    if (!InitOnceExecuteOnce(&dq_class_once, dq_register_class, NULL, NULL))
        return dq_last_error();
    q->thread = GetCurrentThreadId();
    if (!dq_register(q))
        return HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
    HWND window = CreateWindowExW(0, DQ_CLASS, NULL, 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, dq_module(), NULL);
    if (!window) {
        HRESULT hr = dq_last_error();
        if (dq_unregister(q))
            drop(&q->base);
        return hr;
    }
    SetWindowLongPtrW(window, GWLP_USERDATA, (LONG_PTR)q);
    AcquireSRWLockExclusive(&q->lock);
    q->window = window;
    ReleaseSRWLockExclusive(&q->lock);
    return S_OK;
}
typedef struct {
    DqQueueObject *queue;
    INT32 apartment;
    HANDLE ready;
    HRESULT hr;
    HMODULE module; /* 執行緒持有的模組引用，以 FreeLibraryAndExitThread 釋放 */
} DqStart;
static DWORD WINAPI dq_thread(LPVOID parameter) {
    DqStart *start = parameter;
    DqQueueObject *q = start->queue;
    HMODULE module = start->module;
    BOOL ro = FALSE, com = FALSE;
    HRESULT hr = S_OK;
    if (start->apartment == 1) {
        hr = RoInitialize(RO_INIT_SINGLETHREADED);
        ro = SUCCEEDED(hr);
    } else if (start->apartment == 2) {
        hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
        com = SUCCEEDED(hr);
    }
    if (SUCCEEDED(hr))
        hr = dq_attach(q);
    start->hr = hr;
    SetEvent(start->ready); /* 之後 start 不再有效 */
    if (SUCCEEDED(hr)) {
        MSG message;
        while (GetMessageW(&message, NULL, 0, 0) > 0) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    if (ro)
        RoUninitialize();
    if (com)
        CoUninitialize();
    if (module)
        FreeLibraryAndExitThread(module, 0);
    return 0;
}

/* ---- 佇列 ---- */
#define DQ_QUEUE_OF(s) ((DqQueueObject *)owner(s))
static HRESULT dq_enqueue(DqQueueObject *q, INT32 priority, DqHandler *handler, boolean *out) {
    CHECK_OUT(out);
    *out = FALSE;
    if (!handler)
        return E_INVALIDARG;
    DqWork *w = alloc_zero(sizeof(DqWork));
    if (!w)
        return E_OUTOFMEMORY;
    unsigned lane = priority > 0 ? 0 : priority < 0 ? 2 : 1;
    AcquireSRWLockExclusive(&q->lock);
    /* 關閉的延遲全部完成後不再接受；喚醒送不出去時也不接受（工作不會被執行） */
    BOOL accepted = (q->state == DQ_RUNNING || q->state == DQ_STARTING) && dq_post_wake_locked(q);
    if (accepted) {
        handler->lpVtbl->AddRef(handler);
        w->handler = handler;
        if (!q->first_used) { /* 建立後第一個排入的工作不論優先權最先執行 */
            q->first_used = TRUE;
            q->first = w;
        } else {
            if (q->tail[lane])
                q->tail[lane]->next = w;
            else
                q->head[lane] = w;
            q->tail[lane] = w;
        }
    }
    ReleaseSRWLockExclusive(&q->lock);
    if (!accepted)
        dispose_memory(w);
    *out = (boolean)(accepted != FALSE);
    return S_OK;
}
INSPECT_METHODS(DqQueue, dqq)
static HRESULT STDMETHODCALLTYPE dqq_create_timer(DqQueue *s, DqTimer **out) {
    CHECK_OUT(out);
    *out = NULL;
    DqTimerObject *t = make_object(sizeof(DqTimerObject), dq_timer_bindings, 1, L"Windows.System.DispatcherQueueTimer", dq_destroy_timer);
    if (!t)
        return E_OUTOFMEMORY;
    InitializeSRWLock(&t->lock);
    t->queue = DQ_QUEUE_OF(s);
    retain(&t->queue->base);
    t->repeating = TRUE; /* 預設重複觸發 */
    return publish(&t->base, &iid_dq_timer, (void **)out);
}
static HRESULT STDMETHODCALLTYPE dqq_enqueue(DqQueue *s, DqHandler *handler, boolean *out) {
    return dq_enqueue(DQ_QUEUE_OF(s), 0, handler, out);
}
static HRESULT STDMETHODCALLTYPE dqq_enqueue_priority(DqQueue *s, __x_ABI_CWindows_CSystem_CDispatcherQueuePriority priority, DqHandler *handler,
                                                     boolean *out) {
    return dq_enqueue(DQ_QUEUE_OF(s), (INT32)priority, handler, out);
}
static HRESULT STDMETHODCALLTYPE dqq_add_starting(DqQueue *s, DqStartingHandler *handler, EventRegistrationToken *token) {
    DqQueueObject *q = DQ_QUEUE_OF(s);
    return dq_subscribe(&q->lock, &q->starting, (IUnknown *)handler, token);
}
static HRESULT STDMETHODCALLTYPE dqq_remove_starting(DqQueue *s, EventRegistrationToken token) {
    DqQueueObject *q = DQ_QUEUE_OF(s);
    return dq_unsubscribe(&q->lock, &q->starting, token);
}
static HRESULT STDMETHODCALLTYPE dqq_add_completed(DqQueue *s, DqCompletedHandler *handler, EventRegistrationToken *token) {
    DqQueueObject *q = DQ_QUEUE_OF(s);
    return dq_subscribe(&q->lock, &q->completed, (IUnknown *)handler, token);
}
static HRESULT STDMETHODCALLTYPE dqq_remove_completed(DqQueue *s, EventRegistrationToken token) {
    DqQueueObject *q = DQ_QUEUE_OF(s);
    return dq_unsubscribe(&q->lock, &q->completed, token);
}
INSPECT_METHODS(DqQueue2, dqq2)
static HRESULT STDMETHODCALLTYPE dqq2_access(DqQueue2 *s, boolean *out) {
    CHECK_OUT(out);
    *out = (boolean)(GetCurrentThreadId() == DQ_QUEUE_OF(s)->thread);
    return S_OK;
}
static const __x_ABI_CWindows_CSystem_CIDispatcherQueueVtbl dqq_vt = {
    INSPECT_SLOTS(dqq), dqq_create_timer, dqq_enqueue, dqq_enqueue_priority,
    dqq_add_starting, dqq_remove_starting, dqq_add_completed, dqq_remove_completed};
static const __x_ABI_CWindows_CSystem_CIDispatcherQueue2Vtbl dqq2_vt = {INSPECT_SLOTS(dqq2), dqq2_access};
static const Binding dq_queue_bindings[] = {{&iid_dq_queue, &dqq_vt}, {&iid_dq_queue2, &dqq2_vt}};
static void dq_destroy_queue(Object *o) {
    DqQueueObject *q = (DqQueueObject *)o;
    for (;;) {
        DqHandler *handler = dq_pop_locked(q);
        if (!handler)
            break;
        handler->lpVtbl->Release(handler);
    }
    dq_clear(&q->starting);
    dq_clear(&q->completed);
    if (q->shutdown)
        drop(&q->shutdown->base);
}

/* ---- 控制器 ---- */
#define DQ_CONTROLLER_OF(s) ((DqControllerObject *)owner(s))
INSPECT_METHODS(DqController, dqc)
static HRESULT STDMETHODCALLTYPE dqc_queue(DqController *s, DqQueue **out) {
    CHECK_OUT(out);
    return query(&DQ_CONTROLLER_OF(s)->queue->base, &iid_dq_queue, (void **)out);
}
static HRESULT STDMETHODCALLTYPE dqc_shutdown(DqController *s, IAsyncAction **out) {
    CHECK_OUT(out);
    *out = NULL;
    DqQueueObject *q = DQ_CONTROLLER_OF(s)->queue;
    AcquireSRWLockExclusive(&q->lock);
    Action *a = q->shutdown;
    BOOL created = FALSE, posted = FALSE, owner = GetCurrentThreadId() == q->thread;
    DWORD error = 0;
    if (!a && (a = dq_pending_action())) {
        created = TRUE;
        posted = q->window && PostMessageW(q->window, DQ_SHUTDOWN, 0, 0);
        if (!posted)
            error = GetLastError();
        /* 佇列持有建構時的引用。送出失敗的非所屬執行緒不公開作業（同一個鎖區段內決定），後續呼叫端不會拿到永遠不完成的作業，
           而是自行重試送出；所屬執行緒直接開始關閉，作業一定會完成。 */
        if (posted || owner)
            q->shutdown = a;
    }
    if (a && q->shutdown == a)
        retain(&a->base); /* 交給呼叫端 */
    ReleaseSRWLockExclusive(&q->lock);
    if (!a)
        return E_OUTOFMEMORY;
    if (created && !posted) {
        if (!owner) {
            drop(&a->base);
            return error ? HRESULT_FROM_WIN32(error) : E_FAIL;
        }
        dq_begin_shutdown(q); /* 控制器仍持有 q */
    }
    return publish(&a->base, &iid_async_action, (void **)out);
}
static const __x_ABI_CWindows_CSystem_CIDispatcherQueueControllerVtbl dqc_vt = {INSPECT_SLOTS(dqc), dqc_queue, dqc_shutdown};
static const Binding dq_controller_bindings[] = {{&iid_dq_controller, &dqc_vt}};
static void dq_destroy_controller(Object *o) {
    DqControllerObject *c = (DqControllerObject *)o;
    if (c->queue)
        drop(&c->queue->base);
}
/* type：1 專用執行緒、2 目前執行緒；apartment：0 不初始化 COM、1 ASTA、2 STA（只用於專用執行緒） */
static HRESULT dq_create(INT32 type, INT32 apartment, DqController **out) {
    *out = NULL;
    DqControllerObject *c = make_object(sizeof(DqControllerObject), dq_controller_bindings, 1, L"Windows.System.DispatcherQueueController", dq_destroy_controller);
    if (!c)
        return E_OUTOFMEMORY;
    DqQueueObject *q = make_object(sizeof(DqQueueObject), dq_queue_bindings, 2, L"Windows.System.DispatcherQueue", dq_destroy_queue);
    if (!q) {
        drop(&c->base);
        return E_OUTOFMEMORY;
    }
    InitializeSRWLock(&q->lock);
    c->queue = q;
    HRESULT hr;
    if (type == 2)
        hr = dq_attach(q);
    else {
        q->dedicated = TRUE;
        DqStart start = {q, apartment, CreateEventW(NULL, TRUE, FALSE, NULL), E_FAIL, NULL};
        if (!start.ready)
            hr = dq_last_error();
        else {
            GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (LPCWSTR)(void *)dq_thread, &start.module);
            HANDLE thread = CreateThread(NULL, 0, dq_thread, &start, 0, NULL);
            if (!thread) {
                hr = dq_last_error();
                if (start.module)
                    FreeLibrary(start.module);
            } else {
                WaitForSingleObject(start.ready, INFINITE);
                hr = start.hr;
                CloseHandle(thread);
            }
            CloseHandle(start.ready);
        }
    }
    if (FAILED(hr)) {
        drop(&c->base);
        return hr;
    }
    return publish(&c->base, &iid_dq_controller, (void **)out);
}
typedef struct {
    DWORD dwSize;
    INT32 threadType;
    INT32 apartmentType;
} DqOptions; /* DispatcherQueueOptions（dispatcherqueue.h，12 位元組，以值傳遞） */
HRESULT WINAPI CreateDispatcherQueueController(DqOptions options, DqController **out) {
    CHECK_OUT(out);
    *out = NULL;
    if (options.dwSize != sizeof(DqOptions) || (options.threadType != 1 && options.threadType != 2) || options.apartmentType < 0 ||
        options.apartmentType > 2)
        return E_INVALIDARG;
    return dq_create(options.threadType, options.apartmentType, out);
}

/* ---- 啟用工廠：DispatcherQueue.GetForCurrentThread、DispatcherQueueController.CreateOnDedicatedThread ---- */
INSPECT_METHODS(DqStatics, dqs)
static HRESULT STDMETHODCALLTYPE dqs_current(DqStatics *s, DqQueue **out) {
    (void)s;
    CHECK_OUT(out);
    *out = NULL;
    DqQueueObject *q = dq_current();
    return q ? publish(&q->base, &iid_dq_queue, (void **)out) : S_OK; /* 目前執行緒沒有佇列時傳回 NULL */
}
INSPECT_METHODS(DqControllerStatics, dqcs)
static HRESULT STDMETHODCALLTYPE dqcs_dedicated(DqControllerStatics *s, DqController **out) {
    (void)s;
    CHECK_OUT(out);
    return dq_create(1, 0, out);
}
static const __x_ABI_CWindows_CSystem_CIDispatcherQueueStaticsVtbl dqs_vt = {INSPECT_SLOTS(dqs), dqs_current};
static const __x_ABI_CWindows_CSystem_CIDispatcherQueueControllerStaticsVtbl dqcs_vt = {INSPECT_SLOTS(dqcs), dqcs_dedicated};
static const Binding dispatcher_queue_factory_bindings[] = {{&iid_activation, &activation_none_vt}, {&iid_dq_statics, &dqs_vt}};
static const Binding dispatcher_controller_factory_bindings[] = {{&iid_activation, &activation_none_vt}, {&iid_dq_controller_statics, &dqcs_vt}};
