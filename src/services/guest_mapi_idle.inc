/* 排程執行緒只等事件或下一個期限，回呼經既有 MAPI 訊息視窗回到初始化執行緒。 */
#include <mapiutil.h>

typedef struct IdleRoutine {
    struct IdleRoutine *next;
    UINT_PTR tag;
    PFNIDLE callback;
    void *context;
    short priority;
    USHORT options;
    ULONG centiseconds;
    ULONGLONG last_wall,last_awake,order;
    DWORD last_input;
    BOOL ran;
} IdleRoutine;

typedef struct {
    UINT_PTR generation;
    unsigned users;
    MapiPort *port;
    IMalloc *allocator;
    HWND window;
    HANDLE wake,worker;
    IdleRoutine *routines;
    ULONGLONG order,defer_until,sampled_at,input_wall,input_awake;
    DWORD input_stamp;
    BOOL closing,posted,running,sampled;
} MapiIdle;
typedef struct {ULONGLONG wall,awake; DWORD input;} IdleClock;

static SRWLOCK idle_lock=SRWLOCK_INIT;
static MapiIdle *idle_engine;
static UINT_PTR idle_serial;

static UINT_PTR next_idle_tag(void){
    if(!++idle_serial)++idle_serial;
    return idle_serial;
}
static IdleClock idle_clock(void){
    LASTINPUTINFO input={.cbSize=sizeof(input)};
    ULONGLONG ticks;
    IdleClock clock={.wall=GetTickCount64()};
    clock.awake=QueryUnbiasedInterruptTime(&ticks)?ticks/10000:clock.wall;
    GetLastInputInfo(&input);
    clock.input=input.dwTime;
    return clock;
}
static IdleRoutine **idle_slot(FTG tag){
    if(!idle_engine || !tag)return NULL;
    IdleRoutine **slot=&idle_engine->routines;
    while(*slot && (*slot)->tag!=(UINT_PTR)tag)slot=&(*slot)->next;
    return *slot?slot:NULL;
}
static ULONGLONG elapsed_idle_time(ULONGLONG now,ULONGLONG since){
    return now>=since?now-since:0;
}
static ULONGLONG idle_delay(const MapiIdle *engine,const IdleRoutine *task,IdleClock now){
    if(task->options&FIRODISABLED)return UINT64_MAX;
    if((task->options&FIROPERBLOCK) && task->ran && task->last_input==engine->input_stamp)
        return 250; /* 等待下個輸入區段，無其他工作時保持睡眠。 */
    ULONGLONG period=(ULONGLONG)task->centiseconds*10;
    ULONGLONG delay=0,elapsed=elapsed_idle_time(now.awake,task->last_awake);
    ULONGLONG inactive=elapsed_idle_time(now.awake,engine->input_awake);
#ifdef FIRONOADJUSTMENT
    if(task->options&FIRONOADJUSTMENT){
        elapsed=elapsed_idle_time(now.wall,task->last_wall);
        inactive=elapsed_idle_time(now.wall,engine->input_wall);
    }
#endif
    if((task->options&FIROINTERVAL) && elapsed<period)delay=period-elapsed;
    if(task->options&FIROWAIT){
        if(inactive<period && period-inactive>delay)delay=period-inactive;
    }
    // 同優先權輪流執行，每輪讓訊息泵有機會處理使用者事件。
    if(task->ran && elapsed<USER_TIMER_MINIMUM && USER_TIMER_MINIMUM-elapsed>delay)
        delay=USER_TIMER_MINIMUM-elapsed;
    return delay;
}
static IdleRoutine **next_idle_routine(MapiIdle *engine,IdleClock now,BOOL busy,ULONGLONG *delay){
    IdleRoutine **best=NULL;
    *delay=UINT64_MAX;
    // LASTINPUTINFO 只有低 32 位。首次看到新的輸入戳記時還原時間，跨越回捲後沿用完整時刻。
    if(!engine->sampled || now.wall>=engine->sampled_at){
        if(!engine->sampled || engine->input_stamp!=now.input){
            DWORD age=(DWORD)now.wall-now.input;
            engine->input_wall=elapsed_idle_time(now.wall,age);
            engine->input_awake=elapsed_idle_time(now.awake,age);
            engine->input_stamp=now.input;
        }
        engine->sampled=TRUE;engine->sampled_at=now.wall;
    }
    for(IdleRoutine **slot=&engine->routines;*slot;slot=&(*slot)->next){
        IdleRoutine *task=*slot;
        ULONGLONG wait=idle_delay(engine,task,now);
        if(!wait && busy && task->priority<=PRIUSER)wait=USER_TIMER_MINIMUM;
        if(wait<*delay)*delay=wait;
        if(!wait && (!best || task->priority>(*best)->priority ||
                      (task->priority==(*best)->priority && task->order<(*best)->order)))best=slot;
    }
    return best;
}
static DWORD WINAPI idle_worker(void *context){
    MapiIdle *engine=context;
    SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_IDLE);
    for(;;){
        IdleClock now=idle_clock();
        ULONGLONG delay=UINT64_MAX;
        AcquireSRWLockExclusive(&idle_lock);
        if(engine->closing){ReleaseSRWLockExclusive(&idle_lock);break;}
        if(!engine->posted && !engine->running){
            if(now.wall<engine->defer_until)delay=engine->defer_until-now.wall;
            else if(next_idle_routine(engine,now,FALSE,&delay)){
                engine->posted=PostMessageW(engine->window,mapi_idle_message,engine->generation,0);
                if(!engine->posted && !IsWindow(engine->window)){
                    ReleaseSRWLockExclusive(&idle_lock);
                    break;
                }
                delay=engine->posted?UINT64_MAX:USER_TIMER_MINIMUM;
            }
        }
        ReleaseSRWLockExclusive(&idle_lock);
        DWORD wait=delay==UINT64_MAX?INFINITE:delay>=INFINITE?INFINITE-1:(DWORD)delay;
        if(WaitForSingleObject(engine->wake,wait)==WAIT_FAILED)break;
    }
    return 0;
}
static void dispatch_mapi_idle(MapiPort *port,UINT_PTR generation){
    IdleClock now=idle_clock();
    BOOL busy=HIWORD(GetQueueStatus(QS_INPUT|QS_PAINT))!=0;
    AcquireSRWLockExclusive(&idle_lock);
    MapiIdle *engine=idle_engine;
    if(!engine || engine->port!=port || engine->generation!=generation || !engine->posted){
        ReleaseSRWLockExclusive(&idle_lock);
        return;
    }
    engine->posted=FALSE;
    ULONGLONG delay;
    IdleRoutine **slot=next_idle_routine(engine,now,busy,&delay);
    if(!slot){
        if(busy && delay==USER_TIMER_MINIMUM)engine->defer_until=now.wall+delay;
        SetEvent(engine->wake);
        ReleaseSRWLockExclusive(&idle_lock);
        return;
    }
    IdleRoutine *task=*slot;
    PFNIDLE callback=task->callback;
    void *parameter=task->context;
    task->last_input=engine->input_stamp;
    task->last_wall=now.wall;task->last_awake=now.awake;
    task->order=++engine->order;task->ran=TRUE;
    if(task->options&FIROONCEONLY){*slot=task->next;HeapFree(GetProcessHeap(),0,task);}
    engine->running=TRUE;
    ReleaseSRWLockExclusive(&idle_lock);

    callback(parameter); /* 回呼可變更或移除自己，也可結束整個引擎。 */

    AcquireSRWLockExclusive(&idle_lock);
    if(idle_engine && idle_engine->generation==generation){
        idle_engine->running=FALSE;
        SetEvent(idle_engine->wake);
    }
    ReleaseSRWLockExclusive(&idle_lock);
}
static void release_idle_engine(MapiIdle *engine){
    if(engine->worker){WaitForSingleObject(engine->worker,INFINITE);CloseHandle(engine->worker);}
    if(engine->wake)CloseHandle(engine->wake);
    while(engine->routines){
        IdleRoutine *task=engine->routines;
        engine->routines=task->next;
        HeapFree(GetProcessHeap(),0,task);
    }
    if(engine->port)drop_port(engine->port);
    IMalloc *allocator=engine->allocator;
    allocator->lpVtbl->Free(allocator,engine);
    allocator->lpVtbl->Release(allocator);
}
LONG WINAPI MAPIInitIdle(void *reserved){
    if(reserved)return 1;
    AcquireSRWLockExclusive(&idle_lock);
    if(idle_engine){++idle_engine->users;ReleaseSRWLockExclusive(&idle_lock);return 0;}
    ReleaseSRWLockExclusive(&idle_lock);
    IMalloc *allocator=acquire_mapi_allocator();
    if(!allocator)return 1;
    MapiIdle *engine=allocator->lpVtbl->Alloc(allocator,sizeof(*engine));
    if(!engine){allocator->lpVtbl->Release(allocator);return 1;}
    *engine=(MapiIdle){.allocator=allocator};
    engine->port=current_port();
    if(engine->port)engine->window=engine->port->window;
    engine->wake=CreateEventW(NULL,FALSE,FALSE,NULL);
    LONG result=1;
    AcquireSRWLockExclusive(&idle_lock);
    if(idle_engine){++idle_engine->users;result=0;}
    else if(engine->port && engine->wake){
        engine->generation=next_idle_tag();engine->users=1;
        engine->worker=CreateThread(NULL,0,idle_worker,engine,0,NULL);
        if(engine->worker){idle_engine=engine;engine=NULL;result=0;}
    }
    ReleaseSRWLockExclusive(&idle_lock);
    if(engine)release_idle_engine(engine);
    return result;
}
void WINAPI MAPIDeinitIdle(void){
    MapiIdle *retired=NULL;
    AcquireSRWLockExclusive(&idle_lock);
    if(idle_engine && !--idle_engine->users){
        retired=idle_engine;idle_engine=NULL;
        retired->closing=TRUE;
        SetEvent(retired->wake);
    }
    ReleaseSRWLockExclusive(&idle_lock);
    if(retired)release_idle_engine(retired);
}
FTG WINAPI FtgRegisterIdleRoutine(PFNIDLE callback,void *context,short priority,ULONG period,USHORT options){
    if(!callback || ((options&FIROWAIT) && (options&FIROINTERVAL)))return NULL;
    IdleClock now=idle_clock();
    AcquireSRWLockExclusive(&idle_lock);
    MapiIdle *engine=idle_engine;
    IdleRoutine *task=engine?HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,sizeof(*task)):NULL;
    FTG tag=NULL;
    if(task){
        task->tag=next_idle_tag();tag=(FTG)task->tag;
        task->callback=callback;task->context=context;task->priority=priority;
        task->centiseconds=period;task->options=options;
        task->last_awake=now.awake;task->last_wall=now.wall;
        task->order=++engine->order;task->next=engine->routines;engine->routines=task;
        SetEvent(engine->wake);
    }
    ReleaseSRWLockExclusive(&idle_lock);
    return tag;
}
void WINAPI DeregisterIdleRoutine(FTG tag){
    AcquireSRWLockExclusive(&idle_lock);
    IdleRoutine **slot=idle_slot(tag);
    if(slot){
        IdleRoutine *task=*slot;*slot=task->next;
        HeapFree(GetProcessHeap(),0,task);
        SetEvent(idle_engine->wake);
    }
    ReleaseSRWLockExclusive(&idle_lock);
}
void WINAPI EnableIdleRoutine(FTG tag,BOOL enable){
    AcquireSRWLockExclusive(&idle_lock);
    IdleRoutine **slot=idle_slot(tag);
    if(slot){
        if(enable)(*slot)->options&=~FIRODISABLED;
        else (*slot)->options|=FIRODISABLED;
        SetEvent(idle_engine->wake);
    }
    ReleaseSRWLockExclusive(&idle_lock);
}
void WINAPI ChangeIdleRoutine(FTG tag,PFNIDLE callback,void *context,short priority,ULONG period,USHORT options,USHORT mask){
    if(((mask&FIRCPFN) && !callback) || ((mask&FIRCIRO) && (options&FIROWAIT) && (options&FIROINTERVAL)))return;
    AcquireSRWLockExclusive(&idle_lock);
    IdleRoutine **slot=idle_slot(tag);
    if(slot){
        IdleRoutine *task=*slot;
        if(mask&FIRCPFN)task->callback=callback;
        if(mask&FIRCPV)task->context=context;
        if(mask&FIRCPRI)task->priority=priority;
        if(mask&FIRCCSEC)task->centiseconds=period;
        if(mask&FIRCIRO)task->options=options;
        SetEvent(idle_engine->wake);
    }
    ReleaseSRWLockExclusive(&idle_lock);
}
